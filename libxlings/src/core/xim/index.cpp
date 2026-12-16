module xlings.core.xim.index;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.index;
import nlohmann.json;
import xlings.core.log;
import xlings.core.config;
import luban.platform;
import luban.platform.target;

namespace xlings::xim::cache_detail_ {

int type_to_int(xpkg::PackageType t) {
    return static_cast<int>(t);
}

xpkg::PackageType int_to_type(int v) {
    switch (v) {
        case 1: return xpkg::PackageType::Script;
        case 2: return xpkg::PackageType::Template;
        case 3: return xpkg::PackageType::Config;
        case 4: return xpkg::PackageType::Subos;
        default: return xpkg::PackageType::Package;
    }
}

bool save_index_cache(const xpkg::PackageIndex& index,
                      const std::filesystem::path& cacheFile,
                      const std::string& repoHeadHash,
                      const std::string& defaultNamespace) {
    try {
        nlohmann::json entries = nlohmann::json::object();
        for (auto& [key, entry] : index.entries) {
            entries[key] = {
                {"identity", {
                    {"namespace", entry.identity.namespaceName},
                    {"name", entry.identity.name}
                }},
                {"canonical_name", entry.canonicalName},
                {"entry_key", entry.entryKey},
                {"name", entry.name},
                {"version", entry.version},
                {"path", entry.path.string()},
                {"type", type_to_int(entry.type)},
                {"description", entry.description},
                {"ref", entry.ref}
            };
        }

        nlohmann::json mutexGroups = nlohmann::json::object();
        for (auto& [gkey, members] : index.mutex_groups) {
            mutexGroups[gkey] = members;
        }

        nlohmann::json root = {
            {"version", CACHE_FORMAT_VERSION},
            {"repo_head_hash", repoHeadHash},
            {"default_namespace", defaultNamespace},
            {"entries", std::move(entries)},
            {"mutex_groups", std::move(mutexGroups)}
        };

        std::filesystem::create_directories(cacheFile.parent_path());
        luban::platform::write_string_to_file(cacheFile.string(), root.dump());
        return true;
    } catch (...) {
        return false;
    }
}

CacheResult load_index_cache(const std::filesystem::path& cacheFile,
                             xpkg::PackageIndex& index,
                             const std::string& defaultNamespace) {
    CacheResult result;
    if (!std::filesystem::exists(cacheFile)) return result;

    try {
        auto content = luban::platform::read_file_to_string(cacheFile.string());
        auto root = nlohmann::json::parse(content, nullptr, false);
        if (root.is_discarded() || !root.is_object()) return result;

        if (root.value("version", 0) != CACHE_FORMAT_VERSION) return result;
        if (root.value("default_namespace", std::string{}) != defaultNamespace) {
            return result;
        }

        result.repoHeadHash = root.value("repo_head_hash", "");

        if (!root.contains("entries") || !root["entries"].is_object()) {
            return result;
        }
        for (auto it = root["entries"].begin(); it != root["entries"].end(); ++it) {
            auto& val = it.value();
            if (!val.is_object()
                    || !val.contains("identity")
                    || !val["identity"].is_object()) {
                return result;
            }
            auto& identity = val["identity"];
            if (!identity.contains("namespace")
                    || !identity["namespace"].is_string()
                    || !identity.contains("name")
                    || !identity["name"].is_string()
                    || !val.contains("canonical_name")
                    || !val["canonical_name"].is_string()
                    || !val.contains("entry_key")
                    || !val["entry_key"].is_string()) {
                return result;
            }

            xpkg::IndexEntry entry;
            entry.identity.namespaceName = identity["namespace"].get<std::string>();
            entry.identity.name = identity["name"].get<std::string>();
            entry.canonicalName = val["canonical_name"].get<std::string>();
            entry.entryKey = val["entry_key"].get<std::string>();
            entry.name = val.value("name", "");
            entry.version = val.value("version", "");
            entry.path = std::filesystem::path(val.value("path", ""));
            entry.type = int_to_type(val.value("type", 0));
            entry.description = val.value("description", "");
            entry.ref = val.value("ref", "");

            if (entry.identity.name.empty()
                    || entry.identity.canonical_name() != entry.canonicalName
                    || entry.entryKey != it.key()
                    || entry.name != entry.identity.name) {
                return result;
            }

            auto [_, inserted] = index.entries.emplace(entry.entryKey, entry);
            if (!inserted) return result;
            index.identityEntries[entry.canonicalName].push_back(entry.entryKey);
            index.shortNames[entry.identity.name].push_back(entry.canonicalName);
        }

        for (auto& [_, candidates] : index.identityEntries) {
            std::ranges::sort(candidates);
            auto uniqueEnd = std::ranges::unique(candidates).begin();
            candidates.erase(uniqueEnd, candidates.end());
        }
        for (auto& [_, candidates] : index.shortNames) {
            std::ranges::sort(candidates);
            auto uniqueEnd = std::ranges::unique(candidates).begin();
            candidates.erase(uniqueEnd, candidates.end());
        }

        if (root.contains("mutex_groups") && root["mutex_groups"].is_object()) {
            for (auto it = root["mutex_groups"].begin(); it != root["mutex_groups"].end(); ++it) {
                std::vector<std::string> members;
                for (auto& m : it.value()) {
                    members.push_back(m.get<std::string>());
                }
                index.mutex_groups[it.key()] = std::move(members);
            }
        }

        result.valid = true;
    } catch (...) {
        // Corrupt cache — caller will rebuild
    }
    return result;
}

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::xim {

std::expected<xpkg::Package, std::string>
load_native_recipe(const std::filesystem::path& path, const std::string& formal_provider) {
    // The index whose libs a recipe imports at its top level: its own, else the
    // primary index -- the one its hooks get (pkgindex_root_for), so a local
    // recipe that runs with the primary index's libs is also read with them.
    return lua_boundary::metadata(path, {
        .platform = std::string(luban::platform::build().os),
        .arch = std::string(luban::platform::build().arch),
        .pkgindex_dir = pkgindex_root_for(path),
    }, formal_provider);
}

std::optional<BracketedStep> parse_bracketed_step(std::string_view line) {
    // Strip a trailing ANSI CSI sequence (ESC '[' <params> <final-byte>).
    // The one this writer emits is "\x1b[K" (clear to end of line); stripping
    // any CSI is no less correct and also covers a coloured variant.
    if (auto esc = line.rfind('\x1b'); esc != std::string_view::npos) {
        auto rest = line.substr(esc);
        std::size_t i = (rest.size() > 1 && rest[1] == '[') ? 2 : rest.size();
        while (i < rest.size() && ((rest[i] >= '0' && rest[i] <= '9') || rest[i] == ';')) ++i;
        // A parameter section may be empty ("\x1b[K" has none between '['
        // and the final byte) -- what marks a valid CSI is a final byte
        // present after it, not how many parameter characters were consumed.
        if (i >= 2 && i < rest.size()) line = line.substr(0, esc);
    }
    if (line.empty() || line.front() != '[') return std::nullopt;
    auto close = line.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    auto inner = line.substr(1, close - 1);
    auto slash = inner.find('/');
    if (slash == std::string_view::npos) return std::nullopt;

    auto parse_int = [](std::string_view s, int& out) {
        auto r = std::from_chars(s.data(), s.data() + s.size(), out);
        return r.ec == std::errc{} && r.ptr == s.data() + s.size();
    };
    int index = 0, total = 0;
    if (!parse_int(inner.substr(0, slash), index)) return std::nullopt;
    if (!parse_int(inner.substr(slash + 1), total)) return std::nullopt;
    if (total <= 0 || index < 0) return std::nullopt;

    auto rest = line.substr(close + 1);
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    return BracketedStep{ index, total, std::string(rest) };
}

namespace {

IndexBuildObserver& index_build_observer_() {
    static IndexBuildObserver observer;
    return observer;
}

std::mutex& index_build_observer_mutex_() {
    static std::mutex m;
    return m;
}

// What a build script wrote, cut into lines. A frame of the script's progress
// line ends in '\r', not '\n', so both end a line. Steps go to the observer
// and are counted; anything else the script says is passed on as it is -- a
// failure report from the script must not be swallowed with the frames.
class BuildTranscript_ {
public:
    explicit BuildTranscript_(std::string label) : label_(std::move(label)) {}

    void feed(std::string_view text) {
        for (char c : text) {
            if (c == '\n' || c == '\r') { flush_(); continue; }
            pending_.push_back(c);
        }
    }

    void finish() { flush_(); }

    int steps() const { return steps_; }
    int total() const { return total_; }

private:
    void flush_() {
        if (pending_.empty()) return;
        const std::string line = std::exchange(pending_, {});
        if (auto step = parse_bracketed_step(line)) {
            ++steps_;
            total_ = step->total;
            IndexBuildObserver observer;
            {
                std::lock_guard lock(index_build_observer_mutex_());
                observer = index_build_observer_();
            }
            if (observer) observer(label_, *step);
            return;
        }
        if (luban::platform::is_tui_mode()) {
            // The NDJSON interface owns stdout. A script's own words go where
            // its stray output always went there, rather than nowhere.
            std::cerr << "[stray stdout] " << line << "\n";
        } else {
            log::println("{}", line);
        }
    }

    std::string label_;
    std::string pending_;
    int steps_ = 0;
    int total_ = 0;
};

} // namespace

void set_index_build_observer(IndexBuildObserver observer) {
    std::lock_guard lock(index_build_observer_mutex_());
    index_build_observer_() = std::move(observer);
}

IndexManager::IndexManager(const std::filesystem::path& repoDir, std::string defaultNamespace) : repoDir_(repoDir),
      defaultNamespace_(std::move(defaultNamespace)) {}

void IndexManager::set_repo_dir(const std::filesystem::path& dir) {
    repoDir_ = dir;
}

void IndexManager::set_default_namespace(std::string defaultNamespace) {
    defaultNamespace_ = std::move(defaultNamespace);
}

std::expected<void, std::string> IndexManager::rebuild() {
    namespace fs = std::filesystem;

    if (repoDir_.empty()) {
        return std::unexpected("repo directory not set");
    }

    if (!fs::exists(repoDir_ / "pkgs")) {
        return std::unexpected(
            std::format("pkgs/ directory not found in {}", repoDir_.string()));
    }

    log::debug("building package index from {}", repoDir_.string());

    // The index's own build script reports progress as a self-refreshing
    // terminal line. It cannot know where this process's output goes, so it
    // writes to us and we decide (#629): the observer hears each step, and a
    // finished build is one line on any destination -- no carriage returns,
    // no escape sequences in a file or a pipe.
    const auto label = defaultNamespace_.empty()
        ? repoDir_.filename().string() : defaultNamespace_;
    BuildTranscript_ transcript(label);
    // Each recipe is read with the index its hooks get for libs: this one's,
    // else the primary's (an overlay has none) -- pkgindex_root_for of a recipe
    // in it.
    auto result = lua_boundary::build_index(repoDir_, defaultNamespace_,
        {.platform = std::string(luban::platform::build().os),
         .arch = std::string(luban::platform::build().arch),
         .pkgindex_dir = pkgindex_root_for(repoDir_ / "pkgs" / "_" / "_.lua")},
        [&transcript](std::string_view text) { transcript.feed(text); });
    transcript.finish();
    if (transcript.steps() > 0) {
        log::info("[index] built {} ({} files)", label, transcript.total());
    }
    if (!result) {
        return std::unexpected(
            std::format("build_index failed: {}", result.error()));
    }

    index_ = std::move(*result);
    loaded_ = true;

    log::debug("index built: {} entries", index_.entries.size());
    return {};
}

std::expected<void, std::string> IndexManager::load_or_rebuild(const std::string& repoHeadHash, bool forceRebuild) {
    if (repoDir_.empty()) {
        return std::unexpected("repo directory not set");
    }

    auto cacheFile = repoDir_ / ".xlings-index-cache.json";

    // Try loading from cache (unless forced or no git hash)
    if (!forceRebuild && !repoHeadHash.empty()) {
        xpkg::PackageIndex cached;
        auto cacheResult = cache_detail_::load_index_cache(
            cacheFile, cached, defaultNamespace_);
        // A cache records absolute recipe paths. One that names files outside
        // this index directory was written somewhere else -- shipped inside a
        // release, or carried along with a moved home -- and trusting it sent
        // every install to a path that is not there (or not readable: one
        // CI runner refused it with EACCES). Rebuilt, not trusted.
        const auto root = repoDir_.lexically_normal().string();
        const bool here = std::ranges::all_of(cached.entries, [&](const auto& kv) {
            const auto path = kv.second.path.lexically_normal().string();
            return path.empty() || path.starts_with(root);
        });
        if (cacheResult.valid && cacheResult.repoHeadHash == repoHeadHash && !here)
            log::debug("index cache of {} names files elsewhere; rebuilding it", repoDir_.string());
        if (cacheResult.valid && cacheResult.repoHeadHash == repoHeadHash && here) {
            index_ = std::move(cached);
            loaded_ = true;
            log::debug("index loaded from cache: {} entries", index_.entries.size());
            return {};
        }
    }

    // Cache miss or forced: full rebuild
    auto result = rebuild();
    if (!result) return result;

    // Save cache (best effort: a system reads its host's index read-only,
    // and rebuilding is all a missing cache costs -- not a warning).
    if (!cache_detail_::save_index_cache(
            index_, cacheFile, repoHeadHash, defaultNamespace_)) {
        log::debug("index cache for {} not saved", repoDir_.string());
    }

    return {};
}

bool IndexManager::is_loaded() const { return loaded_; }

std::size_t IndexManager::size() const { return index_.entries.size(); }

std::vector<std::string> IndexManager::search(const std::string& keyword) const {
    return xpkg::search(index_, keyword);
}

std::vector<std::string> IndexManager::find_candidates(std::string_view name, std::optional<std::string_view> namespaceName) const {
    return xpkg::find_candidates(index_, name, namespaceName);
}

std::optional<std::string> IndexManager::match_version(const std::string& name) const {
    if (name.contains(':') || index_.entries.contains(name)) {
        return xpkg::match_version(index_, name);
    }
    auto candidates = find_candidates(name);
    if (candidates.size() != 1) return std::nullopt;
    return xpkg::match_version(index_, candidates.front());
}

std::string IndexManager::resolve(const std::string& name) const {
    if (name.contains(':') || index_.entries.contains(name)) {
        return xpkg::resolve(index_, name);
    }
    auto candidates = find_candidates(name);
    if (candidates.size() != 1) return name;
    return xpkg::resolve(index_, candidates.front());
}

std::vector<std::string> IndexManager::mutex_packages(const std::string& name) const {
    return xpkg::mutex_packages(index_, name);
}

std::expected<xpkg::Package, std::string> IndexManager::load_package(const std::string& name) const {
    auto it = index_.entries.find(name);
    if (it == index_.entries.end()) {
        return std::unexpected(std::format("package '{}' not found in index", name));
    }
    return load_native_recipe(it->second.path, it->second.canonicalName);
}

const xpkg::IndexEntry* IndexManager::find_entry(const std::string& name) const {
    auto it = index_.entries.find(name);
    return it != index_.entries.end() ? &it->second : nullptr;
}

void IndexManager::mark_installed(const std::string& name, bool installed) {
    xpkg::set_installed(index_, name, installed);
}

void IndexManager::merge(xpkg::PackageIndex other, const std::string& ns) {
    index_ = xpkg::merge(std::move(index_), other, ns);
}

std::vector<std::pair<std::string, std::filesystem::path>> IndexManager::drop_namespace(std::string_view ns) {
    std::vector<std::pair<std::string, std::filesystem::path>> dropped;
    std::set<std::string> keys;
    for (const auto& [key, entry] : index_.entries)
        if (entry.identity.namespaceName == ns) {
            keys.insert(key);
            dropped.emplace_back(entry.canonicalName, entry.path);
        }
    if (keys.empty()) return dropped;
    for (const auto& key : keys) index_.entries.erase(key);
    auto prune = [&](std::unordered_map<std::string, std::vector<std::string>>& lists) {
        for (auto it = lists.begin(); it != lists.end();) {
            std::erase_if(it->second, [&](const std::string& k) { return keys.contains(k); });
            it = it->second.empty() ? lists.erase(it) : std::next(it);
        }
    };
    prune(index_.identityEntries);
    prune(index_.shortNames);
    std::ranges::sort(dropped);
    std::ranges::unique(dropped);
    return dropped;
}

std::vector<std::string> IndexManager::all_names() const {
    std::vector<std::string> names;
    names.reserve(index_.entries.size());
    for (auto& [k, v] : index_.entries) {
        names.push_back(k);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> IndexManager::installed_names() const {
    std::vector<std::string> names;
    for (auto& [k, v] : index_.entries) {
        if (v.installed) names.push_back(k);
    }
    std::sort(names.begin(), names.end());
    return names;
}

const xpkg::PackageIndex& IndexManager::raw_index() const { return index_; }

std::optional<std::filesystem::path> IndexManager::entry_path(const std::string& name) const {
    auto it = index_.entries.find(name);
    if (it == index_.entries.end()) return std::nullopt;
    return it->second.path;
}

} // namespace xlings::xim
