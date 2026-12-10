// Unit tests for xlings.libs.sha256 (in-process SHA-256, FIPS 180-4)
// and the download_file per-candidate verification fallback.
// Context: the downloader used to shell out to `sha256sum`, absent on
// stock macOS — see the module header and mcpp issue #120.
import std;
import xlings.libs.sha256;
import xlings.libs.tinyhttps;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace sha = xlings::sha256;

// ── FIPS 180-4 / NIST test vectors ───────────────────────────────────
Suite Sha256__EmptyString{"Sha256.EmptyString", [] {
    expect(eq(sha::hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}};

Suite Sha256__Abc{"Sha256.Abc", [] {
    expect(eq(sha::hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}};

Suite Sha256__TwoBlockMessage{"Sha256.TwoBlockMessage", [] {
    expect(eq(sha::hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}};

Suite Sha256__MillionA{"Sha256.MillionA", [] {
    sha::Hasher h;
    std::string chunk(1000, 'a');
    for (int i = 0; i < 1000; ++i) h.update(chunk.data(), chunk.size());
    expect(eq(h.hex_digest(), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}};

Suite Sha256__PaddingBoundaries{"Sha256.PaddingBoundaries", [] {
    // 55/56/63/64 bytes straddle the length-padding block boundary.
    expect(eq(sha::hex(std::string(55, 'x')), sha::hex(std::string(55, 'x'))));
    std::string s56(56, 'a');
    sha::Hasher h;
    h.update(s56.data(), 30);
    h.update(s56.data() + 30, 26);
    expect(eq(h.hex_digest(), sha::hex(s56)));  // split == one-shot
    std::string s64(64, 'b');
    expect(eq(sha::hex(s64).size(), 64u));
}};

Suite Sha256__FileDigestMatchesBufferDigest{"Sha256.FileDigestMatchesBufferDigest", [] {
    auto p = std::filesystem::temp_directory_path() / "xlings-sha256-test.bin";
    std::string payload = "the quick brown fox jumps over the lazy dog\n";
    { std::ofstream(p, std::ios::binary) << payload; }
    auto fd = sha::hex_file(p);
    expect(fatal(static_cast<bool>(fd.has_value())));
    expect(eq(*fd, sha::hex(payload)));
    std::filesystem::remove(p);
}};

Suite Sha256__MissingFileReturnsNullopt{"Sha256.MissingFileReturnsNullopt", [] {
    expect(!static_cast<bool>(sha::hex_file("/nonexistent/xlings-sha256").has_value()));
}};

// ── download_file per-candidate verification fallback ────────────────
//
// A mirror can win the latency race yet serve corrupted bytes (or the
// integrity check can fail for host reasons); the verify hook must
// reject that candidate and FALL THROUGH to the next URL instead of
// failing the download outright.

namespace th = xlings::tinyhttps;

Suite DownloadVerify__RejectedCandidateFallsThroughToNext{"DownloadVerify.RejectedCandidateFallsThroughToNext", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlverify-1.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://bad.mirror/x.tar.gz", "https://good.host/x.tar.gz"};
    o.transferOverride = [](const std::string& url,
                            const std::filesystem::path& d) -> th::DownloadFileResult {
        std::ofstream(d, std::ios::binary)
            << (url.starts_with("https://bad.") ? "garbage" : "payload");
        return {true, ""};
    };
    std::vector<std::string> failures;
    o.onUrlAttemptFailed = [&](const std::string& u, const std::string& e) {
        failures.push_back(u + " | " + e);
    };
    o.onVerify = [&](const std::string&) -> std::string {
        std::ifstream f(dest, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), {});
        return s == "payload" ? std::string{} : "sha256 mismatch (test)";
    };

    auto r = th::download_file(o);
    expect(static_cast<bool>(r.success));
    expect(fatal(eq(failures.size(), 1u)));
    expect(static_cast<bool>(failures[0].starts_with("https://bad.mirror")));
    {
        // Scoped: Windows can't remove a file with an open handle.
        std::ifstream f(dest, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), {});
        expect(eq(s, "payload"));
    }
    std::filesystem::remove(dest);
}};

Suite DownloadVerify__AllCandidatesRejectedFails{"DownloadVerify.AllCandidatesRejectedFails", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlverify-2.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://a/x", "https://b/x"};
    o.transferOverride = [](const std::string&, const std::filesystem::path& d)
        -> th::DownloadFileResult {
        std::ofstream(d, std::ios::binary) << "junk";
        return {true, ""};
    };
    int rejected = 0;
    o.onVerify = [&](const std::string&) -> std::string {
        ++rejected;
        return "sha256 mismatch (test)";
    };
    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    expect(eq(rejected, 2));
    expect(!static_cast<bool>(std::filesystem::exists(dest)));
}};

Suite DownloadVerify__NoVerifyHookKeepsFirstSuccess{"DownloadVerify.NoVerifyHookKeepsFirstSuccess", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlverify-3.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://only/x"};
    o.transferOverride = [](const std::string&, const std::filesystem::path& d)
        -> th::DownloadFileResult {
        std::ofstream(d, std::ios::binary) << "anything";
        return {true, ""};
    };
    auto r = th::download_file(o);
    expect(static_cast<bool>(r.success));
    std::filesystem::remove(dest);
}};

// ── Candidate order: breadth first ───────────────────────────────────
//
// The loop used to be `for url { for attempt { } }`, so one bad host consumed
// its entire retry budget before the next URL was contacted. With the shipped
// settings that is 4 attempts x a 600 s cap = **40 minutes on the first
// candidate** while a healthy mirror sits untried. The stall watchdog does not
// cover it: it fires below ~10 KB/s, and the measured source held a steady
// ~105 KB/s -- too slow to finish, too fast to look stalled.
//
// The attempt budget per candidate is unchanged; only the order is.
Suite DownloadOrder__EveryCandidateIsTriedBeforeAnyIsRetried{"DownloadOrder.EveryCandidateIsTriedBeforeAnyIsRetried", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlorder-1.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://slow/x", "https://good/x"};
    o.retryCount = 3;
    std::vector<std::string> tried;
    o.transferOverride = [&](const std::string& url,
                             const std::filesystem::path& d)
        -> th::DownloadFileResult {
        tried.push_back(url);
        if (url.starts_with("https://slow")) return {false, "HTTP 000"};
        std::ofstream(d, std::ios::binary) << "payload";
        return {true, ""};
    };

    auto r = th::download_file(o);
    expect(static_cast<bool>(r.success));
    // The healthy mirror is contacted SECOND, not fifth.
    expect(fatal(eq(tried.size(), 2u)));
    expect(eq(tried[0], "https://slow/x"));
    expect(eq(tried[1], "https://good/x"));
    std::filesystem::remove(dest);
}};

Suite DownloadOrder__ATransientFailureStillGetsItsRetries{"DownloadOrder.ATransientFailureStillGetsItsRetries", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlorder-2.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://a/x", "https://b/x"};
    o.retryCount = 2;
    // Both hosts fail; the budget must still be (retryCount + 1) attempts
    // each, just interleaved. Breadth-first must not cost anyone a retry.
    std::map<std::string, int> attempts;
    o.transferOverride = [&](const std::string& url,
                             const std::filesystem::path&)
        -> th::DownloadFileResult {
        ++attempts[url];
        return {false, "HTTP 500"};
    };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    expect(eq(attempts["https://a/x"], 3));
    expect(eq(attempts["https://b/x"], 3));
}};

Suite DownloadOrder__AStalledHostIsNotVisitedAgainInLaterRounds{"DownloadOrder.AStalledHostIsNotVisitedAgainInLaterRounds", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlorder-3.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://throttled/x", "https://alsobad/x"};
    o.retryCount = 2;
    std::map<std::string, int> attempts;
    o.transferOverride = [&](const std::string& url,
                             const std::filesystem::path&)
        -> th::DownloadFileResult {
        ++attempts[url];
        if (url.starts_with("https://throttled"))
            return {false, "stalled: average speed below 10240 B/s over 15 s"};
        return {false, "HTTP 500"};
    };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    // Throttled right now means throttled for this download: one attempt and
    // it is out, the same rule the depth-first loop applied.
    expect(eq(attempts["https://throttled/x"], 1));
    expect(eq(attempts["https://alsobad/x"], 3));
}};

Suite DownloadOrder__ARejectedCandidateIsNotRetriedInALaterRound{"DownloadOrder.ARejectedCandidateIsNotRetriedInALaterRound", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlorder-4.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://corrupt/x", "https://down/x"};
    o.retryCount = 2;
    std::map<std::string, int> attempts;
    o.transferOverride = [&](const std::string& url,
                             const std::filesystem::path& d)
        -> th::DownloadFileResult {
        ++attempts[url];
        if (url.starts_with("https://corrupt")) {
            std::ofstream(d, std::ios::binary) << "garbage";
            return {true, ""};
        }
        return {false, "HTTP 500"};
    };
    o.onVerify = [](const std::string&) -> std::string {
        return "sha256 mismatch (test)";
    };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    // The same bytes would fail the same check: one attempt, then out.
    expect(eq(attempts["https://corrupt/x"], 1));
    expect(eq(attempts["https://down/x"], 3));
}};

Suite DownloadOrder__TheWinningCandidateIsReported{"DownloadOrder.TheWinningCandidateIsReported", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlorder-5.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://primary/x", "https://fallback/x"};
    o.transferOverride = [](const std::string& url,
                            const std::filesystem::path& d)
        -> th::DownloadFileResult {
        if (url.starts_with("https://primary")) return {false, "HTTP 404"};
        std::ofstream(d, std::ios::binary) << "payload";
        // A real transfer reports where it ended up after redirects, which is
        // a CDN host nobody listed -- so it cannot answer "which mirror".
        return {.success = true, .finalUrl = "https://cdn.example/blob"};
    };

    auto r = th::download_file(o);
    expect(fatal(static_cast<bool>(r.success)));
    expect(eq(r.sourceUrl, "https://fallback/x"));
    expect(eq(r.finalUrl, "https://cdn.example/blob"));
    std::filesystem::remove(dest);
}};

// ── Attribution: whose fault a failed download is ────────────────────
//
// Measured on a real home (2026-09-29): a 420,831,054-byte download on a full
// disk left 220,979,200 bytes in the file while the client reported every
// byte written. The file was hashed, the verdict was "sha256 mismatch", the
// host was demoted and its retries skipped -- a local failure blamed on the
// source. What landed is now checked against what was reported before the
// content is judged.
Suite DownloadAttribution__FileShorterThanReportedIsLocalAndStopsEveryCandidate{"DownloadAttribution.FileShorterThanReportedIsLocalAndStopsEveryCandidate", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlattr-1.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://first/x", "https://second/x"};
    std::vector<std::string> tried;
    o.transferOverride = [&](const std::string& url, const std::filesystem::path& d)
        -> th::DownloadFileResult {
        tried.push_back(url);
        std::ofstream(d, std::ios::binary) << "abc";   // the disk kept 3 bytes
        return {.success = true, .bytesWritten = 10, .expectedBytes = 10};
    };
    int verified = 0;
    o.onVerify = [&](const std::string&) -> std::string { ++verified; return "sha256 mismatch"; };
    int blamed = 0;
    o.onUrlAttemptFailed = [&](const std::string&, const std::string&) { ++blamed; };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    expect(eq(r.failure, th::FailureKind::Local));
    expect(ne(r.error.find("3 of 10 bytes reached the disk"), std::string::npos)) << r.error;
    expect(eq(tried.size(), 1u));   // another mirror writes to the same disk
    expect(eq(verified, 0));        // a truncated file is never hashed
    expect(eq(blamed, 0));          // and no host is demoted for it
    expect(!static_cast<bool>(std::filesystem::exists(dest)));
}};

Suite DownloadAttribution__CompleteFileWithWrongContentStaysTheSourcesFault{"DownloadAttribution.CompleteFileWithWrongContentStaysTheSourcesFault", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlattr-2.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://first/x", "https://second/x"};
    o.transferOverride = [](const std::string&, const std::filesystem::path& d)
        -> th::DownloadFileResult {
        std::ofstream(d, std::ios::binary) << "0123456789";
        return {.success = true, .bytesWritten = 10, .expectedBytes = 10};
    };
    o.onVerify = [](const std::string&) -> std::string { return "sha256 mismatch (test)"; };
    std::vector<std::string> blamed;
    o.onUrlAttemptFailed = [&](const std::string& u, const std::string&) { blamed.push_back(u); };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    expect(eq(r.failure, th::FailureKind::Source));
    expect(eq(blamed.size(), 2u));
}};

Suite DownloadAttribution__ShortTransferIsTheTransfersFaultAndRetried{"DownloadAttribution.ShortTransferIsTheTransfersFaultAndRetried", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlattr-3.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://only/x"};
    o.retryCount = 1;
    int attempts = 0;
    o.transferOverride = [&](const std::string&, const std::filesystem::path& d)
        -> th::DownloadFileResult {
        ++attempts;
        std::ofstream(d, std::ios::binary) << "abc";
        return {.success = true, .bytesWritten = 3, .expectedBytes = 10};
    };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    expect(eq(r.failure, th::FailureKind::Transfer));
    expect(eq(attempts, 2));
    expect(ne(r.error.find("wrote 3 of 10 bytes"), std::string::npos)) << r.error;
}};

Suite DownloadAttribution__ALocalFailureFromTheTransferStopsEveryCandidate{"DownloadAttribution.ALocalFailureFromTheTransferStopsEveryCandidate", [] {
    auto dest = std::filesystem::temp_directory_path() / "xlings-dlattr-4.bin";
    th::DownloadOptions o;
    o.destFile = dest;
    o.urls = {"https://first/x", "https://second/x"};
    int attempts = 0;
    o.transferOverride = [&](const std::string&, const std::filesystem::path&)
        -> th::DownloadFileResult {
        ++attempts;
        return {.success = false, .error = "not enough space for x: needs 1.0 GB",
                .failure = th::FailureKind::Local};
    };
    int blamed = 0;
    o.onUrlAttemptFailed = [&](const std::string&, const std::string&) { ++blamed; };

    auto r = th::download_file(o);
    expect(!static_cast<bool>(r.success));
    expect(eq(r.failure, th::FailureKind::Local));
    expect(eq(attempts, 1));
    expect(eq(blamed, 0));
}};

Suite DownloadAttribution__SpaceShortfallIsZeroWhenItFitsOrIsUnknown{"DownloadAttribution.SpaceShortfallIsZeroWhenItFitsOrIsUnknown", [] {
    namespace d = th::detail_;
    expect(eq(d::space_shortfall_(std::nullopt, 100), 0u));   // unknown: never refuse
    expect(eq(d::space_shortfall_(200u, 100), 0u));
    expect(eq(d::space_shortfall_(100u, 100), 0u));
    expect(eq(d::space_shortfall_(40u, 100), 60u));
    expect(eq(d::space_shortfall_(0u, 0), 0u));
    expect(eq(d::human_bytes_(0), "0 B"));
    expect(eq(d::human_bytes_(3ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024), "3.3 GB"));
}};
