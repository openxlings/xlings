module xlings.core.config;

import std;
import xlings.core.state.selection;
import mcpplibs.mwrap.libc.macros;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import xlings.core.utils;
import xlings.core.home;
import xlings.core.home_identity;
import luban.http;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.lock;
import xlings.core.state.store;
import xlings.core.home_config;
import xlings.core.home_health;
import luban.subos.situation;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import luban.subos.home_view;

using mcpplibs::mwrap::libc::macros::stdout;

namespace xlings {

namespace {

// What a Luban root records of the generation its /usr presents (design
// 2026-10-16 L §6.2): the home and the system are read from it where no
// environment says them (a `sudo` that reset the environment) --
// luban.subos.situation reads it, for every part that asks.
std::optional<luban::subos::situation::RootRecord> root_record_() { return luban::subos::situation::root_record(); }

bool inside_root_() {
    return !utils::get_env_or_default("XLINGS_ROOT_INSTANCE").empty() || root_record_().has_value();
}

} // namespace

namespace detail_ {

// Size and mtime of a file, or nothing when it cannot be stat'ed. Used to tell
// whether the home config changed since this process last read it.
std::optional<std::pair<std::uintmax_t, std::filesystem::file_time_type>>
file_stat_(const std::filesystem::path& p) {
    std::error_code sizeEc;
    std::error_code timeEc;
    const auto size = std::filesystem::file_size(p, sizeEc);
    const auto mtime = std::filesystem::last_write_time(p, timeEc);
    if (sizeEc || timeEc) return std::nullopt;
    return std::pair{size, mtime};
}

// The top-level `aliases` of a subos file: package -> alias (§7.3). A value
// that is not a string is not an alias, and is dropped.

} // namespace detail_

using detail_::file_stat_;

void capture_ambient_home_env() {
    if (detail_::ambientHomeCaptured_) return;   // first call wins
    detail_::ambientHomeCaptured_ = true;
    if (const char* v = xlings::utils::env_cstr("XLINGS_HOME"); v != nullptr && *v != '\0') {
        detail_::ambientHome_ = std::string(v);
    }
}

const std::optional<std::string>& ambient_home_env() {
    return detail_::ambientHome_;
}

std::vector<ArtifactBase> parse_region_chain(const nlohmann::json& value,
                                             const std::string& mirror) {
    std::vector<ArtifactBase> chain;
    auto push = [&](std::string region, std::string url) {
        url = utils::trim_string(std::move(url));
        while (url.size() > 1 && url.ends_with('/')) url.pop_back();
        if (url.empty()) return;
        // Two regions naming the same URL is one location, not two attempts.
        for (auto& e : chain) if (e.url == url) return;
        chain.push_back(ArtifactBase{std::move(region), std::move(url)});
    };

    if (value.is_string()) { push({}, value.get<std::string>()); return chain; }
    if (!value.is_object()) return chain;

    // Preferred region, then GLOBAL, then everything else as declared. The
    // mirror decides the ORDER; it never decides the set.
    const std::string key = mirror.empty() ? "GLOBAL" : mirror;
    if (auto it = value.find(key); it != value.end() && it->is_string())
        push(key, it->get<std::string>());
    if (key != "GLOBAL")
        if (auto it = value.find("GLOBAL"); it != value.end() && it->is_string())
            push("GLOBAL", it->get<std::string>());
    for (auto it = value.begin(); it != value.end(); ++it)
        if (it->is_string()) push(it.key(), it->get<std::string>());
    return chain;
}

std::vector<Upstream> parse_upstreams_json(const nlohmann::json& json) {
    std::vector<Upstream> out;
    const auto list = json.find("upstreams");
    if (list == json.end() || !list->is_array()) return out;
    for (const auto& entry : *list) {
        if (!entry.is_object() || !entry.contains("home") || !entry["home"].is_string()) continue;
        Upstream u;
        u.home = entry["home"].get<std::string>();
        if (u.home.empty() || !u.home.is_absolute()) continue;
        if (entry.contains("store") && entry["store"].is_string()) u.store = entry["store"].get<std::string>();
        if (u.store.empty()) u.store = u.home / "data" / "xpkgs";
        if (entry.contains("namespaces") && entry["namespaces"].is_array())
            for (const auto& ns : entry["namespaces"])
                if (ns.is_string() && !ns.get<std::string>().empty()) u.namespaces.push_back(ns.get<std::string>());
        out.push_back(std::move(u));
    }
    return out;
}

std::vector<std::filesystem::path> parse_archives_json(const nlohmann::json& json,
                                                      const std::filesystem::path& home) {
    std::vector<std::filesystem::path> out;
    const auto list = json.find("archives");
    if (list == json.end() || !list->is_array()) return out;
    for (const auto& entry : *list) {
        if (!entry.is_string() || entry.get<std::string>().empty()) continue;
        std::filesystem::path dir = entry.get<std::string>();
        if (dir.is_relative()) dir = home / dir;
        dir = dir.lexically_normal();
        if (std::ranges::find(out, dir) == out.end()) out.push_back(std::move(dir));
    }
    return out;
}

std::vector<IndexRepo> parse_index_repos_json(const nlohmann::json& json,
                                                     const std::string& mirror) {
    std::vector<IndexRepo> out;
    if (!json.contains("index_repos") || !json["index_repos"].is_array()) return out;
    for (auto it = json["index_repos"].begin(); it != json["index_repos"].end(); ++it) {
        if (!it->is_object() || !it->contains("name") || !it->contains("url")) continue;
        IndexRepo repo;
        repo.name = (*it)["name"].get<std::string>();
        repo.url  = (*it)["url"].get<std::string>();
        if (repo.name.empty() || repo.url.empty()) continue;
        if (it->contains("artifact"))
            repo.artifactBases = parse_region_chain((*it)["artifact"], mirror);
        if (it->contains("source") && (*it)["source"].is_string())
            repo.source = (*it)["source"].get<std::string>();
        // Not validated: the version namespace belongs to the index publisher,
        // and xlings should not have an opinion about its shape.
        if (it->contains("version") && (*it)["version"].is_string())
            repo.version = (*it)["version"].get<std::string>();
        if (it->contains("dir") && (*it)["dir"].is_string())
            repo.dir = (*it)["dir"].get<std::string>();
        // A store is a directory named xpkgs: a payload's path is its
        // identity (<store>/<ns>-x-<name>/<version>), and that is how every
        // reader of a path recognises one. Any other name is not taken.
        if (it->contains("store") && (*it)["store"].is_string()) {
            const std::filesystem::path store = (*it)["store"].get<std::string>();
            if (store.lexically_normal().filename() == "xpkgs"
                || (store.lexically_normal().filename().empty() && store.lexically_normal().parent_path().filename() == "xpkgs"))
                repo.store = store;
            else
                log::warn("index '{}': its store {} is not a directory named xpkgs; its payloads go to the home's store",
                          repo.name, store.string());
        }
        out.push_back(std::move(repo));
    }
    return out;
}

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings {

void Config::override_home(const std::filesystem::path& home) {
    home_override_() = home;
}

namespace {
bool& reads_only_() {
    static bool v = false;
    return v;
}
bool& changes_where_it_stands_() {
    static bool v = false;
    return v;
}
std::optional<std::pair<System, std::optional<std::filesystem::path>>>& system_selection_() {
    static std::optional<std::pair<System, std::optional<std::filesystem::path>>> v;
    return v;
}
// The home's statement of its system: its configuration, when that names one.
std::optional<nlohmann::json> system_statement_(const std::filesystem::path& home) {
    auto cap = home_config_capture(home / ".xlings.json", HomeCaptureMode::AbortAtVersions);
    if (!cap || !cap->ok || !cap->json.contains("system") || !cap->json["system"].is_string()) return std::nullopt;
    return cap->json;
}
}  // namespace

bool Config::names_a_system(std::string_view word) { return parse_system(word).has_value(); }

std::expected<void, std::string> Config::select_system(std::string_view system, std::optional<std::filesystem::path> at) {
    auto parsed = parse_system(system);
    if (!parsed) return std::unexpected(parsed.error());
    system_selection_() = std::pair(std::move(*parsed), std::move(at));
    return {};
}

System Config::system() {
    (void)instance_();   // the home's statement is read
    return current_system();
}

bool Config::foreign_system() { return !same_system(system(), machine_system()); }

bool Config::made_for_elsewhere() { return foreign_system() || logical_home() != paths().homeDir; }

std::filesystem::path Config::logical_home() {
    const auto& p = instance_().paths_;
    return p.systemHome.empty() ? p.homeDir : p.systemHome;
}

std::filesystem::path Config::downloads_dir(const std::filesystem::path& dataRoot) {
    const auto& p = instance_().paths_;
    if (!p.sharedHome.empty() && dataRoot == p.dataDir) return p.sharedHome / "data" / "runtimedir";
    return dataRoot / "runtimedir";
}

std::filesystem::path Config::index_data_dir() {
    const auto& shared = instance_().paths_.sharedHome;
    return shared.empty() ? global_data_dir() : shared / "data";
}

// `--system`: beneath the home chosen, a home of its own for that system. Its statement is written when it is
// made and does not change; the downloads and indices stay those of the home above it.
void Config::enter_system_home_() {
    namespace fs = std::filesystem;
    auto statement = system_statement_(paths_.homeDir);
    const auto& asked = system_selection_();
    if (asked && !statement) {
        const auto home = paths_.homeDir / "systems" / asked->first.str();
        std::error_code ec;
        if (!fs::exists(home / ".xlings.json", ec)) {
            nlohmann::json own{{"activeSubos", "default"}, {"shared_home", "../.."}, {"system", asked->first.str()}};
            if (asked->second) own["system_home"] = asked->second->generic_string();
            // A command that only reads makes no home: the statement is this run's.
            if (reads_only_()) statement = std::move(own);
            else try {
                fs::create_directories(home / "data", ec);
                luban::platform::write_file_atomic((home / ".xlings.json").string(), own.dump(2) + "\n");
            } catch (const std::exception& e) {
                paths_.systemError = std::format("cannot make the home of {} at {}: {}", asked->first.str(), home.string(), e.what());
                return;
            }
        }
        paths_.homeDir = home;
        if (!statement) statement = system_statement_(home);
        if (!statement) {
            paths_.systemError = std::format("{} is a home that states no system; --system makes its own there", home.string());
            return;
        }
    }
    if (!statement) return;
    const auto parsed = parse_system((*statement)["system"].get<std::string>());
    if (!parsed) {
        paths_.systemError = std::format("{}: {}", (paths_.homeDir / ".xlings.json").string(), parsed.error());
        return;
    }
    const auto text = [&](const char* key) {
        const auto it = statement->find(key);
        return it != statement->end() && it->is_string() ? it->template get<std::string>() : std::string();
    };
    paths_.system = *parsed;
    set_home_system(*parsed);
    paths_.systemLayer.clear();   // a home of one system takes nothing from a layer of another
    if (const auto at = text("system_home"); !at.empty()) paths_.systemHome = at;
    if (const auto shared = text("shared_home"); !shared.empty())
        paths_.sharedHome = (fs::path(shared).is_absolute() ? fs::path(shared) : paths_.homeDir / shared).lexically_normal();
    if (!asked) return;
    if (!same_system(asked->first, *parsed))
        paths_.systemError = std::format("{} is a home for {}, and --system asks for {}: a home belongs to one system",
                                         paths_.homeDir.string(), parsed->str(), asked->first.str());
    else if (const auto here = paths_.systemHome.empty() ? paths_.homeDir : paths_.systemHome;
             asked->second && asked->second->lexically_normal() != here.lexically_normal())
        paths_.systemError = std::format("{} lies at {} in its system, and --at names {}: that was stated when the home was made",
                                         paths_.homeDir.string(), here.string(), asked->second->string());
}

void Config::command_reads_only(bool readsOnly) { reads_only_() = readsOnly; }
void Config::command_changes_where_it_stands(bool changes) { changes_where_it_stands_() = changes; }
bool Config::changes_a_project() { return changes_where_it_stands_() && has_project_config(); }

std::expected<void, std::string> Config::start_own_home() {
    namespace fs = std::filesystem;
    const auto& p = paths();
    if (p.systemLayer.empty()) return {};
    std::error_code ec;
    fs::create_directories(p.homeDir / "data", ec);
    if (ec) return std::unexpected(std::format("cannot make {}: {}", p.homeDir.string(), ec.message()));
    auto system = nlohmann::json::parse(luban::platform::read_file_to_string((p.systemLayer / ".xlings.json").string()), nullptr, false);
    if (!system.is_object()) system = nlohmann::json::object();
    const auto file = p.homeDir / ".xlings.json";
    if (!fs::exists(file, ec)) {
        auto own = nlohmann::json::object();
        // The view's own settings; its index is the system's (V1).
        for (const auto* key : {"mirror", "lang"})
            if (system.contains(key)) own[key] = system[key];
        try {
            luban::platform::write_file_atomic(file.string(), own.dump(2) + "\n");
        } catch (const std::exception& e) {
            return std::unexpected(std::format("cannot write {}: {}", file.string(), e.what()));
        }
    }
    // Its subos: the system's description (its runtime binding, its envs), a
    // workspace of its own -- `self doctor` reads a subos with no subos_info
    // block as broken.
    const auto manifest = luban::subos::HomeView{p.homeDir}.instance("default") / ".xlings.json";
    if (!fs::exists(manifest, ec)) {
        // The instance this is a view in; a sandbox shows no other of the home.
        const auto instance = system_scope();
        const auto described = luban::subos::HomeView{p.systemLayer}.instance(instance.empty() ? "default" : instance) / ".xlings.json";
        auto theirs = fs::exists(described, ec)
            ? nlohmann::json::parse(luban::platform::read_file_to_string(described.string()), nullptr, false) : nlohmann::json();
        auto view = nlohmann::json::object();
        view["workspace"] = nlohmann::json::object();
        if (theirs.is_object() && theirs.contains("subos_info")) view["subos_info"] = theirs["subos_info"];
        // Not what its packages export: they are the system's, exported from
        // the layer below; here `self doctor` read them as orphans (part 2).
        if (view.contains("subos_info") && view["subos_info"].is_object()) view["subos_info"]["envs"] = nlohmann::json::object();
        fs::create_directories(manifest.parent_path(), ec);
        try {
            luban::platform::write_file_atomic(manifest.string(), view.dump(2) + "\n");
        } catch (const std::exception& e) {
            return std::unexpected(std::format("cannot write {}: {}", manifest.string(), e.what()));
        }
    }
    // `subos/current`, as a home has it: a user's PATH puts its bin first
    // (profile.d/xlings-user.sh, and a machine's commands run for them).
    if (const auto current = luban::subos::HomeView{p.homeDir}.instance("current"); !fs::exists(fs::symlink_status(current, ec)))
        luban::platform::create_directory_link(current, manifest.parent_path());
    return {};
}

std::optional<std::filesystem::path>& Config::home_override_() {
    static std::optional<std::filesystem::path> v;
    return v;
}

std::vector<IndexRepo> Config::default_global_index_repos_(const std::string& mirror,
                                                           const std::string& declaredUrl) {
    // The default index's URL is CONFIGURATION. `xlings self install` has been
    // writing xim.index-repo (and xim.mirrors.index-repo) since it shipped, and
    // nothing read it: three writes, zero reads. Meanwhile this function kept a
    // second copy of the URL, so "which repo is the official index" was
    // answered by a literal compiled into xlings rather than by the home it was
    // running against.
    //
    // `declaredUrl` is passed IN rather than read off the singleton: this runs
    // DURING Config's own initialisation, and reaching for instance_() from
    // here is a recursive init of the function-local static (it aborts with
    // __gnu_cxx::recursive_init_error, which names nothing useful).
    //
    // The literals below are the last-resort default for a home whose config
    // predates the key -- not the source of truth.
    if (!declaredUrl.empty()) {
        return { IndexRepo{std::string(DEFAULT_INDEX_REPO_NAME), declaredUrl} };
    }
    std::string url = "https://github.com/openxlings/xim-pkgindex.git";
    if (mirror == "CN") {
        url = "https://gitee.com/sunrisepeak/xim-pkgindex.git";
    }
    return { IndexRepo{std::string(DEFAULT_INDEX_REPO_NAME), url} };
}

bool Config::inside_root() { return inside_root_(); }
bool Config::inside_a_boundary() { return inside_root_() || utils::get_env_or_default("XLINGS_SUBOS_MODE") == "sandbox"; }

[[nodiscard]] std::string Config::declared_index_repo_url(std::string_view name) {
    if (name != DEFAULT_INDEX_REPO_NAME) return {};
    // Safe to reach the singleton here: every caller asks at sync time, long
    // after initialisation. (default_global_index_repos_ above cannot.)
    auto& self = instance_();
    self.ensure_index_config_();
    if (!self.defaultIndexRepoUrl_.empty()) return self.defaultIndexRepoUrl_;
    // No key in the config: fall back to the same built-in the default entry
    // itself would have used, so an entry that matches the built-in default is
    // still recognised as the declared source.
    auto defaults = default_global_index_repos_(self.mirror_, {});
    return defaults.empty() ? std::string{} : defaults.front().url;
}

MirrorServerMap Config::default_resource_servers_() {
    return {
        { "GLOBAL", { "https://github.com/xlings-res" } },
        { "CN", { "https://gitcode.com/xlings-res" } },
    };
}

std::vector<ArtifactBase> Config::resolve_index_base_(const nlohmann::json& json,
                                                     const std::string& mirror) {
    if (!json.contains("xim") || !json["xim"].is_object()) return {};
    auto& xim = json["xim"];
    if (!xim.contains("index-base")) return {};
    return parse_region_chain(xim["index-base"], mirror);
}

std::string Config::resolve_default_index_repo_(const nlohmann::json& json,
                                                const std::string& mirror) {
    // `xim.mirrors.index-repo` is the region map and `xim.index-repo` is the
    // already-resolved value for the region the home was installed for. Read
    // the region map FIRST so a home whose mirror changed since install follows
    // the change, and fall back to the flat key -- which is what a hand-edited
    // config is most likely to carry.
    if (!json.contains("xim") || !json["xim"].is_object()) return {};
    auto& xim = json["xim"];

    if (xim.contains("mirrors") && xim["mirrors"].is_object()) {
        auto& mirrors = xim["mirrors"];
        if (mirrors.contains("index-repo") && mirrors["index-repo"].is_object()) {
            // #598: read through the same chain parser as every other
            // region-keyed key, but keep only the head -- this one names a git
            // REMOTE, and a local clone has exactly one origin. Chaining here
            // would mean rewriting a checkout's origin, which is a different
            // decision; it is not an omission.
            auto chain = parse_region_chain(mirrors["index-repo"], mirror);
            if (!chain.empty()) return chain.front().url;
        }
    }
    if (xim.contains("index-repo") && xim["index-repo"].is_string())
        return xim["index-repo"].get<std::string>();
    return {};
}

std::vector<std::string> Config::parse_server_list_(const nlohmann::json& value) {
    std::vector<std::string> servers;
    auto append_server = [&](std::string server) {
        server = utils::trim_string(server);
        while (server.size() > 1 && server.ends_with('/')) {
            server.pop_back();
        }
        if (server.empty()) return;
        if (std::ranges::find(servers, server) == servers.end()) {
            servers.push_back(std::move(server));
        }
    };

    if (value.is_string()) {
        append_server(value.get<std::string>());
    } else if (value.is_array()) {
        for (auto& item : value) {
            if (item.is_string()) append_server(item.get<std::string>());
        }
    }
    return servers;
}

void Config::merge_resource_servers_into_(MirrorServerMap& dst, const MirrorServerMap& src) {
    for (auto& [mirror, servers] : src) {
        if (!servers.empty()) dst[mirror] = servers;
    }
}

void Config::load_resource_servers_from_json_(const nlohmann::json& json,
                                                 MirrorServerMap& out) {
    out.clear();

    auto normalize_key = [](std::string key) {
        key = utils::trim_string(key);
        if (key == "default" || key == "DEFAULT" || key == "_default") return std::string("DEFAULT");
        return key;
    };

    auto load_object = [&](const nlohmann::json& obj) {
        if (!obj.is_object()) return;
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            auto servers = parse_server_list_(it.value());
            if (!servers.empty()) out[normalize_key(it.key())] = std::move(servers);
        }
    };

    auto load_default_list = [&](const nlohmann::json& value) {
        auto servers = parse_server_list_(value);
        if (!servers.empty()) out["DEFAULT"] = std::move(servers);
    };

    if (json.contains("XLINGS_RES")) {
        if (json["XLINGS_RES"].is_object()) {
            load_object(json["XLINGS_RES"]);
        } else {
            load_default_list(json["XLINGS_RES"]);
        }
    }

    // Backward compatibility for older config shapes.
    if (out.empty()) {
        if (json.contains("resource_server")) {
            load_default_list(json["resource_server"]);
        }

        if (json.contains("resource_servers")) {
            if (json["resource_servers"].is_object()) {
                load_object(json["resource_servers"]);
            } else {
                load_default_list(json["resource_servers"]);
            }
        }

        if (json.contains("res_servers")) {
            if (json["res_servers"].is_object()) {
                load_object(json["res_servers"]);
            } else {
                load_default_list(json["res_servers"]);
            }
        }

        if (json.contains("xim") && json["xim"].is_object()) {
            auto& xim = json["xim"];
            if (xim.contains("mirrors") && xim["mirrors"].is_object()) {
                auto& mirrors = xim["mirrors"];
                if (mirrors.contains("res-server")) {
                    load_object(mirrors["res-server"]);
                }
            }
        }
    }
}

std::optional<xvm::SubosWorkspace>
Config::read_workspace_file_(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        // THREE cases, not two. A missing file is not automatically "could not
        // observe": a subos that exists and has never had anything activated
        // in it legitimately has no workspace file, and that is an OBSERVED
        // empty workspace. Collapsing it into nullopt makes the consumers that
        // refuse to act on nullopt refuse on every fresh home -- measured:
        // `project_shim_mirror_test` stopped mirroring the project's shim into
        // a brand-new global bin, which is the mirror image of the bug this
        // whole change exists to fix.
        //
        // What is genuinely unobservable is being pointed at a subos that is
        // not there at all.
        ec.clear();
        if (fs::is_directory(path.parent_path(), ec) && !ec) {
            return xvm::SubosWorkspace{};
        }
        return std::nullopt;
    }
    try {
        auto content = luban::platform::read_file_to_string(path.string());
        auto json = nlohmann::json::parse(content, nullptr, false);
        if (json.is_discarded() || !json.is_object()) return std::nullopt;
        // A subos file with no `workspace` key IS observed -- it is the shape a
        // freshly created subos has before anything is activated in it. Only a
        // file we could not read at all is unobserved.
        xvm::SubosWorkspace sws;
        if (auto it = json.find("workspace");
            it != json.end() && it->is_object()) {
            sws = xvm::subos_workspace_from_json(*it);
        }
        sws.configured = xvm::configured_from_json(json);
        sws.hostFacts = xvm::subos_host_facts_from_json(json);
        sws.aliases = xvm::subos_aliases_from_json(json);
        return sws;
    } catch (...) {}
    return std::nullopt;
}

xvm::SubosWorkspace Config::load_workspace_from_file_(const std::filesystem::path& path) {
    // The lossy view, kept for the callers whose input is a PROJECT file: a
    // project that cannot be read contributes nothing and removes nothing,
    // which `xvm::ProjectContribution::readable` already expresses for them.
    return read_workspace_file_(path).value_or(xvm::SubosWorkspace{});
}

std::string Config::load_project_subos_name_(const nlohmann::json& json) {
    if (json.contains("subos") && json["subos"].is_string()) {
        auto val = json["subos"].get<std::string>();
        if (!val.empty()) return val;
    }
    if (json.contains("projectSubos") && json["projectSubos"].is_string()) {
        auto val = json["projectSubos"].get<std::string>();
        if (!val.empty()) return val;
    }
    return {};
}

void Config::merge_versions_into_(xvm::VersionDB& dst, const xvm::VersionDB& src) {
    for (auto& [target, info] : src) {
        auto& dstInfo = dst[target];
        if (dstInfo.type.empty() && !info.type.empty())
            dstInfo.type = info.type;
        if (dstInfo.filename.empty() && !info.filename.empty())
            dstInfo.filename = info.filename;
        for (auto& [ver, vdata] : info.versions) {
            dstInfo.versions[ver] = vdata;
        }
        for (auto& [name, vermap] : info.bindings) {
            for (auto& [ver, value] : vermap) {
                dstInfo.bindings[name][ver] = value;
            }
        }
    }
}

void Config::merge_workspace_into_(xvm::Workspace& dst, const xvm::Workspace& src) {
    for (auto& [target, version] : src) {
        dst[target] = version;
    }
}

std::string Config::effective_mirror_name_(std::string_view mirror,
                                              std::string_view fallback) {
    auto name = std::string(mirror.empty() ? fallback : mirror);
    if (name.empty()) return "GLOBAL";
    return name;
}

std::vector<std::string> Config::workspace_targets_from_workspace_(const xvm::Workspace& ws) {
    std::vector<std::string> targets;
    targets.reserve(ws.size());
    for (auto& [name, version] : ws) {
        if (name.empty()) continue;
        if (version.empty()) {
            targets.push_back(name);
        } else if (const auto [ns, bare] = xvm::parse_ns_version(version); !ns.empty()) {
            targets.push_back(ns + ":" + name + "@" + bare);   // a package of another index (`fixture:1.0.0`)
        } else {
            targets.push_back(name + "@" + version);
        }
    }
    return targets;
}

[[nodiscard]] std::filesystem::path Config::project_data_dir_() const {
    return projectDir_.empty() ? std::filesystem::path{} : view::ProjectPlace{projectDir_, projectState_}.data();
}

[[nodiscard]] std::filesystem::path Config::project_home_dir_() const {
    return projectDir_.empty() ? std::filesystem::path{} : view::ProjectPlace{projectDir_, projectState_}.state();
}

[[nodiscard]] std::filesystem::path Config::project_state_path_() const {
    auto homeDir = project_home_dir_();
    if (homeDir.empty()) return {};
    return homeDir / ".xlings.json";
}

[[nodiscard]] std::filesystem::path Config::project_manifest_path_() const {
    // The declaration it was read from: xlings.toml, or the .xlings.json a person wrote.
    if (!projectDeclaration_.empty()) return projectDeclaration_;
    return projectDir_.empty() ? std::filesystem::path{} : view::ProjectPlace{projectDir_, projectState_}.legacy_declaration();
}

[[nodiscard]] std::filesystem::path Config::project_subos_dir_() const {
    if (projectDir_.empty()) return {};
    if (!projectSubosName_.empty()) return view::ProjectPlace{projectDir_, projectState_}.environment(projectSubosName_);
    if (projectSubosMode_ == ProjectSubosMode::Anonymous) return view::ProjectPlace{projectDir_, projectState_}.environment("_");
    return {};
}

[[nodiscard]] std::string Config::global_subos_name_() const {
    // The shell's environment, as view::resolve names it outside a project: the override (every
    // caller of `set_active_subos_override` pairs it with XLINGS_ACTIVE_SUBOS), then
    // XLINGS_ACTIVE_SUBOS, then the Luban system this runs in (the scope said "h25" while the
    // workspace was read from the home's `default`, and in a machine every program the system had
    // placed was "not installed in this subos (h25)"), then the home's activeSubos.
    return view::shell_environment(scope_ask_());
}

[[nodiscard]] std::string Config::root_instance_name_() const {
    // A user's own home is not the system's: its subos is its own.
    if (!paths_.systemLayer.empty()) return {};
    auto name = utils::get_env_or_default("XLINGS_ROOT_INSTANCE");
    if (!name.empty()) return name;
    std::error_code ec;
    if (auto record = root_record_(); record && std::filesystem::equivalent(record->home, paths_.homeDir, ec)) return record->name;
    return {};
}

[[nodiscard]] std::filesystem::path Config::global_subos_dir_() const {
    return luban::subos::HomeView{paths_.homeDir}.instance(global_subos_name_());
}

[[nodiscard]] std::vector<std::string> Config::lookup_resource_servers_in_(const MirrorServerMap& source, std::string_view mirror) {
    auto key = effective_mirror_name_(mirror, "GLOBAL");
    if (auto it = source.find(key); it != source.end() && !it->second.empty()) {
        return it->second;
    }
    if (auto it = source.find("DEFAULT"); it != source.end() && !it->second.empty()) {
        return it->second;
    }
    return {};
}

[[nodiscard]] std::vector<std::string> Config::candidate_resource_servers_for_(std::string_view mirror) const {
    auto key = effective_mirror_name_(mirror, mirror_);

    auto project = lookup_resource_servers_in_(projectResourceServers_, key);
    if (!project.empty()) return project;

    auto global = lookup_resource_servers_in_(globalResourceServers_, key);
    if (!global.empty()) return global;

    auto defaults = lookup_resource_servers_in_(default_resource_servers_(), key);
    if (!defaults.empty()) return defaults;

    auto fallback = lookup_resource_servers_in_(default_resource_servers_(), "GLOBAL");
    if (!fallback.empty()) return fallback;
    return {};
}

[[nodiscard]] std::vector<std::string> Config::all_resource_servers_for_(std::string_view mirror) const {
    auto servers = candidate_resource_servers_for_(mirror);
    auto key = effective_mirror_name_(mirror, mirror_);

    std::set<std::string> seen(servers.begin(), servers.end());
    auto append_other_regions = [&](const MirrorServerMap& source) {
        // unordered_map: sort the keys so the fallback order is the same
        // on every run and every machine.
        std::vector<std::string> regions;
        for (const auto& [region, _] : source) {
            if (region != key) regions.push_back(region);
        }
        std::ranges::sort(regions);
        for (const auto& region : regions) {
            for (const auto& server : source.at(region)) {
                if (seen.insert(server).second) servers.push_back(server);
            }
        }
    };
    append_other_regions(projectResourceServers_);
    append_other_regions(globalResourceServers_);
    append_other_regions(default_resource_servers_());
    return servers;
}

double Config::probe_resource_server_latency_(const std::string& server) {
    return luban::http::probe_latency(server, 2000);
}

[[nodiscard]] std::string Config::selected_resource_server_for_(std::string_view mirror) const {
    auto key = effective_mirror_name_(mirror, mirror_);
    {
        std::scoped_lock lock(resourceServerMutex_);
        if (auto it = selectedResourceServerCache_.find(key);
            it != selectedResourceServerCache_.end()) {
            return it->second;
        }
    }

    auto candidates = candidate_resource_servers_for_(key);
    if (candidates.empty()) return {};

    auto selected = candidates.front();
    // Without a network (XLINGS_NET_UNREACHABLE) a probe can only time out,
    // and an archive taken from a directory needs no server at all.
    const char* down = xlings::utils::env_cstr("XLINGS_NET_UNREACHABLE");
    if (candidates.size() > 1 && !(down && *down)) {
        double bestLatency = std::numeric_limits<double>::infinity();
        for (auto& candidate : candidates) {
            auto latency = probe_resource_server_latency_(candidate);
            if (latency < bestLatency) {
                bestLatency = latency;
                selected = candidate;
            }
            if (std::isfinite(latency) && latency <= 0.1) {
                selected = candidate;
                break;
            }
        }
    }

    {
        std::scoped_lock lock(resourceServerMutex_);
        selectedResourceServerCache_[key] = selected;
    }
    return selected;
}

void Config::update_effective_paths_() {
    auto scope = resolve_subos_scope_();
    paths_.activeSubos = std::move(scope.name);
    paths_.subosDir = std::move(scope.root);
    paths_.binDir = paths_.subosDir / "bin";
    paths_.libDir = paths_.subosDir / "lib";
}

Config::Config() {
    namespace fs = std::filesystem;
    xvm::set_before_release([](const fs::path& home) {
        if (home == paths().homeDir) settle();
        else settle_state(home);
    });

    auto envHome = utils::get_env_or_default("XLINGS_HOME");
    if (auto& anchored = home_override_(); anchored && !anchored->empty()) {
        // Owner-anchored shim dispatch: the dispatch home was chosen
        // before Config construction (main.cpp → resolve_dispatch_home).
        paths_.homeDir = *anchored;
        paths_.homeSource = home::Source::Anchored;
    } else if (!envHome.empty()) {
        paths_.homeDir = envHome;
        paths_.homeSource = home::Source::Env;
    } else {
        auto exePath   = luban::platform::get_executable_path();
        auto exeParent = exePath.parent_path();
        auto candidate = exeParent.parent_path();
        auto hasRootConfig = !exePath.empty() && fs::exists(candidate / ".xlings.json");
        const auto kBinName = (luban::platform::os_name() == "windows")
            ? "bin/xlings.exe" : "bin/xlings";
        auto hasRootBin = !exePath.empty() && fs::exists(candidate / kBinName);

        bool isSelfContained = hasRootConfig && hasRootBin;
        if (luban::platform::on_windows()) {
            // Windows: shims are hardlinks/copies (not symlinks), so
            // get_executable_path() returns the shim path inside a subos
            // dir (e.g. ~/.xlings/subos/current/bin/xlings.exe). That
            // directory has both .xlings.json and bin/xlings.exe, falsely
            // matching the selfContained pattern. Disambiguate by checking
            // json content: real home/selfContained config always has both
            // "version" and "activeSubos"; subos config only has workspace.
            if (isSelfContained) {
                try {
                    auto cfg = luban::platform::read_file_to_string(
                        (candidate / ".xlings.json").string());
                    auto j = nlohmann::json::parse(cfg, nullptr, false);
                    isSelfContained = !j.is_discarded()
                        && j.contains("version")
                        && j.contains("activeSubos");
                } catch (...) { isSelfContained = false; }
            }
        }
        std::error_code rec;
        if (isSelfContained) {
            paths_.homeDir       = candidate;
            paths_.selfContained = true;
            paths_.homeSource    = home::Source::SelfContained;
        } else if (auto record = root_record_(); record && fs::is_directory(record->home, rec)) {
            paths_.homeDir = record->home;
        } else {
            paths_.homeDir = fs::path(luban::platform::get_home_dir()) / ".xlings";
        }
    }
    // The locator (SPEC-010): one hop from the raw home to the actual home.
    // Not for an anchored shim (it runs what its owner home placed, which is
    // already an actual home) and not under a Luban system root, whose home
    // is the administrator's and adopts no user's locator.
    paths_.rawHomeDir = paths_.homeDir;
    if (paths_.homeSource != home::Source::Anchored && !root_record_()) {
        const auto locator = home_locator_path(paths_.homeDir);
        std::error_code lec;
        if (fs::exists(locator, lec)) {
            nlohmann::json doc = nlohmann::json::parse(
                luban::platform::read_file_to_string(locator.string()), nullptr, false);
            const auto target = !doc.is_discarded() && doc.is_object() && doc.contains("home")
                && doc["home"].is_string() ? fs::path(doc["home"].get<std::string>()) : fs::path{};
            if (target.empty() || !target.is_absolute())
                paths_.locatorError = std::format("{}: unreadable home locator", locator.string());
            else if (!fs::is_directory(target, lec))
                paths_.locatorError = std::format("{}: names {}, which is not a directory",
                                                  locator.string(), target.string());
            else {
                paths_.homeDir = target.lexically_normal();
                if (doc.contains("previous_home") && doc["previous_home"].is_string())
                    paths_.previousHome = doc["previous_home"].get<std::string>();
            }
        }
    }
    // Reached by another name, the home is still the one it was created as
    // (home_identity::own_name): what this run writes for later names it so.
    paths_.homeDir = home_identity::own_name(paths_.homeDir);
    // A view has a SubOS of its own: the instance this process is in is the layer below's, and is kept as that.
    const auto leave_the_instance_below_ = [&] {
        for (const auto* name : {"XLINGS_ROOT_INSTANCE", "XLINGS_ACTIVE_SUBOS"}) {
            if (systemInstance_.empty()) systemInstance_ = utils::get_env_or_default(name);
            xlings::utils::unset_env(name);
        }
    };
    // Inside a Luban system its home is root's. A regular user's xlings has
    // its own, ~/.xlings, with the system's as the layer below it
    // (deployment R, SubOS design part 2 §5; design 2026-10-16 L §8): an
    // install needs no root, and `sudo xlings install --system` installs for
    // everyone. Not in a sandbox (the broker installs into the system there),
    // and not for a shim, which runs what its owner home placed.
    // Who that is, and where, is the situation's (design 2026-10-21 §3.0).
    // A project is a view too, whoever changes it: its state is in its own directory, and the home it takes its
    // packages from is read-only here (design 2026-12-30 D321).
    const auto keeps_a_view = [&] {
        namespace where = luban::subos::situation;
        const auto s = where::measure(paths_.homeDir);
        return s.who == where::Who::User
               || (s.store == where::Store::Shared && changes_where_it_stands_() && !project_to_act_on_().empty());
    };
    if (std::error_code lec; paths_.homeSource != home::Source::Anchored && fs::is_directory(paths_.homeDir, lec)
        && keeps_a_view() && !luban::platform::can_write(paths_.homeDir)) {
        const auto own = fs::path(luban::platform::get_home_dir()) / ".xlings";
        // A command that only reads, by a user with no home of their own yet,
        // reads the system's as it is: no ~/.xlings made, nothing said.
        if (!fs::equivalent(own, paths_.homeDir, lec) && !(reads_only_() && !fs::exists(own, lec))) {
            paths_.systemLayer = paths_.homeDir;
            // A home of one's own made now: main asks once, starts it from
            // the system's and says how to install for every user.
            if (!fs::exists(own, lec)) paths_.ownHomeNew = true;
            paths_.homeDir = own;
            paths_.homeSource = home::Source::Default;
            if (utils::get_env_or_default("XLINGS_SYSTEM_LAYER").empty())
                xlings::utils::set_env("XLINGS_SYSTEM_LAYER", paths_.systemLayer.string());
            // What it and the xlings it starts act on is this home, not the
            // system's subos and runtime.
            xlings::utils::set_env("XLINGS_HOME", own.string());
            leave_the_instance_below_();
        }
    }
    // A shim of a user's own view (part 2 J48): anchored at their ~/.xlings,
    // it runs what they chose there -- the system's home the layer below, its
    // subos their own -- as their xlings does. It read the system's subos and
    // ran the system's choice (or none).
    if (paths_.homeSource == home::Source::Anchored && paths_.systemLayer.empty())
        if (auto below = home::viewed_from(paths_.homeDir); !below.empty()) {
            paths_.systemLayer = std::move(below);
            if (utils::get_env_or_default("XLINGS_SYSTEM_LAYER").empty())
                xlings::utils::set_env("XLINGS_SYSTEM_LAYER", paths_.systemLayer.string());
            leave_the_instance_below_();
        }

    enter_system_home_();

    // A system install's defaults (/etc/xlings/config.json, design §4): read
    // first, so this home's own file overrides every key it sets.
    {
        const auto sys = home::read_system_config();
        if (auto it = sys.find("mirror"); it != sys.end() && it->is_string())
            mirror_ = it->get<std::string>();
        if (auto it = sys.find("lang"); it != sys.end() && it->is_string())
            lang_ = it->get<std::string>();
    }

    auto configPath = paths_.homeDir / ".xlings.json";
    // A home of another system downloads as the home it shares with does, unless it states its own.
    if (!paths_.sharedHome.empty())
        if (auto cap = home_config_capture(paths_.sharedHome / ".xlings.json", HomeCaptureMode::AbortAtVersions);
            cap && cap->ok) {
            if (cap->json.contains("mirror") && cap->json["mirror"].is_string())
                mirror_ = cap->json["mirror"].template get<std::string>();
            if (cap->json.contains("lang") && cap->json["lang"].is_string())
                lang_ = cap->json["lang"].template get<std::string>();
        }
    // The cheap capture, not a full parse: it stops before `versions`,
    // which is ~90% of the bytes on a real home and which nothing here
    // reads anymore (globalVersions_ loads on first use, from the versions
    // DB file when the home has one). Index config waits too -- it needs
    // `xim`, which sorts after `versions` -- so `ensure_index_config_`
    // re-captures with SkipVersions on first use.
    if (auto cap = home_config_capture(configPath, HomeCaptureMode::AbortAtVersions);
        cap && cap->ok) {
        remember_known_projects_(cap->json, cap->size, cap->mtime);
        const auto& json = cap->json;
        read_runner_entry_(json);
        read_hook_boundary_(json);
        if (json.contains("activeSubos") && json["activeSubos"].is_string()) {
            auto val = json["activeSubos"].get<std::string>();
            if (!val.empty()) globalActiveSubos_ = val;
        }
        if (json.contains("mirror") && json["mirror"].is_string())
            mirror_ = json["mirror"].get<std::string>();
        if (json.contains("lang") && json["lang"].is_string())
            lang_ = json["lang"].get<std::string>();
        load_ui_prefs_from_json_(json);
    }
    // The home's declaration (<home>/xlings.toml, XT-3): its settings come before the selections
    // `xlings config` wrote. One that cannot be used is said by every command, which goes on with
    // the selections (the home config's own policy: one failure domain, never silently).
    {
        std::error_code tec;
        if (const auto toml = view::home_declaration(paths_.homeDir); std::filesystem::is_regular_file(toml, tec)) {
            homeDeclaration_ = toml;
            if (auto d = view::read(toml, view::Declares::Home)) {
                homeDeclared_ = std::move(d->settings);
                homeDeclared_.erase("workspace");
                if (const auto it = homeDeclared_.find("mirror"); it != homeDeclared_.end() && it->is_string()) {
                    mirror_ = it->get<std::string>();
                    mirrorDeclaredAbove_ = true;
                }
                if (const auto it = homeDeclared_.find("lang"); it != homeDeclared_.end() && it->is_string())
                    lang_ = it->get<std::string>();
                load_ui_prefs_from_json_(homeDeclared_);
                read_hook_boundary_(homeDeclared_);
            } else {
                homeFailure_ = d.error();
            }
        }
    }
    paths_.dataDir  = paths_.homeDir / "data";
    update_effective_paths_();

    log::debug("config: home={}, selfContained={}", paths_.homeDir.string(), paths_.selfContained);

    // The global subos workspace loads lazily too (ensure_global_workspace_):
    // a shim dispatch on a shim-view cache hit never reads it.

    // Load project-level config (walk up from cwd)
    load_project_config_();
    update_effective_paths_();
}

void Config::ensure_global_versions_() {
    if (globalVersionsLoaded_) return;
    globalVersionsLoaded_ = true;
    // ONE source decision, owned by load_versions_json: the versions DB
    // file when the home has one, else the home config's `versions` field,
    // and never "unreadable" mistaken for "empty".
    if (const auto known = home_versions(paths_.homeDir)) {
        globalVersions_ = *known;
    } else {
        log::debug("config: versions unreadable in {}; treating as empty",
                   paths_.homeDir.string());
        globalVersions_.clear();
    }
}

void Config::ensure_global_workspace_() {
    if (globalWorkspaceLoaded_) return;
    globalWorkspaceLoaded_ = true;
    // Load subos workspace from the path resolved by global_subos_dir_(),
    // which honors XLINGS_ACTIVE_SUBOS env overrides. Using
    // `globalActiveSubos_` directly here (a snapshot of
    // `~/.xlings.json activeSubos`) would silently load the wrong subos's
    // workspace whenever the user is in a spawned subos shell with
    // XLINGS_ACTIVE_SUBOS set, which then corrupts that subos when
    // `xvm use` writes back through save_workspace().
    load_global_workspace_();
}

void Config::ensure_index_config_() {
    if (indexConfigLoaded_) return;
    indexConfigLoaded_ = true;
    // SkipVersions, not AbortAtVersions: this layer needs `xim`, which
    // sorts AFTER `versions` and is therefore absent from the cheap
    // capture by design. The capture still skips `versions` itself, so an
    // oversized database costs a lex pass here, not a DOM.
    // A user's view in a system (design 2026-10-20 §4.13 V1): the index and
    // its settings are the system's -- one index, kept by root.
    auto configPath = (paths_.systemLayer.empty() ? paths_.homeDir : paths_.systemLayer) / ".xlings.json";
    nlohmann::json json = nlohmann::json::object();
    if (auto cap = home_config_capture(configPath, HomeCaptureMode::SkipVersions);
        cap && cap->ok) {
        json = cap->json;
    }
    // A home of another system reads the indices of the home it shares them with, as that home configures
    // them; what it states of its own stands over that.
    if (!paths_.sharedHome.empty()) {
        if (auto cap = home_config_capture(paths_.sharedHome / ".xlings.json", HomeCaptureMode::SkipVersions);
            cap && cap->ok) {
            auto merged = cap->json;
            // Directories that home states relative to itself are its own.
            if (const auto it = merged.find("index_repos"); it != merged.end() && it->is_array())
                for (auto& repo : *it)
                    if (repo.is_object() && repo.contains("dir") && repo["dir"].is_string())
                        if (const std::filesystem::path dir = repo["dir"].template get<std::string>(); dir.is_relative())
                            repo["dir"] = (paths_.sharedHome / dir).lexically_normal().generic_string();
            for (auto it = json.begin(); it != json.end(); ++it) merged[it.key()] = *it;
            json = std::move(merged);
        }
    }
    // The home's declaration over its selections (XT-3); a user's view takes the system's index.
    if (paths_.systemLayer.empty())
        for (auto it = homeDeclared_.begin(); it != homeDeclared_.end(); ++it) json[it.key()] = *it;
    // BEFORE parse_index_repos_json / default_global_index_repos_:
    // both of those ask what the default index's URL is, and this
    // is where the answer comes from. `mirror_` is already read
    // (at construction), which the region lookup needs.
    defaultIndexRepoUrl_ = resolve_default_index_repo_(json, mirror_);
    globalIndexRepos_ = parse_index_repos_json(json, mirror_);
    upstreams_ = parse_upstreams_json(json);
    archives_ = parse_archives_json(json, paths_.homeDir);
    load_resource_servers_from_json_(json, globalResourceServers_);
    globalIndexBases_ = resolve_index_base_(json, mirror_);

    if (globalIndexRepos_.empty()) {
        globalIndexRepos_ = default_global_index_repos_(mirror_, defaultIndexRepoUrl_);
    } else {
        // Ensure the default index repo is always present when user
        // defines custom index_repos (e.g. adding "ros2").  Without
        // this, user-defined repos replace the default and packages
        // in the primary index (like "python") become unfindable.
        auto defaults = default_global_index_repos_(mirror_, defaultIndexRepoUrl_);
        for (auto& def : defaults) {
            bool found = false;
            for (auto& repo : globalIndexRepos_) {
                if (repo.name == def.name) { found = true; break; }
            }
            if (!found) {
                globalIndexRepos_.insert(globalIndexRepos_.begin(), std::move(def));
            }
        }
    }
    // After the defaults: a bundle's snapshots are the whole list, and the
    // default index is among them only when the bundle carries it.
    if (indexSnapshots_) globalIndexRepos_ = *indexSnapshots_;
}

std::optional<xvm::VInfo> Config::find_vinfo_(const std::string& target) {
    ensure_global_versions_();
    std::optional<xvm::VInfo> out;
    if (auto it = globalVersions_.find(target); it != globalVersions_.end()) {
        out = it->second;
    }
    // The overlay merge_versions_into_ performs, restricted to this target:
    // the project's versions and bindings WIN per entry, type and filename
    // are filled from global when the project leaves them empty.
    if (acts_on_project_()) {
        if (auto it = projectVersions_.find(target); it != projectVersions_.end()) {
            auto& p = it->second;
            if (!out) out = xvm::VInfo{};
            if (out->type.empty() && !p.type.empty()) out->type = p.type;
            if (out->filename.empty() && !p.filename.empty()) out->filename = p.filename;
            for (auto& [ver, vdata] : p.versions) out->versions[ver] = vdata;
            for (auto& [name, vermap] : p.bindings) {
                for (auto& [ver, value] : vermap) out->bindings[name][ver] = value;
            }
        }
    }
    return out;
}

void Config::load_global_workspace_() {
    // `global_subos_dir_()`, NOT `paths_.activeSubos`.
    //
    // `paths_.activeSubos` answers "which subos does this command act on". In
    // project scope that is the project's subos, and reading the GLOBAL
    // workspace out of it meant reading `<home>/subos/_/.xlings.json` (absent
    // -> empty) or `<home>/subos/<projectSubos>/.xlings.json` (a different
    // subos's state).
    auto subosConfigPath = global_subos_dir_() / ".xlings.json";
    auto read = subos_selection(paths_.homeDir, subosConfigPath.parent_path());
    std::optional<xvm::SubosWorkspace> sws;
    if (read && *read) sws = std::move(**read);
    // A SubOS that is there and never had anything in it is observed, and has nothing.
    else if (std::error_code ec; read && std::filesystem::is_directory(subosConfigPath.parent_path(), ec)) sws.emplace();
    globalWorkspaceObserved_ = sws.has_value();
    if (!sws) {
        log::debug("config: global workspace at {} is unreadable; "
                   "consumers that remove state must not act on it",
                   subosConfigPath.string());
        globalWorkspace_.clear();
        globalInstalled_.clear();
        globalConfigured_.clear();
        globalHostFacts_.clear();
        globalAliases_.clear();
        return;
    }
    globalWorkspace_ = std::move(sws->active);
    globalInstalled_ = std::move(sws->installed);
    globalConfigured_ = std::move(sws->configured);
    globalHostFacts_ = std::move(sws->hostFacts);
    globalAliases_ = std::move(sws->aliases);
}

void Config::reload_state_() {
    drop_state_();
    // Read here, in the state lock a command reloads under, and not at the first question.
    ensure_global_workspace_();
}

void Config::drop_state_() {
    stateTimes_ = state_times_();
    // Drop the lazily-loaded layers; the next accessor re-reads them from
    // disk. The capture memo self-invalidates against the file's stat, so
    // a capture taken after the write this reload follows reflects it.
    globalVersionsLoaded_ = false;
    globalWorkspaceLoaded_ = false;
    seen_ = {};
    environmentDeclarations_.clear();
    indexConfigLoaded_ = false;
    if (auto cap = home_config_capture(paths_.homeDir / ".xlings.json",
                                       HomeCaptureMode::AbortAtVersions);
        cap && cap->ok) {
        remember_known_projects_(cap->json, cap->size, cap->mtime);
        read_runner_entry_(cap->json);
        read_hook_boundary_(cap->json);
        read_hook_boundary_(homeDeclared_);
    }
    if (hasProjectConfig_) load_project_config_();
    update_effective_paths_();
}

[[nodiscard]] std::vector<std::string> Config::workspace_install_targets(const xvm::Workspace& ws) {
    return workspace_targets_from_workspace_(ws);
}

[[nodiscard]] xvm::VersionDB Config::merged_versions(const xvm::VersionDB& globalVersions,
                                                        const xvm::VersionDB& projectVersions) {
    auto db = globalVersions;
    merge_versions_into_(db, projectVersions);
    return db;
}

[[nodiscard]] xvm::Workspace Config::merged_workspace(const xvm::Workspace& globalWorkspace,
                                                         const xvm::Workspace& projectWorkspace,
                                                         const xvm::Workspace& projectSubosWorkspace,
                                                         ProjectSubosMode mode) {
    // Within the project's layer the declaration comes before its selections (design 2026-12-11
    // §5.4, XT-5): what the project declares is what runs, a `use` there notwithstanding.
    // What this command is about to declare is not yet what the file says: its old value does not stand
    // over the version the command installs (design 2026-12-15 D118).
    auto declared = projectWorkspace;
    for (const auto& [name, value] : instance_().declaring_) {
        if (value.empty()) declared.erase(name);
        else declared[name] = value;
    }
    // A version the index keys by name (`lts`) selects nothing by itself: what the install activated serves.
    // Nor does a package declared with no version, or a command two declared packages have.
    std::erase_if(declared, [](const auto& entry) { return entry.second.empty() || xvm::names_a_version(entry.second); });
    if (mode == ProjectSubosMode::Named) {
        auto ws = projectSubosWorkspace;
        merge_workspace_into_(ws, declared);
        return ws;
    }

    if (mode == ProjectSubosMode::Anonymous) {
        auto ws = globalWorkspace;
        merge_workspace_into_(ws, projectSubosWorkspace);
        merge_workspace_into_(ws, declared);
        return ws;
    }

    return globalWorkspace;
}

void Config::reload_state() { instance_().reload_state_(); }

std::expected<xvm::StateLock, std::string> Config::begin_change() {
    const auto& home = paths().homeDir;
    auto lock = xvm::acquire_state_lock(home);
    if (!lock) return lock;
    if (auto whole = home_health::make_whole(home); !whole) return std::unexpected(whole.error());
    try {
        begin_versions(home);
    } catch (const std::exception& e) {
        return std::unexpected(std::format("the version records of {} cannot be written: {}", display_path(home), e.what()));
    }
    reload_state();
    return lock;
}

[[nodiscard]] const Config::PathInfo& Config::paths() { return instance_().paths_; }

[[nodiscard]] const home::HomeContext& Config::home_context() {
    static const home::HomeContext ctx =
        home::describe(paths().homeDir, paths().homeSource);
    return ctx;
}

[[nodiscard]] std::string Config::display_path(
            const std::filesystem::path& p) {
    const auto& home = paths().homeDir;
    if (home.empty()) return p.string();
    // lexically_relative rather than a string prefix test: it compares
    // whole components, so a sibling `.xlings-backup` cannot match, and
    // it resolves `..` on the way. A prefix test needed both of those
    // bolted on by hand, and the hand-rolled version also normalized the
    // separators of paths it was supposed to return untouched -- on
    // Windows `/usr/lib` came back as `\usr\lib`, breaking the one
    // promise this function makes about paths outside the home.
    const auto rel = p.lexically_normal()
                      .lexically_relative(home.lexically_normal());
    if (rel.empty() || *rel.begin() == "..") return p.string();
    if (rel == std::filesystem::path(".")) return "@xlings";
    return (std::filesystem::path("@xlings") / rel).string();
}

[[nodiscard]] std::string Config::display_path(const std::string& p) {
    return display_path(std::filesystem::path{p});
}

[[nodiscard]] const std::string& Config::mirror() { return instance_().mirror_; }

void Config::read_runner_entry_(const nlohmann::json& json) {
    runnerEntry_.clear();
    if (const auto it = json.find("runner_entry"); it != json.end() && it->is_string() && !it->get<std::string>().empty()) {
        const std::filesystem::path entry = it->get<std::string>();
        runnerEntry_ = entry.is_absolute() ? entry : paths_.homeDir / entry;
    }
}

void Config::read_hook_boundary_(const nlohmann::json& json) {
    if (const auto it = json.find("hook_boundary"); it != json.end() && it->is_string()) hookBoundary_ = it->get<std::string>();
}

const std::string& Config::hook_boundary() { return instance_().hookBoundary_; }

const std::filesystem::path& Config::runner_entry() { return instance_().runnerEntry_; }

void Config::note_home_mirror(const std::string& value) {
    if (!instance_().mirrorDeclaredAbove_) instance_().mirror_ = value;
}

void Config::load_ui_prefs_from_json_(const nlohmann::json& json) {
    if (json.contains("uiMode") && json["uiMode"].is_string())
        uiMode_ = json["uiMode"].get<std::string>();
    if (json.contains("theme") && json["theme"].is_string())
        theme_ = json["theme"].get<std::string>();
    if (json.contains("icons") && json["icons"].is_string())
        icons_ = json["icons"].get<std::string>();
    // Nested under `tui` because it is that frontend's own setting -- it means
    // nothing in `cli` mode. Contrast `uiMode`/`theme`/`lang`, which are
    // global choices and stay flat.
    if (json.contains("tui") && json["tui"].is_object()) {
        const auto& tui = json["tui"];
        if (tui.contains("interactive") && tui["interactive"].is_boolean())
            tuiInteractive_ = tui["interactive"].get<bool>();
    }
    if (json.contains("updateNotice") && json["updateNotice"].is_boolean())
        updateNotice_ = json["updateNotice"].get<bool>();
    if (json.contains("indexRefreshTtl") && json["indexRefreshTtl"].is_number_integer()
        && json["indexRefreshTtl"].get<int>() >= 0)
        indexRefreshTtl_ = json["indexRefreshTtl"].get<int>();
}

[[nodiscard]] const std::string& Config::lang() { return instance_().lang_; }

[[nodiscard]] const std::string& Config::ui_mode() { return instance_().uiMode_; }

[[nodiscard]] const std::string& Config::theme() { return instance_().theme_; }

[[nodiscard]] const std::string& Config::icons() { return instance_().icons_; }

[[nodiscard]] std::optional<bool> Config::tui_interactive() {
    return instance_().tuiInteractive_;
}

namespace {

nlohmann::json read_notices_(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return nlohmann::json::object();
    try {
        auto j = nlohmann::json::parse(luban::platform::read_file_to_string(file.string()), nullptr, false);
        return j.is_object() ? j : nlohmann::json::object();
    } catch (...) {
        return nlohmann::json::object();
    }
}

// A lost write here repeats a notice once: no lock, an atomic replace.
void write_notices_(const std::filesystem::path& file, const std::function<void(nlohmann::json&)>& change) {
    auto j = read_notices_(file);
    change(j);
    try {
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        luban::platform::write_file_atomic(file.string(), j.dump(2));
    } catch (...) {}
}

}  // namespace

std::filesystem::path Config::notices_path() { return instance_().paths_.homeDir / "state" / "notices.json"; }

[[nodiscard]] bool Config::hint_seen(std::string_view id) {
    const auto j = read_notices_(notices_path());
    const auto it = j.find("hints");
    if (it == j.end() || !it->is_array()) return false;
    for (const auto& e : *it)
        if (e.is_string() && e.get<std::string>() == id) return true;
    return false;
}

[[nodiscard]] std::filesystem::path Config::resolve_theme_path() {
    return resolve_theme_path_for(instance_().theme_);
}

[[nodiscard]] std::filesystem::path Config::resolve_theme_path_for(std::string value) {
    namespace fs = std::filesystem;
    auto& self = instance_();
    if (value.empty() || value == "default") return {};

    const bool looksLikePath = value.contains('/') || value.contains('\\')
                            || value.ends_with(".json") || value.starts_with(".");
    if (!looksLikePath) {
        // Bare name: one of the shipped files. Not searched anywhere else --
        // a name that resolves differently depending on the working directory
        // is how a config value stops being reproducible.
        return self.paths_.homeDir / "config" / "themes" / (value + ".json");
    }

    fs::path source(value);
    if (source.is_absolute()) return source.lexically_normal();
    // Relative to whichever config claimed it. `hasProjectConfig_` is the same
    // discriminator resolve_repo_source uses, so the two path-valued keys
    // cannot disagree about what "./x" means.
    const auto base = (self.hasProjectConfig_ && !self.forceGlobalScope_
                       && !self.projectDir_.empty())
        ? self.projectDir_ : self.paths_.homeDir;
    return (base / source).lexically_normal();
}

[[nodiscard]] std::vector<std::string> Config::resource_servers(std::string_view mirror) {
    instance_().ensure_index_config_();
    return instance_().candidate_resource_servers_for_(mirror);
}

[[nodiscard]] std::vector<std::string> Config::resource_servers_with_cross_region(std::string_view mirror) {
    instance_().ensure_index_config_();
    return instance_().all_resource_servers_for_(mirror);
}

[[nodiscard]] std::string Config::resource_server(std::string_view mirror) {
    instance_().ensure_index_config_();
    return instance_().selected_resource_server_for_(mirror);
}

[[nodiscard]] std::vector<ArtifactBase> Config::index_bases() {
    auto& self = instance_();
    if (self.hasProjectConfig_ && !self.projectIndexBases_.empty())
        return self.projectIndexBases_;
    self.ensure_index_config_();
    return self.globalIndexBases_;
}

[[nodiscard]] xvm::VersionDB Config::versions() {
    auto& self = instance_();
    self.ensure_global_versions_();
    // The scope's database: the home's, with the project's over it only when
    // the command acts on the project (`-g`, an override: the home's alone).
    if (!self.acts_on_project_()) return self.globalVersions_;
    return merged_versions(self.globalVersions_, self.projectVersions_);
}

[[nodiscard]] std::optional<xvm::VInfo> Config::find_vinfo(const std::string& target) {
    return instance_().find_vinfo_(target);
}

[[nodiscard]] const xvm::VersionDB& Config::scope_versions() {
    auto& self = instance_();
    if (self.acts_on_project_()) return self.projectVersions_;
    self.ensure_global_versions_();
    return self.globalVersions_;
}

void Config::assign_scope_versions(xvm::VersionDB merged) {
    auto& self = instance_();
    self.seen_ = {};
    if (!self.acts_on_project_()) {
        self.ensure_global_versions_();
        self.globalVersions_ = std::move(merged);
        return;
    }
    self.ensure_global_versions_();
    self.projectVersions_ = self.own_versions_(std::move(merged));
}

const xvm::VersionDB& Config::seen_versions_() {
    ensure_global_versions_();
    if (!acts_on_project_()) return globalVersions_;
    if (!seen_.ready) seen_ = {.merged = merged_versions(globalVersions_, projectVersions_), .ready = true};
    return seen_.merged;
}

const xvm::VersionDB& Config::versions_view() { return instance_().seen_versions_(); }

xvm::VersionDB Config::versions_of_package(const std::string& package) {
    return xvm::part_of(versions_view(), versions_around({.packages = {package}}));
}

std::set<std::string> Config::versions_around(const xvm::Neighbours::Change& change) {
    auto& self = instance_();
    const auto& all = self.seen_versions_();
    if (!self.seen_.neighbours) self.seen_.neighbours.emplace(all);
    return self.seen_.neighbours->around(all, change);
}

void Config::put_versions_of(const std::set<std::string>& targets, const xvm::VersionDB& part) {
    auto& self = instance_();
    (void)self.seen_versions_();
    const auto put = [&](xvm::VersionDB& into, const xvm::VersionDB& from) {
        for (const auto& target : targets)
            if (const auto it = from.find(target); it != from.end()) into.insert_or_assign(target, it->second);
            else into.erase(target);
    };
    if (self.acts_on_project_()) {
        put(self.projectVersions_, self.own_versions_(part));
        put(self.seen_.merged, part);
        if (self.seen_.neighbours) self.seen_.neighbours->add(part);
        if (!self.projectDir_.empty()) self.write_versions_(/*home=*/false);
    } else {
        const auto home = self.paths_.homeDir;
        const auto place = state::place_of_home(home);
        begin_versions(home);   // what is written is a change of what another client left as well
        const auto records = [&](const xvm::VersionDB& versions) {
            return state::records_of(xvm::versions_to_record(versions, home.string()), home.string());
        };
        const auto before = records(xvm::part_of(self.globalVersions_, targets));
        put(self.globalVersions_, part);
        // A release that was registered now can have a program in another's directory, and is then in the other's
        // record as well: a record is written whole, with what the change itself had nothing to do with.
        if (self.seen_.neighbours) self.seen_.neighbours->add(part);
        else self.seen_.neighbours.emplace(self.globalVersions_);
        const auto after = records(xvm::part_of(self.globalVersions_, self.seen_.neighbours->whole(self.globalVersions_, targets)));
        for (const auto& [file, record] : after)
            if (state::record(place, file) != record) state::put(place, file, record);
        for (const auto& [file, record] : before)
            if (!after.contains(file)) state::drop(place, file);
        members_changed(home, targets, self.globalVersions_);
        self.stateTimes_ = self.state_times_();
    }
}

// What of the scope's records is the project's own: the rest is the home's, seen through it.
xvm::VersionDB Config::own_versions_(xvm::VersionDB merged) const {
    const auto& self = *this;
    xvm::VersionDB own;
    for (auto& [target, info] : merged) {
        const auto global = self.globalVersions_.find(target);
        xvm::VInfo kept;
        for (auto& [ver, vdata] : info.versions) {
            const bool home = global != self.globalVersions_.end()
                && global->second.versions.contains(ver)
                && xvm::vdata_to_json(global->second.versions.at(ver)) == xvm::vdata_to_json(vdata);
            if (!home) kept.versions[ver] = std::move(vdata);
        }
        for (auto& [name, vermap] : info.bindings) {
            for (auto& [ver, value] : vermap) {
                const bool home = global != self.globalVersions_.end()
                    && global->second.bindings.contains(name)
                    && global->second.bindings.at(name).contains(ver)
                    && global->second.bindings.at(name).at(ver) == value;
                if (!home) kept.bindings[name][ver] = value;
            }
        }
        if (kept.versions.empty() && kept.bindings.empty()) continue;
        kept.type = info.type;
        kept.filename = info.filename;
        own[target] = std::move(kept);
    }
    return own;
}

[[nodiscard]] xvm::VersionDB& Config::versions_mut() {
    auto& self = instance_();
    self.seen_ = {};   // the caller may change them
    if (!self.acts_on_project_()) {
        self.ensure_global_versions_();
        return self.globalVersions_;
    }
    return self.projectVersions_;
}

[[nodiscard]] const xvm::VersionDB& Config::global_versions() {
    instance_().ensure_global_versions_();
    return instance_().globalVersions_;
}

[[nodiscard]] const xvm::Workspace& Config::global_workspace() {
    instance_().ensure_global_workspace_();
    return instance_().globalWorkspace_;
}

[[nodiscard]] bool Config::global_workspace_observed() {
    instance_().ensure_global_workspace_();
    return instance_().globalWorkspaceObserved_;
}

[[nodiscard]] const xvm::VersionDB& Config::project_versions() { return instance_().projectVersions_; }

[[nodiscard]] std::filesystem::path Config::global_data_dir() {
    // A user's view in a system: the index and the store are the system's
    // (design 2026-10-20 §4.13 V1); the view keeps only its own state.
    if (const auto& layer = instance_().paths_.systemLayer; !layer.empty()) return layer / "data";
    return instance_().paths_.dataDir;
}

[[nodiscard]] std::filesystem::path Config::project_data_dir() {
    return instance_().project_data_dir_();
}

[[nodiscard]] std::filesystem::path Config::project_home_dir() {
    return instance_().project_home_dir_();
}

[[nodiscard]] std::filesystem::path Config::project_state_path() {
    return instance_().project_state_path_();
}

[[nodiscard]] std::filesystem::path Config::project_manifest_path() {
    return instance_().project_manifest_path_();
}

[[nodiscard]] std::filesystem::path Config::effective_data_dir() {
    auto& self = instance_();
    if (self.hasProjectConfig_ && !self.projectDir_.empty() && !self.projectIndexRepos_.empty()) {
        return self.project_data_dir_();
    }
    return self.paths_.dataDir;
}

[[nodiscard]] const std::vector<IndexRepo>& Config::global_index_repos() {
    instance_().ensure_index_config_();
    return instance_().globalIndexRepos_;
}

[[nodiscard]] const std::vector<IndexRepo>& Config::project_index_repos() {
    static const std::vector<IndexRepo> kNone;
    if (instance_().indexSnapshots_) return kNone;
    return instance_().projectIndexRepos_;
}

void Config::use_index_snapshots(std::vector<IndexRepo> snapshots) {
    auto& self = instance_();
    self.indexSnapshots_ = std::move(snapshots);
    self.indexConfigLoaded_ = false;
    self.ensure_index_config_();
}

void Config::stop_index_snapshots() {
    auto& self = instance_();
    self.indexSnapshots_.reset();
    self.indexConfigLoaded_ = false;
    self.ensure_index_config_();
}

[[nodiscard]] bool Config::index_snapshots_in_use() {
    return instance_().indexSnapshots_.has_value();
}

[[nodiscard]] const std::vector<IndexRepo>& Config::index_repos() {
    auto& self = instance_();
    if (!self.indexSnapshots_ && self.hasProjectConfig_ && !self.projectIndexRepos_.empty()) {
        return self.projectIndexRepos_;
    }
    self.ensure_index_config_();
    return self.globalIndexRepos_;
}

[[nodiscard]] std::filesystem::path Config::repo_dir_for(const IndexRepo& repo,
                                                            bool projectScope) {
    if (!repo.dir.empty()) {
        if (repo.dir.is_absolute()) return repo.dir.lexically_normal();
        const auto base = projectScope ? project_dir() : paths().homeDir;
        return (base / repo.dir).lexically_normal();
    }
    auto root = projectScope ? project_data_dir() : index_data_dir();
    auto dirName = repo.name == DEFAULT_INDEX_REPO_NAME ? DEFAULT_INDEX_REPO_DIR : repo.name;
    return root / dirName;
}

[[nodiscard]] std::filesystem::path Config::store_for(const IndexRepo& repo, bool projectScope) {
    if (!repo.store.empty()) {
        if (repo.store.is_absolute()) return repo.store.lexically_normal();
        const auto base = projectScope ? project_dir() : paths().homeDir;
        return (base / repo.store).lexically_normal();
    }
    return (projectScope ? project_data_dir() : global_data_dir()) / "xpkgs";
}

[[nodiscard]] std::vector<std::filesystem::path> Config::stores() {
    std::vector<std::filesystem::path> out;
    const auto add = [&](std::filesystem::path p) {
        if (!p.empty() && std::ranges::find(out, p) == out.end()) out.push_back(std::move(p));
    };
    if (has_project_config()) {
        add(project_data_dir() / "xpkgs");
        for (const auto& repo : project_index_repos()) add(store_for(repo, true));
    }
    add(global_data_dir() / "xpkgs");
    for (const auto& repo : global_index_repos()) add(store_for(repo, false));
    return out;
}

[[nodiscard]] const std::vector<Upstream>& Config::upstreams() {
    auto& self = instance_();
    self.ensure_index_config_();
    return self.upstreams_;
}

[[nodiscard]] const std::vector<std::filesystem::path>& Config::archives() {
    auto& self = instance_();
    self.ensure_index_config_();
    return self.archives_;
}

[[nodiscard]] std::filesystem::path Config::resolve_repo_source(const IndexRepo& repo,
                                                                   bool projectScope) {
    namespace fs = std::filesystem;
    auto value = repo.url;
    if (value.rfind("file://", 0) == 0) {
        value.erase(0, 7);
        // file:///C:/path → /C:/path after erase; strip leading '/' before drive letter
        if (luban::platform::on_windows()) {
            if (value.size() >= 3 && value[0] == '/' && std::isalpha(static_cast<unsigned char>(value[1])) && value[2] == ':') {
                value.erase(0, 1);
            }
        }
        return fs::path(value).lexically_normal();
    }
    if (value.find("://") != std::string::npos) {
        return {};
    }

    fs::path source(value);
    if (source.is_absolute()) return source.lexically_normal();

    auto base = projectScope ? project_dir() : paths().homeDir;
    if (base.empty()) return source.lexically_normal();
    return (base / source).lexically_normal();
}

[[nodiscard]] bool Config::is_local_repo_source(const IndexRepo& repo,
                                                   bool projectScope) {
    return !resolve_repo_source(repo, projectScope).empty();
}

bool Config::set_force_global_scope(bool force) {
    auto& self = instance_();
    const bool previous = self.forceGlobalScope_;
    if (previous == force) return previous;
    const auto told = self.told_project_();
    self.forceGlobalScope_ = force;
    self.tell_project_(told);
    self.update_effective_paths_();
    return previous;
}

std::string Config::set_active_subos_override(std::string name) {
    auto& self = instance_();
    auto previous = self.activeSubosOverride_;
    if (previous == name) return previous;
    self.activeSubosOverride_ = std::move(name);
    // drop_state_, not just update_effective_paths_: the paths are
    // derived state but so is the WORKSPACE, and that one is read by the
    // activation path. Recomputing only the paths put a package in the
    // right subos and then reported it absent, because the two readers
    // were looking at different subos. The workspace is read when it is asked
    // for: libxlings states the environment around every call, and most calls
    // (a payload's state, the upstreams, the mirror) never ask.
    self.drop_state_();
    return previous;
}

std::filesystem::path Config::subos_dir(const std::string& name) {
    return luban::subos::HomeView{instance_().paths_.homeDir}.instance(name);
}

[[nodiscard]] std::string Config::recorded_active_subos() { return instance_().globalActiveSubos_; }

[[nodiscard]] std::filesystem::path Config::global_subos_dir() {
    return instance_().global_subos_dir_();
}

[[nodiscard]] std::filesystem::path Config::global_subos_bin_dir() {
    return global_subos_dir() / "bin";
}

[[nodiscard]] std::filesystem::path Config::xvm_artifact_subos_dir() {
    return instance_().resolve_subos_scope_().root;
}

[[nodiscard]] SubosScope Config::subos_scope() {
    return instance_().resolve_subos_scope_();
}

[[nodiscard]] std::string Config::scope_label() {
    const auto scope = subos_scope();
    if (scope.project.empty()) return scope.name.empty() ? "default" : scope.name;
    const auto& stated = project_name();
    return "project " + (stated.empty() ? scope.project.filename().string() : stated);
}

[[nodiscard]] std::string Config::system_instance() {
    auto& self = instance_();
    if (!self.systemInstance_.empty()) return self.systemInstance_;
    if (auto name = utils::get_env_or_default("XLINGS_ROOT_INSTANCE"); !name.empty()) return name;
    if (auto record = root_record_()) return record->name;
    return {};
}

std::string Config::system_scope() {
    const auto& layer = instance_().paths_.systemLayer;
    const auto name = system_instance();
    if (layer.empty() || name.empty()) return {};
    std::error_code ec;
    return std::filesystem::exists(luban::subos::HomeView{layer}.instance(name) / ".xlings.json", ec) ? name : std::string{};
}

std::vector<std::string> Config::list_subos_names() {
    std::vector<std::string> names;
    auto dir = luban::subos::HomeView{instance_().paths_.homeDir}.subos_root();
    if (!std::filesystem::exists(dir)) return names;
    for (auto& entry : luban::platform::dir_entries(dir)) {
        if (entry.is_directory()) {
            auto name = entry.path().filename().string();
            if (name != "current") names.push_back(name);
        }
    }
    std::ranges::sort(names);
    return names;
}

void Config::save_versions() {
    auto& self = instance_();
    const bool home = !self.acts_on_project_() || self.projectDir_.empty();
    if (home) self.ensure_global_versions_();
    self.write_versions_(home);
}

void Config::save_home_versions(xvm::VersionDB versions) {
    auto& self = instance_();
    self.ensure_global_versions_();
    self.globalVersions_ = std::move(versions);
    self.write_versions_(/*home=*/true);
}

// The records of the home, release by release: what differs from the directory is written, and nothing else is.
void Config::write_home_versions_(const xvm::VersionDB& versions) {
    const auto home = paths_.homeDir;
    const auto place = state::place_of_home(home);
    begin_versions(home);
    const auto wanted = state::records_of(xvm::versions_to_record(versions, home.string()), home.string());
    for (const auto& [file, record] : state::records(place)) if (!wanted.contains(file)) state::drop(place, file);
    for (const auto& [file, record] : wanted)
        if (state::record(place, file) != record) state::put(place, file, record);
    stateTimes_ = state_times_();
}

std::array<std::optional<std::filesystem::file_time_type>, 5> Config::state_times_() const {
    const auto of = [](const std::filesystem::path& file) -> std::optional<std::filesystem::file_time_type> {
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(file, ec);
        return ec ? std::nullopt : std::optional(time);
    };
    // Of both scopes, whichever the command acts in now.
    return { of(state::place_of_home(paths_.homeDir).records), of(state::selection_file(global_subos_dir_())),
             of(global_subos_dir_() / ".xlings.json"),
             hasProjectConfig_ ? of(project_subos_dir_() / ".xlings.json") : std::nullopt,
             hasProjectConfig_ ? of(project_state_path_()) : std::nullopt };
}

void Config::settle() {
    auto& self = instance_();
    if (!xvm::holds_state_lock(self.paths_.homeDir)) return;
    // What another changed is not taken for what this process wrote.
    const bool seen = self.state_times_() == self.stateTimes_;
    settle_state(self.paths_.homeDir);
    if (seen) self.stateTimes_ = self.state_times_();
}

void Config::reload_changed_state() {
    auto& self = instance_();
    if (self.state_times_() != self.stateTimes_) self.reload_state_();
}

void Config::write_versions_(bool useGlobal) {
    namespace fs = std::filesystem;
    auto& self = *this;
    if (useGlobal) {
        self.write_home_versions_(self.globalVersions_);
        return;
    }
    const auto configPath = self.project_state_path_();
    const auto projectHomeDir = self.project_home_dir_();
    if (!projectHomeDir.empty()) fs::create_directories(projectHomeDir);
    // Never replace what could not be read: this file also holds what the project has installed and selected.
    auto read = home::read_json_for_update(configPath);
    if (!read) {
        log::warn("{} -- leaving it untouched rather than overwriting it; the "
                  "version change is not recorded. Run `xlings self doctor`.",
                  read.error());
        return;
    }
    nlohmann::json json = std::move(*read);
    json["versions"] = xvm::versions_to_record(self.projectVersions_, self.paths_.homeDir.string());
    luban::platform::write_file_atomic(configPath.string(), json.dump(2));
    self.stateTimes_ = self.state_times_();
}

namespace {

// RMW of `~/.xlings.json` under the home-wide state lock, for the three
// near-every-command writers below (the client-version stamp, the
// verified-version stamp, the hints-seen memo) -- the same file the
// versions DB lives in, mutated without the lock `install`/`remove`/`use`
// already take for it. `list` and `use` now call `notice::notice_once` on
// nearly every invocation (2026.9.12), and a `list` racing an `install`'s
// own read-modify-write of this file was a plain lost update: two readers
// of the old bytes, two writers of a new version each containing only
// their own change, last writer wins over the versions DB, not just the
// field this function meant to touch.
//
// Deliberately NOT worth what `install`/`remove` pay to take this lock.
// None of these three writes is worth blocking a `list` over, so the
// timeout is short and the failure mode is silent: skip the write, let the
// note repeat (or the version stamp lag) until the next call gets a clear
// run at the lock. A LOST hint is an inconvenience; a lost versions-DB
// entry -- which is what writing without the lock risked -- is not.
//
// `XLINGS_LOCK_TIMEOUT` is cleared for the one call below and restored
// immediately after. That variable exists so a machine doing a genuinely
// long install can wait longer than the ten-minute default for ANOTHER
// xlings to get out of the way -- exactly the wait this helper must not
// inherit, since honouring it here would turn a passive version-stamp
// write into another blocked-on-that-same-install command.
//
// Reentry is handled by `acquire_state_lock` itself, not by this function:
// its marker is a process environment variable, read the same way whether
// the holder is an ancestor process or an outer call further up THIS
// process's own stack, so a caller that already holds the lock (a doctor
// `--fix` stamping the home at the end of a repair pass it took the lock
// for) gets `inherited()` back immediately -- no second flock, no wait, no
// deadlock.
//
// `mutate` receives the parsed document (a fresh empty object when the
// file is absent) and returns false to refuse the write outright -- what
// every one of these three writers already did for a file that exists but
// does not parse as JSON: overwriting it would trade a stale field for a
// lost versions DB, and that is never the right trade. Refusing (parse
// failure or `mutate` declining) is reported the same way it always was --
// success, having done nothing. A genuine write I/O failure still comes
// back as an error, exactly as before this lock existed. The one new
// outcome is the lock itself: unlike the other two refusals, "another
// xlings has this home right now" is worth telling a caller that already
// has somewhere to put it (doctor's stamp-failure note), so it comes back
// as an error too rather than being silently folded into "did nothing".
std::expected<void, std::string> rmw_home_config_locked_(
        const std::filesystem::path& homeDir,
        const std::filesystem::path& configPath,
        const std::function<bool(nlohmann::json&)>& mutate) {
    constexpr auto kTimeout = std::chrono::seconds{2};

    // Put back as it was: set to its value, or not set at all -- an unset
    // variable must not come back as an empty one (#594).
    const std::string timeoutEnv(xvm::lock_timeout_env());
    const bool timeoutWasSet = utils::env_is_set(timeoutEnv);
    const auto savedTimeout = utils::get_env_or_default(timeoutEnv);
    xlings::utils::set_env(timeoutEnv, "");
    auto lock = xvm::acquire_state_lock(homeDir, kTimeout);
    if (timeoutWasSet) xlings::utils::set_env(timeoutEnv, savedTimeout);
    else xlings::utils::unset_env(timeoutEnv);
    if (!lock) return std::unexpected(lock.error());

    nlohmann::json json = nlohmann::json::object();
    if (std::filesystem::exists(configPath)) {
        try {
            auto content = luban::platform::read_file_to_string(configPath.string());
            json = nlohmann::json::parse(content, nullptr, false);
            if (json.is_discarded() || !json.is_object()) return {};
        } catch (...) { return {}; }
    }

    if (!mutate(json)) return {};

    try {
        luban::platform::write_string_to_file(configPath.string(), json.dump(2));
    } catch (const std::exception& e) {
        return std::unexpected(e.what());
    }

    // The config write just invalidated the versions DB file's stamp; carry
    // it forward only if the DB still mirrors the `versions` just written
    // (see restamp_versions_db_if_equal for why write order is not proof).
    xlings::restamp_versions_db_if_equal(homeDir, json);
    return {};
}

std::string text_of_(const nlohmann::json& config, const char* key) {
    const auto it = config.find(key);
    return it != config.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

}  // namespace

[[nodiscard]] std::string Config::recorded_client_version() {
    return text_of_(read_home_config(instance_().paths_.homeDir), "version");
}

[[nodiscard]] nlohmann::json Config::recorded_upgrade() {
    const auto config = read_home_config(instance_().paths_.homeDir);
    const auto it = config.find("upgrade");
    return it != config.end() && it->is_object() ? *it : nlohmann::json::object();
}

std::expected<void, std::string> Config::record_upgrade(const nlohmann::json& record) {
    auto& self = instance_();
    auto configPath = self.paths_.homeDir / ".xlings.json";
    return rmw_home_config_locked_(self.paths_.homeDir, configPath, [&](nlohmann::json& json) {
        json["upgrade"] = record;
        return true;
    });
}

std::expected<void, std::string>
Config::record_client_version(const std::string& version) {
    auto& self = instance_();
    auto configPath = self.paths_.homeDir / ".xlings.json";
    // Under the state lock (see rmw_home_config_locked_): this is the same
    // file the versions DB lives in, and a mutating command running at the
    // same moment must not have its own write clobbered by this one.
    return rmw_home_config_locked_(self.paths_.homeDir, configPath,
                                   [&](nlohmann::json& json) {
                                       json["version"] = version;
                                       return true;
                                   });
}

[[nodiscard]] std::string Config::recorded_verified_version() {
    return text_of_(read_home_config(instance_().paths_.homeDir), "verifiedBy");
}

std::expected<void, std::string>
Config::record_verified_version(const std::string& version) {
    auto& self = instance_();
    auto configPath = self.paths_.homeDir / ".xlings.json";
    // Under the state lock: see record_client_version and
    // rmw_home_config_locked_. `self doctor --fix` stamps this at the very
    // end of a repair pass, by which point every lock this same process
    // took for its own repairs has already gone out of scope -- so this is
    // an ordinary, uncontended lock/unlock in the common case, not a
    // reentrant one.
    return rmw_home_config_locked_(self.paths_.homeDir, configPath,
                                   [&](nlohmann::json& json) {
                                       json["verifiedBy"] = version;
                                       return true;
                                   });
}

bool Config::update_notice() { return instance_().updateNotice_.value_or(true); }
int Config::index_refresh_ttl() { return instance_().indexRefreshTtl_.value_or(600); }

std::string Config::update_notice_said() {
    const auto j = read_notices_(notices_path());
    return j.value("update", std::string{});
}

void Config::mark_update_notice_said(std::string_view key) {
    write_notices_(notices_path(), [&](nlohmann::json& j) { j["update"] = std::string(key); });
}

std::string Config::advisory_said(std::string_view id) {
    const auto j = read_notices_(notices_path());
    const auto it = j.find("advisories");
    if (it == j.end() || !it->is_object()) return {};
    return it->value(std::string(id), std::string{});
}

void Config::mark_advisory_said(std::string_view id, std::string_view day) {
    write_notices_(notices_path(), [&](nlohmann::json& j) {
        if (!j.contains("advisories") || !j["advisories"].is_object()) j["advisories"] = nlohmann::json::object();
        j["advisories"][std::string(id)] = std::string(day);
    });
}

void Config::mark_hint_seen(std::string_view id) {
    write_notices_(notices_path(), [&](nlohmann::json& j) {
        auto& seen = j["hints"];
        if (!seen.is_array()) seen = nlohmann::json::array();
        for (const auto& e : seen)
            if (e.is_string() && e.get<std::string>() == id) return;
        seen.push_back(std::string(id));
    });
}

// The map `save_workspace` writes for the scope this command acts on -- the
// same selection as workspace_installed_mut(), so a record always lands next
// to the installed[] it is checked against.
std::map<std::string, int>& Config::configured_mut_() {
    if (!acts_on_project_()) {
        ensure_global_workspace_();
        return globalConfigured_;
    }
    if (projectSubosMode_ == ProjectSubosMode::Named ||
        projectSubosMode_ == ProjectSubosMode::Anonymous) return projectSubosConfigured_;
    ensure_global_workspace_();
    return globalConfigured_;
}

[[nodiscard]] std::vector<std::string> Config::configured_identities() {
    std::vector<std::string> out;
    for (const auto& [identity, _] : instance_().configured_mut_()) out.push_back(identity);
    return out;
}

[[nodiscard]] std::optional<int> Config::configured_revision(std::string_view identity) {
    const auto& map = instance_().configured_mut_();
    if (auto it = map.find(std::string(identity)); it != map.end()) return it->second;
    return std::nullopt;
}

void Config::mark_configured(const std::string& identity, int revision) {
    instance_().configured_mut_()[identity] = revision;
}

bool Config::forget_configured(std::string_view identity) {
    instance_().host_facts_mut_().erase(std::string(identity));
    return instance_().configured_mut_().erase(std::string(identity)) > 0;
}

// The same scope selection as configured_mut_(), for the same reason.
std::map<std::string, std::string>& Config::aliases_mut_() {
    if (!acts_on_project_()) {
        ensure_global_workspace_();
        return globalAliases_;
    }
    if (projectSubosMode_ == ProjectSubosMode::Named ||
        projectSubosMode_ == ProjectSubosMode::Anonymous) return projectSubosAliases_;
    ensure_global_workspace_();
    return globalAliases_;
}

std::string Config::alias_of(std::string_view package) {
    const auto& aliases = instance_().aliases_mut_();
    const auto it = aliases.find(std::string(package));
    return it == aliases.end() ? std::string{} : it->second;
}

void Config::mark_alias(const std::string& package, const std::string& alias) {
    auto& aliases = instance_().aliases_mut_();
    if (alias.empty()) aliases.erase(package);
    else aliases[package] = alias;
}

// The same scope selection as configured_mut_(): the facts sit beside the
// record they qualify.
std::map<std::string, std::map<std::string, std::string>>& Config::host_facts_mut_() {
    if (!acts_on_project_()) {
        ensure_global_workspace_();
        return globalHostFacts_;
    }
    if (projectSubosMode_ == ProjectSubosMode::Named ||
        projectSubosMode_ == ProjectSubosMode::Anonymous) return projectSubosHostFacts_;
    ensure_global_workspace_();
    return globalHostFacts_;
}

std::optional<std::map<std::string, std::string>> Config::host_facts_record(std::string_view identity) {
    const auto& map = instance_().host_facts_mut_();
    if (auto it = map.find(std::string(identity)); it != map.end()) return it->second;
    return std::nullopt;
}

std::map<std::string, std::map<std::string, std::string>> Config::host_facts_records() {
    return instance_().host_facts_mut_();
}

void Config::mark_host_facts(const std::string& identity, std::map<std::string, std::string> facts) {
    if (facts.empty()) instance_().host_facts_mut_().erase(identity);
    else instance_().host_facts_mut_()[identity] = std::move(facts);
}

bool Config::forget_configured_binding(std::string_view binding) {
    // A binding is "<name>@<version>" with no namespace; a record key is
    // "<ns>:<name>@<version>". Every namespace's record of that name and
    // version goes -- the binding that was unbound names no namespace to keep.
    auto& map = instance_().configured_mut_();
    bool any = false;
    for (auto it = map.begin(); it != map.end();) {
        const auto& key = it->first;
        const auto colon = key.find(':');
        const std::string_view bare = colon == std::string::npos
            ? std::string_view(key) : std::string_view(key).substr(colon + 1);
        if (bare == binding) {
            instance_().host_facts_mut_().erase(key);
            it = map.erase(it);
            any = true;
        }
        else ++it;
    }
    return any;
}

std::filesystem::path Config::home_locator_path(const std::filesystem::path& raw) {
    return raw / "home.json";
}

} // namespace xlings
