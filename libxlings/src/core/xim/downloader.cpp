module xlings.core.xim.downloader;

import std;
import mcpplibs.os;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.log;
import xlings.terminal.palette;
import xlings.compat;
import luban.platform;
import luban.subos.door;
import luban.platform.loopback_http;
import xlings.core.config;
import xlings.core.utils;
import luban.http;
import luban.runtime.cancellation;
import xlings.core.mirror;
import luban.sha.sha256;
import xlings.core.xim.extract;
import xlings.core.xim.archives;
import xlings.core.xim.trust;

namespace xlings::xim {

bool is_git_url(const std::string& url) {
    return url.ends_with(".git");
}

bool looks_like_archive_filename_(const std::filesystem::path& path) {
    auto name = path.filename().string();
    return name.ends_with(".tar.gz")
        || name.ends_with(".tar.xz")
        || name.ends_with(".tar.bz2")
        || name.ends_with(".tar.zst")
        || name.ends_with(".tgz")
        || name.ends_with(".zip");
}


std::filesystem::path unique_sibling_path_(
        const std::filesystem::path& base,
        std::string_view marker) {
    static std::atomic_uint64_t sequence { 0 };
    auto path = base;
    path += std::format(
        ".{}.{}.{}", marker,
        std::chrono::steady_clock::now().time_since_epoch().count(),
        sequence.fetch_add(1));
    return path;
}

bool commit_staging_file_(const std::filesystem::path& staging, const std::filesystem::path& destination, std::string& error, bool failAfterBackupForTest) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto backup = unique_sibling_path_(destination, "old");
    const bool hadDestination = fs::exists(destination, ec);
    if (ec) {
        error = std::format("failed to inspect {}: {}",
                            destination.string(), ec.message());
        return false;
    }
    if (hadDestination) {
        fs::rename(destination, backup, ec);
        if (ec) {
            error = std::format("failed to preserve {}: {}",
                                destination.string(), ec.message());
            return false;
        }
    }
    if (failAfterBackupForTest) {
        if (hadDestination) {
            fs::rename(backup, destination, ec);
        }
        error = "injected commit failure after backup";
        return false;
    }
    fs::rename(staging, destination, ec);
    if (ec) {
        auto commitError = ec.message();
        if (hadDestination) {
            std::error_code restoreEc;
            fs::rename(backup, destination, restoreEc);
            if (restoreEc) {
                error = std::format(
                    "failed to commit {} ({}) and restore previous file ({})",
                    destination.string(), commitError, restoreEc.message());
                return false;
            }
        }
        error = std::format("failed to commit {}: {}",
                            destination.string(), commitError);
        return false;
    }
    if (hadDestination) {
        fs::remove(backup, ec);
    }
    return true;
}

std::expected<void, PlaceFailure_> place_verified_(const std::filesystem::path& from,
                                                   const std::filesystem::path& destination,
                                                   std::string_view sha256) {
    namespace fs = std::filesystem;
    std::error_code ec;
    // The file a symlink names, never the link: a relative link would dangle
    // beside `destination`, an absolute one would travel into a bundle.
    const auto source = fs::canonical(from, ec);
    if (ec) return std::unexpected(PlaceFailure_{.error = std::format("cannot resolve {}: {}", from.string(), ec.message())});
    auto staging = unique_sibling_path_(destination, "part");
    // A hard link shares the inode, so whoever owns it may change the bytes
    // after they were verified. Linked only when the file is this process's
    // owner's -- the destination's -- and never elevated (a user's file under
    // install --system); copied otherwise.
    const auto owner = luban::subos::door::owner(source);
    const bool mayLink = !luban::subos::door::is_admin() && owner && owner == luban::subos::door::owner(destination.parent_path());
    if (mayLink) fs::create_hard_link(source, staging, ec);
    std::string failure;
    if (!mayLink || ec) {
        ec.clear();
        if (auto copied = mcpplibs::os::fs::copy_file(source, staging, false); !copied)
            failure = copied.error().message();
    }
    if (!failure.empty()) {
        const auto why = failure;
        fs::remove(staging, ec);
        return std::unexpected(PlaceFailure_{.error = std::format("cannot write {}: {}", destination.string(), why)});
    }
    const auto want = archives::lower_hex(sha256);
    if (auto digest = luban::sha256::hex_file(staging); !digest || *digest != want) {
        fs::remove(staging, ec);
        return std::unexpected(PlaceFailure_{
            .mismatch = true, .error = std::format("{} does not have sha256 {}", source.string(), want)});
    }
    std::string error;
    if (!commit_staging_file_(staging, destination, error)) {
        fs::remove(staging, ec);
        return std::unexpected(PlaceFailure_{.error = std::move(error)});
    }
    return {};
}

bool recover_download_transaction_(
        const std::filesystem::path& destination,
        std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> backups;
    std::vector<fs::path> stagingFiles;
    const auto backupPrefix = destination.filename().string() + ".old.";
    const auto stagingPrefix = destination.filename().string() + ".part.";
    auto parent = destination.parent_path();
    for (auto it = fs::directory_iterator(parent, ec);
         !ec && it != std::default_sentinel; it.increment(ec)) {
        auto name = it->path().filename().string();
        if (name.starts_with(backupPrefix)) backups.push_back(it->path());
        else if (name.starts_with(stagingPrefix)) stagingFiles.push_back(it->path());
    }
    if (ec) {
        error = std::format("failed to inspect download transaction for {}: {}",
                            destination.string(), ec.message());
        return false;
    }

    std::ranges::sort(backups);
    const bool liveExists = fs::exists(destination, ec);
    if (ec) {
        error = std::format("failed to inspect {}: {}",
                            destination.string(), ec.message());
        return false;
    }
    if (!liveExists && !backups.empty()) {
        auto restore = backups.back();
        backups.pop_back();
        fs::rename(restore, destination, ec);
        if (ec) {
            error = std::format("failed to restore interrupted download {}: {}",
                                destination.string(), ec.message());
            return false;
        }
    }
    for (const auto& path : backups) {
        fs::remove(path, ec);
        if (ec) {
            error = std::format("failed to remove stale backup {}: {}",
                                path.string(), ec.message());
            return false;
        }
    }
    for (const auto& path : stagingFiles) {
        fs::remove(path, ec);
        if (ec) {
            error = std::format("failed to remove stale staging file {}: {}",
                                path.string(), ec.message());
            return false;
        }
    }
    return true;
}

std::optional<MetaSidecar_> read_meta_sidecar_(const std::filesystem::path& p) {
    std::ifstream in(p);
    if (!in) return std::nullopt;
    MetaSidecar_ m;
    std::string line;
    while (std::getline(in, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);
        // trim
        auto trim = [](std::string& s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.erase(s.begin());
            while (!s.empty() && (s.back()  == ' ' || s.back()  == '\t' || s.back()  == '\r')) s.pop_back();
        };
        trim(key); trim(val);
        for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (key == "format") {
            int parsed {};
            auto [ptr, err] = std::from_chars(val.data(), val.data() + val.size(), parsed);
            if (err != std::errc{} || ptr != val.data() + val.size()) return std::nullopt;
            m.format = parsed;
        } else if (key == "complete") {
            if (val == "true") m.complete = true;
            else if (val == "false") m.complete = false;
            else return std::nullopt;
        } else if (key == "size") {
            std::int64_t parsed {};
            auto [ptr, err] = std::from_chars(val.data(), val.data() + val.size(), parsed);
            if (err != std::errc{} || ptr != val.data() + val.size() || parsed < 0) {
                return std::nullopt;
            }
            m.size = parsed;
        } else if (key == "source-url") {
            m.sourceUrl = std::move(val);
        } else if (key == "cache-identity") {
            m.cacheIdentity = std::move(val);
        } else if (key == "last-modified") {
            m.lastModified = std::move(val);
        } else if (key == "etag") {
            m.etag = std::move(val);
        }
    }
    if (m.format != 1 && m.format != 2) return std::nullopt;
    if (m.format == 2
        && (!m.complete || m.size < 0 || m.cacheIdentity.empty())) {
        return std::nullopt;
    }
    return m;
}

bool write_meta_sidecar_(const std::filesystem::path& p,
                         const luban::http::RemoteFileMeta& meta,
                         std::int64_t size,
                         std::string_view cacheIdentity,
                         std::string_view sourceUrl) {
    auto staging = unique_sibling_path_(p, "tmp");
    {
        std::ofstream out(staging, std::ios::trunc);
        if (!out) return false;
        out << "format: 2\n";
        out << "complete: true\n";
        out << "size: " << size << "\n";
        out << "source-url: " << sourceUrl << "\n";
        out << "cache-identity: " << cacheIdentity << "\n";
        if (!meta.lastModified.empty()) out << "last-modified: " << meta.lastModified << "\n";
        if (!meta.etag.empty())         out << "etag: "          << meta.etag         << "\n";
        out.flush();
        if (!out) {
            std::error_code ec;
            std::filesystem::remove(staging, ec);
            return false;
        }
    }
    std::string error;
    if (!commit_staging_file_(staging, p, error)) {
        std::error_code ec;
        std::filesystem::remove(staging, ec);
        return false;
    }
    return true;
}

CacheAdmission_ decide_cache_admission_(const CacheAdmissionInput_& input) {
    if (input.localSize <= 0) return CacheAdmission_::Redownload;

    if (!input.headSucceeded) {
        if (!input.sidecar) return CacheAdmission_::Redownload;
        const auto& stored = *input.sidecar;
        const bool committedV2 =
            stored.format == 2
            && stored.complete
            && stored.size == input.localSize
            && !input.expectedCacheIdentity.empty()
            && stored.cacheIdentity == input.expectedCacheIdentity;
        return committedV2
            ? CacheAdmission_::OfflineUnverifiedHit
            : CacheAdmission_::Redownload;
    }

    const bool sizeMatch =
        input.remoteSize > 0 && input.remoteSize == input.localSize;
    if (!sizeMatch) return CacheAdmission_::Redownload;

    if (!input.sidecar) return CacheAdmission_::Hit;
    const auto& stored = *input.sidecar;
    const bool freshMatch =
        (!input.remoteLastModified.empty()
            && input.remoteLastModified == stored.lastModified)
        || (!input.remoteEtag.empty() && input.remoteEtag == stored.etag);
    const bool noFreshnessEvidence =
        stored.lastModified.empty() && stored.etag.empty();
    return (freshMatch || noFreshnessEvidence)
        ? CacheAdmission_::Hit
        : CacheAdmission_::Redownload;
}

luban::http::RemoteFileMeta query_remote_meta_(
        const std::string& url,
        const DownloadTestHooks_* hooks) {
    if (hooks && hooks->queryRemoteMeta) return hooks->queryRemoteMeta(url);
    return luban::http::query_remote_meta(url);
}

std::string git_dest_repo_name_(const std::string& url, const std::string& fallback) {
    std::string repoName;
    auto lastSlash = url.rfind('/');
    if (lastSlash != std::string::npos) {
        repoName = url.substr(lastSlash + 1);
        if (repoName.ends_with(".git"))
            repoName = repoName.substr(0, repoName.size() - 4);
    }
    return repoName.empty() ? fallback : repoName;
}

std::vector<std::string> git_candidate_urls_(const DownloadTask& task) {
    std::vector<std::string> urls;
    urls.push_back(task.url);
    for (auto& fb : task.fallbackUrls) urls.push_back(fb);

    auto mirrored = mirror::expand(task.url, {.type = mirror::ResourceType::Git});
    for (auto& u : mirrored) {
        if (std::ranges::find(urls, u) == urls.end())
            urls.push_back(std::move(u));
    }
    return urls;
}

bool atomic_swap_dir_(const std::filesystem::path& staging,
                      const std::filesystem::path& live) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto old = live.parent_path() / (live.filename().string() + ".old");
    fs::remove_all(old, ec);          // crashed-run leftovers
    ec.clear();
    if (fs::exists(live)) {
        fs::rename(live, old, ec);
        if (ec) return false;
    }
    fs::rename(staging, live, ec);
    if (ec) {
        std::error_code ec2;
        fs::rename(old, live, ec2);   // best-effort restore
        return false;
    }
    fs::remove_all(old, ec);
    return true;
}

DownloadResult git_clone_one(const DownloadTask& task) {
    namespace fs = std::filesystem;

    DownloadResult result;
    result.name = task.name;

    std::error_code ec;
    fs::create_directories(task.destDir, ec);
    if (ec) {
        result.error = std::format("failed to create directory {}: {}",
                                   task.destDir.string(), ec.message());
        return result;
    }

    auto repoName = git_dest_repo_name_(task.url, task.name);
    auto destDir = task.destDir / repoName;
    result.localFile = destDir;

    // If already cloned, pull latest. Pull is single-URL by design — we
    // don't switch remotes here. Pull failure falls through to a STAGED
    // re-clone; the live tree stays untouched until a replacement is ready.
    const bool hadLive = fs::exists(destDir / ".git");
    if (hadLive) {
        log::debug("already cloned {}, pulling latest...", task.name);
        auto pull = compat::git::pull_ff_only(destDir);
        if (pull.rc == 0) {
            result.success = true;
            return result;
        }
        log::warn("pull failed for {}, re-cloning into staging...", task.name);
    }

    auto staging = task.destDir / (".staging-" + repoName);
    ec.clear();
    fs::remove_all(staging, ec);      // crashed-run leftovers

    auto urls = git_candidate_urls_(task);
    for (std::size_t i = 0; i < urls.size(); ++i) {
        const auto& url = urls[i];
        log::debug("cloning {} attempt {}/{}: {}",
                   task.name, i + 1, urls.size(), url);
        auto clone = compat::git::clone_shallow(url, staging, true);
        if (clone.rc == 0 && fs::exists(staging / ".git")) {
            if (i > 0)
                log::info("[mirror] git clone fallback succeeded via {}", url);
            if (atomic_swap_dir_(staging, destDir)) {
                result.success = true;
                return result;
            }
            log::warn("atomic swap failed for {}", task.name);
        }
        // Clean partial staging clone before next attempt.
        ec.clear();
        fs::remove_all(staging, ec);
    }

    if (hadLive) {
        // Every URL failed but a previous copy exists: keep serving it.
        log::warn("{}: refresh failed on all URLs; keeping the previous copy",
                  task.name);
        result.success = true;
        return result;
    }
    result.error = std::format("all git clone URLs failed for {}", task.name);
    return result;
}

DownloadResult download_one(const DownloadTask& task, std::function<void(double total, double now)> onProgress, luban::runtime::CancellationToken* cancel, const DownloadTestHooks_* testHooks, std::function<void(std::string_view)> onSource) {
    namespace fs = std::filesystem;

    DownloadResult result;
    result.name = task.name;

    // Ensure dest directory exists
    std::error_code ec;
    fs::create_directories(task.destDir, ec);
    if (ec) {
        result.error = std::format("failed to create directory {}: {}",
                                   task.destDir.string(), ec.message());
        return result;
    }

    // Git clone for .git URLs. The non-cancellable path delegates to
    // git_clone_one which already handles mirror fallback; the cancellable
    // path needs the same fallback wiring inline because it uses
    // spawn_command/wait_or_kill instead of blocking exec.
    if (is_git_url(task.url)) {
        if (cancel) {
            namespace fs = std::filesystem;
            auto repoName = git_dest_repo_name_(task.url, task.name);
            auto destDir = task.destDir / repoName;
            result.localFile = destDir;

            // Staged acquisition, mirroring git_clone_one: clone into a
            // sibling .staging dir, atomic-swap on success, and keep any
            // previous live copy when every URL fails (or on cancel).
            const bool hadLive = fs::exists(destDir / ".git");
            auto staging = task.destDir / (".staging-" + repoName);
            std::error_code ecs;
            fs::remove_all(staging, ecs);

            auto urls = git_candidate_urls_(task);
            std::string lastError;
            for (std::size_t i = 0; i < urls.size(); ++i) {
                const auto& url = urls[i];
                log::debug("cloning {} (cancellable) attempt {}/{}: {}",
                           task.name, i + 1, urls.size(), url);
                auto h = compat::git::spawn({
                    "clone", "--depth", "1", "--recursive", "--quiet",
                    url, staging.string()
                });
                if (h.pid <= 0) { lastError = "failed to spawn git"; continue; }
                auto [code, output] = luban::platform::wait_or_kill(
                    h, cancel, std::chrono::minutes{10});
                if (cancel->is_paused() || cancel->is_cancelled()) {
                    fs::remove_all(staging, ecs);
                    result.error = "cancelled";
                    return result;
                }
                if (code == 0 && fs::exists(staging / ".git")
                    && atomic_swap_dir_(staging, destDir)) {
                    if (i > 0)
                        log::info("[mirror] git clone fallback succeeded via {}", url);
                    result.success = true;
                    return result;
                }
                lastError = output;
                fs::remove_all(staging, ecs);
            }
            if (hadLive) {
                log::warn("{}: refresh failed on all URLs; keeping the previous copy",
                          task.name);
                result.success = true;
                return result;
            }
            result.error = lastError.empty()
                ? std::format("all git clone URLs failed for {}", task.name)
                : lastError;
            return result;
        }
        return git_clone_one(task);
    }

    log::debug("downloading {} from {}", task.name, task.url);

    // The archive's identity: the sha256 its recipe states, or -- for a
    // recipe that states none -- the one a bundle's manifest in an archive
    // directory records for this package's archive on this host.
    std::string want = archives::lower_hex(task.sha256);
    if (want.empty() && !task.package.empty()) {
        if (auto recorded = archives::recorded_sha256(task.package, task.version, task.host))
            want = *recorded;
    }

    // THE FILE IS NAMED BY WHAT IT HOLDS (D67, #769): `downloads/<sha256>/<name>`, or
    // `downloads/url-<hash of the URL>/<name>` when the identity is not known. Two archives of
    // one name (GitHub's tag archives of one release in several repositories) used to share
    // `<runtimedir>/<name>`: the later download replaced the earlier one between its check and
    // its package's extraction, which then unpacked the other package's files. A path names one
    // content now, so a file once verified is never replaced by another; the same URL with the
    // same bytes still finds its cache. The name keeps the URL's last segment (without a
    // query), which is what install_file() names and what tells the archive's format.
    std::string url = task.url;
    std::string filename;
    auto lastSlash = url.rfind('/');
    if (lastSlash != std::string::npos) {
        filename = url.substr(lastSlash + 1);
        auto q = filename.find('?');
        if (q != std::string::npos) filename = filename.substr(0, q);
    }
    if (filename.empty()) filename = task.name + ".download";
    const std::string key = !want.empty() ? want : "url-" + luban::sha256::hex(url).substr(0, 32);

    auto destFile = task.destDir / "downloads" / key / filename;
    {
        std::error_code dirEc;
        fs::create_directories(destFile.parent_path(), dirEc);
    }
    auto sidecarPath = destFile;
    sidecarPath += ".meta";
    result.localFile = destFile;

    auto lockPath = destFile;
    lockPath += ".lock";
    luban::platform::FileLock cacheLock;
    std::string lockError;
    auto cancelled = [cancel] {
        return cancel && (cancel->is_paused() || cancel->is_cancelled());
    };
    if (!cacheLock.acquire(
            lockPath, std::chrono::minutes{10}, cancelled, lockError)) {
        result.error = std::move(lockError);
        return result;
    }
    if (!recover_download_transaction_(destFile, lockError)) {
        result.error = std::move(lockError);
        return result;
    }

    const auto offline = archives::offline_reason();

    // ── The previous layout: `<runtimedir>/<name>` (before D67) ──
    // A file there whose bytes are this archive's is taken into its place by content (linked,
    // copied where a link cannot be made), so a home's cache and an archive placed there by hand
    // still serve offline. Only by its sha256: by name alone it may be another package's.
    if (!want.empty() && !fs::exists(destFile)) {
        std::error_code lec;
        const auto legacy = task.destDir / filename;
        if (fs::is_regular_file(legacy, lec)) {
            if (auto digest = luban::sha256::hex_file(legacy); digest && *digest == want) {
                fs::create_hard_link(legacy, destFile, lec);
                if (lec) (void)mcpplibs::os::fs::copy_file(legacy, destFile);
            }
        }
    }

    // ── Cache hit path 1: sha256 verified (cheapest, most reliable) ──
    // If the identity is known and the on-disk file matches, we're
    // byte-identical to upstream — skip download outright. The download
    // cache is the first of the sources.
    if (fs::exists(destFile) && !want.empty()) {
        // In-process hash — `sha256sum` is a coreutils tool absent on
        // stock macOS, where shelling out made every pinned download
        // "mismatch" (see luban.sha.sha256 header).
        auto digest = luban::sha256::hex_file(destFile);
        if (digest && *digest == want) {
            log::debug("already downloaded (sha256): {}", destFile.string());
            // Known through a bundle only: the sidecar is what serves it
            // when that bundle is gone (path 2).
            std::error_code sec;
            if (task.sha256.empty() && !task.cacheIdentity.empty() && !fs::exists(sidecarPath, sec))
                write_meta_sidecar_(sidecarPath, {}, static_cast<std::int64_t>(fs::file_size(destFile, sec)),
                                    task.cacheIdentity, task.url);
            result.success = true;
            return result;
        }
        // sha mismatch: stale/corrupt cache. Remove before falling through
        // so the next download_to_file starts from a clean slate (defends
        // against a future tinyhttps that might enable Range/resume).
        // Keep the previous file until a verified replacement is ready.
    }

    // ── The archive directories, by content ──
    // A file there is placed beside the cache entry (place_verified_),
    // verified, and committed as a download would be; the install then
    // proceeds as from the network. A candidate whose bytes no longer match
    // (changed with its size and mtime kept) is forgotten and the next one is
    // asked.
    for (int attempt = 0; !want.empty() && attempt < 3; ++attempt) {
        auto hit = archives::find(want);
        if (!hit) break;
        auto placed = place_verified_(hit->file, destFile, want);
        if (!placed && placed.error().mismatch) {
            archives::forget(hit->file);
            continue;
        }
        if (!placed) {
            log::warn("{}: {} could not be taken from {}: {}", task.name, hit->file.string(),
                      hit->directory.string(), placed.error().error);
            break;
        }
        log::debug("[archives] {} from {}", task.name, hit->file.string());
        std::error_code sec;
        const auto size = fs::file_size(destFile, sec);
        if (onProgress) onProgress(static_cast<double>(size), static_cast<double>(size));
        // A recipe that states no sha256 is served from the cache later only
        // through its sidecar (path 2): without one, a run without this
        // directory would download it again, or offline find nothing.
        if (task.sha256.empty() && !sec && !task.cacheIdentity.empty())
            write_meta_sidecar_(sidecarPath, {}, static_cast<std::int64_t>(size), task.cacheIdentity, task.url);
        result.success = true;
        return result;
    }

    // ── Cache hit path 2: HEAD-based freshness (when sha256 is unset) ──
    // Trade a tiny HEAD round-trip for not re-downloading toolchain-sized
    // payloads on every `xlings install`. We only consult this when the
    // archive's identity is unknown -- otherwise path 1 already decided.
    luban::http::RemoteFileMeta probedMeta;
    bool probedMetaValid = false;
    if (fs::exists(destFile) && want.empty()) {
        // Offline the probe is not made: its failure is the answer, and the
        // transaction-committed cache below is what may still serve.
        if (offline.empty()) probedMeta = query_remote_meta_(task.url, testHooks);
        else probedMeta = luban::http::RemoteFileMeta{.ok = false, .error = offline};
        probedMetaValid = true;

        if (probedMeta.ok) {
            std::error_code sec;
            auto localSize = static_cast<std::int64_t>(fs::file_size(destFile, sec));
            auto admission = decide_cache_admission_({
                .localSize = sec ? -1 : localSize,
                .headSucceeded = true,
                .remoteSize = probedMeta.contentLength,
                .remoteLastModified = probedMeta.lastModified,
                .remoteEtag = probedMeta.etag,
                .sidecar = read_meta_sidecar_(sidecarPath),
                .expectedCacheIdentity = task.cacheIdentity,
            });
            if (admission == CacheAdmission_::Hit) {
                log::debug("already downloaded (HEAD cache hit, size={}): {}",
                           localSize, destFile.string());
                result.success = true;
                return result;
            }
            // Stale: retain the previous committed pair until the replacement
            // has transferred and passed all acceptance checks.
        } else {
            std::error_code sec;
            auto localSize = static_cast<std::int64_t>(fs::file_size(destFile, sec));
            auto admission = decide_cache_admission_({
                .localSize = sec ? -1 : localSize,
                .headSucceeded = false,
                .sidecar = read_meta_sidecar_(sidecarPath),
                .expectedCacheIdentity = task.cacheIdentity,
            });
            if (admission == CacheAdmission_::OfflineUnverifiedHit) {
                log::warn("HEAD probe failed for {} ({}); using transaction-committed "
                          "cache without cryptographic verification: {}",
                          task.url,
                          probedMeta.error.empty() ? "unknown" : probedMeta.error,
                          destFile.string());
                result.success = true;
                return result;
            }
        }
    }

    // No source so far had it, and the network is not one: said for every
    // such archive together, by the caller (archives::report_unavailable).
    if (!offline.empty()) {
        result.error = std::format("in no archive source, and the network is not used ({})", offline);
        result.errorCode = "E_NETWORK";
        result.unavailable = true;
        return result;
    }

    // Nothing to verify a server against: no mirror and no retry changes that (xlings#780).
    if (task.url.starts_with("https://")) {
        if (auto why = trust::missing(); !why.empty()) {
            result.error = std::move(why);
            result.errorCode = "E_NETWORK";
            return result;
        }
    }

    // Build ordered list of URLs to try:
    //   1. primary URL (as-is)
    //   2. package-author-declared fallback URLs (already mirror-selected
    //      by upstream resolver)
    //   3. github mirror fallbacks (only appended if URL is github.com/
    //      raw.githubusercontent.com/etc and mirror mode != Off)
    std::vector<std::string> urls;
    urls.push_back(url);
    for (auto& fb : task.fallbackUrls) urls.push_back(fb);

    auto mirrored = mirror::expand(url);
    for (auto& u : mirrored) {
        if (std::ranges::find(urls, u) == urls.end())
            urls.push_back(std::move(u));
    }

    // Adaptive ordering (0.4.49): probe candidate hosts' connect latency
    // (memoized per process) and order accordingly. With a declared sha256
    // the bytes are pinned, so faster mirrors may be tried before the
    // original URL; without one the author-declared URL stays first unless
    // its host is unreachable/penalized. See
    // .agents/docs/2026-06-04-github-asset-adaptive-mirror.md.
    urls = mirror::adaptive::reorder(std::move(urls), !want.empty());

    // Which sources are in play, in the order they will be tried. When a
    // download is slow or 404s, the first question is always "where is it
    // even pulling from, and what else could it have used" -- and until now
    // nothing answered it, so a CN outage looked like a dead package rather
    // than a mirror with a gap.
    if (urls.size() > 1) {
        // Newline-separated, NOT hand-indented. The log layer now aligns
        // continuation lines under the message itself (log.cpp's emit_line_),
        // so the four spaces this used to add produced a second indent on top
        // of that one. One place decides what a wrapped log line looks like.
        std::string candidates;
        for (const auto& u : urls) {
            if (!candidates.empty()) candidates += '\n';
            candidates += u;
        }
        log::debug("[download] {} candidates ({}):\n{}",
                   task.name, urls.size(), candidates);
    }
    const std::string primaryUrl = urls.front();

    auto stagingFile = unique_sibling_path_(destFile, "part");
    luban::http::DownloadFileResult transferResult;

    // Use in-process tinyhttps for all downloads (streaming progress).
    // When a CancellationToken is available, wire isCancelled so ESC aborts.
    {
        luban::http::DownloadOptions opts;
        opts.destFile = stagingFile;
        opts.urls = std::move(urls);
        opts.retryCount = 3;
        opts.connectTimeoutSec = 30;
        opts.maxTimeSec = 600;
        state_download_bounds(opts);
        opts.onProgress = onProgress;
        opts.onUrlAttempt = onSource;
        if (testHooks) opts.transferOverride = testHooks->transferOverride;
        if (cancel) {
            opts.isCancelled = [cancel] { return cancel->is_paused() || cancel->is_cancelled(); };
        }
        opts.loopbackHttp = [&opts](const std::string& url, const fs::path& destination) {
            namespace http = luban::platform::loopback_http;
            auto wire = http::download(url, destination, std::chrono::seconds(opts.maxTimeSec),
                                       opts.onProgress, opts.isCancelled);
            luban::http::FailureKind kind = luban::http::FailureKind::None;
            switch (wire.failure) {
                case http::Failure::None: break;
                case http::Failure::Source: kind = luban::http::FailureKind::Source; break;
                case http::Failure::Transfer: kind = luban::http::FailureKind::Transfer; break;
                case http::Failure::Local: kind = luban::http::FailureKind::Local; break;
                case http::Failure::Cancelled: kind = luban::http::FailureKind::Cancelled; break;
            }
            return luban::http::DownloadFileResult{
                .success = wire.success, .error = std::move(wire.error), .bytesWritten = wire.written,
                .expectedBytes = wire.expected, .finalUrl = url, .failure = kind};
        };
        // A stalled host is throttled for us right now, and a host that
        // served bytes failing the integrity check is worse — demote both
        // for the rest of the session so later downloads skip them.
        opts.onUrlAttemptFailed = [](const std::string& u, const std::string& err) {
            if (err.rfind("stalled:", 0) == 0
                || err.rfind("sha256 mismatch", 0) == 0)
                mirror::adaptive::penalize_host(u);
        };
        // Per-candidate integrity acceptance: verify INSIDE the URL loop
        // so a mirror that wins the latency race but serves corrupted
        // bytes is rejected and the next candidate (ultimately the
        // author URL) is tried — previously a single mismatch failed the
        // whole download with the remaining candidates untried.
        // The identity a bundle recorded binds a network download too.
        if (!want.empty()) {
            opts.onVerify = [stagingFile, want, &task](const std::string& u)
                -> std::string {
                auto digest = luban::sha256::hex_file(stagingFile);
                if (digest && *digest == want) return {};
                return std::format(
                    "sha256 mismatch for {} (source {}): got {}, want {}",
                    task.name, u, digest ? *digest : "<unreadable>", want);
            };
        }

        transferResult = luban::http::download_file(opts);
        if (!transferResult.success) {
            fs::remove(stagingFile, ec);
            result.error = transferResult.error;
            // The same wire code an extraction that could not write carries
            // (#376): what the user does next is free space, not retry.
            if (transferResult.failure == luban::http::FailureKind::Local) {
                result.errorCode = "E_DISK_FULL";
                result.hint = std::format(
                    "free space under {} (or check its permissions), then retry",
                    task.destDir.string());
            }
            return result;
        }
        // Say so when the bytes did not come from where the plan said they
        // would. A fallback that works silently is indistinguishable from a
        // primary that works, right up until the day the fallback is the only
        // thing holding the install together and nobody knew.
        if (!transferResult.sourceUrl.empty()
            && transferResult.sourceUrl != primaryUrl) {
            // In -v: the default output is the conclusion (design 2026-10-21 §3.5).
            log::debug("[mirror] {} served by {}", task.name,
                       transferResult.sourceUrl);
        }
    }

    // Size sanity check for archives without sha256. When a recipe
    // omits sha256 we have no way to cross-check content authenticity,
    // so a CDN serving 200 OK + a tiny error stub (e.g., gitcode's
    // 9-byte "Not Found" body for missing release artifacts) would
    // otherwise propagate to extract and fail there. Reject early so
    // the error message points at the actual problem instead of a
    // misleading libarchive "unrecognized format". Skip when sha256
    // is declared — that's a stronger check than size alone.
    if (want.empty() && looks_like_archive_filename_(destFile)) {
        auto sz = fs::file_size(stagingFile, ec);
        if (!ec && sz < kMinPlausibleArchiveBytes_) {
            result.error = std::format(
                "{}: downloaded payload is only {} bytes — likely an "
                "error stub returned as 200 OK (no sha256 declared to "
                "cross-check). URL: {}",
                task.name, sz, task.url);
            fs::remove(stagingFile, ec);
            return result;
        }
    }

    // Final SHA256 re-check (defense in depth — the per-candidate
    // onVerify above already gated acceptance; in-process hash, no
    // dependency on a host `sha256sum` binary, which stock macOS lacks).
    if (!want.empty()) {
        auto digest = luban::sha256::hex_file(stagingFile);
        if (!digest || *digest != want) {
            result.error = std::format("SHA256 mismatch for {}", task.name);
            fs::remove(stagingFile, ec);
            return result;
        }
    }

    std::string commitError;
    if (!commit_staging_file_(stagingFile, destFile, commitError)) {
        fs::remove(stagingFile, ec);
        result.error = std::move(commitError);
        return result;
    }

    if (task.sha256.empty()) {
        // No sha256 declared: persist server-reported Last-Modified / ETag
        // alongside the payload so the next install can use a HEAD probe
        // to decide cache freshness instead of re-downloading.
        luban::http::RemoteFileMeta committedMeta {
            .ok = transferResult.success,
            .contentLength = transferResult.expectedBytes.value_or(-1),
            .lastModified = transferResult.lastModified,
            .etag = transferResult.etag,
        };
        if (committedMeta.lastModified.empty() && committedMeta.etag.empty()
                && !transferResult.expectedBytes && !probedMetaValid) {
            probedMeta = query_remote_meta_(task.url, testHooks);
            probedMetaValid = true;
        }
        if (committedMeta.lastModified.empty() && committedMeta.etag.empty()
                && !transferResult.expectedBytes && probedMetaValid) {
            committedMeta = probedMeta;
        }
        std::error_code sizeEc;
        auto committedSize = static_cast<std::int64_t>(fs::file_size(destFile, sizeEc));
        if (!sizeEc && !task.cacheIdentity.empty()) {
            write_meta_sidecar_(
                sidecarPath, committedMeta, committedSize,
                task.cacheIdentity,
                transferResult.finalUrl.empty()
                    ? task.url : transferResult.finalUrl);
        }
    }

    result.success = true;
    return result;
}

void state_download_bounds(luban::http::DownloadOptions& opts) {
    if (auto v = utils::env_value("XLINGS_DOWNLOAD_CONNECT_TIMEOUT"); v && !v->empty())
        opts.connectTimeoutSec = luban::http::bounded_timeout_seconds(opts.connectTimeoutSec, *v);
    if (auto v = utils::env_value("XLINGS_DOWNLOAD_IDLE_TIMEOUT"); v && !v->empty())
        opts.idleTimeoutSec = luban::http::bounded_timeout_seconds(opts.maxTimeSec, *v);
    if (auto v = utils::env_value("XLINGS_DOWNLOAD_LOW_SPEED"); v && !v->empty()) {
        if (*v == "off" || *v == "0") {
            opts.lowSpeedLimitBytes = 0;
            opts.lowSpeedTimeSec = 0;
        } else if (const auto colon = v->find(':'); colon != std::string::npos) {
            int bytes = 0, seconds = 0;
            const auto* text = v->data();
            const auto [a, ea] = std::from_chars(text, text + colon, bytes);
            const auto [b, eb] = std::from_chars(text + colon + 1, text + v->size(), seconds);
            if (ea == std::errc{} && eb == std::errc{} && a == text + colon && b == text + v->size()
                && bytes >= 0 && seconds >= 0) {
                opts.lowSpeedLimitBytes = bytes;
                opts.lowSpeedTimeSec = seconds;
            }
        }
    }
    if (auto v = utils::env_value("XLINGS_DOWNLOAD_SPACE_CHECK"); v && (*v == "off" || *v == "0"))
        opts.spaceCheck = false;
}

std::vector<DownloadResult>
download_all(std::span<const DownloadTask> tasks, const DownloaderConfig& config, DownloadProgressSink onProgressState, std::function<void(std::string_view name, float progress)> onProgress, luban::runtime::CancellationToken* cancel) {

    if (tasks.empty()) return {};

    luban::http::global_init();

    std::vector<DownloadResult> results(tasks.size());
    std::mutex mutex;
    std::condition_variable cv;
    int activeCount = 0;
    int maxConcur = std::max(1, config.maxConcurrency);

    // Shared progress state for TUI
    std::vector<TaskProgress> progState(tasks.size());
    for (std::size_t i = 0; i < tasks.size(); ++i)
        progState[i].name = tasks[i].name;

    std::atomic<bool> allDone { false };
    std::atomic<bool> sizesReady { false };

    // A byte-count floor for the name column. The renderer re-measures it in
    // display columns and fits it to the terminal — measuring here would
    // mean pulling the UI's width table into core.
    std::size_t nameWidth = 20;
    for (auto& t : tasks) {
        if (t.name.size() > nameWidth) nameWidth = t.name.size();
    }
    nameWidth += 2; // padding

    // Sizes come from the transfers themselves. Background HEAD requests
    // duplicated traffic even for verified cache hits, and their joins could
    // hold a completed download batch behind a stalled metadata request.
    auto update_sizes_ready = [&] {
        sizesReady.store(std::ranges::all_of(progState, [](const auto& p) {
            return p.totalBytes > 0 || p.finished;
        }));
    };

    // Progress thread: sends the batch's state to the sink (protocol 1.3).
    //
    // A fixed cadence, whatever stdout is. Whether a frame is drawn in place,
    // appended, or reduced to a line per item is the renderer's decision; this
    // thread used to make it, and to hide the cursor, which is how a producer
    // came to carry a renderer's state. Unchanged state is not sent again, and
    // the final state always reaches the sink, once.
    auto startTime = std::chrono::steady_clock::now();

    std::jthread tuiThread([&](std::stop_token stoken) {
        if (!onProgressState) return;

        const auto still_running = [&] {
            return !stoken.stop_requested() && !allDone.load()
                && !(cancel && (cancel->is_paused() || cancel->is_cancelled()));
        };
        auto snapshot_key = [&] {
            // What a consumer can see change: bytes and the three flags.
            std::string key;
            for (auto const& p : progState)
                key += std::format("{}:{}:{}{}{};", p.totalBytes, p.downloadedBytes,
                                   p.started ? 1 : 0, p.finished ? 1 : 0,
                                   p.success ? 1 : 0) + std::format("{}:{};", p.sourceHost, p.sourceAttempt);
            return key + (sizesReady.load() ? "r" : "");
        };
        std::string lastKey;

        while (still_running()) {
            for (auto waited = std::chrono::milliseconds(0);
                 waited < kProgressInterval && still_running();
                 waited += std::chrono::milliseconds(25)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            if (!still_running()) break;

            auto elapsed = std::chrono::steady_clock::now() - startTime;
            auto elapsedSec = std::chrono::duration<double>(elapsed).count();
            std::lock_guard lock(mutex);
            auto key = snapshot_key();
            if (key == lastKey) continue;
            lastKey = std::move(key);
            onProgressState(progState, nameWidth, elapsedSec, sizesReady.load());
        }

        // The final state reaches the sink, once: it is how a renderer knows
        // the batch ended. A tick in the loop may already have sent it (every
        // task finished before allDone was set); sent again, a renderer that
        // had closed the stream on it opened a new one and printed each
        // download's start and finish lines twice.
        {
            auto elapsed = std::chrono::steady_clock::now() - startTime;
            auto elapsedSec = std::chrono::duration<double>(elapsed).count();
            std::lock_guard lock(mutex);
            if (snapshot_key() != lastKey)
                onProgressState(progState, nameWidth, elapsedSec, sizesReady.load());
        }
    });

    std::vector<std::jthread> threads;
    threads.reserve(tasks.size());

    for (std::size_t i = 0; i < tasks.size(); ++i) {
        threads.emplace_back([&, i]() {
            // Wait for concurrency slot
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] {
                    return activeCount < maxConcur || (cancel && (cancel->is_paused() || cancel->is_cancelled()));
                });
                if (cancel && (cancel->is_paused() || cancel->is_cancelled())) {
                    std::lock_guard lk(mutex);
                    results[i].name = tasks[i].name;
                    results[i].error = "cancelled";
                    progState[i].finished = true;
                    cv.notify_one();
                    return;
                }
                ++activeCount;
                progState[i].started = true;
            }

            if (onProgress) {
                onProgress(tasks[i].name, 0.0f);
            }

            // Per-task progress callback updates shared state
            auto taskProgress = [&](double total, double now) {
                std::lock_guard lock(mutex);
                progState[i].totalBytes = total;
                progState[i].downloadedBytes = now;
                update_sizes_ready();
            };

            auto source = [&](std::string_view url) {
                auto host = url.substr(url.find("://") == std::string_view::npos ? 0 : url.find("://") + 3);
                host = host.substr(0, host.find_first_of("/?#"));
                if (auto at = host.rfind('@'); at != std::string_view::npos) host.remove_prefix(at + 1);
                std::lock_guard lock(mutex);
                progState[i].sourceHost = std::string(host);
                ++progState[i].sourceAttempt;
                progState[i].downloadedBytes = 0;
            };
            auto result = download_one(tasks[i], taskProgress, cancel, nullptr, source);

            {
                std::lock_guard lock(mutex);
                progState[i].finished = true;
                progState[i].success = result.success;
                update_sizes_ready();
                results[i] = std::move(result);
                --activeCount;
            }

            if (onProgress) {
                onProgress(tasks[i].name, results[i].success ? 1.0f : -1.0f);
            }

            cv.notify_one();
        });
    }

    // jthread destructor joins automatically
    threads.clear();
    allDone.store(true);

    // Stop TUI thread
    tuiThread.request_stop();
    tuiThread.join();

    luban::http::global_cleanup();
    return results;
}

}
