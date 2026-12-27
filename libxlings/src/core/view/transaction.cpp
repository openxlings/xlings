module xlings.core.view.transaction;

import std;
import nlohmann.json;
import xlings.core.config;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.store;
import xlings.core.diag;
import xlings.runtime;
import luban.journal;

namespace xlings::view::transaction {

namespace fs = std::filesystem;

namespace {

// The release a program's active version belongs to (a member of a release carries its own version
// string: node's `npm` is at `node-24.15.0`).
// The version in effect for a program: what the scope's workspace names, which a declaration's constraint
// (`^16`) names as the highest installed version it admits (design 2026-12-15 D116).
std::string in_effect_(const xvm::VersionDB& db, const xvm::Workspace& ws, const std::string& program) {
    const auto it = ws.find(program);
    if (it == ws.end()) return {};
    return xvm::match_version(db, program, it->second);
}

bool serves_(const xvm::VersionDB& db, const std::string& active, const std::string& program,
             const std::string& version) {
    if (active.empty()) return false;
    // `version` is a key, or the bare number of a version that no key names alone: another package's of that number
    // does not serve in its place.
    if (active == version || (xvm::strip_namespace(active) == version && !xvm::has_version(db, program, version))) return true;
    if (const auto* vd = xvm::get_vdata(db, program, active); vd && vd->bindingGroup)
        return vd->bindingGroup->rootVersion == version;
    return false;
}

}  // namespace

nlohmann::json scope_record() {
    const auto scope = Config::subos_scope();
    if (scope.project.empty()) return {{"kind", "subos"}, {"name", scope.name}};
    return {{"kind", "project"}, {"dir", scope.project.string()}, {"base", scope.base}};
}

namespace {

// The payload directory a registration's path lies in, when it is `payload`'s: that identity in that store, or, for a
// registration borrowed from another layer, in the store of the layer. The same identity in another store is another
// copy, registered for the scopes that took that one (design 2026-12-27 §9.4).
std::optional<fs::path> root_in_(const xvm::VData& data, const fs::path& payload) {
    auto root = store::payload_root(data.path);
    if (!root || root->filename() != payload.filename()
        || root->parent_path().filename() != payload.parent_path().filename()) return std::nullopt;
    if (data.sourceHome.empty() && !xvm::same_store(*root, payload)) return std::nullopt;
    return root;
}

struct Registration {
    std::string program;
    std::string version;
    fs::path root;
};

std::vector<Registration> registrations_(const xvm::VersionDB& db, const fs::path& payload) {
    std::vector<Registration> out;
    if (payload.empty()) return out;
    for (const auto& [program, info] : db)
        for (const auto& [version, data] : info.versions) {
            if (data.path.empty()) continue;
            if (auto root = root_in_(data, payload)) out.push_back({program, version, *root});
        }
    return out;
}

}  // namespace

std::vector<std::pair<std::string, std::string>> programs_of(const fs::path& payload) {
    std::vector<std::pair<std::string, std::string>> out;
    for (auto& r : registrations_(Config::versions(), payload)) out.emplace_back(std::move(r.program), std::move(r.version));
    return out;
}

bool in_effect(const std::string& program, const std::string& version) {
    Config::reload_state();
    return serves_(Config::versions(), in_effect_(Config::versions(), Config::effective_workspace(), program), program, version);
}

Outcome check(std::span<const Want> wants) {
    luban::journal::Timed timed("postcondition");
    Config::reload_state();
    const auto& db = Config::versions();
    const auto& ws = Config::effective_workspace();
    const auto& installed = Config::workspace_installed();
    Outcome out;
    out.record = {{"scope", scope_record()}, {"targets", nlohmann::json::array()}};
    for (const auto& want : wants) {
        nlohmann::json row{{"package", want.package}, {"version", want.version}};
        std::error_code ec;
        const auto regs = registrations_(db, want.payload);
        // In the store: this store's directory, or the layer's whose payload its registrations name.
        const bool inStore = !want.payload.empty()
            && (fs::is_directory(want.payload, ec)
                || std::ranges::any_of(regs, [](const Registration& r) { std::error_code e; return fs::is_directory(r.root, e); }));
        if (!want.payload.empty()) row["store"] = inStore ? "present" : "absent";
        // Registered in this scope: every program the payload registered, at its version, is one
        // this scope opted into (F3: in the store is not in the scope).
        std::vector<std::pair<std::string, std::string>> programs;
        for (const auto& r : regs) programs.emplace_back(r.program, r.version);
        bool registered = !programs.empty();
        for (const auto& [program, version] : programs) {
            const auto it = installed.find(program);
            if (it == installed.end() || std::ranges::find(it->second, version) == it->second.end()) registered = false;
        }
        if (!want.payload.empty()) row["registered"] = registered ? "yes" : "no";
        if (want.registered && !want.payload.empty() && !inStore)
            out.unmet.push_back({want.package, want.version, std::format("{} is not in the store", want.payload.string())});
        if (want.registered && !programs.empty() && !registered)
            out.unmet.push_back({want.package, want.version, "it is not registered in this scope"});
        if (!want.registered && registered)
            out.unmet.push_back({want.package, want.version, "it is still registered in this scope"});
        nlohmann::json active = nlohmann::json::object();
        for (const auto& program : want.serves) {
            // The version the payload registered the program at, else the one asked for.
            std::string version = want.version;
            for (const auto& [p, v] : programs) if (p == program) version = v;
            const auto now = in_effect_(db, ws, program);
            active[program] = {{"to", version}, {"in_effect", now}};
            if (serves_(db, now, program, version)) continue;
            Unmet u{want.package, want.version,
                    now.empty() ? std::format("{} has no version in effect", program)
                                : std::format("{} is {} in effect, not {}", program, now, version)};
            if (const auto declared = Config::declared_version(program);
                declared && !xvm::declaration_selects(Config::versions(), program, *declared, version)) {
                u.pinned = *declared;
                u.program = program;
            }
            out.unmet.push_back(std::move(u));
        }
        if (!active.empty()) row["active"] = std::move(active);
        out.record["targets"].push_back(std::move(row));
    }
    out.record["satisfied"] = out.satisfied();
    return out;
}

int settle(const Outcome& outcome, EventStream& stream) {
    stream.emit(DataEvent{"scope_change", outcome.record.dump()});
    for (const auto& u : outcome.unmet) {
        if (!u.pinned.empty()) {
            const auto origin = Config::version_origin(u.program);
            std::vector<diag::Action> ways{{"change the declaration and install it", std::format("xlings install {}@{}", u.program, u.version)}};
            if (Config::has_project_config() && origin.declarer == "this project")
                ways.push_back({"or in the shell's SubOS instead", std::format("xlings use {} {} -g", u.program, u.version)});
            diag::emit({
                .code    = "xvm.pinned_by_declaration",
                .summary = std::format("{} is {} in {}'s declaration, so {} does not run here", u.program, u.pinned,
                                       origin.declarer.empty() ? "this scope" : origin.declarer, u.version),
                .source  = origin.source,
                .facts   = {{"to switch", "xlings install writes the new version into the declaration"}},
                .actions = std::move(ways),
            });
            continue;
        }
        stream.emit(ErrorEvent{
            .code = ErrorCode::Internal,
            .message = std::format("{}@{} is not in effect in this scope: {}", u.package, u.version, u.what),
            .recoverable = false,
            .hint = "xlings self doctor --fix",
        });
    }
    return outcome.satisfied() ? 0 : 1;
}

}  // namespace xlings::view::transaction
