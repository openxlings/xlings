module xlings.core.profile;

import std;
import xlings.core.destructive_log;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.home;
import xlings.core.home.layers;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import xlings.core.utils;
import xlings.core.xvm.db;
import xlings.core.xvm.types;
import xlings.store;
import luban.subos.rootfs;
import luban.subos.home_view;
import xlings.core.view.scope;

namespace xlings::profile {

std::string utc_now_iso_() {
    auto now   = std::chrono::system_clock::now();
    auto nowTT = std::chrono::system_clock::to_time_t(now);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&nowTT));
    return buf;
}

int next_gen_number_(const fs::path& gensDir) {
    int maxNum = 0;
    if (!fs::exists(gensDir)) return 1;
    for (auto& entry : luban::platform::dir_entries(gensDir)) {
        auto stem = entry.path().stem().string();
        try { maxNum = std::max(maxNum, std::stoi(stem)); }
        catch (...) {}
    }
    return maxNum + 1;
}

// NOTE: `.workspace.xvm.yaml` used to be written here and by rollback().
// Nothing in the tree ever read it -- which is what made `profile rollback`
// a no-op with respect to version selection: it recorded an intent in a file
// no reader consulted, and the live workspace kept whatever it had. Rollback
// now returns the selection so the caller can apply it through the real
// switch path, and the file is gone rather than left as a decoy.
std::uintmax_t dir_size_(const fs::path& dir) {
    std::uintmax_t total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); it != std::default_sentinel; ++it) {
        if (it->is_regular_file())
            total += it->file_size();
    }
    return total;
}

Generation load_current(const fs::path& envDir) {
    auto profilePath = envDir / ".profile.json";
    if (!fs::exists(profilePath)) return {0, "", "init", {}};
    try {
        auto content = luban::platform::read_file_to_string(profilePath.string());
        auto json = nlohmann::json::parse(content);
        Generation gen;
        gen.number  = json.value("current_generation", 0);
        gen.created = json.value("created", "");
        gen.reason  = json.value("reason", "");
        if (json.contains("packages") && json["packages"].is_object()) {
            for (auto it = json["packages"].begin(); it != json["packages"].end(); ++it)
                gen.packages[it.key()] = it.value().get<std::string>();
        }
        return gen;
    } catch (...) { return {0, "", "init", {}}; }
}

int commit(const fs::path& envDir,
                  std::map<std::string, std::string> packages,
                  const std::string& reason) {
    auto gensDir = envDir / "generations";
    fs::create_directories(gensDir);

    int nextGen = next_gen_number_(gensDir);
    auto now = utc_now_iso_();

    nlohmann::json genJson = {
        {"generation", nextGen},
        {"created",    now},
        {"reason",     reason},
        {"packages",   packages}
    };
    auto genFile = gensDir / (([](int n) { char b[8]; std::snprintf(b, sizeof(b), "%03d", n); return std::string(b); })(nextGen) + ".json");
    luban::platform::write_string_to_file(genFile.string(), genJson.dump(2));

    nlohmann::json profileJson = {
        {"current_generation", nextGen},
        {"packages",           packages}
    };
    luban::platform::write_string_to_file((envDir / ".profile.json").string(),
                                profileJson.dump(2));

    return 0;
}

std::vector<Generation> list_generations(const fs::path& envDir) {
    std::vector<Generation> result;
    auto gensDir = envDir / "generations";
    if (!fs::exists(gensDir)) return result;

    for (auto& entry : luban::platform::dir_entries(gensDir)) {
        if (!entry.is_regular_file()) continue;
        try {
            auto content = luban::platform::read_file_to_string(entry.path().string());
            auto json = nlohmann::json::parse(content);
            Generation gen;
            gen.number  = json.value("generation", 0);
            gen.created = json.value("created", "");
            gen.reason  = json.value("reason", "");
            if (json.contains("packages") && json["packages"].is_object())
                for (auto it = json["packages"].begin(); it != json["packages"].end(); ++it)
                    gen.packages[it.key()] = it.value().get<std::string>();
            result.push_back(gen);
        } catch (...) {}
    }

    std::ranges::sort(result, {}, &Generation::number);
    return result;
}

std::expected<std::map<std::string, std::string>, std::string>
rollback(const fs::path& envDir, int targetGen) {
    std::map<std::string, std::string> packages;

    if (targetGen > 0) {
        auto gensDir = envDir / "generations";
        auto genFile = gensDir / (([](int n) { char b[8]; std::snprintf(b, sizeof(b), "%03d", n); return std::string(b); })(targetGen) + ".json");
        if (!fs::exists(genFile)) {
            return std::unexpected(
                std::format("generation {} not found", targetGen));
        }
        try {
            auto content = luban::platform::read_file_to_string(genFile.string());
            auto json = nlohmann::json::parse(content);
            for (auto it = json["packages"].begin(); it != json["packages"].end(); ++it)
                packages[it.key()] = it.value().get<std::string>();
        } catch (...) {
            return std::unexpected(
                std::format("failed to read generation {}", targetGen));
        }
    }

    nlohmann::json profileJson = {
        {"current_generation", targetGen},
        {"packages",           packages}
    };
    luban::platform::write_string_to_file((envDir / ".profile.json").string(),
                                profileJson.dump(2));

    return packages;
}

std::vector<SubosSnapshot> load_subos_snapshots(const fs::path& xlingsHome,
                                                 std::vector<std::string>* unreadable) {
    std::vector<SubosSnapshot> snapshots;
    auto subosDir = luban::subos::HomeView{xlingsHome}.subos_root();
    std::error_code ec;
    if (!fs::is_directory(subosDir, ec)) return snapshots;

    for (auto& entry : luban::platform::dir_entries(subosDir)) {
        std::error_code dec;
        if (!entry.is_directory(dec)) continue;
        auto name = entry.path().filename().string();
        if (name == "current") continue;
        auto wsPath = entry.path() / ".xlings.json";
        std::error_code fec;
        if (!fs::exists(wsPath, fec)) continue;
        auto mark_unreadable = [&] { if (unreadable) unreadable->push_back(name); };
        try {
            auto content = luban::platform::read_file_to_string(wsPath.string());
            auto json = nlohmann::json::parse(content, nullptr, false);
            if (json.is_discarded() || !json.is_object()) {
                mark_unreadable();
                continue;
            }
            if (!json.contains("workspace") || !json["workspace"].is_object()) {
                mark_unreadable();
                continue;
            }
            auto workspace = xvm::subos_workspace_from_json(json["workspace"]);
            workspace.hostFacts = xvm::subos_host_facts_from_json(json);
            workspace.configured = xvm::configured_from_json(json);
            snapshots.push_back({
                .name = name,
                .dir = entry.path(),
                .workspace = std::move(workspace),
            });
        } catch (...) {
            mark_unreadable();
        }
    }
    std::ranges::sort(snapshots, [](const auto& a, const auto& b) {
        return a.name < b.name;
    });
    return snapshots;
}

ProjectSnapshots load_project_snapshots(const fs::path& xlingsHome, std::span<const view::ProjectPlace> places) {
    ProjectSnapshots out;
    std::set<fs::path> read;   // one project may be named by two spellings of its path
    const auto workspace_of = [](const nlohmann::json& state) {
        const auto at = state.find("workspace");
        auto workspace = at != state.end() ? xvm::subos_workspace_from_json(*at) : xvm::SubosWorkspace{};
        workspace.configured = xvm::configured_from_json(state);
        return workspace;
    };
    for (const auto& place : places) {
        std::error_code ec;
        const auto file = place.state_file();
        if (!read.insert(fs::weakly_canonical(file, ec)).second) continue;
        if (!fs::exists(file, ec)) {
            (ec ? out.unreadable : out.gone).push_back(place);
            continue;
        }
        const auto state = home::read_json_for_update(file);
        if (!state) {
            out.unreadable.push_back(place);
            continue;
        }
        const auto versions = state->contains("versions")
            ? xvm::versions_from_record((*state)["versions"], xlingsHome.string()) : xvm::VersionDB{};
        out.readable.push_back({place, {}, file, workspace_of(*state), versions});
        if (!fs::is_directory(place.environments(), ec)) continue;
        for (const auto& entry : luban::platform::dir_entries(place.environments())) {
            const auto own = entry.path() / ".xlings.json";
            if (!fs::exists(own, ec)) continue;
            if (const auto selections = home::read_json_for_update(own))
                out.readable.push_back({place, entry.path().filename().string(), own, workspace_of(*selections), versions});
            else
                out.unreadable.push_back(place);
        }
    }
    return out;
}

bool save_subos_workspace(const fs::path& subosRoot,
                                 const xvm::SubosWorkspace& workspace) {
    const auto wsPath = subosRoot / ".xlings.json";
    nlohmann::json json = nlohmann::json::object();
    std::error_code ec;
    if (fs::exists(wsPath, ec)) {
        try {
            auto content = luban::platform::read_file_to_string(wsPath.string());
            auto parsed = nlohmann::json::parse(content, nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                json = std::move(parsed);
            } else {
                // Refuse rather than replace: an unreadable file is not an
                // empty one, and overwriting it would turn "we could not read
                // your subos" into "your subos is now blank".
                return false;
            }
        } catch (...) {
            return false;
        }
    }
    json["workspace"] = xvm::subos_workspace_to_json(workspace);
    try {
        luban::platform::write_string_to_file(wsPath.string(), json.dump(2));
    } catch (...) {
        return false;
    }
    return true;
}

// Every `<store>/<version>` something in this home still references -- or why
// that cannot be answered. Four parts, the union (store design, xlings#712):
//
//   1. the workspace registrations: the active and installed targets of every
//      SubOS, and of every project that installed through this home, mapped
//      through the versions DB (a project's: its own) to their payloads; and
//      the packages it recorded as configured, which one that registers
//      nothing (used by its path) is in no other way;
//   2. the views: every link a SubOS's or a project environment's trees (`usr`,
//      `etc`, `share`, `lib`, `lib64`, `bin`), a root generation's record, or the
//      environment's runtime (`abi.gen`) holds into a payload -- the measured case is
//      `usr/include/linux` into scode-x-linux-headers, a payload no
//      registration names because the registered package is its meta package;
//   3. the closure of the runtime dependencies the install records
//      (`.xlings-resolution.json`) of those payloads state;
//   4. the roots other programs hold (`<data>/roots/<owner>/`, store::read_roots).
//
// "Could not read" is not "references nothing": an unreadable subos config or
// version DB used to contribute no references, and every payload only it used
// was then collected (measured with `self clean --dry-run`: one bad subos
// config, its package listed for removal). So a reader that cannot see every
// part refuses, and says which part it could not see. The refusal is binary on
// purpose -- see AGENTS.md on derived tables.
struct References {
    std::set<std::string> keys;
    std::vector<fs::path> danglingRoots;
    std::vector<fs::path> ignoredRoots;
};

namespace {

// The projects that installed through this home (`knownProjects`), as their state reads now. Before, the collection read
// the SubOS alone, and removed the payload of every package only a project used.
std::expected<std::vector<ProjectSnapshot>, std::string> projects_of_(const fs::path& xlingsHome) {
    const auto configPath = xlingsHome / ".xlings.json";
    const auto config = home::read_json_for_update(configPath);
    if (!config)
        return std::unexpected(std::format("{} could not be read, so which projects use its packages is unknown",
                                           configPath.string()));
    std::vector<view::ProjectPlace> places;
    for (auto& project : known_projects_in(*config)) places.push_back({std::move(project.root), std::move(project.state)});
    auto projects = load_project_snapshots(xlingsHome, places);
    if (projects.unreadable.empty()) return std::move(projects.readable);
    return std::unexpected(std::format("the state of project {} could not be read ({}), so the packages it uses are unknown; "
                                       "`xlings install` in the project writes it again",
                                       projects.unreadable.front().root.string(),
                                       projects.unreadable.front().state_file().string()));
}

// Part 1: the workspace registrations.
std::expected<void, std::string>
add_registered_(const fs::path& xlingsHome, const std::vector<ProjectSnapshot>& projects,
                std::set<std::string>& referenced) {
    // Load global versions DB -- from the versions DB file when the home
    // has one, else the home config's `versions` field (load_versions_json
    // owns that choice). This collector REFUSES when neither source is
    // readable: "could not read" is not "references nothing", and an empty
    // answer here would list live payloads for removal.
    auto configPath = xlingsHome / ".xlings.json";
    xvm::VersionDB globalDB;
    if (auto versionsRoot = load_versions_json(xlingsHome)) {
        globalDB = xvm::versions_from_record(*versionsRoot, xlingsHome.string());
    } else {
        return std::unexpected(std::format(
            "{} could not be read, so which packages are in use is unknown",
            configPath.string()));
    }
    // Build a map: xpkg_dir_name/version -> key, from versions DB paths
    // e.g., "xim-x-gcc/15.1.0" from path "/home/.../.xlings/data/xpkgs/xim-x-gcc/15.1.0/bin"
    //
    // Pin every payload of every target name that appears in either the
    // active or installed[] map. (The lambda is intentionally coarse:
    // currently a target name in workspace pins ALL versions of that
    // target; finer-grained per-version pinning is a separate
    // refactor.) The 0.4.19 fix here is to also walk installed[] —
    // pre-fix, a target only pinned in installed[] of some subos (e.g.
    // after `xlings remove` cleared its active but the user kept
    // installed[]) was eligible for GC.
    auto add_refs_from_workspace = [&](const xvm::SubosWorkspace& sws, const xvm::VersionDB& db) {
        for (const auto& [identity, _] : sws.configured)
            if (const auto package = xvm::coordinate_from_identity(identity)) referenced.insert(package->store_key());
        std::set<std::string> targetNames;
        for (auto& [target, _] : sws.active) targetNames.insert(target);
        for (auto& [target, _] : sws.installed) targetNames.insert(target);
        for (auto& target : targetNames) {
            auto it = db.find(target);
            if (it == db.end()) continue;
            for (auto& [verKey, vdata] : it->second.versions) {
                if (vdata.path.empty()) continue;
                // `.../xpkgs/<store>/<version>/...`, by path component: a
                // substring search for "xpkgs/" missed every record written
                // with backslashes.
                // Split by hand on both separators: portable across libc++
                // (whose path iterators do not compare here) and across
                // records written on another platform.
                std::vector<std::string> parts;
                std::string current;
                for (char c : vdata.path) {
                    if (c == '/' || c == '\\') {
                        if (!current.empty()) parts.push_back(std::move(current));
                        current.clear();
                    } else {
                        current += c;
                    }
                }
                if (!current.empty()) parts.push_back(std::move(current));
                for (std::size_t i = 0; i + 2 < parts.size(); ++i) {
                    if (parts[i] != "xpkgs") continue;
                    referenced.insert(parts[i + 1] + "/" + parts[i + 2]);
                    break;
                }
            }
        }
    };

    // Scan all subos workspace files
    std::vector<std::string> unreadable;
    for (auto& snapshot : load_subos_snapshots(xlingsHome, &unreadable)) {
        add_refs_from_workspace(snapshot.workspace, globalDB);
    }
    for (const auto& project : projects) {
        add_refs_from_workspace(project.workspace, project.versions);
        add_refs_from_workspace(project.workspace, globalDB);
    }
    if (!unreadable.empty()) {
        std::string names;
        for (const auto& n : unreadable) names += (names.empty() ? "" : ", ") + n;
        return std::unexpected(std::format(
            "the config of subos {} could not be read, so the packages it uses "
            "are unknown; `xlings self doctor --fix` repairs it", names));
    }

    return {};
}

void add_link_target_(const fs::path& target, std::set<std::string>& referenced) {
    if (auto root = store::payload_root(target)) referenced.insert(store::payload_key(*root));
}

// Part 2: the views.
std::expected<void, std::string>
add_view_links_(const fs::path& xlingsHome, const std::vector<ProjectSnapshot>& projects,
                std::set<std::string>& referenced) {
    namespace rf = luban::subos::rootfs;
    std::vector<std::string> unreadable;
    auto add_walk = [&](const fs::path& dir) {
        auto walk = store::walk_links(dir);
        for (const auto& link : walk.links) add_link_target_(link.target, referenced);
        for (auto& u : walk.unreadable) unreadable.push_back(std::move(u));
    };
    const auto add_environment = [&](const fs::path& environment) {
        for (const auto* sub : {"usr", "etc", "share", "lib", "lib64", "bin"}) add_walk(environment / sub);
        for (const int k : rf::generations(environment)) {
            auto targets = rf::linked_targets(environment, k);
            if (!targets) {
                unreadable.push_back(std::format("generation {} of subos '{}' ({})", k,
                                                 environment.filename().string(), targets.error()));
                continue;
            }
            for (const auto& target : *targets) add_link_target_(target, referenced);
        }
    };
    const auto add_environments = [&](const fs::path& root) {
        std::error_code ec;
        for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code sec;
            // `current` is a link to one of the others.
            if (!fs::is_symlink(it->symlink_status(sec)) && it->is_directory(sec)) add_environment(it->path());
        }
        if (ec && ec != std::errc::no_such_file_or_directory)
            unreadable.push_back(root.string() + " (" + ec.message() + ")");
    };
    add_environments(luban::subos::HomeView{xlingsHome}.subos_root());
    for (const auto& project : projects)
        if (project.environment.empty()) add_environments(project.place.environments());
    add_walk(xlingsHome / "abi.gen");
    if (unreadable.empty()) return {};
    return std::unexpected(std::format(
        "{} could not be read, so the payloads its links name are unknown", unreadable.front()));
}

// Part 3: what the payloads referenced so far depend on, as their install
// records state it, to the closure. A payload without a record (installed
// before records existed) states nothing; a record that cannot be read
// refuses, like any other part.
std::expected<void, std::string>
add_dependency_closure_(const fs::path& xlingsHome, std::set<std::string>& referenced) {
    const auto store = xlingsHome / "data" / "xpkgs";
    std::vector<std::string> pending(referenced.begin(), referenced.end());
    while (!pending.empty()) {
        const auto key = std::move(pending.back());
        pending.pop_back();
        const auto record = store / key / ".xlings-resolution.json";
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(record, ec))) {
            if (ec && ec != std::errc::no_such_file_or_directory)
                return std::unexpected(std::format("{} could not be read ({})", record.string(), ec.message()));
            continue;
        }
        auto doc = home::read_json_for_update(record);
        if (!doc || !doc->is_object() || !doc->contains("deps") || !(*doc)["deps"].is_array())
            return std::unexpected(std::format(
                "{} could not be read, so what that payload depends on is unknown", record.string()));
        for (const auto& dep : (*doc)["deps"]) {
            const auto dir = dep.is_object() ? dep.value("install_dir", std::string{}) : std::string{};
            auto root = store::payload_root(xvm::expand_path(dir, xlingsHome.string()));
            if (!root) continue;
            if (auto depKey = store::payload_key(*root); referenced.insert(depKey).second)
                pending.push_back(depKey);
        }
    }
    return {};
}

}  // namespace

std::expected<References, std::string>
collect_subos_references_(const fs::path& xlingsHome) {
    References refs;
    const auto projects = projects_of_(xlingsHome);
    if (!projects) return std::unexpected(projects.error());
    if (auto ok = add_registered_(xlingsHome, *projects, refs.keys); !ok) return std::unexpected(ok.error());
    if (auto ok = add_view_links_(xlingsHome, *projects, refs.keys); !ok) return std::unexpected(ok.error());
    auto roots = store::read_roots(xlingsHome / "data");
    if (!roots)
        return std::unexpected(std::format(
            "the store's roots could not be read ({}), so the payloads other programs hold are unknown",
            roots.error()));
    for (const auto& root : roots->live) refs.keys.insert(store::payload_key(root.payload));
    refs.danglingRoots = std::move(roots->dangling);
    refs.ignoredRoots = std::move(roots->ignored);
    if (auto ok = add_dependency_closure_(xlingsHome, refs.keys); !ok) return std::unexpected(ok.error());
    return refs;
}

std::vector<std::string> find_subos_referencing(
        const fs::path& xlingsHome, const std::string& target,
        std::vector<std::string>* unreadable) {
    std::vector<std::string> result;
    for (auto& snapshot : load_subos_snapshots(xlingsHome, unreadable)) {
        const auto named = [&](const auto& configured) {
            const auto package = xvm::coordinate_from_identity(configured.first);
            return package && package->package == target;
        };
        if (snapshot.workspace.active.contains(target)
            || snapshot.workspace.installed.contains(target)
            || std::ranges::any_of(snapshot.workspace.configured, named)) {
            result.push_back(snapshot.name);
        }
    }
    return result;
}

std::vector<std::string> find_subos_pinning_version(
        const fs::path& xlingsHome,
        const std::string& target,
        const std::string& version,
        std::vector<std::string>* unreadable) {
    // Both spellings of a key name the same record; see
    // xvm::version_key_matches for which spellings those are.
    auto matches = [&](std::string_view stored) {
        return xvm::version_key_matches(version, stored);
    };

    std::vector<std::string> result;
    for (auto& snapshot : load_subos_snapshots(xlingsHome, unreadable)) {
        const auto& ws = snapshot.workspace;
        bool pinned = false;
        if (auto it = ws.active.find(target);
            it != ws.active.end() && matches(it->second)) {
            pinned = true;
        }
        if (!pinned) {
            // installed[] pins the payload just as hard as active does — a
            // subos that opted into the version but is not currently using it
            // still breaks if the payload goes.
            if (auto it = ws.installed.find(target); it != ws.installed.end()) {
                for (auto& v : it->second) {
                    if (matches(v)) { pinned = true; break; }
                }
            }
        }
        const auto configured = [&](const auto& record) {
            const auto package = xvm::coordinate_from_identity(record.first);
            return package && package->package == target && package->version == xvm::strip_namespace(version);
        };
        if (pinned || std::ranges::any_of(ws.configured, configured)) result.push_back(snapshot.name);
    }
    return result;
}

int gc(const fs::path& xlingsHome, bool dryRun, std::vector<Collected>* collected) {
    const auto shared = home::shares_store(xlingsHome);
    if (!shared) {
        log::failed("[xlings:store] gc refused: {}", shared.error());
        return 1;
    }
    if (*shared) {
        log::println("[xlings:store] shared store retained: read-only borrowers may reference its payloads");
        return 0;
    }
    auto references = collect_subos_references_(xlingsHome);
    if (!references) {
        log::failed("[xlings:store] gc refused: {}", references.error());
        log::detail("nothing was removed");
        return 1;
    }
    const auto& referenced = references->keys;
    // A root whose payload is gone holds nothing; it is the owner's
    // bookkeeping left behind, and removing the link is all there is to do.
    for (const auto& root : references->danglingRoots) {
        if (dryRun) {
            log::detail("would remove dangling root {}", root.string());
            continue;
        }
        std::error_code ec;
        fs::remove(root, ec);
        if (ec) log::failed("[xlings:store] dangling root {} could not be removed: {}", root.string(), ec.message());
    }
    for (const auto& entry : references->ignoredRoots)
        log::println("[xlings:store] {} is not a root (a link to a payload directory) and holds nothing",
                     entry.string());

    auto pkgDir = xlingsHome / "data" / "xpkgs";
    std::error_code inspected;
    for (const auto& directory : {pkgDir.parent_path(), pkgDir}) {
        const auto status = fs::symlink_status(directory, inspected);
        if ((inspected && inspected != std::errc::no_such_file_or_directory)
            || (fs::exists(status) && !fs::is_directory(status))) {
            log::failed("[xlings:store] gc refused: store ownership cannot be proved at {}", directory.string());
            return 1;
        }
    }
    if (!fs::exists(pkgDir)) {
        log::println("[xlings:store] xpkgs not found, nothing to gc");
        return 0;
    }

    std::uintmax_t freedBytes = 0;
    int removedCount = 0;

    for (auto& pkgEntry : luban::platform::dir_entries(pkgDir)) {
        if (fs::is_symlink(pkgEntry.symlink_status())) continue;
        if (!pkgEntry.is_directory()) continue;
        auto pkgName = pkgEntry.path().filename().string();
        for (auto& verEntry : luban::platform::dir_entries(pkgEntry)) {
            if (fs::is_symlink(verEntry.symlink_status())
                || !home::layers::owns_payload(xlingsHome, verEntry.path())) continue;
            if (!verEntry.is_directory()) continue;
            auto ver = verEntry.path().filename().string();
            auto key = pkgName + "/" + ver;
            if (!referenced.count(key)) {
                auto size = dir_size_(verEntry.path());
                if (dryRun) {
                    auto mb = static_cast<int>(static_cast<double>(size) / 1e5) / 10.0;
                    log::detail("would remove xpkgs/{}/{} ({} MB)", pkgName, ver, mb);
                } else {
                    std::error_code ec;
                    const auto held = destructive_log::measure(verEntry.path());
                    fs::remove_all(verEntry.path(), ec);
                    destructive_log::record({
                        .op = "gc", .path = verEntry.path(), .bytes = held.bytes,
                        .files = held.files, .confirmedBy = "self clean",
                        .detail = ec ? "incomplete: " + ec.message() : std::string{},
                    });
                    if (!ec)
                        log::result("[xlings:store] removed xpkgs/{}/{}", pkgName, ver);
                }
                if (collected) collected->push_back({pkgName, ver, verEntry.path(), size});
                freedBytes += size;
                ++removedCount;
            }
        }
    }

    auto totalMb = static_cast<int>(static_cast<double>(freedBytes) / 1e5) / 10.0;
    if (dryRun) {
        log::total("[xlings:store] gc dry-run: {} packages, {} MB would be freed",
            removedCount, totalMb);
    } else {
        log::total("[xlings:store] gc: {} packages removed, {} MB freed",
            removedCount, totalMb);
    }
    return 0;
}

}
