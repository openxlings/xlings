module xlings.core.subos.root;

import std;
import xlings.core.state.selection;
import xlings.core.state.store;
import xlings.core.home_config;
import xlings.core.abi;
import xlings.core.version_order;
import luban.subos.root_etc;
import nlohmann.json;
import luban.platform;
import xlings.core.profile;
import xlings.core.config;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.shim;
import xlings.core.xvm.runner;
import luban.subos.rootfs;
import luban.subos.service.generation;
import luban.subos.roles;
import luban.subos.boot;
import luban.subos.home_view;
import xlings.core.subos.store_closure;
import luban.subos.root_view;
import xlings.store;
import xlings.core.xim.retention;
import xlings.compat.companions;

namespace xlings::subos_root {

namespace rf = luban::subos::rootfs;

namespace {

std::expected<nlohmann::json, std::string> read_json(const fs::path& p) {
    std::error_code ec;
    const auto status = fs::symlink_status(p, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return std::unexpected(p.string() + ": cannot be inspected: " + ec.message());
    if (status.type() == fs::file_type::not_found) return nlohmann::json::object();
    if (!fs::is_regular_file(p, ec) || ec)
        return std::unexpected(p.string() + ": is not a readable regular file");
    auto read = luban::platform::read_file(p);
    if (!read) return std::unexpected(p.string() + ": cannot be read: " + read.error().message());
    auto j = nlohmann::json::parse(*read, nullptr, false);
    if (!j.is_object())
        return std::unexpected(p.string() + ": could not be parsed as a JSON object");
    return j;
}

std::expected<rl::Kind, std::string> kind_in(const nlohmann::json& j, const fs::path& file) {
    auto it = j.find("kind");
    if (it == j.end()) return rl::Kind::View;
    if (it->is_string())
        if (auto kind = rl::kind_from_string(it->get<std::string>()); kind) return *kind;
    return std::unexpected(file.string() + ": unknown or invalid SubOS kind");
}

fs::path entry_of(const fs::path& home) { return home / "bin" / "xlings"; }

}  // namespace

rl::Kind kind_of(const fs::path& home, std::string_view name) {
    return read_kind(home, name).value_or(rl::Kind::View);
}

std::expected<rl::Kind, std::string> read_kind(const fs::path& home, std::string_view name) {
    const auto file = luban::subos::HomeView{home}.instance_file(name);
    const auto j = read_json(file);
    if (!j) return std::unexpected(j.error());
    return kind_in(*j, file);
}

std::expected<void, std::string> declare_kind(const fs::path& home, std::string_view name,
                                              rl::Kind kind) {
    const auto file = luban::subos::HomeView{home}.instance_file(name);
    auto j = read_json(file);
    if (!j) return std::unexpected(j.error());
    if (auto previous = kind_in(*j, file); !previous) return std::unexpected(previous.error());
    (*j)["kind"] = std::string(rl::to_string(kind));
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return std::unexpected("cannot create " + file.parent_path().string() + ": " + ec.message());
    try {
        luban::platform::write_file_atomic(file.string(), j->dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(e.what());
    }
    return {};
}

std::optional<std::string> running_host(const fs::path& home) {
    return read_running_host(home).value_or(std::nullopt);
}

std::expected<std::optional<std::string>, std::string> read_running_host(const fs::path& home) {
    const auto anchor = read_json("/etc/xlings/root.json");
    if (!anchor) return std::unexpected(anchor.error());
    auto it = anchor->find("home");
    std::error_code anchor_ec;
    const auto status = fs::symlink_status("/etc/xlings/root.json", anchor_ec);
    if (status.type() == fs::file_type::not_found) return std::nullopt;
    if (it == anchor->end() || !it->is_string())
        return std::unexpected("/etc/xlings/root.json: home must be an absolute path string");
    const auto declared = fs::path(it->get<std::string>());
    if (declared.empty() || !declared.is_absolute() || declared.lexically_normal() != declared)
        return std::unexpected("/etc/xlings/root.json: home must be a nonempty absolute path");
    std::error_code ec;
    if (!fs::equivalent(declared, home, ec)) return std::nullopt;
    return rf::host_of("/", declared);
}

rl::Role role_of(const fs::path& home, std::string_view name) {
    return read_role(home, name).value_or(rl::Role{});
}

std::expected<rl::Role, std::string> read_role(const fs::path& home, std::string_view name) {
    rl::Role r;
    auto host = read_running_host(home);
    if (!host) return std::unexpected(host.error());
    r.host = *host == std::string(name);
    auto c = luban::subos::boot::load(luban::subos::HomeView{home}.boot_file());
    if (!c) return std::unexpected(c.error());
    {
        std::error_code ec;
        if (fs::exists(luban::subos::HomeView{home}.boot_file(), ec))
            r.boot_entry = c->default_entry == name || c->fallback == name
                        || (c->once && *c->once == name);
    }
    return r;
}

fs::path tree_of(const fs::path& home, std::string_view name) {
    if (running_host(home) == std::string(name)) return "/";
    return luban::subos::HomeView{home}.instance(name) / std::string(rf::kTree);
}

rf::Inputs inputs(const fs::path& home, const fs::path& subos_dir,
                  const xvm::Workspace& workspace, const xvm::VersionDB& db) {
    rf::Inputs in;
    in.sysroot_usr = subos_dir / "usr";
    in.sysroot_lib = subos_dir / "lib";
    in.sysroot_share = subos_dir / "share";
    const auto h = home.string();
    std::set<fs::path> seen;
    std::vector<abi::Provider> runtimes;
    const auto runners = Config::runners();
    bool have_xlings = false;
    for (const auto& [target, version] : workspace) {
        auto it = db.find(target);
        if (it == db.end()) continue;
        auto vit = it->second.versions.find(version);
        if (vit == it->second.versions.end()) continue;
        const auto& info = it->second;
        const auto& data = vit->second;
        const auto kind = xvm::effective_kind(info, data);
        const auto source = xvm::effective_source_name(target, info, data, kind);
        const auto dest = xvm::effective_destination_name(target, data, kind, source);
        const fs::path dir = xvm::expand_path(data.path, h);
        if (auto root = store::payload_root(dir); root && seen.insert(*root).second) {
            in.payloads.push_back(*root);
            // <ns>-x-<package>/<version>: a runtime payload is the root's runtime.
            const auto store_name = root->parent_path().filename().string();
            if (const auto x = store_name.find("-x-"); x != std::string::npos)
                if (auto p = abi::provider_at(store_name.substr(x + 3), root->filename().string(), *root))
                    runtimes.push_back(std::move(*p));
        }
        if (kind == "program" && !dest.empty()) {
            if (dest == "xlings") have_xlings = true;
            // The name leads straight to a file the system starts as it is. Any other keeps its shim, which adds the
            // arguments and the environment its recipe registered (vim's $VIM, curl's CA bundle, tmux's terminfo),
            // gives a file of another format its runner, and names a file that is not there. Nothing on
            // the boot path needs that. The shim of xlings is the launcher of the version the generation holds.
            const bool plain = data.alias.empty() && data.envs.empty() && xvm::runner::native(data.format, runners);
            const auto file = plain || dest == "xlings" ? xvm::resolve_executable(source, data.path, h) : fs::path{};
            in.programs.push_back({dest, file.empty() ? entry_of(home) : file});
        } else if (kind == "lib" && !dest.empty()) {
            in.libraries.push_back({dest, dir / source});
        }
    }
    if (!have_xlings) in.programs.push_back({"xlings", entry_of(home)});
    // The programs an older archive placed beside the entry travel with it into every root (`luban`
    // inside a root says where it is and manages it, as it does on the host), and stage-0 stands at a
    // fixed path in every root (part 2 §8.2): what an init's restart hands / to.
    for (const auto& name : compat::companions::v2026_12::beside_the_entry(home / "bin"))
        if (std::ranges::none_of(in.programs, [&](const auto& p) { return p.name == name; }))
            in.programs.push_back({name, home / "bin" / name});
    for (auto& [name, target] : compat::companions::v2026_12::stage0_programs(home, entry_of(home)))
        if (std::ranges::none_of(in.programs, [&](const auto& p) { return p.name == name; }))
            in.programs.push_back({std::move(name), std::move(target)});
    // Its default runtime: each libc it has (the newest, when it has two),
    // and the C++ runtime beside glibc.
    std::vector<abi::Family> families;
    const auto newest = [&](std::string_view package) -> std::optional<abi::Provider> {
        std::optional<abi::Provider> best;
        for (const auto& p : runtimes)
            if (p.package == package && (!best || version_order::compare(best->version, p.version) == std::strong_ordering::less))
                best = p;
        return best;
    };
    for (const auto* libc : {"glibc", "musl"})
        if (auto p = newest(libc))
            if (auto f = abi::family_of(*p)) {
                if (std::string_view(libc) == "glibc") f->cxx = newest("gcc-runtime");
                families.push_back(std::move(*f));
            }
    // The families packages state, of the payloads and of what their records bound through the environment.
    for (auto& f : abi::stated_by(in.payloads)) families.push_back(std::move(f));
    for (auto& [rel, target] : abi::links(families)) in.runtime.emplace_back(rel.generic_string(), target);
    return in;
}

std::expected<void, std::string> restore_selection(const fs::path& home, const fs::path& dir, const nlohmann::json& workspace,
                                                   const nlohmann::json* facts) {
    auto held = subos_selection(home, dir);
    if (!held) return std::unexpected(held.error());
    auto saved = xvm::subos_workspace_from_json(workspace);
    auto selection = std::move(*held).value_or(xvm::SubosWorkspace{});
    selection.active = std::move(saved.active);
    selection.installed = std::move(saved.installed);
    // A generation from before they were kept leaves them as they are.
    if (facts) state::give_facts(selection, *facts);
    try {
        write_subos_selection(home, dir, selection);
        settle_state(home);
    } catch (const std::exception& e) {
        return std::unexpected(std::string(e.what()));
    }
    return {};
}

namespace {

// The keys of a SubOS's manifest that are the scope's own: what it has selected, and what is written of it.
constexpr std::array<std::string_view, 8> kOwnKeys{"workspace", "configured", "host_facts", "aliases", "subos_info", "versions", "installed", "schema"};

nlohmann::json declared_by_template_(const nlohmann::json& manifest) {
    auto out = nlohmann::json::object();
    for (auto it = manifest.begin(); it != manifest.end(); ++it)
        if (!std::ranges::contains(kOwnKeys, it.key())) out[it.key()] = it.value();
    return out;
}

// What the owner file of a system says of its edition: the record of it, and what its template declares.
constexpr std::array<std::string_view, 4> kOfEdition{"edition", "init", "root_abi", "boot"};

void put_edition_(const fs::path& home, const fs::path& dir, const nlohmann::json& given) {
    if (!given.is_object()) return;
    const auto owner = luban::subos::HomeView{home}.instance_file(dir.filename().string());
    if (auto instance = read_json(owner); instance && instance->is_object()) {
        const auto before = *instance;
        for (const auto key : kOfEdition) {
            if (const auto it = given.find(key); it != given.end()) (*instance)[std::string(key)] = *it;
            else instance->erase(std::string(key));
        }
        if (*instance != before) luban::platform::write_file_atomic(owner.string(), instance->dump(2) + "\n");
    }
    const auto file = dir / ".xlings.json";
    if (auto manifest = read_json(file); manifest && manifest->is_object()) {
        const auto wanted = given.value("template", nlohmann::json::object());
        const auto was = declared_by_template_(*manifest);
        if (wanted == was) return;
        for (auto it = was.begin(); it != was.end(); ++it) manifest->erase(it.key());
        for (auto it = wanted.begin(); it != wanted.end(); ++it) (*manifest)[it.key()] = it.value();
        luban::platform::write_file_atomic(file.string(), manifest->dump(2));
    }
}

}  // namespace

nlohmann::json edition_of(const fs::path& home, const fs::path& dir) {
    nlohmann::json out{{"template", nlohmann::json::object()}};
    if (const auto instance = read_json(luban::subos::HomeView{home}.instance_file(dir.filename().string())); instance && instance->is_object())
        for (const auto key : kOfEdition)
            if (const auto it = instance->find(key); it != instance->end()) out[std::string(key)] = *it;
    if (const auto manifest = read_json(dir / ".xlings.json"); manifest && manifest->is_object()) out["template"] = declared_by_template_(*manifest);
    return out;
}

std::expected<void, std::string> follow_generation(const fs::path& home, const fs::path& dir) {
    namespace sv = luban::subos::service;
    if (auto done = sv::settle(dir); !done) return done;
    if (auto done = sv::bring_back(dir); !done) return done;
    const auto facts = sv::facts_of(dir, luban::subos::rootfs::current(dir).value_or(0));
    if (!facts || !facts->selection.is_object()) return {};
    try {
        const auto place = state::place_of_home(home);
        const auto releases = sv::beside(dir, luban::subos::rootfs::current(dir).value_or(0), "releases.json").value_or(nlohmann::json::object());
        for (auto it = releases.begin(); it != releases.end(); ++it)
            if (!state::record(place, it.key())) state::put(place, it.key(), it.value());
        put_edition_(home, dir, facts->origin.value("of", nlohmann::json()));
        state::put_selection_document(dir, facts->selection);
        settle_state(home);
    } catch (const std::exception& e) {
        return std::unexpected(std::string(e.what()));
    }
    return {};
}

std::expected<bool, std::string> restore_packages(const fs::path& home, std::string_view name, int generation) {
    const auto dir = luban::subos::HomeView{home}.instance(name);
    const auto record = dir / "generations" / std::format("{}.workspace.json", generation);
    std::error_code ec;
    if (!fs::is_regular_file(record, ec)) return false;
    const auto saved = read_json(record);
    if (!saved || !saved->contains("workspace"))
        return std::unexpected("cannot read " + record.string() + (saved ? std::string{} : ": " + saved.error()));
    if (auto done = restore_selection(home, dir, (*saved)["workspace"]); !done) return std::unexpected(done.error());
    return true;
}

}  // namespace xlings::subos_root
