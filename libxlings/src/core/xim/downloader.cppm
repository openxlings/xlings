export module xlings.core.xim.downloader;

import std;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.log;
import xlings.core.config;
import luban.http;
import luban.runtime.cancellation;
import xlings.core.mirror;
// Re-export extract_archive so existing importers (installer) keep working.
export import xlings.core.xim.extract;

export namespace xlings::xim {

// Check if a URL is a git repository URL
bool is_git_url(const std::string& url);

// Filename-based archive sniff for the post-download sanity check
// below. Kept here (not shared with installer.cppm::is_archive_) so this
// module stays self-contained — the two predicates can diverge if a
// downloader-specific format ever needs filtering.
bool looks_like_archive_filename_(const std::filesystem::path& path);

// Lower bound for what we accept as a real archive payload when there's
// no sha256 to cross-check. Any compressed archive's own format header
// (gzip 10B, xz 12B, zip 22B EOCD, tar 512B block) plus realistic
// content already pushes past 256B; 1 KiB gives us headroom without
// risking false rejection of intentionally-tiny xpkg stub archives.
//
// The motivating failure: gitcode's file-cdn returns 200 OK + a 9-byte
// "Not Found" body (with valid Content-Type / ETag / Content-Disposition
// headers!) for missing release artifacts, and caches that response
// with TTL=1y. Without this check, libarchive eventually fails the
// extract phase but cmd_install historically swallowed the failure as
// exitCode=0. See .agents/docs/2026-05-22-cmd-install-silent-failure-analysis.md
constexpr std::uintmax_t kMinPlausibleArchiveBytes_ = 1024;


// ── Sidecar (.meta) helpers for HEAD-based cache freshness ────────────
//
// When a package recipe omits sha256 (~8% of pkgindex entries declare a
// URL but no checksum), we can't verify a cached file by hash. Instead
// we save the server-reported Last-Modified / ETag next to the file in
// a tiny <name>.meta sidecar and use it on the next install to decide
// whether to reuse the cached payload.
//
// Format: one "key: value" per line, only `last-modified` and `etag`
// recognized. Anything else is ignored. Missing sidecar = no metadata.
struct MetaSidecar_ {
    int format { 1 };
    bool complete { false };
    std::int64_t size { -1 };
    std::string sourceUrl;
    std::string cacheIdentity;
    std::string lastModified;
    std::string etag;
};

std::filesystem::path unique_sibling_path_(
        const std::filesystem::path& base,
        std::string_view marker);

bool commit_staging_file_(const std::filesystem::path& staging,
                          const std::filesystem::path& destination,
                          std::string& error,
                          bool failAfterBackupForTest = false);

// `from`'s bytes at `destination`: the file a symlink names, hard-linked only
// when this process's owner owns it and is not elevated, copied otherwise;
// verified against `sha256`, then committed. How an archive directory's file
// enters the cache and a cache file enters a bundle.
struct PlaceFailure_ {
    bool mismatch { false };   // the bytes are not the archive's
    std::string error;
};
std::expected<void, PlaceFailure_> place_verified_(const std::filesystem::path& from,
                                                   const std::filesystem::path& destination,
                                                   std::string_view sha256);

bool recover_download_transaction_(
        const std::filesystem::path& destination,
        std::string& error);

std::optional<MetaSidecar_> read_meta_sidecar_(const std::filesystem::path& p);

bool write_meta_sidecar_(const std::filesystem::path& p,
                         const luban::http::RemoteFileMeta& meta,
                         std::int64_t size,
                         std::string_view cacheIdentity,
                         std::string_view sourceUrl);

enum class CacheAdmission_ {
    Hit,
    OfflineUnverifiedHit,
    Redownload,
};

struct CacheAdmissionInput_ {
    std::int64_t localSize { -1 };
    bool headSucceeded { false };
    std::int64_t remoteSize { -1 };
    std::string remoteLastModified;
    std::string remoteEtag;
    std::optional<MetaSidecar_> sidecar;
    std::string expectedCacheIdentity;
};

CacheAdmission_ decide_cache_admission_(const CacheAdmissionInput_& input);

struct DownloadTestHooks_ {
    std::function<luban::http::DownloadFileResult(
        const std::string&, const std::filesystem::path&)> transferOverride;
    std::function<luban::http::RemoteFileMeta(const std::string&)> queryRemoteMeta;
};

luban::http::RemoteFileMeta query_remote_meta_(
        const std::string& url,
        const DownloadTestHooks_* hooks);

// Derive the destination directory name from a git URL, e.g.
// "https://github.com/user/repo.git" -> "repo" (or task.name fallback).
std::string git_dest_repo_name_(const std::string& url, const std::string& fallback);

// Build the ordered list of git clone URLs to try: primary + author-
// declared fallbacks + mirror expansions. Mirror::expand handles the
// Mode::Off / non-GitHub passthrough cases internally.
std::vector<std::string> git_candidate_urls_(const DownloadTask& task);

// Atomically replace `live` with `staging`: live -> live.old,
// staging -> live, drop live.old. Any failure restores/keeps the previous
// live tree — a consumer never observes an absent or half-written dir.
// (Root fix for "pkgs/ directory not found in <index>": the old flow
// removed the live clone BEFORE acquiring its replacement, so a failed or
// interrupted re-clone left nothing behind and the error surfaced much
// later at catalog build.)
bool atomic_swap_dir_(const std::filesystem::path& staging,
                      const std::filesystem::path& live);

// Clone a git repository, trying the primary URL then mirror fallbacks.
// Acquisition is STAGED: clones land in a sibling .staging dir and are
// atomically swapped into place only once complete — the live tree is
// never removed first. When a previous copy exists and every URL fails,
// the previous copy is kept (stale-but-consistent beats absent) with a
// loud warning at fetch time.
DownloadResult git_clone_one(const DownloadTask& task,
                             std::function<void(double total, double now)> onProgress = nullptr,
                             luban::runtime::CancellationToken* cancel = nullptr);

// One archive, or a repository for a `.git` URL, with its progress as it goes.
DownloadResult download_one(const DownloadTask& task,
                            std::function<void(double total, double now)> onProgress = nullptr,
                            luban::runtime::CancellationToken* cancel = nullptr,
                            const DownloadTestHooks_* testHooks = nullptr,
                            std::function<void(std::string_view)> onSource = {});

// Per-task progress state, shared between download threads and the TUI refresh thread
struct TaskProgress {
    std::string name;
    double totalBytes { 0.0 };
    double downloadedBytes { 0.0 };
    bool started  { false };
    bool finished { false };
    bool success  { false };
    std::string sourceHost;
    int sourceAttempt = 0;
    bool cached { false };   // the file was here: nothing of it was fetched
};

// Where the state of a batch of downloads is sent (protocol 1.3).
//
// DATA, NOT A FRAME. The sink receives the per-task state and nothing about how
// it was last drawn: whether a terminal is rewritten in place, how many lines
// the previous frame took and how often a frame is drawn are the renderer's
// decisions, kept by the renderer per stream. A producer that computed them
// (the `prevLines` of protocol 1.2) put a renderer's state on the wire, and the
// one producer that did not compute it -- the index download -- printed a new
// frame for every received chunk.
//
// Called from the refresh thread, under the downloader's mutex, at most once
// per `kProgressInterval` while the state changes, and once more when every task
// has finished.
using DownloadProgressSink = std::function<void(
    std::span<const TaskProgress> state,
    std::size_t nameWidth,
    double elapsedSec,
    bool sizesReady)>;

// THE PRODUCER BOUNDS WHAT IT SENDS; THE RENDERER DECIDES WHAT IT DRAWS.
//
// A download reports progress for every chunk it receives, and on the NDJSON
// interface each report is a line every consumer parses in full. So a producer
// sends at most one `download_progress` event per interval and stream, and
// always the final one. This bounds the data on the wire; it carries no
// rendering state, and a renderer is free to draw less often still.
inline constexpr std::chrono::milliseconds kProgressInterval{100};

class ProgressCoalescer {
public:
    // Whether an event observed at `now` is sent. The first event is sent, then
    // at most one per `kProgressInterval`; a final event is always sent, once.
    // After the final one nothing more is sent: a stream has one end.
    bool admit(bool final,
               std::chrono::steady_clock::time_point now =
                   std::chrono::steady_clock::now()) {
        if (finalSent_) return false;
        if (final) {
            finalSent_ = true;
            last_ = now;
            return true;
        }
        if (last_ && now - *last_ < kProgressInterval) return false;
        last_ = now;
        return true;
    }

private:
    std::optional<std::chrono::steady_clock::time_point> last_;
    bool finalSent_ = false;
};

// A download's bounds as the program that runs xlings stated them (mcpp#1115 W4): the
// connection's (XLINGS_DOWNLOAD_CONNECT_TIMEOUT, lowering 30 s), a source's without a byte before
// the next is tried (XLINGS_DOWNLOAD_IDLE_TIMEOUT), the stall watchdog's
// (XLINGS_DOWNLOAD_LOW_SPEED, `off` or `<bytes>:<seconds>`) and the free-space check
// (XLINGS_DOWNLOAD_SPACE_CHECK, `off`). Read through the core's view of the environment, which in a
// program that holds the home as a library is the call's stated variables over the process's own.
void state_download_bounds(luban::http::DownloadOptions& opts);
// A source on the loopback is asked through the platform's own transport: the TLS client refuses plain HTTP, and a
// server of this machine serves packages and indexes over it. `opts` outlives the download it is given to.
void take_loopback(luban::http::DownloadOptions& opts);

// Download all tasks with limited concurrency, real-time per-task progress
std::vector<DownloadResult>
download_all(std::span<const DownloadTask> tasks,
             const DownloaderConfig& config,
             DownloadProgressSink onProgressState,
             std::function<void(std::string_view name, float progress)> onProgress,
             luban::runtime::CancellationToken* cancel = nullptr,
             // Of each file as it comes, on the thread that fetched it: no other download waits for it.
             std::function<void(std::size_t task, const DownloadResult&)> onFetched = {});

// extract_archive lives in xlings.core.xim.extract (libarchive-backed).
// Re-exported above so existing importers keep working without changes.

} // namespace xlings::xim
