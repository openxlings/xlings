module xlings.core.xim.repo;

import std;
import nlohmann.json;
import xlings.core.log;
import xlings.core.xim.git_source;
import luban.platform;
import xlings.core.config;
import xlings.core.xvm.lock;
import xlings.core.utils;
import xlings.core.mirror;
import xlings.core.xim.indexfetch;
import xlings.core.xim.route;
import luban.http;

namespace xlings::xim {

namespace detail_ {

bool ensure_local_repo_link_(const std::filesystem::path& localDir,
                             const std::filesystem::path& sourceDir) {
    namespace fs = std::filesystem;

    std::error_code ec;
    if (!fs::exists(sourceDir, ec) || !fs::exists(sourceDir / "pkgs", ec)) {
        // #374: caller (syncRepos) now treats this as a best-effort skip and
        // emits the user-facing warning naming the repo; keep this at debug
        // so a tolerated missing-pkgs source is not reported as a hard error.
        log::debug("local index repo missing pkgs/: {}", sourceDir.string());
        return false;
    }

    if (fs::exists(localDir, ec) || fs::is_symlink(localDir, ec)) {
        auto canonicalLocal = fs::weakly_canonical(localDir, ec);
        ec.clear();
        auto canonicalSource = fs::weakly_canonical(sourceDir, ec);
        if (!ec && canonicalLocal == canonicalSource) {
            return true;
        }
        ec.clear();
        fs::remove_all(localDir, ec);
        if (ec) {
            log::error("failed to replace local index repo mapping {}: {}",
                       localDir.string(), ec.message());
            return false;
        }
    }

    fs::create_directories(localDir.parent_path(), ec);
    if (ec) {
        log::error("failed to create repo parent directory {}: {}",
                   localDir.parent_path().string(), ec.message());
        return false;
    }

    if (luban::platform::on_windows()) {
        if (!luban::platform::create_directory_link(localDir, sourceDir)) {
            log::error("failed to create directory link: {} -> {}",
                       localDir.string(), sourceDir.string());
            return false;
        }
    } else {
        fs::create_directory_symlink(sourceDir, localDir, ec);
        if (ec) {
            log::error("failed to create symlink: {} -> {} ({})",
                       localDir.string(), sourceDir.string(), ec.message());
            return false;
        }
    }

    log::debug("linked local index repo: {} -> {}", localDir.string(), sourceDir.string());
    return true;
}

std::vector<IndexRepo> discover_sub_repos_(const std::filesystem::path& repoDir,
                                            const std::string& mirror) {
    namespace fs = std::filesystem;
    auto luaFile = repoDir / "xim-indexrepos.lua";
    if (!fs::exists(luaFile)) return {};

    std::string content;
    try {
        content = luban::platform::read_file_to_string(luaFile.string());
    } catch (...) {
        return {};
    }

    std::vector<IndexRepo> repos;
    // Simple line-based parser to avoid std::regex in modules
    // State machine: look for ["name"] = { blocks, then ["KEY"] = "url" inside.
    //
    // #598/#600: a block may also declare its own artifact source, flat or
    // region-keyed, and a `source` mode:
    //   ["awesome"] = {
    //       ["GLOBAL"] = "https://github.com/o/xim-pkgindex-awesome.git",
    //       ["CN"]     = "https://gitee.com/o/xim-pkgindex-awesome.git",
    //       ["artifact"] = { ["GLOBAL"] = "...", ["CN"] = "..." },
    //       ["source"]   = "auto",
    //   }
    // Until this parsed, a sub-index had NO way to name an artifact base of
    // its own -- the artifact path, which is the default mechanism and the one
    // that follows the mirror, was reachable for top-level index_repos entries
    // only. That is the gap, not the mirror selection: git is the fallback.
    std::istringstream iss(content);
    std::string line;
    std::string currentName;
    std::string globalUrl, mirrorUrl, sourceMode;
    nlohmann::json artifactDecl;          // string or region object, as declared
    bool inBlock = false;
    bool inArtifactBlock = false;

    while (std::getline(iss, line)) {
        // Trim leading whitespace
        auto pos = line.find_first_not_of(" \t");
        if (pos == std::string::npos) continue;
        auto trimmed = line.substr(pos);

        // ["key"] = "value" on one line; returns false when the line is not
        // that shape (a nested table opener, a comment, a closing brace).
        auto key_value = [](const std::string& text,
                            std::string& key, std::string& value) -> bool {
            if (!text.starts_with("[\"")) return false;
            auto endQuote = text.find("\"]", 2);
            if (endQuote == std::string::npos) return false;
            key = text.substr(2, endQuote - 2);
            auto eqPos = text.find("= \"", endQuote);
            if (eqPos == std::string::npos) return false;
            auto valStart = eqPos + 3;
            auto valEnd = text.find('"', valStart);
            if (valEnd == std::string::npos) return false;
            value = text.substr(valStart, valEnd - valStart);
            return true;
        };

        if (!inBlock) {
            // Look for ["name"] = {
            if (trimmed.starts_with("[\"")) {
                auto endQuote = trimmed.find("\"]", 2);
                if (endQuote != std::string::npos && trimmed.find("= {") != std::string::npos) {
                    currentName = trimmed.substr(2, endQuote - 2);
                    inBlock = true;
                    inArtifactBlock = false;
                    globalUrl.clear();
                    mirrorUrl.clear();
                    sourceMode.clear();
                    artifactDecl = nullptr;
                }
            }
        } else if (inArtifactBlock) {
            if (trimmed.starts_with("}")) { inArtifactBlock = false; continue; }
            std::string key, value;
            if (key_value(trimmed, key, value)) artifactDecl[key] = value;
        } else {
            // Inside a block - look for closing } or ["KEY"] = "url"
            if (trimmed.starts_with("}")) {
                // End of block
                // Mirror selection for sub-index repos happens here:
                // prefer URL of current mirror key (e.g. CN), fallback to GLOBAL.
                auto url = mirrorUrl.empty() ? globalUrl : mirrorUrl;
                if (!url.empty()) {
                    IndexRepo repo;
                    repo.name = currentName;
                    repo.url  = url;
                    repo.source = sourceMode;
                    if (!artifactDecl.is_null())
                        repo.artifactBases = parse_region_chain(artifactDecl, mirror);
                    repos.push_back(std::move(repo));
                }
                inBlock = false;
            } else if (trimmed.starts_with("[\"artifact\"]") && trimmed.find("= {") != std::string::npos) {
                artifactDecl = nlohmann::json::object();
                auto open = trimmed.find("= {") + 3;
                // Written on one line? Then it also CLOSES on this line, and
                // entering the sub-block state would eat the enclosing block's
                // `}` -- dropping the whole repo entry, silently.
                auto close = trimmed.find('}', open);
                if (close == std::string::npos) {
                    inArtifactBlock = true;
                } else {
                    auto inner = trimmed.substr(open, close - open);
                    std::string key, value;
                    std::size_t at = 0;
                    while ((at = inner.find("[\"", at)) != std::string::npos) {
                        if (!key_value(inner.substr(at), key, value)) break;
                        artifactDecl[key] = value;
                        at += 2;
                    }
                }
            } else {
                std::string key, value;
                if (key_value(trimmed, key, value)) {
                    if (key == "GLOBAL")   globalUrl  = value;
                    if (key == mirror)     mirrorUrl  = value;
                    if (key == "artifact") artifactDecl = value;   // flat form
                    if (key == "source")   sourceMode = value;
                }
            }
        }
    }

    return repos;
}

std::string sync_repo_url_(const std::string& url, const std::string& mirror [[maybe_unused]]) {
    // Repo URLs are already resolved by mirror in config/xim-indexrepos.lua.
    return url;
}

// Strip a trailing `.git` and trailing slashes so two spellings of one repo
// compare equal. Deliberately does NOT touch scheme or host: a mirror is a
// different source, and treating gitee's copy as "the same repo" as github's
// would be the very conflation this whole change removes.
std::string normalize_repo_url_(std::string_view url) {
    std::string s{url};
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s.ends_with(".git")) s.resize(s.size() - 4);
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

}

std::vector<IndexRepo> discover_sub_repos(const std::filesystem::path& repoDir,
                                           const std::string& mirror) {
    return detail_::discover_sub_repos_(repoDir, mirror);
}

std::string sync_repo_url(const std::string& url, const std::string& mirror) {
    return detail_::sync_repo_url_(url, mirror);
}

std::vector<IndexRepo> merge_sub_repos(const std::vector<IndexRepo>& luaDefaults,
                                       const std::vector<IndexRepo>& jsonRepos) {
    std::unordered_map<std::string, IndexRepo> seen;
    std::vector<IndexRepo> out;
    out.reserve(luaDefaults.size() + jsonRepos.size());
    for (auto& r : luaDefaults) {
        if (seen.emplace(r.name, r).second) out.push_back(r);
    }
    for (auto& r : jsonRepos) {
        if (seen.emplace(r.name, r).second) out.push_back(r);
    }
    return out;
}

std::string index_pointer_key(const IndexRepo& repo) {
    if (auto src = artifact_source_for(repo)) return src->key;
    return repo.name;
}

bool url_matches_declared_source(std::string_view repoUrl,
                                 std::string_view declaredUrl) {
    if (repoUrl.empty() || declaredUrl.empty()) return false;
    return detail_::normalize_repo_url_(repoUrl)
        == detail_::normalize_repo_url_(declaredUrl);
}

bool is_local_repo_url(std::string_view u) {
    return u.starts_with("file://")
        || u.starts_with("/")
        || u.starts_with("./")
        || u.starts_with("../");
}

namespace {

// An index that came as an archive: a tree with no `.git`. No clone replaces it -- one did, and wiped the version
// marker, which left the index on git for good (.agents/docs/2026-06-30-index-artifact-git-regression-analysis.md).
// XLINGS_INDEX_SOURCE=git is how a clone is asked for.
bool keeps_snapshot_(const std::filesystem::path& dir) {
    std::error_code ec;
    const auto* source = xlings::utils::env_cstr("XLINGS_INDEX_SOURCE");
    return !(source && std::string_view(source) == "git")
        && !std::filesystem::exists(dir / ".git", ec) && std::filesystem::exists(dir / "pkgs", ec);
}

std::string first_line_(std::string_view text) { return std::string(text.substr(0, text.find('\n'))); }

}  // namespace

namespace {

// The bytes of a repository, to whoever shows them, or said by the wait for its host.
std::function<void(double, double)> told_(route::Wait& wait, const BytesProgress& onBytes, std::string label) {
    return [&wait, &onBytes, label = std::move(label)](double total, double now) {
        if (!onBytes) return wait.had(now);
        if (now > 0) wait.came();
        onBytes(label, total, now);
    };
}

std::atomic<std::chrono::steady_clock::rep>& refreshed_() {
    static std::atomic<std::chrono::steady_clock::rep> at{0};
    return at;
}

}  // namespace

bool refreshed_just_now() {
    const std::chrono::steady_clock::time_point at{std::chrono::steady_clock::duration(refreshed_().load())};
    return refreshed_().load() != 0 && std::chrono::steady_clock::now() - at < std::chrono::seconds(60);
}

std::expected<void, std::string> sync_repo(const std::filesystem::path& localDir, const std::string& url, bool force, const BytesProgress& onBytes) {
    namespace fs = std::filesystem;

    if (!fs::exists(localDir / ".git")) {
        // ── Non-destructive guard (regression fix, see
        // .agents/docs/2026-06-30-index-artifact-git-regression-analysis.md) ──
        // A directory with pkgs/ but no .git is an artifact-managed index (or an
        // extracted snapshot). The git-clone path below does fs::remove_all(localDir)
        // before swapping the clone in — that wipes .xlings-index-version and strands
        // the index on git PERMANENTLY. Never let a fallback clone destroy a usable
        // artifact index: keep it (the caller's next artifact attempt migrates it
        // atomically). An explicit XLINGS_INDEX_SOURCE=git opts out of this guard.
        if (keeps_snapshot_(localDir)) return std::unexpected("it came as an archive, which a clone does not replace");

        // Build mirror fallback list for the index repo URL. Mirror::expand
        // returns just [url] when mirror_fallback=off or url is non-github.
        auto urls = mirror::expand(url, {.type = mirror::ResourceType::Git});
        if (urls.empty()) urls.push_back(url);

        std::string lastErr;
        auto tmpDir = fs::path(localDir.string() + ".tmp." + std::to_string(luban::platform::get_pid()));
        std::error_code ec;
        fs::remove_all(tmpDir, ec);
        for (std::size_t i = 0; i < urls.size(); ++i) {
            log::debug("cloning index repo attempt {}/{}: {}",
                       i + 1, urls.size(), urls[i]);
            // A host that is not there (github from a network that blocks it) is found out by a TCP
            // connect, within a route's bound and once in a command: git has no connect timeout of
            // its own (~127 s of the system's).
            if (!is_local_repo_url(urls[i]))
                if (const auto there = route::reach(urls[i]); !there) {
                    lastErr = there.error();
                    continue;
                }
            // One of several that carries nothing is not waited for as an only one is: a mirror that took the
            // connection and stayed silent held a first `self init` for minutes.
            const auto idle = urls.size() > 1 ? std::optional(std::chrono::milliseconds(route::kIdle)) : std::nullopt;
            route::Wait wait(urls[i]);
            const auto cloned = git_source::clone(urls[i], tmpDir, { .progress = told_(wait, onBytes, localDir.filename().string()), .idle = idle });
            if (cloned) {
                if (i > 0)
                    log::info("[mirror] index repo fallback succeeded via {}", urls[i]);
                fs::remove_all(localDir, ec);
                if (ec) {
                    auto why = std::format("cannot replace {}: {}", localDir.string(), ec.message());
                    fs::remove_all(tmpDir, ec);
                    return std::unexpected(std::move(why));
                }
                fs::rename(tmpDir, localDir, ec);
                if (ec) {
                    auto why = std::format("cannot move the clone to {}: {}", localDir.string(), ec.message());
                    fs::remove_all(tmpDir, ec);
                    return std::unexpected(std::move(why));
                }
                return {};
            }
            lastErr = cloned.error();
            fs::remove_all(tmpDir, ec);
        }
        return std::unexpected(std::format("{} could not be cloned: {}", url, first_line_(lastErr)));
    }

    // Check throttle: skip if pulled within 7 days (unless forced)
    if (!force) {
        auto stampFile = localDir / ".xlings-sync-stamp";
        if (fs::exists(stampFile)) {
            auto lastWrite = fs::last_write_time(stampFile);
            auto now = fs::file_time_type::clock::now();
            auto age = std::chrono::duration_cast<std::chrono::hours>(now - lastWrite);
            if (age.count() < 7 * 24) {
                log::debug("skipping sync for {} (last sync {}h ago)",
                           localDir.string(), age.count());
                return {};
            }
        }
    }

    log::debug("updating index repo: {}", localDir.filename().string());
    // As for a clone. The copy there is stays valid and serves.
    if (!is_local_repo_url(url))
        if (auto there = route::reach(url); !there) return there;
    route::Wait wait(url);
    if (const auto updated = git_source::update(localDir, url, { .progress = told_(wait, onBytes, localDir.filename().string()) }); !updated) {
        return std::unexpected(std::format("{} could not be pulled: {}", url, first_line_(updated.error())));
    }

    // Update stamp file
    auto stampFile = localDir / ".xlings-sync-stamp";
    std::ofstream(stampFile).put('.');
    return {};
}

std::string url_to_dirname(const std::string& url) {
    auto name = std::filesystem::path(url).stem().string();
    if (name.empty()) {
        // fallback: strip trailing .git and take last path component
        auto tmp = url;
        if (tmp.ends_with(".git")) tmp.resize(tmp.size() - 4);
        auto pos = tmp.find_last_of('/');
        name = pos != std::string::npos ? tmp.substr(pos + 1) : tmp;
    }
    return name;
}

std::vector<IndexRepo> load_sub_repos_json(const std::filesystem::path& jsonFile) {
    namespace fs = std::filesystem;
    if (!fs::exists(jsonFile)) return {};

    try {
        auto content = luban::platform::read_file_to_string(jsonFile.string());
        auto json = nlohmann::json::parse(content, nullptr, false);
        if (json.is_discarded() || !json.is_object()) return {};

        std::vector<IndexRepo> repos;
        for (auto it = json.begin(); it != json.end(); ++it) {
            IndexRepo repo;
            repo.name = it.key();
            if (it.value().is_string()) {
                repo.url = it.value().get<std::string>();
            } else if (it.value().is_object()) {
                // #377: object form carries the artifact declaration.
                auto& v = it.value();
                if (v.contains("url") && v["url"].is_string())
                    repo.url = v["url"].get<std::string>();
                // #598: the artifact declaration may be a region object, and
                // a load -> save round trip must not collapse it to whichever
                // region this run happens to prefer.
                if (v.contains("artifact"))
                    repo.artifactBases = parse_region_chain(v["artifact"], Config::mirror());
                if (v.contains("source") && v["source"].is_string())
                    repo.source = v["source"].get<std::string>();
            }
            if (!repo.url.empty()) repos.push_back(std::move(repo));
        }
        return repos;
    } catch (...) {
        return {};
    }
}

void save_sub_repos_json(const std::filesystem::path& jsonFile,
                         const std::vector<IndexRepo>& repos) {
    nlohmann::json json = nlohmann::json::object();
    for (auto& repo : repos) {
        if (repo.artifactBases.empty() && repo.source.empty()) {
            json[repo.name] = repo.url;       // legacy string form
        } else {
            // #377: object form; old xlings skips non-string values gracefully.
            nlohmann::json v;
            v["url"] = repo.url;
            if (repo.artifactBases.size() == 1 && repo.artifactBases.front().region.empty()) {
                v["artifact"] = repo.artifactBases.front().url;
            } else if (!repo.artifactBases.empty()) {
                // #598: write the regions back, not the resolved preference.
                // Writing the head here is how a region object became a single
                // base permanently, one sync at a time.
                nlohmann::json byRegion = nlohmann::json::object();
                for (const auto& ab : repo.artifactBases)
                    byRegion[ab.region.empty() ? "GLOBAL" : ab.region] = ab.url;
                v["artifact"] = std::move(byRegion);
            }
            if (!repo.source.empty())       v["source"]   = repo.source;
            json[repo.name] = v;
        }
    }
    try {
        std::filesystem::create_directories(jsonFile.parent_path());
        luban::platform::write_string_to_file(jsonFile.string(), json.dump(2));
    } catch (...) {
        log::warn("failed to save sub-repos JSON: {}", jsonFile.string());
    }
}

std::filesystem::path sub_repos_dir(bool projectScope) {
    auto base = projectScope ? Config::project_data_dir() : Config::index_data_dir();
    if (base.empty()) return {};
    return base / "xim-index-repos";
}

std::filesystem::path sub_repos_json_path(bool projectScope) {
    auto dir = sub_repos_dir(projectScope);
    if (dir.empty()) return {};
    return dir / "xim-indexrepos.json";
}

std::filesystem::path sub_repo_dir_for(const IndexRepo& repo, bool projectScope) {
    return sub_repos_dir(projectScope) / url_to_dirname(repo.url);
}

std::vector<IndexRepo> discovered_global_sub_repos() {
    // A bundle's snapshots are the whole index (install --from): its
    // sub-indexes are snapshots of their own, and the home's are not read.
    if (Config::index_snapshots_in_use()) return {};
    return load_sub_repos_json(sub_repos_json_path(false));
}

std::vector<IndexRepo> discovered_project_sub_repos() {
    if (Config::index_snapshots_in_use()) return {};
    auto path = sub_repos_json_path(true);
    if (path.empty()) return {};
    return load_sub_repos_json(path);
}

bool sub_indexes_initialized() {
    auto p = sub_repos_json_path(false);
    return !p.empty() && std::filesystem::exists(p);
}

std::filesystem::path main_repo_dir() {
    return Config::index_data_dir() / Config::DEFAULT_INDEX_REPO_DIR;
}

std::string declared_sub_index_url(std::string_view name) {
    // Reads the GLOBAL default index's declaration, in project scope too. A
    // project sub-index declared only by a PROJECT index repo therefore finds
    // no declaration and stays on git -- the safe direction, and what it did
    // before this change. Widening it means scanning every project index
    // repo's lua, which is a separate decision; the failure mode of NOT doing
    // it is "no artifact acceleration", never wrong content.
    auto mirror = Config::mirror();
    for (auto& r : detail_::discover_sub_repos_(main_repo_dir(),
                                                mirror.empty() ? "GLOBAL" : mirror)) {
        if (r.name == name) return r.url;
    }
    return {};
}

namespace {

// Whether `url` is where the default index says `name` is: in the region in use, or in another, so that an entry
// written where one address was in use is the same index where another is.
bool is_declared_address_(std::string_view name, std::string_view url) {
    return std::ranges::any_of(std::array<std::string, 3>{Config::mirror(), "GLOBAL", "CN"}, [&](const std::string& region) {
        return !region.empty() && std::ranges::any_of(detail_::discover_sub_repos_(main_repo_dir(), region), [&](const IndexRepo& declared) {
            return declared.name == name && url_matches_declared_source(url, declared.url);
        });
    });
}

}  // namespace

IndexEntryKind classify_index_entry(const IndexRepo& repo) {
    if (repo.name == Config::DEFAULT_INDEX_REPO_NAME) return IndexEntryKind::Independent;
    // Each snapshot of a bundle is its own tree, whatever the home's default
    // index declares for its name.
    if (Config::index_snapshots_in_use()) return IndexEntryKind::Independent;
    const auto declared = declared_sub_index_url(repo.name);
    if (declared.empty()) return IndexEntryKind::Independent;
    return is_declared_address_(repo.name, repo.url)
        ? IndexEntryKind::DeclaredSubIndex
        : IndexEntryKind::NameCollision;
}

std::filesystem::path effective_repo_dir(const IndexRepo& repo, bool projectScope) {
    if (!projectScope && classify_index_entry(repo) == IndexEntryKind::DeclaredSubIndex) {
        return sub_repo_dir_for(repo, false);
    }
    return Config::repo_dir_for(repo, projectScope);
}

IndexRepo with_configured_settings(IndexRepo subIndex) {
    for (const auto& entry : Config::global_index_repos()) {
        if (entry.name != subIndex.name) continue;
        if (classify_index_entry(entry) != IndexEntryKind::DeclaredSubIndex) break;
        if (!entry.version.empty())       subIndex.version = entry.version;
        if (!entry.artifactBases.empty()) subIndex.artifactBases = entry.artifactBases;
        if (!entry.source.empty())        subIndex.source = entry.source;
        break;
    }
    return subIndex;
}

bool artifact_is_declared_for(const IndexRepo& repo, bool projectScope) {
    // #377: a repo that names its own artifact base has declared its source.
    if (!repo.artifactBases.empty()) return true;
    // A local tree is served by the filesystem, not by a pointer.
    if (Config::is_local_repo_source(repo, projectScope)) return false;

    if (const auto declared = Config::declared_index_repo_url(repo.name); !declared.empty()) return url_matches_declared_source(repo.url, declared);
    return is_declared_address_(repo.name, repo.url);
}

// How long after every source was asked for an archive each is asked once more.
static constexpr std::chrono::seconds kAgainAfter{2};

RepoOutcome sync_one_repo(const IndexRepo& repo,
                          const std::filesystem::path& repoDir,
                          const std::string& globalIndexSource,
                          const std::string& mirror,
                          bool projectScope,
                          bool force,
                          bool linkLocalSource,
                          BytesProgress onBytesProgress,
                          std::chrono::steady_clock::time_point deadline) {
    const std::string mode = repo.source.empty() ? globalIndexSource : repo.source;
    auto custom = artifact_source_for(repo);
    // The snapshot or revision before, and what an index that is not refreshed keeps.
    const std::string before = get_repo_revision_label(repoDir);
    const auto failed = [&](std::string why) {
        std::error_code ec;
        return RepoOutcome{.name = repo.name, .state = RepoOutcome::State::Failed, .from = before, .to = before,
                           .reason = std::move(why), .keyed = !before.empty(), .here = std::filesystem::exists(repoDir / "pkgs", ec)};
    };
    const auto synced = [&] {
        RepoOutcome out{.name = repo.name, .from = before, .to = get_repo_revision_label(repoDir), .here = true};
        out.state = out.from == out.to ? RepoOutcome::State::Unchanged : RepoOutcome::State::Updated;
        out.keyed = !out.to.empty();
        return out;
    };
    const char* down = xlings::utils::env_cstr("XLINGS_NET_UNREACHABLE");
    const auto offline = [&] { down = xlings::utils::env_cstr("XLINGS_NET_UNREACHABLE"); return down && *down; };
    std::string archiveFailure;   // why the archive this index comes as was not taken

    if (mode != "git" && artifact_is_declared_for(repo, projectScope)) {
        // This repo HAS a declared artifact source, so every way of not getting
        // one from here is worth saying out loud. An earlier draft returned
        // silently when no manifest described it -- so a repo pointed at a
        // wrong `artifact` base fell through to git with no message at all,
        // which is the never-happened/succeeded shape this code base keeps
        // paying for. custom_index_artifact_test.sh scenario C caught it.
        //
        // The pointer is CONFIGURED (xim.index-base, or the repo's own base),
        // so "is there a manifest for this name" is the home answering, not a
        // pattern compiled into xlings.
        const auto key = index_pointer_key(repo);
        // A process without a network does not use it (XLINGS_NET_UNREACHABLE): neither the
        // pointer nor the artifact is fetched, as no clone is.
        static const std::map<std::string, IndexManifest> kNoPointers;
        const bool alone = offline();
        const auto& pointers = alone ? kNoPointers : load_index_pointers(mirror, custom ? &*custom : nullptr);

        bool ok = false;
        auto& ferr = archiveFailure;
        IndexFetchFacts facts;
        if (alone) {
            ferr = std::string("no network: ") + down;
        } else if (select_manifest(pointers, key, custom.has_value())) {
            const auto fetch = [&] {
                facts = {};
                return fetch_index_artifact(repoDir, ferr, key, custom ? &*custom : nullptr, repo.version,
                                            onBytesProgress, &facts);
            };
            ok = fetch();
            // Each source was asked, and a moment in which none of them answered does not decide it.
            if (!ok && facts.notReceived && !offline() && std::chrono::steady_clock::now() + kAgainAfter < deadline) {
                log::debug("[index] '{}': {}; every source once more", repo.name, ferr);
                std::this_thread::sleep_for(kAgainAfter);
                ok = fetch();
            }
        } else if (offline()) {   // the pointer was asked for just now
            ferr = std::string("no network: ") + down;
        } else {
            // Say how many bases were declared only when there IS a chain.
            // A repo entitled through the official pointer declares none of
            // its own, and calling that "1 declared artifact base" would name
            // the wrong thing (that path has several servers).
            ferr = pointers.empty()
                ? (repo.artifactBases.size() > 1
                     ? std::format("no pointer available at any of its {} declared "
                                   "artifact bases (offline, or they are wrong)",
                                   repo.artifactBases.size())
                     : std::string("no pointer available at the declared source "
                                   "(offline, or the base is wrong)"))
                : std::format("no pointer entry for '{}' ({} entries)",
                              key, pointers.size());
        }
        if (ok)
            return {.name = repo.name, .state = facts.unchanged ? RepoOutcome::State::Unchanged : RepoOutcome::State::Updated,
                    .from = facts.from, .to = facts.to, .bytes = facts.bytes, .keyed = true, .here = true};
        if (mode == "artifact") return failed(ferr);
        if (offline() || keeps_snapshot_(repoDir))
            log::debug("[index] '{}' artifact fetch failed ({})", repo.name, ferr);
        else
            log::warn("[index] '{}' artifact fetch failed ({}); falling back to its "
                      "git/local source", repo.name, ferr);
    }

    if (mode == "artifact") return failed("no artifact is published under its name, and source=artifact takes no other");

    if (linkLocalSource && Config::is_local_repo_source(repo, projectScope)) {
        auto sourceDir = Config::resolve_repo_source(repo, projectScope);
        if (!detail_::ensure_local_repo_link_(repoDir, sourceDir)) {
            return failed(std::format("its local source has no pkgs/: {}", sourceDir.string()));
        }
        auto linked = synced();
        linked.keyed = false;   // read live from its source: nothing keys a cache
        return linked;
    }

    auto url = detail_::sync_repo_url_(repo.url, mirror);
    // The network is not there (the pointer could not be reached): a clone
    // would fail the same way, and bootstrap git to do it first.
    if (offline() && url.find("://") != std::string::npos) return failed(std::string("no network: ") + down);
    // An index that comes as an archive is told of by why the archive was not taken: that is what brings it up to date.
    if (const auto done = sync_repo(repoDir, url, force, onBytesProgress); !done)
        return failed(keeps_snapshot_(repoDir) && !archiveFailure.empty() ? archiveFailure : done.error());
    return synced();
}

bool sync_all_repos(bool force, RepoSyncProgress onProgress, BytesProgress onBytesProgress, SyncReport* report) {
    namespace fs = std::filesystem;
    // install --from: the indexes are a bundle's snapshots, fixed by what
    // wrote them, and there is nothing to fetch.
    if (Config::index_snapshots_in_use()) {
        log::debug("[index] the bundle's snapshots are the index; nothing is fetched");
        return true;
    }
    // Indices shared with the home above are written under that home's lock, as its own commands write them.
    std::optional<xvm::StateLock> sharedLock;
    if (const auto& shared = Config::paths().sharedHome; !shared.empty()) {
        auto held = xvm::acquire_state_lock(shared);
        if (!held) {
            log::warn("{}; the indices shared with {} are not refreshed", held.error(), Config::display_path(shared));
            return false;
        }
        sharedLock = std::move(*held);
    }
    auto mirror = Config::mirror();

    auto mainDir = main_repo_dir();
    struct Refreshed {
        ~Refreshed() { refreshed_() = std::chrono::steady_clock::now().time_since_epoch().count(); }
    } const refreshed;

    // What each index did: the caller's to tell, or this function's where the caller takes no report.
    SyncReport done;
    struct Tell {
        SyncReport& done; SyncReport* report;
        ~Tell() {
            if (report) { *report = std::move(done); return; }
            // Without a network whoever needed the index says that, once.
            const char* down = xlings::utils::env_cstr("XLINGS_NET_UNREACHABLE");
            for (const auto& line : done.trouble()) down && *down ? log::debug("[index] {}", line) : log::warn("[index] {}", line);
        }
    } tell{done, report};

    // ── #599: one refresh has a wall-clock bound ────────────────────
    // Every individual network operation under here is bounded now (HTTP:
    // connect + read timeout + stall watchdog; git: GIT_HTTP_LOW_SPEED_*), so
    // a bound CHECKED BETWEEN SOURCES is a real bound on the whole command and
    // not a hopeful one. What it stops is the aggregate shape: N sources whose
    // route is unusable, each paying its own timeout in turn.
    //
    // A source skipped this way keeps the index it already has -- which is the
    // outcome a caller wants ("continuing with the local copy"), and which is
    // reported rather than left to look like success.
    const auto refreshStart = std::chrono::steady_clock::now();
    int  refreshBudgetSec = 300;
    bool refreshBounded   = true;
    if (auto* e = xlings::utils::env_cstr("XLINGS_UPDATE_TIMEOUT"); e && *e) {
        auto v = utils::trim_string(e);
        if (v == "off" || v == "0") refreshBounded = false;
        else {
            try { if (auto n = std::stoi(v); n > 0) refreshBudgetSec = n; }
            catch (...) { /* unparsable: keep the default rather than fail */ }
        }
    }
    // Whoever asked for the refresh may have less time for it (route::Until), and says so itself.
    const auto given = route::end();
    if (given && (!refreshBounded || *given < refreshStart + std::chrono::seconds(refreshBudgetSec))) refreshBounded = false;
    const auto deadline = refreshBounded ? refreshStart + std::chrono::seconds(refreshBudgetSec)
                                         : given.value_or(std::chrono::steady_clock::time_point::max());
    std::optional<route::Until> until;
    if (refreshBounded) until.emplace(deadline);
    int skippedForDeadline = 0;
    auto pastDeadline = [&]() -> bool {
        return std::chrono::steady_clock::now() >= deadline;
    };
    struct DeadlineReport {
        const int& skipped; const int& budget; const bool& bounded;
        ~DeadlineReport() {
            if (!bounded || skipped <= 0) return;
            log::warn("[index] {}s refresh budget reached: {} source(s) were not "
                      "refreshed and keep their local copy", budget, skipped);
            log::warn("[index]   set XLINGS_UPDATE_TIMEOUT=<seconds|off> to wait longer");
        }
    } deadlineReport{skippedForDeadline, refreshBudgetSec, refreshBounded};

    // Heal leftovers from any crashed/killed run BEFORE deciding git-vs-artifact:
    // restores an index dir orphaned by an interrupted swap and reclaims leaked
    // staging dirs, so the gating below never sees a spurious "no index" gap.
    if (auto dataDir = Config::index_data_dir(); !dataDir.empty()) {
        reconcile_index_temps(dataDir);
        reconcile_index_temps(sub_repos_dir());
    }

    // ── Index-as-Resource (Y-asset), peer edition ───────────────────
    // Every index_repos entry is fetched as a versioned artifact when one is
    // published under ITS OWN name, over the resource-server HTTP path (adaptive
    // mirror reorder + stall watchdog). git clone is the fallback.
    // XLINGS_INDEX_SOURCE=git|artifact|auto (auto), overridable per repo via
    // `source`.
    //
    // There is no "main index" branch any more. There used to be: index_repos[0]
    // was fetched with a hardcoded pointer key into a directory derived from
    // that entry's name, so the destination and the content were independent
    // parameters and a sub-index listed first received the official index.
    std::string indexSource = "auto";
    if (auto* e = xlings::utils::env_cstr("XLINGS_INDEX_SOURCE"); e && *e) indexSource = e;

    // One group of indexes, in order; for each, whether there is an index to go by afterwards.
    struct Step { IndexRepo repo; fs::path dir; bool projectScope; bool linkLocalSource; bool asked; };
    const auto sync_group = [&](const std::vector<Step>& steps) {
        std::vector<RepoOutcome> out;
        for (const auto& step : steps) {
            if (onProgress) onProgress(step.repo.name, static_cast<int>(out.size()) + 1, static_cast<int>(steps.size()));
            if (pastDeadline()) {
                ++skippedForDeadline;
                std::error_code ec;
                out.push_back({.name = step.repo.name, .state = RepoOutcome::State::Skipped,
                               .reason = "the refresh budget was reached", .here = fs::exists(step.dir / "pkgs", ec)});
            } else {
                out.push_back(sync_one_repo(step.repo, step.dir, indexSource, mirror, step.projectScope, force,
                                            step.linkLocalSource, onBytesProgress, deadline));
            }
            out.back().asked = step.asked;
        }
        done.repos.append_range(out);
        return out;
    };
    // The indexes a sync goes on registering: each it could go by, and one the clock left out, which was not withdrawn.
    const auto registered = [](const RepoOutcome& r) { return r.here || r.state == RepoOutcome::State::Skipped; };

    // #374: best-effort. A single degenerate/unreachable index repo (no
    // pkgs/, empty default-namespace redirect target, dead URL) must NOT
    // abort the whole sync and collapse the catalog — that is the exact
    // ">=2 index_repos -> silent exit 1" trigger. The bad repo is told of
    // and the rest are synced. Returns false only when NOTHING in a
    // non-empty list can be gone by; the catalog rebuild's load-gate is the
    // real "nothing usable" safety net.
    auto syncRepos = [&](const std::vector<IndexRepo>& repos, bool projectScope) {
        auto rootDir = projectScope ? Config::project_data_dir() : Config::index_data_dir();
        if (rootDir.empty()) return true;
        fs::create_directories(rootDir);
        // The DEFAULT entry syncs first. Not because position means anything
        // any more -- it deliberately does not -- but because the default index
        // is what DECLARES the others (xim-indexrepos.lua), and
        // artifact_is_declared_for reads that file off disk. On a fresh home,
        // judging another entry before the default has landed would find no
        // declaration and quietly drop it to git for one run.
        //
        // Order of the rest is the config's, untouched.
        std::vector<const IndexRepo*> ordered;
        ordered.reserve(repos.size());
        for (auto& repo : repos)
            if (repo.name == Config::DEFAULT_INDEX_REPO_NAME) ordered.push_back(&repo);
        for (auto& repo : repos)
            if (repo.name != Config::DEFAULT_INDEX_REPO_NAME) ordered.push_back(&repo);

        // Filtered up front so the progress callback can report a true
        // total -- a declared sub-index is configuration, not a step of its
        // own (see above), and must not inflate the count it is reported
        // against.
        std::vector<Step> toSync;
        toSync.reserve(ordered.size());
        for (auto* repo : ordered) {
            if (!projectScope
                && classify_index_entry(*repo) == IndexEntryKind::DeclaredSubIndex) {
                continue;
            }
            // An index whose data directory its client declared (mcpp
            // 2026-10-16 §6, X1) is that client's to refresh once it is
            // there: through sync_index into a staging directory the client
            // judges before the copy in use is replaced. Fetched here only
            // while it is not there yet.
            if (std::error_code present; !repo->dir.empty()
                && !fs::is_empty(Config::repo_dir_for(*repo, projectScope), present) && !present) continue;
            toSync.push_back({*repo, Config::repo_dir_for(*repo, projectScope), projectScope, /*linkLocalSource=*/true, /*asked=*/true});
        }
        return toSync.empty() || std::ranges::any_of(sync_group(toSync), &RepoOutcome::here);
    };

    if (!syncRepos(Config::global_index_repos(), false)) return false;

    // Discover and sync sub-index repos from the main repo's xim-indexrepos.lua
    auto luaSubRepos = detail_::discover_sub_repos_(mainDir, mirror.empty() ? "GLOBAL" : mirror);
    auto jsonSubRepos = load_sub_repos_json(sub_repos_json_path());

    // Merge: lua defaults are authoritative for their own names; json adds only
    // user-added sub-indexes (names absent from the lua defaults). See
    // merge_sub_repos for why json must NOT override lua defaults (an
    // org-drifted default would otherwise stay pinned to a stale json URL and
    // never migrate to the artifact path).
    auto allSubRepos = merge_sub_repos(luaSubRepos, jsonSubRepos);
    std::vector<IndexRepo> syncedSubRepos;

    // Sub-indexes are peers of the top-level entries and go through the same
    // function. `artifact_is_declared_for` makes the same judgement the inline
    // `subDefaultOfficial` check used to make here — the name must be declared
    // AND the URL must match what declared it — except it is now the general
    // rule rather than a special case that only sub-indexes got.
    auto subReposRoot = sub_repos_dir();
    fs::create_directories(subReposRoot);

    std::vector<Step> subSteps;
    for (const auto& declared : allSubRepos) {
        // Asked for where the home configures it: a pin, an archive of its own.
        const bool configured = std::ranges::any_of(Config::global_index_repos(), [&](const IndexRepo& r) {
            return r.name == declared.name && classify_index_entry(r) == IndexEntryKind::DeclaredSubIndex; });
        subSteps.push_back({with_configured_settings(declared), sub_repo_dir_for(declared), false, /*linkLocalSource=*/false, configured});
    }
    // The saved set records what is DECLARED; a pin or artifact base from index_repos stays in the config it came from.
    const auto subs = sync_group(subSteps);
    for (std::size_t i = 0; i < subs.size(); ++i)
        if (registered(subs[i])) syncedSubRepos.push_back(allSubRepos[i]);

    save_sub_repos_json(sub_repos_json_path(), syncedSubRepos);

    if (Config::has_project_config() && !Config::project_index_repos().empty()) {
        if (!syncRepos(Config::project_index_repos(), true)) return false;

        // Discover and sync sub-index repos from project index repos
        auto mirrorKey = mirror.empty() ? "GLOBAL" : mirror;
        auto& projRepos = Config::project_index_repos();
        std::unordered_map<std::string, IndexRepo> projMerged;
        for (auto& repo : projRepos) {
            auto repoDir = Config::repo_dir_for(repo, true);
            for (auto& sub : detail_::discover_sub_repos_(repoDir, mirrorKey)) {
                projMerged[sub.name] = sub;
            }
        }
        auto projJsonSubs = load_sub_repos_json(sub_repos_json_path(true));
        for (auto& repo : projJsonSubs) projMerged[repo.name] = repo;

        std::vector<IndexRepo> projSyncedSubs;
        auto projSubRoot = sub_repos_dir(true);
        fs::create_directories(projSubRoot);
        std::vector<Step> projSteps;
        for (const auto& [name, repo] : projMerged)
            projSteps.push_back({repo, sub_repo_dir_for(repo, true), true, /*linkLocalSource=*/false, /*asked=*/false});
        const auto projSubs = sync_group(projSteps);
        for (std::size_t i = 0; i < projSubs.size(); ++i)
            if (registered(projSubs[i])) projSyncedSubs.push_back(projSteps[i].repo);
        save_sub_repos_json(sub_repos_json_path(true), projSyncedSubs);
    }
    // The publisher was asked, whether or not anything changed: what `update <package>` and an
    // install's refresh read to know the index was just checked (design 2026-12-14 D101). One that came along with
    // the main index and could not be had does not have every command after it ask again.
    if (!done.asked_failed()) record_index_check();
    return true;
}

std::string get_repo_head_hash(const std::filesystem::path& repoDir) {
    namespace fs = std::filesystem;
    auto headFile = repoDir / ".git" / "HEAD";
    if (!fs::exists(headFile)) {
        // Artifact-managed index (no .git): key the parsed-index cache
        // (.xlings-index-cache.json) on the .xlings-index-version marker.
        // Artifacts are version-unique, so the marker is a stable cache key
        // that changes only on re-install. Without this the hash is empty and
        // load_or_rebuild disables caching -> a full index rebuild (the noisy
        // "[1/7] awesome::..." scan) on EVERY xlings install/search.
        auto verFile = repoDir / ".xlings-index-version";
        if (fs::exists(verFile)) {
            try {
                auto v = luban::platform::read_file_to_string(verFile.string());
                while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' '))
                    v.pop_back();
                if (!v.empty()) return "artifact:" + v;
            } catch (...) {}
        }
        return {};
    }

    try {
        auto content = luban::platform::read_file_to_string(headFile.string());
        // Trim trailing whitespace/newlines
        while (!content.empty() && (content.back() == '\n' || content.back() == '\r' || content.back() == ' '))
            content.pop_back();

        // Direct hash (detached HEAD)
        if (!content.starts_with("ref: ")) return content;

        // Symbolic ref: read the referenced file
        auto ref = content.substr(5);
        auto refFile = repoDir / ".git" / ref;
        if (fs::exists(refFile)) {
            auto hash = luban::platform::read_file_to_string(refFile.string());
            while (!hash.empty() && (hash.back() == '\n' || hash.back() == '\r' || hash.back() == ' '))
                hash.pop_back();
            if (!hash.empty()) return hash;
        }

        // Packed refs, when the loose file is absent.
        //
        // NOT "the common shape for a freshly synced index" -- that claim was
        // inherited from the reader this replaces and it does not survive
        // measurement: all four index repos on the machine this was written on
        // have BOTH a `packed-refs` and a loose `refs/heads/<branch>`, and a
        // plain `git clone` writes the loose ref for the branch it checks out.
        //
        // What actually produces a packed-only ref is `git gc` / `git
        // pack-refs`, which runs on its own schedule inside a long-lived
        // index checkout. So this is a real fallback on a real timeline, just
        // not the default one -- and worth saying precisely, because a
        // fallback believed to be the common path is one nobody tests.
        auto packedFile = repoDir / ".git" / "packed-refs";
        if (!fs::exists(packedFile)) return {};
        auto packed = luban::platform::read_file_to_string(packedFile.string());
        std::size_t pos = 0;
        while (pos < packed.size()) {
            auto eol = packed.find('\n', pos);
            auto line = packed.substr(pos, eol == std::string::npos
                                            ? std::string::npos : eol - pos);
            pos = (eol == std::string::npos) ? packed.size() : eol + 1;
            // Strip CR here as well as at every other read in this function.
            // Doing it in one place and not the other is how a CRLF file
            // turns into "no revision" with nothing said -- the caller then
            // prints the message it was trying to improve on.
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (line.empty() || line[0] == '#' || line[0] == '^') continue;
            auto sp = line.find(' ');
            if (sp == std::string::npos) continue;
            if (line.substr(sp + 1) == ref) return line.substr(0, sp);
        }
        return {};
    } catch (...) {
        return {};
    }
}

std::string get_repo_revision_label(const std::filesystem::path& repoDir) {
    auto hash = get_repo_head_hash(repoDir);
    if (hash.starts_with("artifact:")) return hash;
    // Only shorten what is actually a sha. A short string that is not one is
    // returned whole rather than truncated into something that looks like a
    // sha and is not.
    const bool hex = hash.size() >= 7
        && std::ranges::all_of(hash, [](unsigned char c) {
               return std::isxdigit(c) != 0;
           });
    return hex ? hash.substr(0, 7) : hash;
}

std::optional<SnapshotFacts> get_repo_snapshot_facts(const std::filesystem::path& repoDir) {
    std::ifstream in(repoDir / ".xlings-index-snapshot.json", std::ios::binary);
    if (!in) return std::nullopt;
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return std::nullopt;
    SnapshotFacts facts;
    facts.generatedAt = json.value("generated_at", std::string{});
    facts.mirror = json.value("mirror", std::string{});
    facts.frozenSince = json.value("frozen_since", std::string{});
    // `2026-12-03T01:24:00Z` (fractional seconds and an offset of Z only).
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
    if (facts.generatedAt.size() >= 19
        && std::sscanf(facts.generatedAt.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sec) == 6) {
        const auto day = std::chrono::year_month_day{std::chrono::year{y}, std::chrono::month{static_cast<unsigned>(mo)},
                                                     std::chrono::day{static_cast<unsigned>(d)}};
        if (day.ok()) {
            const auto at = std::chrono::sys_days{day} + std::chrono::hours{h} + std::chrono::minutes{mi}
                          + std::chrono::seconds{sec};
            const auto age = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now() - at).count();
            facts.publishedAgeSeconds = age < 0 ? 0 : age;
        }
    }
    return facts;
}

long long get_repo_sync_age_seconds(const std::filesystem::path& repoDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    // FETCH_HEAD is written by every fetch, so it dates the SYNC rather than
    // the commit -- an index cloned once and never refreshed has an old
    // FETCH_HEAD and a recent HEAD mtime, and the question here is staleness.
    // `.xlings-index-version` plays the same role for the artifact shape.
    const fs::path candidates[] = {
        repoDir / ".git" / "FETCH_HEAD",
        repoDir / ".xlings-index-version",
        repoDir / ".git" / "HEAD",
    };
    std::optional<fs::file_time_type> newest;
    for (const auto& c : candidates) {
        auto t = fs::last_write_time(c, ec);
        if (ec) { ec.clear(); continue; }
        if (!newest || t > *newest) newest = t;
    }
    if (!newest) return -1;
    const auto age = std::chrono::duration_cast<std::chrono::seconds>(
        fs::file_time_type::clock::now() - *newest).count();
    return age < 0 ? 0 : age;
}

namespace {
std::filesystem::path index_checked_file_() {
    return Config::index_data_dir() / "index-checked.json";
}
}  // namespace

long long index_checked_age_seconds() {
    const auto text = luban::platform::read_file(index_checked_file_());
    if (!text) return -1;
    const auto j = nlohmann::json::parse(*text, nullptr, false);
    if (!j.is_object() || !j.contains("checked_at") || !j["checked_at"].is_number_integer()) return -1;
    const auto then = j["checked_at"].get<long long>();
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return now < then ? 0 : now - then;
}

void record_index_check() {
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    try {
        std::error_code ec;
        std::filesystem::create_directories(index_checked_file_().parent_path(), ec);
        luban::platform::write_file_atomic(index_checked_file_().string(),
                                           nlohmann::json{{"schema", 1}, {"checked_at", now}}.dump() + "\n");
    } catch (const std::exception&) {
        // Derived state: without it the next command checks again.
    }
}

}
