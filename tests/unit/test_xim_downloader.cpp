// tests/unit/test_xim_downloader.cpp — the downloader, its file lock, and resource resolution.
//
// Split out of the former single 12.7k-line test_main.cpp. Section order
// and contents are unchanged; only the file boundary is new.



import std;
import xlings.i18n;
import xlings.core.log;
import xlings.core.utils;
import xlings.ui;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.index;
import xlings.core.xim.catalog;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.installer;
import xlings.core.xim.commands;
import xlings.core.xim.repo;
import xlings.core.xim.extract;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;
import xlings.core.xvm.removal;
import xlings.core.xvm.registration;
import xlings.core.xvm.errors;
import xlings.core.xvm.inspect;
import xlings.core.xvm.lock;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.shim;
import xlings.core.xvm.commands;
import xlings.compat;
import xlings.core.config;
import xlings.core.home_config;
import luban.platform;
import nlohmann.json;
import xlings.core.xself;
import xlings.core.profile;
import xlings.subos.gpu;
import xlings.core.xim.downloader;
import xlings.runtime;
import luban.runtime.cancellation;
import xlings.capabilities;
import luban.http;
import luban.sha.sha256;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import mcpplibs.cmdline;

import mcpplibs.os;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace cap = luban::testkit::cap;
namespace {

struct ScopedEnvVar {
    std::string name;
    bool had_prev{false};
    std::string prev_value;

    ScopedEnvVar(std::string_view key, std::string_view value) : name(key) {
        if (auto* prev = std::getenv(name.c_str())) {
            had_prev = true;
            prev_value = prev;
        }
        set(value);
    }

    ~ScopedEnvVar() {
        if (had_prev) set(prev_value);
        else set("");
    }

    void set(std::string_view value) {
        luban::platform::set_env_variable(name, std::string(value));
    }
};

std::optional<std::filesystem::path> find_pkgindex_repo() {
    namespace fs = std::filesystem;

    if (auto env = std::getenv("XIM_PKGINDEX_DIR")) {
        fs::path path(env);
        if (fs::exists(path / "pkgs")) return path;
    }

    const std::vector<fs::path> candidates = {
        fs::current_path() / "tests/fixtures/xim-pkgindex",
        fs::current_path() / "../xim-pkgindex",
        fs::current_path() / "../d2learn/xim-pkgindex",
        fs::current_path() / "../../xim-pkgindex",
        fs::current_path() / "../../d2learn/xim-pkgindex",
    };

    for (auto& path : candidates) {
        std::error_code ec;
        if (fs::exists(path / "pkgs", ec)) return fs::weakly_canonical(path, ec);
    }

    return std::nullopt;
}

std::optional<std::filesystem::path> find_fixture_repo(std::string_view name) {
    namespace fs = std::filesystem;

    const std::vector<fs::path> candidates = {
        fs::current_path() / "tests/fixtures" / name,
        fs::current_path() / "../../tests/fixtures" / name,
    };
    for (auto& path : candidates) {
        std::error_code ec;
        if (fs::exists(path / "pkgs", ec)) {
            return fs::weakly_canonical(path, ec);
        }
    }
    return std::nullopt;
}

}  // namespace

// ============================================================
// xim downloader tests
// ============================================================
// THE BOUNDS A PROGRAM STATED REACH THE TRANSFER (mcpp#1115 W4). mcpp states a source's connect
// and idle bounds and turns the slow-speed watchdog off for its installs; the transfer read them
// from the process environment, where a program holding the home as a library never puts them,
// so a source that sent nothing outlived mcpp's own watchdog and the mirror was never tried.
UTest XimDownloaderTest__StatedBoundsReachTheTransfer{"XimDownloaderTest.StatedBoundsReachTheTransfer", [] {
    const std::vector<std::pair<std::string, std::string>> stated{
        {"XLINGS_DOWNLOAD_CONNECT_TIMEOUT", "8"}, {"XLINGS_DOWNLOAD_IDLE_TIMEOUT", "30"},
        {"XLINGS_DOWNLOAD_LOW_SPEED", "off"}, {"XLINGS_DOWNLOAD_SPACE_CHECK", "off"}};
    for (const auto& [name, value] : stated) xlings::utils::set_env(name, value);
    luban::http::DownloadOptions opts;
    opts.connectTimeoutSec = 30;
    opts.maxTimeSec = 600;
    xlings::xim::state_download_bounds(opts);
    for (const auto& [name, value] : stated) xlings::utils::unset_env(name);
    expect(eq(opts.connectTimeoutSec, 8)) << "the connection's bound";
    expect(eq(opts.idleTimeoutSec, 30)) << "a source's bound without a byte";
    expect(eq(opts.lowSpeedLimitBytes, 0) && eq(opts.lowSpeedTimeSec, 0)) << "the watchdog turned off";
    expect(!opts.spaceCheck) << "the free-space check turned off";

    xlings::utils::set_env("XLINGS_DOWNLOAD_LOW_SPEED", "2048:20");
    xlings::utils::set_env("XLINGS_DOWNLOAD_CONNECT_TIMEOUT", "90");
    luban::http::DownloadOptions other;
    other.connectTimeoutSec = 30;
    xlings::xim::state_download_bounds(other);
    xlings::utils::unset_env("XLINGS_DOWNLOAD_LOW_SPEED");
    xlings::utils::unset_env("XLINGS_DOWNLOAD_CONNECT_TIMEOUT");
    expect(eq(other.lowSpeedLimitBytes, 2048) && eq(other.lowSpeedTimeSec, 20)) << "a stated watchdog";
    expect(eq(other.connectTimeoutSec, 30)) << "a stated bound only lowers the caller's";
    expect(eq(other.idleTimeoutSec, 0)) << "none stated, none bounds a source but its whole time";
}};

UTest XimDownloaderTest__DownloadTaskExtractFilename{"XimDownloaderTest.DownloadTaskExtractFilename", [] {
    xlings::xim::DownloadTask task {
        .name = "test",
        .url = "https://example.com/path/to/file.tar.gz?token=abc",
        .sha256 = "",
        .destDir = "/tmp/xim_test_dl"
    };
    // download_one would extract "file.tar.gz" from URL
    // We just verify the task structure is valid
    expect(eq(task.name, "test"));
    expect(!static_cast<bool>(task.url.empty()));
}};

UTest XimDownloaderTest__ExtractArchiveBadFormat{"XimDownloaderTest.ExtractArchiveBadFormat", [] {
    namespace fs = std::filesystem;
    auto tmpDir = fs::temp_directory_path() / "xim_test_extract";
    auto result = xlings::xim::extract_archive("/tmp/nonexistent.xyz", tmpDir);
    expect(!static_cast<bool>(result.has_value()));
    fs::remove_all(tmpDir);
}};

UTest XimDownloaderTest__DownloadAllEmpty{"XimDownloaderTest.DownloadAllEmpty", [] {
    std::vector<xlings::xim::DownloadTask> tasks;
    xlings::xim::DownloaderConfig config;
    auto results = xlings::xim::download_all(tasks, config, nullptr, nullptr);
    expect(static_cast<bool>(results.empty()));
}};

// More downloads than run at once, cancelled: those still waiting for their turn end too, each with its
// answer. One that waited took the batch's lock a second time and never came back.
UTest XimDownloaderTest__ACancelledBatchEndsWhatWaits{"XimDownloaderTest.ACancelledBatchEndsWhatWaits", [] {
    const auto dir = std::filesystem::temp_directory_path() / "xim_cancelled_batch";
    std::vector<xlings::xim::DownloadTask> tasks;
    for (int i = 0; i < 4; ++i)
        tasks.push_back({.name = std::format("package-{}", i), .url = "https://example.invalid/a.tar.gz", .sha256 = "", .destDir = dir});
    xlings::xim::DownloaderConfig config;
    config.maxConcurrency = 1;
    luban::runtime::CancellationToken token;
    token.cancel();
    const auto results = xlings::xim::download_all(tasks, config, nullptr, nullptr, &token);
    expect(fatal(eq(results.size(), tasks.size())));
    for (const auto& r : results) expect(!r.success && !r.error.empty()) << r.name;
}};

// HEAD-based cache sidecar (used when sha256 is unset). Round-trips a
// minimal sidecar through the writer + parser and verifies missing-file
// and malformed-line handling.
UTest XimDownloaderTest__MetaSidecarRoundTrip{"XimDownloaderTest.MetaSidecarRoundTrip", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_meta_sidecar_test";
    fs::create_directories(tmp);
    auto path = tmp / "payload.tar.gz.meta";
    fs::remove(path);

    luban::http::RemoteFileMeta meta;
    meta.ok = true;
    meta.lastModified = "Wed, 21 Oct 2015 07:28:00 GMT";
    meta.etag = "\"abc123\"";

    expect(fatal(static_cast<bool>(xlings::xim::write_meta_sidecar_(
        path, meta, 1234,
        "test/1.0.0/linux/x86_64/url",
        "https://example.test/payload.tar.gz"))));
    auto roundtrip = xlings::xim::read_meta_sidecar_(path);
    expect(fatal(static_cast<bool>(roundtrip.has_value())));
    expect(eq(roundtrip->format, 2));
    expect(static_cast<bool>(roundtrip->complete));
    expect(eq(roundtrip->size, 1234));
    expect(eq(roundtrip->cacheIdentity, "test/1.0.0/linux/x86_64/url"));
    expect(eq(roundtrip->lastModified, meta.lastModified));
    expect(eq(roundtrip->etag, meta.etag));

    fs::remove(path);
    expect(!static_cast<bool>(xlings::xim::read_meta_sidecar_(path).has_value()));

    // Malformed input: extra colons, blank lines, unknown keys all ignored
    {
        std::ofstream out(path);
        out << "\n";
        out << "x-custom: ignored\n";
        out << "Last-Modified: Mon, 01 Jan 2024 00:00:00 GMT\n";
        out << "no-colon-line\n";
    }
    auto m2 = xlings::xim::read_meta_sidecar_(path);
    expect(fatal(static_cast<bool>(m2.has_value())));
    expect(eq(m2->lastModified, "Mon, 01 Jan 2024 00:00:00 GMT"));
    expect(static_cast<bool>(m2->etag.empty()));

    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__HeadFailureRejectsLegacyNonEmptyCache{"XimDownloaderTest.HeadFailureRejectsLegacyNonEmptyCache", [] {
    xlings::xim::CacheAdmissionInput_ input {
        .localSize = 114 * 1024,
        .headSucceeded = false,
        .sidecar = xlings::xim::MetaSidecar_ {
            .lastModified = "Wed, 21 Oct 2015 07:28:00 GMT",
        },
        .expectedCacheIdentity = "mcpp/0.0.81/linux/x86_64/xlings-res",
    };

    expect(eq(xlings::xim::decide_cache_admission_(input), xlings::xim::CacheAdmission_::Redownload));
}};

UTest XimDownloaderTest__HeadFailureAcceptsMatchingCommittedV2Cache{"XimDownloaderTest.HeadFailureAcceptsMatchingCommittedV2Cache", [] {
    xlings::xim::CacheAdmissionInput_ input {
        .localSize = 12628937,
        .headSucceeded = false,
        .sidecar = xlings::xim::MetaSidecar_ {
            .format = 2,
            .complete = true,
            .size = 12628937,
            .cacheIdentity = "mcpp/0.0.81/linux/x86_64/xlings-res",
        },
        .expectedCacheIdentity = "mcpp/0.0.81/linux/x86_64/xlings-res",
    };

    expect(eq(xlings::xim::decide_cache_admission_(input), xlings::xim::CacheAdmission_::OfflineUnverifiedHit));
}};

UTest XimDownloaderTest__HeadFailureRejectsV2CacheWithWrongSizeOrIdentity{"XimDownloaderTest.HeadFailureRejectsV2CacheWithWrongSizeOrIdentity", [] {
    xlings::xim::CacheAdmissionInput_ input {
        .localSize = 114 * 1024,
        .headSucceeded = false,
        .sidecar = xlings::xim::MetaSidecar_ {
            .format = 2,
            .complete = true,
            .size = 12628937,
            .cacheIdentity = "other/0.0.81/linux/x86_64/xlings-res",
        },
        .expectedCacheIdentity = "mcpp/0.0.81/linux/x86_64/xlings-res",
    };

    expect(eq(xlings::xim::decide_cache_admission_(input), xlings::xim::CacheAdmission_::Redownload));
}};

UTest XimDownloaderTest__FailedTransferPreservesCommittedDestination{"XimDownloaderTest.FailedTransferPreservesCommittedDestination", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_transaction_failure";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto destination = tmp / "payload.tar.gz";
    {
        std::ofstream out(destination);
        out << "previous-good-payload";
    }

    xlings::xim::DownloadTask task {
        .name = "transaction-test",
        .url = "https://example.test/payload.tar.gz",
        .cacheIdentity = "transaction-test/1/linux/x86_64/url",
        .destDir = tmp,
    };
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.queryRemoteMeta = [](const std::string&) {
        return luban::http::RemoteFileMeta{
            .ok = true,
            .contentLength = 999,
        };
    };
    hooks.transferOverride = [](const std::string&, const fs::path& path) {
        std::ofstream(path) << "partial";
        return luban::http::DownloadFileResult{false, "connection reset"};
    };

    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(!static_cast<bool>(result.success));
    expect(eq(luban::platform::read_file_to_string(destination.string()), "previous-good-payload"));
    for (const auto& entry : fs::directory_iterator(tmp)) {
        expect(!static_cast<bool>(entry.path().filename().string().contains(".part.")));
    }
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__HashRejectedCandidateCommitsFallbackFromStaging{"XimDownloaderTest.HashRejectedCandidateCommitsFallbackFromStaging", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_transaction_fallback";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    const std::string goodPayload = "fallback-good-payload";
    auto expectedHash = luban::sha256::hex(goodPayload);
    xlings::xim::DownloadTask task {
        .name = "fallback-test",
        .url = "https://mirror.test/payload.bin",
        .sha256 = expectedHash,
        .cacheIdentity = "fallback-test/1/linux/x86_64/url",
        .destDir = tmp,
        .fallbackUrls = {"https://origin.test/payload.bin"},
    };
    int attempts = 0;
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.transferOverride = [&](const std::string&, const fs::path& path) {
        std::ofstream(path) << (++attempts == 1 ? "bad" : goodPayload);
        return luban::http::DownloadFileResult{true, {}};
    };

    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(fatal(static_cast<bool>(result.success))) << result.error;
    expect(eq(attempts, 2));
    expect(eq(luban::platform::read_file_to_string(result.localFile.string()), goodPayload));
    for (const auto& entry : fs::directory_iterator(tmp)) {
        expect(!static_cast<bool>(entry.path().filename().string().contains(".part.")));
    }
    fs::remove_all(tmp);
}};

// A recipe with another file's digest: the source served it and the mirror after it was not reached. What is told is
// the digest, which was taken for a network that failed.
UTest XimDownloaderTest__OtherBytesAreToldBeforeAnUnreachedMirror{"XimDownloaderTest.OtherBytesAreToldBeforeAnUnreachedMirror", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_other_bytes";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    xlings::xim::DownloadTask task {
        .name = "other-bytes",
        .url = "https://origin.test/payload.bin",
        .sha256 = luban::sha256::hex("what the recipe states"),
        .cacheIdentity = "other-bytes/1/linux/x86_64/url",
        .destDir = tmp,
        .fallbackUrls = {"https://mirror.test/payload.bin"},
    };
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.transferOverride = [&](const std::string& url, const fs::path& path) {
        if (url.contains("mirror.test")) return luban::http::DownloadFileResult{false, "Connection failed"};
        std::ofstream(path) << "what is published";
        return luban::http::DownloadFileResult{true, {}};
    };
    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(!static_cast<bool>(result.success));
    expect(result.error.starts_with("sha256 mismatch for other-bytes (source https://origin.test/payload.bin)")) << result.error;
    expect(result.hint.contains("recipe states another file")) << result.hint;
    fs::remove_all(tmp);
}};

// A source that answered with an error status is not asked again, and a failed download says what the declared address
// answered; the mirror is counted.
UTest XimDownloaderTest__AnAbsentFileIsReportedAsTheDeclaredAddressAnswers{"XimDownloaderTest.AnAbsentFileIsReportedAsTheDeclaredAddressAnswers", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_declared_answer";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    xlings::xim::DownloadTask task {
        .name = "declared-answer",
        .url = "https://origin.test/payload.tar.gz",
        .cacheIdentity = "declared-answer/1/linux/x86_64/url",
        .destDir = tmp,
        .fallbackUrls = {"https://mirror.test/payload.tar.gz"},
    };
    int originAsked = 0;
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.transferOverride = [&](const std::string& url, const fs::path&) {
        if (url.contains("origin.test")) {
            ++originAsked;
            return luban::http::DownloadFileResult{.error = "HTTP 404", .failure = luban::http::FailureKind::Source, .status = 404};
        }
        return luban::http::DownloadFileResult{.error = "Connection failed", .failure = luban::http::FailureKind::Transfer, .answered = false};
    };
    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(!static_cast<bool>(result.success));
    expect(eq(originAsked, 1));
    expect(result.error == "HTTP 404 (1 other source failed)") << result.error;
    fs::remove_all(tmp);
}};

UTest TinyhttpsWrapperTest__ReturnsAcceptedCandidateTransferMetadata{"TinyhttpsWrapperTest.ReturnsAcceptedCandidateTransferMetadata", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "tinyhttps_transfer_metadata";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    luban::http::DownloadOptions options;
    options.destFile = tmp / "payload.bin";
    options.urls = {"https://origin.test/payload.bin"};
    options.retryCount = 0;
    options.transferOverride = [](const std::string&, const fs::path& path) {
        std::ofstream(path) << "payload";
        return luban::http::DownloadFileResult {
            .success = true,
            .bytesWritten = 7,
            .expectedBytes = 7,
            .finalUrl = "https://cdn.test/final.bin",
            .etag = "etag-1",
            .lastModified = "Sat, 12 Jul 2026 00:00:00 GMT",
        };
    };

    auto result = luban::http::download_file(options);
    expect(fatal(static_cast<bool>(result.success))) << result.error;
    expect(eq(result.bytesWritten, 7));
    expect(fatal(static_cast<bool>(result.expectedBytes.has_value())));
    expect(eq(*result.expectedBytes, 7));
    expect(eq(result.finalUrl, "https://cdn.test/final.bin"));
    expect(eq(result.etag, "etag-1"));
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__RejectsIncompleteReportedTransferBeforeCommit{"XimDownloaderTest.RejectsIncompleteReportedTransferBeforeCommit", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_incomplete_metadata";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto destination = tmp / "payload.bin";
    std::ofstream(destination) << "previous-good-payload";

    xlings::xim::DownloadTask task {
        .name = "incomplete-test",
        .url = "https://origin.test/payload.bin",
        .cacheIdentity = "incomplete-test/1/linux/x86_64/url",
        .destDir = tmp,
    };
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.transferOverride = [](const std::string&, const fs::path& path) {
        std::ofstream(path) << "bad";
        return luban::http::DownloadFileResult {
            .success = true,
            .bytesWritten = 3,
            .expectedBytes = 100,
        };
    };

    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(!static_cast<bool>(result.success));
    expect(ne(result.error.find("wrote 3 of 100 bytes"), std::string::npos));
    expect(eq(luban::platform::read_file_to_string(destination.string()), "previous-good-payload"));
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__ALocalWriteFailureIsReportedAsDiskFullNotAsTheSource{"XimDownloaderTest.ALocalWriteFailureIsReportedAsDiskFullNotAsTheSource", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_local_failure";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    xlings::xim::DownloadTask task {
        .name = "local-failure-test",
        .url = "https://origin.test/payload.bin",
        .sha256 = std::string(64, 'a'),
        .cacheIdentity = "local-failure-test/1/linux/x86_64/url",
        .destDir = tmp,
        .fallbackUrls = {"https://mirror.test/payload.bin"},
    };
    int attempts = 0;
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.transferOverride = [&](const std::string&, const fs::path& path) {
        ++attempts;
        std::ofstream(path) << "trunc";   // the disk kept 5 of 100 bytes
        return luban::http::DownloadFileResult {
            .success = true,
            .bytesWritten = 100,
            .expectedBytes = 100,
        };
    };

    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(!static_cast<bool>(result.success));
    expect(eq(attempts, 1));
    expect(eq(result.errorCode, "E_DISK_FULL"));
    expect(!static_cast<bool>(result.hint.empty()));
    expect(eq(result.error.find("sha256"), std::string::npos)) << result.error;
    expect(ne(result.error.find("5 of 100 bytes reached the disk"), std::string::npos))
        << result.error;
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__PersistsAcceptedGetMetadataInCommittedSidecar{"XimDownloaderTest.PersistsAcceptedGetMetadataInCommittedSidecar", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_get_metadata";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    xlings::xim::DownloadTask task {
        .name = "metadata-test",
        .url = "https://origin.test/payload.bin",
        .cacheIdentity = "metadata-test/1/linux/x86_64/url",
        .destDir = tmp,
    };
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.transferOverride = [](const std::string&, const fs::path& path) {
        std::ofstream(path) << "payload";
        return luban::http::DownloadFileResult {
            .success = true,
            .bytesWritten = 7,
            .expectedBytes = 7,
            .finalUrl = "https://cdn.test/final.bin",
            .etag = "etag-get",
            .lastModified = "Sat, 12 Jul 2026 00:00:00 GMT",
        };
    };

    auto result = xlings::xim::download_one(task, nullptr, nullptr, &hooks);
    expect(fatal(static_cast<bool>(result.success))) << result.error;
    auto sidecar = xlings::xim::read_meta_sidecar_(result.localFile.string() + ".meta");
    expect(fatal(static_cast<bool>(sidecar.has_value())));
    expect(eq(sidecar->format, 2));
    expect(static_cast<bool>(sidecar->complete));
    expect(eq(sidecar->size, 7));
    expect(eq(sidecar->etag, "etag-get"));
    expect(eq(sidecar->sourceUrl, "https://cdn.test/final.bin"));
    expect(eq(sidecar->cacheIdentity, task.cacheIdentity));
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__CancelledDownloadPreservesCommittedDestination{"XimDownloaderTest.CancelledDownloadPreservesCommittedDestination", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_transaction_cancel";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto destination = tmp / "payload.bin";
    std::ofstream(destination) << "previous-good-payload";

    xlings::xim::DownloadTask task {
        .name = "cancel-test",
        .url = "https://example.test/payload.bin",
        .cacheIdentity = "cancel-test/1/linux/x86_64/url",
        .destDir = tmp,
    };
    int transfers = 0;
    xlings::xim::DownloadTestHooks_ hooks;
    hooks.queryRemoteMeta = [](const std::string&) {
        return luban::http::RemoteFileMeta{
            .ok = true,
            .contentLength = 999,
        };
    };
    hooks.transferOverride = [&](const std::string&, const fs::path&) {
        ++transfers;
        return luban::http::DownloadFileResult{true, {}};
    };
    luban::runtime::CancellationToken cancellation;
    cancellation.cancel();

    auto result = xlings::xim::download_one(
        task, nullptr, &cancellation, &hooks);
    expect(!static_cast<bool>(result.success));
    expect(eq(result.error, "cancelled"));
    expect(eq(transfers, 0));
    expect(eq(luban::platform::read_file_to_string(destination.string()), "previous-good-payload"));
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__CommitFailureAfterBackupRestoresPreviousFile{"XimDownloaderTest.CommitFailureAfterBackupRestoresPreviousFile", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_commit_restore";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto destination = tmp / "payload.bin";
    auto staging = tmp / "payload.bin.part.test";
    std::ofstream(destination) << "previous-good-payload";
    std::ofstream(staging) << "replacement-payload";

    std::string error;
    expect(!static_cast<bool>(xlings::xim::commit_staging_file_(
        staging, destination, error, true)));
    expect(eq(error, "injected commit failure after backup"));
    expect(eq(luban::platform::read_file_to_string(destination.string()), "previous-good-payload"));
    expect(static_cast<bool>(fs::exists(staging)));
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__FileLockWaitsForOwnerAndHonorsCancellation{"XimDownloaderTest.FileLockWaitsForOwnerAndHonorsCancellation", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_file_lock";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto path = tmp / "payload.lock";

    luban::platform::FileLock owner;
    std::string error;
    expect(fatal(static_cast<bool>(owner.acquire(
        path, std::chrono::seconds{1}, {}, error)))) << error;

    luban::platform::FileLock cancelledWaiter;
    expect(!static_cast<bool>(cancelledWaiter.acquire(
        path, std::chrono::seconds{1}, [] { return true; }, error)));
    expect(eq(error, "cancelled while waiting for cache lock"));

    std::jthread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        owner.release();
    });
    luban::platform::FileLock waiter;
    error.clear();
    auto start = std::chrono::steady_clock::now();
    expect(fatal(static_cast<bool>(waiter.acquire(
        path, std::chrono::seconds{1}, {}, error)))) << error;
    expect(ge(std::chrono::steady_clock::now() - start, std::chrono::milliseconds{50}));
    waiter.release();
    releaser.join();
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__FileLockSerializesIndependentProcesses{"XimDownloaderTest.FileLockSerializesIndependentProcesses", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path()
        / std::format("xim_download_process_lock_{}", luban::platform::get_pid());
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto lock_path = tmp / "payload.lock";
    auto ready_path = tmp / "child.ready";
    std::string command;
    for (const auto& word : child_command("file-lock-child", std::vector<std::string>{lock_path.string(), ready_path.string()}))
        command += (command.empty() ? "" : " ") + std::format("\"{}\"", word);
    // spawn_command invokes cmd.exe /c on Windows. Its parser removes one outer
    // quote pair, so preserve the quotes around the executable and arguments by
    // wrapping the complete command once more.
    if constexpr (os::is_windows) command = "\"" + command + "\"";
    auto child = luban::platform::spawn_command(command);
    expect(fatal(gt(child.pid, 0)));

    auto ready_deadline = std::chrono::steady_clock::now()
        + std::chrono::seconds{3};
    while (!fs::exists(ready_path)
           && std::chrono::steady_clock::now() < ready_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }

    luban::platform::FileLock waiter;
    std::string error;
    auto start = std::chrono::steady_clock::now();
    bool acquired = false;
    if (fs::exists(ready_path)) {
        acquired = waiter.acquire(
            lock_path, std::chrono::seconds{2}, {}, error);
    }
    auto waited = std::chrono::steady_clock::now() - start;
    auto [child_status, child_output] = luban::platform::wait_or_kill(
        child, nullptr, std::chrono::seconds{3});

    expect(static_cast<bool>(fs::exists(ready_path))) << child_output;
    expect(static_cast<bool>(acquired)) << error << "\n" << child_output;
    expect(ge(waited, std::chrono::milliseconds{150}));
    expect(eq(child_status, 0)) << child_output;
    waiter.release();
    fs::remove_all(tmp);
}};

UTest XimInstallerResourceTest__ResolvesXlingsResSourceAndFinalRefVersion{"XimInstallerResourceTest.ResolvesXlingsResSourceAndFinalRefVersion", [] {
    mcpplibs::xpkg::PlatformMatrix matrix;
    matrix.source = "xlings-res";
    matrix.entries["linux"]["latest"].ref = "1.0.0";
    matrix.entries["linux"]["1.0.0"].sha256_by_arch["x86_64"] = "hash-x86";

    auto resolved = xlings::xim::detail_::resolve_download_resource_(
        matrix, "tool", "latest", "linux", "amd64", "GLOBAL");
    expect(fatal(static_cast<bool>(resolved.has_value()))) << resolved.error();
    expect(eq(resolved->version, "1.0.0"));
    expect(eq(resolved->sha256, "hash-x86"));
    expect(static_cast<bool>(resolved->useResFallbacks));
    expect(ne(resolved->url.find("/tool/releases/download/1.0.0/"), std::string::npos));
}};

UTest XimInstallerResourceTest__ResolvesTemplateAliasAndPreferredMirror{"XimInstallerResourceTest.ResolvesTemplateAliasAndPreferredMirror", [] {
    mcpplibs::xpkg::PlatformMatrix matrix;
    matrix.source = "https://origin.test/${version}/tool-${arch_alias}.${ext}";
    auto& resource = matrix.entries["linux"]["2.0.0"];
    resource.sha256_by_arch["x86_64"] = "hash-x86";
    resource.arch_alias["x86_64"] = "amd64";
    resource.mirrors["CN"] = "https://cn.test/${version}/tool-${arch_alias}.tar.gz";

    auto resolved = xlings::xim::detail_::resolve_download_resource_(
        matrix, "tool", "2.0.0", "linux", "x86_64", "CN");
    expect(fatal(static_cast<bool>(resolved.has_value()))) << resolved.error();
    expect(eq(resolved->url, "https://cn.test/2.0.0/tool-amd64.tar.gz"));
    expect(eq(resolved->sha256, "hash-x86"));
    expect(!static_cast<bool>(resolved->useResFallbacks));
}};

UTest XimInstallerResourceTest__ResolvesGlobalCnSourceMapAndPreferredRegion{"XimInstallerResourceTest.ResolvesGlobalCnSourceMapAndPreferredRegion", [] {
    mcpplibs::xpkg::PlatformMatrix matrix;
    matrix.source = "https://github.com/neovim/neovim/releases/download/v${version}/nvim-${arch_alias}.tar.gz";
    matrix.source_mirrors = {
        {"GLOBAL", matrix.source},
        {"CN", "https://gitcode.com/xlings-res/nvim/releases/download/${version}/nvim-${arch_alias}.tar.gz"},
    };
    auto& resource = matrix.entries["linux"]["0.12.4"];
    resource.sha256_by_arch["x86_64"] = "nvim-hash";
    resource.arch_alias["x86_64"] = "x86_64";

    auto global = xlings::xim::detail_::resolve_download_resource_(
        matrix, "nvim", "0.12.4", "linux", "x86_64", "GLOBAL");
    expect(fatal(static_cast<bool>(global.has_value()))) << global.error();
    expect(eq(global->url, "https://github.com/neovim/neovim/releases/download/v0.12.4/nvim-x86_64.tar.gz"));
    expect(eq(global->mirrors.at("CN"), "https://gitcode.com/xlings-res/nvim/releases/download/0.12.4/nvim-x86_64.tar.gz"));

    auto cn = xlings::xim::detail_::resolve_download_resource_(
        matrix, "nvim", "0.12.4", "linux", "x86_64", "CN");
    expect(fatal(static_cast<bool>(cn.has_value()))) << cn.error();
    expect(eq(cn->url, global->mirrors.at("CN")));
}};

UTest XimInstallerResourceTest__PreservesLegacyXlingsResAndFailsClosedOnArchMiss{"XimInstallerResourceTest.PreservesLegacyXlingsResAndFailsClosedOnArchMiss", [] {
    mcpplibs::xpkg::PlatformMatrix legacy;
    legacy.entries["linux"]["1.0.0"].url = "XLINGS_RES";
    auto resolved = xlings::xim::detail_::resolve_download_resource_(
        legacy, "legacy", "1.0.0", "linux", "x86_64", "GLOBAL");
    expect(fatal(static_cast<bool>(resolved.has_value()))) << resolved.error();
    expect(static_cast<bool>(resolved->useResFallbacks));

    mcpplibs::xpkg::PlatformMatrix per_arch;
    per_arch.entries["linux"]["1.0.0"].archs["x86_64"] = {
        .url = "https://example.test/x86.tar.gz",
        .sha256 = "hash-x86",
    };
    auto missing = xlings::xim::detail_::resolve_download_resource_(
        per_arch, "tool", "1.0.0", "linux", "aarch64", "GLOBAL");
    expect(!static_cast<bool>(missing.has_value()));
}};

UTest XimDownloaderTest__RecoveryRestoresBackupWhenLiveIsMissing{"XimDownloaderTest.RecoveryRestoresBackupWhenLiveIsMissing", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_recover_backup";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto destination = tmp / "payload.bin";
    auto backup = tmp / "payload.bin.old.100.1";
    auto staging = tmp / "payload.bin.part.100.1";
    std::ofstream(backup) << "previous-good-payload";
    std::ofstream(staging) << "partial";

    std::string error;
    expect(fatal(static_cast<bool>(xlings::xim::recover_download_transaction_(
        destination, error)))) << error;
    expect(eq(luban::platform::read_file_to_string(destination.string()), "previous-good-payload"));
    expect(!static_cast<bool>(fs::exists(backup)));
    expect(!static_cast<bool>(fs::exists(staging)));
    fs::remove_all(tmp);
}};

UTest XimDownloaderTest__RecoveryKeepsLiveAndRemovesStaleBackup{"XimDownloaderTest.RecoveryKeepsLiveAndRemovesStaleBackup", [] {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "xim_download_recover_live";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    auto destination = tmp / "payload.bin";
    auto backup = tmp / "payload.bin.old.100.1";
    std::ofstream(destination) << "committed-payload";
    std::ofstream(backup) << "previous-payload";

    std::string error;
    expect(fatal(static_cast<bool>(xlings::xim::recover_download_transaction_(
        destination, error)))) << error;
    expect(eq(luban::platform::read_file_to_string(destination.string()), "committed-payload"));
    expect(!static_cast<bool>(fs::exists(backup)));
    fs::remove_all(tmp);
}};


// ============================================================

// The lock test re-executes this binary, so the child mode has to live in
// the same translation unit.
child file_lock_child{"file-lock-child", [](std::vector<std::string> args) {
    if (args.size() != 2) return 64;
    luban::platform::FileLock lock;
    std::string error;
    if (!lock.acquire(args[0], std::chrono::seconds{2}, {}, error)) {
        std::cerr << error << '\n';
        return 2;
    }
    std::ofstream(args[1]) << "ready";
    std::this_thread::sleep_for(std::chrono::milliseconds{400});
    return 0;
}};
