module xlings.core.xself.scope_change;

import std;
import nlohmann.json;
import luban.journal;
import luban.platform;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.service.generation;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.log;
import xlings.core.profile;
import xlings.core.state.selection;
import xlings.core.xself.init;
import xlings.core.xvm.commands;
import xlings.core.xvm.db;
import xlings.core.xvm.slice;

namespace xlings::xself {

namespace mat = xvm::materialize;

namespace {

// What a change found, of the targets it concerns.
struct Before {
    std::set<std::string> targets;
    xvm::VersionDB versions;
    xvm::SubosWorkspace selection;
};

fs::path pending_file_(const fs::path& home) { return home / "state" / "pending.json"; }

std::map<fs::path, Before> read_pending_(const fs::path& home) {
    std::map<fs::path, Before> out;
    std::error_code ec;
    if (!fs::exists(pending_file_(home), ec)) return out;
    const auto json = nlohmann::json::parse(luban::platform::read_file_to_string(pending_file_(home).string()), nullptr, false);
    if (!json.is_object() || !json.contains("scopes") || !json["scopes"].is_object()) return out;
    const auto& scopes = json["scopes"];
    for (auto it = scopes.begin(); it != scopes.end(); ++it) {
        const auto& was = it.value();
        if (!was.is_object() || !was.contains("targets") || !was.contains("versions") || !was.contains("workspace")) continue;
        auto& one = out[fs::path(std::u8string(it.key().begin(), it.key().end()))];
        for (const auto& target : was["targets"])
            if (target.is_string()) one.targets.insert(target.get<std::string>());
        one.versions = xvm::versions_from_json(was["versions"]);
        one.selection = xvm::subos_workspace_from_json(was["workspace"]);
    }
    return out;
}

// Of scopes this command does not act in: a project's, which is known where a command runs in it.
std::map<fs::path, Before> elsewhere_;

void write_pending_(const fs::path& home, std::map<fs::path, Before> scopes) {
    scopes.insert(elsewhere_.begin(), elsewhere_.end());
    auto json = nlohmann::json::object();
    for (const auto& [root, was] : scopes) {
        const auto name = root.u8string();
        json[std::string(name.begin(), name.end())] = {
            {"targets", was.targets},
            {"versions", xvm::versions_to_record(was.versions, home.string())},
            {"workspace", xvm::subos_workspace_to_json(was.selection)},
        };
    }
    std::error_code ec;
    fs::create_directories(pending_file_(home).parent_path(), ec);
    luban::platform::write_file_atomic(pending_file_(home).string(),
                                       nlohmann::json{{"format", 1}, {"scopes", std::move(json)}}.dump());
}

}  // namespace

namespace {

// The changes made since the outermost RoutesTogether of a scope was opened: what each was, and what undoes it.
struct Made {
    ScopeChange change;
    ScopeChange back;
};
struct Open {
    int depth { 0 };
    std::vector<Made> made;
};
std::map<fs::path, Open>& scopes_open_() {
    static std::map<fs::path, Open> scopes;
    return scopes;
}

// The first change of a command in a system: its own directories and its selection are made those of the generation in
// effect, where an earlier command was interrupted or made one that was not taken, and are being changed from here on.
std::expected<void, std::string> begin_(const fs::path& scope) {
    std::error_code ec;
    if (state::changing(scope) || !fs::exists(scope / std::string(luban::subos::rootfs::kGenerations), ec)) return {};
    const auto said = state::selection_in_effect(scope);
    if (auto begun = luban::subos::service::begin_change(scope); !begun) return std::unexpected(std::format("{}: {}", scope.filename().string(), begun.error()));
    if (said != state::selection_file(scope)) {
        const auto document = nlohmann::json::parse(luban::platform::read_file_to_string(said.string()), nullptr, false);
        if (!document.is_object()) return std::unexpected(said.string() + ": is not a selection");
        state::put_selection_document(scope, document);
        state::changing(scope, true);
        Config::reload_state();
    }
    state::changing(scope, true);
    return {};
}

}  // namespace

struct ScopeTransaction::State {
    ScopeChange change;
    xvm::VersionDB versionsBefore;
    xvm::Workspace activeBefore;
    xvm::WorkspaceInstalled installedBefore;
    std::map<fs::path, Before> pending;
    std::vector<mat::Prepared> prepared;
    std::vector<mat::Applied> applied;
    std::vector<fs::path> removals;
    fs::path root;
    bool published { false };
    bool registers { false };   // more than a selection changes

    void select(const xvm::Workspace& active, const xvm::WorkspaceInstalled& installed) {
        const auto put = [&](auto& into, const auto& from) {
            for (const auto& target : change.targets)
                if (const auto it = from.find(target); it != from.end()) into.insert_or_assign(target, it->second);
                else into.erase(target);
        };
        put(Config::workspace_mut(), active);
        put(Config::workspace_installed_mut(), installed);
        Config::save_workspace();
    }
    void record(const xvm::VersionDB& versions) {
        if (!registers) return;
        Config::put_versions_of(change.targets, versions);
    }
};

ScopeTransaction::ScopeTransaction(std::unique_ptr<State> state) : state_(std::move(state)) {}
ScopeTransaction::ScopeTransaction(ScopeTransaction&&) noexcept = default;
ScopeTransaction& ScopeTransaction::operator=(ScopeTransaction&&) noexcept = default;
ScopeTransaction::~ScopeTransaction() = default;

std::expected<ScopeTransaction, std::string> ScopeTransaction::prepare(ScopeChange change) {
    auto state = std::make_unique<State>();
    state->change = std::move(change);
    const auto& next = state->change;
    const auto home = Config::paths().homeDir;
    state->root = Config::xvm_artifact_subos_dir();
    if (auto begun = begin_(state->root); !begun) return std::unexpected(begun.error());
    state->versionsBefore = xvm::part_of(Config::versions_view(), next.targets);
    state->activeBefore = xvm::part_of(Config::workspace(), next.targets);
    state->installedBefore = xvm::part_of(Config::workspace_installed(), next.targets);
    const auto versions = xvm::part_of(next.versions, next.targets);
    state->registers = versions != state->versionsBefore;

    const auto add = [&](const fs::path& root, const xvm::Workspace& activeBefore, const xvm::WorkspaceInstalled& installedBefore,
                         const xvm::Workspace& active, const xvm::WorkspaceInstalled& installed) -> std::expected<void, std::string> {
        Before was{ next.targets, xvm::part_of(state->versionsBefore, next.placed),
                    { xvm::part_of(activeBefore, next.targets), xvm::part_of(installedBefore, next.targets) } };
        auto one = mat::prepare_projection_change(state->versionsBefore, was.selection.installed, was.selection.active,
                                                  versions, xvm::part_of(installed, next.targets), xvm::part_of(active, next.targets),
                                                  next.placed, root, root / "lib", home.string(), next.released);
        if (!one) return std::unexpected(one.error());
        state->pending.insert_or_assign(root, std::move(was));
        state->prepared.push_back(std::move(*one));
        return {};
    };
    if (auto own = add(state->root, state->activeBefore, state->installedBefore, next.active, next.installed); !own)
        return std::unexpected(own.error());
    if (next.removes) state->removals = state->prepared.front().removals();
    for (const auto& other : next.others)
        if (auto same = add(other.root, other.active, other.installed, other.active, other.installed); !same)
            return std::unexpected(std::format("{}: {}", other.root.filename().string(), same.error()));
    return ScopeTransaction(std::move(state));
}

std::expected<void, std::string> ScopeTransaction::publish() {
    auto& now = *state_;
    const auto& change = now.change;
    try {
        write_pending_(Config::paths().homeDir, now.pending);
        now.published = true;
        // Who reads without the lock never sees a selection of a release that is not there.
        if (!change.removes) now.record(change.versions);
        now.select(change.active, change.installed);
        for (auto& one : now.prepared) {
            auto done = one.execute(change.placing);
            if (!done) return std::unexpected(done.error());
            now.applied.push_back(std::move(*done));
        }
        if (change.removes) now.record(change.versions);
        if (const auto sync = sync_routes_of(change.targets); !sync.root_error.empty()) return std::unexpected(sync.root_error);
    } catch (const std::exception& error) {
        return std::unexpected(std::string(error.what()));
    }
    return {};
}

std::string ScopeTransaction::undo(std::string why) {
    auto& now = *state_;
    if (!std::exchange(now.published, false)) return why;
    try {
        now.record(now.versionsBefore);
        now.select(now.activeBefore, now.installedBefore);
    } catch (const std::exception& error) {
        why += "; metadata rollback failed: " + std::string(error.what());
    }
    for (auto& done : now.applied | std::views::reverse)
        if (const auto back = done.rollback(); !back) why += "; derived rollback failed: " + back.error();
    now.applied.clear();
    if (const auto sync = sync_shim_tables(); !sync.root_error.empty()) why += "; root rollback refresh failed: " + sync.root_error;
    return why;
}

std::expected<void, std::string> ScopeTransaction::commit() {
    auto& now = *state_;
    for (auto& done : now.applied)
        if (const auto ended = done.commit(); !ended) return std::unexpected(ended.error());
    for (const auto& removed : now.removals) xvm::prune_empty_asset_dirs(removed, now.root);
    if (const auto it = scopes_open_().find(now.root); it != scopes_open_().end() && it->second.depth > 0) {
        auto change = std::move(now.change);
        ScopeChange back{ .name = change.name, .targets = change.targets, .versions = std::move(now.versionsBefore),
                          .active = std::move(now.activeBefore), .installed = std::move(now.installedBefore),
                          .placed = change.placed, .removes = !change.removes, .others = change.others };
        change.placing = {};   // what it told is gone when this is made again
        // Kept until the end of the command, so no more than its own part of the scope.
        change.versions = xvm::part_of(change.versions, change.targets);
        change.active = xvm::part_of(change.active, change.targets);
        change.installed = xvm::part_of(change.installed, change.targets);
        it->second.made.push_back({ std::move(change), std::move(back) });
    }
    return {};
}

namespace {

std::expected<void, std::string> make_(const ScopeChange& change) {
    auto transaction = ScopeTransaction::prepare(change);
    if (!transaction) return std::unexpected(transaction.error());
    if (auto done = transaction->publish(); !done) return std::unexpected(transaction->undo(done.error()));
    return transaction->commit();
}

}  // namespace

RoutesTogether::RoutesTogether() : scope_(Config::xvm_artifact_subos_dir()) {
    if (auto begun = begin_(scope_); !begun) log::warn("{}", begun.error());
    ++scopes_open_()[scope_].depth;
    defer_routes(scope_, true);
}
RoutesTogether::~RoutesTogether() {
    if (open_) end_();
}
void RoutesTogether::end_() {
    open_ = false;
    defer_routes(scope_, false);
    auto& scopes = scopes_open_();
    if (--scopes[scope_].depth == 0) scopes.erase(scope_);
}

std::vector<RoutesTogether::Refused> RoutesTogether::finish(const Relies& relies) {
    if (!open_) return {};
    auto& mine = scopes_open_()[scope_];
    if (mine.depth > 1) {   // the outer one ends them
        end_();
        return {};
    }
    const auto made = std::move(mine.made);
    end_();
    auto sync = sync_shim_tables();
    if (sync.root_error.empty()) return {};
    if (made.empty()) return { { {}, sync.root_error, {} } };

    std::vector<Refused> refused;
    defer_routes(scope_, true);
    for (const auto& one : made | std::views::reverse) {
        const auto done = make_(one.back);
        if (done) continue;
        defer_routes(scope_, false);
        return { { one.change.name, sync.root_error + "; not taken back: " + done.error(), {} } };
    }
    defer_routes(scope_, false);
    // What did not stay is not configured either.
    const auto ended = [&] {
        for (const auto& one : refused)
            if (Config::forget_configured(one.name)) Config::save_workspace();
        (void)sync_shim_tables();
        return std::move(refused);
    };
    if (made.size() == 1) {
        refused.push_back({ made.front().change.name, sync.root_error, {} });
        return ended();
    }
    for (const auto& one : made) {
        const auto cause = std::ranges::find_if(refused, [&](const Refused& other) {
            return other.because.empty() && relies && relies(one.change.name, other.name);
        });
        if (cause != refused.end()) {
            refused.push_back({ one.change.name, cause->why, cause->name });
            continue;
        }
        if (const auto done = make_(one.change); !done) refused.push_back({ one.change.name, done.error(), {} });
    }
    return ended();
}

std::set<std::string> altered(const xvm::VersionDB& before, const xvm::VersionDB& after) {
    std::set<std::string> out;
    for (const auto& [target, info] : after)
        if (const auto was = before.find(target); was == before.end() || !(was->second == info)) out.insert(target);
    for (const auto& [target, info] : before)
        if (!after.contains(target)) out.insert(target);
    return out;
}

void nothing_pending(const fs::path& home) {
    std::error_code ec;
    if (elsewhere_.empty()) fs::remove(pending_file_(home), ec);
    else write_pending_(home, {});
}

void finish_pending() {
    const auto home = Config::paths().homeDir;
    auto scopes = read_pending_(home);
    if (scopes.empty()) return;
    const auto here = Config::xvm_artifact_subos_dir();
    // The selections of this home's SubOSes. A project's is known where a command runs in it, and is left until then.
    std::map<fs::path, xvm::SubosWorkspace> selections;
    for (auto& subos : profile::load_subos_snapshots(home, nullptr)) selections.insert_or_assign(subos.dir, std::move(subos.workspace));
    selections.insert_or_assign(here, xvm::SubosWorkspace{ Config::workspace(), Config::workspace_installed() });
    std::size_t placed = 0;
    for (auto it = scopes.begin(); it != scopes.end();) {
        const auto& [root, was] = *it;
        const auto now = selections.find(root);
        if (now == selections.end()) {
            std::error_code ec;
            const bool gone = !fs::exists(root, ec) && !ec;   // the scope itself is: nothing to place there
            it = gone ? scopes.erase(it) : std::next(it);
            continue;
        }
        const auto targets = Config::versions_around({ .targets = was.targets });
        const auto versions = xvm::part_of(Config::versions_view(), targets);
        auto before = versions;
        for (const auto& [target, info] : was.versions) before.insert_or_assign(target, info);
        const auto active = xvm::part_of(now->second.active, targets);
        std::set<std::string> again;
        for (const auto& [target, version] : active) again.insert(target);
        auto change = mat::prepare_projection_change(before, was.selection.installed, was.selection.active, versions,
                                                     xvm::part_of(now->second.installed, targets), active, again, root, root / "lib",
                                                     home.string());
        std::string failed;
        if (!change) failed = change.error();
        else if (auto done = change->execute(); !done) failed = done.error();
        else if (auto ended = done->commit(); !ended) failed = ended.error();
        else ++placed;
        if (!failed.empty())
            log::warn("an earlier command did not end, and what it left to place in {} was refused: {}; run `xlings self doctor`",
                      Config::display_path(root), failed);
        it = scopes.erase(it);
    }
    log::debug("placed what an earlier command left to do in {} scope(s)", placed);
    elsewhere_ = std::move(scopes);
    if (const auto sync = sync_shim_tables(); !sync.root_error.empty())
        log::warn("the root is not presented: {}", sync.root_error);
}

}  // namespace xlings::xself
