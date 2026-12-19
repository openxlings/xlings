// The home's configured indexes as a list to read and edit (design 2026-12-18 §5.1, the index
// group): what `mcpp index add|remove|list` asks of a registry. The machine interface's
// `list_repos`, `add_repo` and `remove_repo` and libxlings::index's repos, add_repo and remove_repo
// are these functions, so the records are one.
export module xlings.core.xim.repo_ops;

import std;
import xlings.runtime;

export namespace xlings::xim::repo_ops {

// Record `repo_list`: `repos` (each `name`, `url`, `scope` -- "global" or "project" -- and
// `artifact_bases`, each `region`, `url`) and `override`, the scope whose list is in force.
int cmd_list(EventStream& stream);

// Adds the index `name` at `url` to the home's configuration, or gives an existing one that URL.
// A sub-index the default index declares under another URL is refused: two repositories cannot
// share one namespace. Record `repo_added`: `name`, `url`, `updated` (it existed).
int cmd_add(std::string_view name, std::string_view url, EventStream& stream);

// Removes the index `name` from the home's configuration; one the home does not have is not found.
// Record `repo_removed`: `name`.
int cmd_remove(std::string_view name, EventStream& stream);

}  // namespace xlings::xim::repo_ops

module :private;

import nlohmann.json;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.xim.repo;

namespace xlings::xim::repo_ops {

int cmd_list(EventStream& stream) {
    nlohmann::json repos = nlohmann::json::array();
    // #598: the artifact chain is part of what a repo IS -- reporting only the git url describes
    // the fallback and hides the path actually taken.
    auto describe = [](const IndexRepo& r, const char* scope) {
        nlohmann::json bases = nlohmann::json::array();
        for (auto& ab : r.artifactBases) bases.push_back({{"region", ab.region}, {"url", ab.url}});
        return nlohmann::json{{"name", r.name}, {"url", r.url}, {"scope", scope}, {"artifact_bases", std::move(bases)}};
    };
    for (auto& r : Config::global_index_repos()) repos.push_back(describe(r, "global"));
    if (Config::has_project_config())
        for (auto& r : Config::project_index_repos()) repos.push_back(describe(r, "project"));
    nlohmann::json payload;
    payload["repos"] = std::move(repos);
    payload["override"] = Config::has_project_config() && !Config::project_index_repos().empty() ? "project" : "global";
    stream.emit(DataEvent{"repo_list", payload.dump()});
    return 0;
}

int cmd_add(std::string_view nameArg, std::string_view urlArg, EventStream& stream) {
    const std::string name(nameArg), url(urlArg);
    if (name.empty() || url.empty()) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = "add_repo requires non-empty name and url",
                               .recoverable = false});
        return 1;
    }
    // Same rule as `xlings config --index-repo`, from the same predicate: a declared sub-index's own
    // url configures it; another url under its name would be two repositories answering to one
    // namespace.
    {
        IndexRepo probe;
        probe.name = name;
        probe.url = url;
        switch (classify_index_entry(probe)) {
        case IndexEntryKind::NameCollision:
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                                   .message = std::format("'{}' is already a sub-index declared by the default index ({}); "
                                                          "two repositories cannot share one namespace",
                                                          name, declared_sub_index_url(name)),
                                   .recoverable = true, .hint = "use another name"});
            return 1;
        case IndexEntryKind::DeclaredSubIndex:
            stream.emit(LogEvent{.level = LogLevel::info,
                                 .message = std::format("'{}' is a sub-index declared by the default index; this entry "
                                                        "configures it and it stays a sub-index", name)});
            break;
        case IndexEntryKind::Independent:
            break;
        }
    }
    bool updated = false;
    auto committed = update_home_config(Config::paths().homeDir, [&](nlohmann::json& cfg) {
        if (!cfg.contains("index_repos") || !cfg["index_repos"].is_array()) cfg["index_repos"] = nlohmann::json::array();
        for (auto& entry : cfg["index_repos"])
            if (entry.is_object() && entry.value("name", std::string{}) == name) {
                entry["url"] = url;
                updated = true;
                return true;
            }
        cfg["index_repos"].push_back(nlohmann::json{{"name", name}, {"url", url}});
        return true;
    });
    if (!committed) {
        stream.emit(ErrorEvent{.code = ErrorCode::Permission, .message = "write .xlings.json failed: " + committed.error(),
                               .recoverable = false});
        return 1;
    }
    Config::reload_state();
    stream.emit(DataEvent{"repo_added", nlohmann::json{{"name", name}, {"url", url}, {"updated", updated}}.dump()});
    return 0;
}

int cmd_remove(std::string_view nameArg, EventStream& stream) {
    const std::string name(nameArg);
    if (name.empty()) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = "remove_repo requires non-empty name",
                               .recoverable = false});
        return 1;
    }
    // "not found" is decided inside the lock too: an earlier read could report success for a repo
    // another process had already deleted, or write back a list that predates one it had added.
    auto committed = update_home_config(Config::paths().homeDir, [&](nlohmann::json& cfg) {
        if (!cfg.contains("index_repos") || !cfg["index_repos"].is_array()) return false;
        auto& arr = cfg["index_repos"];
        const auto before = arr.size();
        for (auto it = arr.begin(); it != arr.end();)
            it = it->is_object() && it->value("name", std::string{}) == name ? arr.erase(it) : std::next(it);
        return arr.size() != before;
    });
    if (!committed) {
        stream.emit(ErrorEvent{.code = ErrorCode::Permission, .message = "write .xlings.json failed: " + committed.error(),
                               .recoverable = false});
        return 1;
    }
    if (!*committed) {
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound, .message = "no repo named '" + name + "'", .recoverable = true});
        return 1;
    }
    Config::reload_state();
    stream.emit(DataEvent{"repo_removed", nlohmann::json{{"name", name}}.dump()});
    return 0;
}

}  // namespace xlings::xim::repo_ops
