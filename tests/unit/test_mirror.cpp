// Unit tests for the xlings.core.mirror module. Covers:
//   - URL classification heuristic
//   - Three URL-rewriting forms (prefix / host-replace / jsdelivr)
//   - expand() across modes (Auto / Off / Force) and resource types
//   - registry filtering by type and size
//   - Same-priority shuffle behavior
import std;
import xlings.core.mirror;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using namespace xlings::mirror;
namespace fs = std::filesystem;

namespace {

class MirrorTestEnvironment final {
public:
    void SetUp() {
        home_ = fs::temp_directory_path()
            / std::format("xlings-mirror-test-{}",
                std::chrono::steady_clock::now().time_since_epoch().count());
        fs::create_directories(home_);
        xlings::test::set_env("XLINGS_HOME", home_.string());
    }

    void TearDown() {
        std::error_code ec;
        fs::remove_all(home_, ec);
    }

private:
    fs::path home_;
};

xlings::test::global_environment<MirrorTestEnvironment> mirror_test_environment_;

// Helper: any item in the list whose URL starts with the given prefix.
bool any_starts_with(const std::vector<std::string>& urls, std::string_view prefix) {
    return std::ranges::any_of(urls, [&](const auto& u) {
        return u.starts_with(prefix);
    });
}

} // namespace

// ============================================================
// classify()
// ============================================================
UTest MirrorClassify__ReleaseAsset{"MirrorClassify.ReleaseAsset", [] {
    expect(eq(classify("https://github.com/owner/repo/releases/download/v1.0/asset.tar.gz"), ResourceType::Release));
}};

UTest MirrorClassify__ObjectsHostIsRelease{"MirrorClassify.ObjectsHostIsRelease", [] {
    expect(eq(classify("https://objects.githubusercontent.com/..."), ResourceType::Release));
}};

UTest MirrorClassify__RawHost{"MirrorClassify.RawHost", [] {
    expect(eq(classify("https://raw.githubusercontent.com/owner/repo/main/file.txt"), ResourceType::Raw));
}};

UTest MirrorClassify__ArchiveByPath{"MirrorClassify.ArchiveByPath", [] {
    expect(eq(classify("https://github.com/owner/repo/archive/v1.tar.gz"), ResourceType::Archive));
}};

UTest MirrorClassify__CodeloadIsArchive{"MirrorClassify.CodeloadIsArchive", [] {
    expect(eq(classify("https://codeload.github.com/owner/repo/tar.gz/refs/heads/main"), ResourceType::Archive));
}};

UTest MirrorClassify__GitDotGitSuffix{"MirrorClassify.GitDotGitSuffix", [] {
    expect(eq(classify("https://github.com/owner/repo.git"), ResourceType::Git));
}};

UTest MirrorClassify__BareGithubIsUnknown{"MirrorClassify.BareGithubIsUnknown", [] {
    // Without a /releases/, /archive/, or .git suffix, the URL is ambiguous.
    expect(eq(classify("https://github.com/owner/repo"), ResourceType::Unknown));
}};

UTest MirrorClassify__NonGithubIsUnknown{"MirrorClassify.NonGithubIsUnknown", [] {
    expect(eq(classify("https://gitee.com/owner/repo"), ResourceType::Unknown));
    expect(eq(classify("https://example.com/foo.tar.gz"), ResourceType::Unknown));
}};

// ============================================================
// is_github_url()
// ============================================================
UTest MirrorIsGithub__ClassifiesGithubFamily{"MirrorIsGithub.ClassifiesGithubFamily", [] {
    expect(static_cast<bool>(is_github_url("https://github.com/x/y")));
    expect(static_cast<bool>(is_github_url("https://raw.githubusercontent.com/x/y/main/f")));
    expect(static_cast<bool>(is_github_url("https://codeload.github.com/x/y/tar/v1")));
    expect(static_cast<bool>(is_github_url("https://objects.githubusercontent.com/abc")));
    expect(!static_cast<bool>(is_github_url("https://gitee.com/x/y")));
    expect(!static_cast<bool>(is_github_url("https://example.com")));
    expect(!static_cast<bool>(is_github_url("")));
}};

// ============================================================
// expand() — Off mode
// ============================================================
UTest MirrorExpand__OffModeReturnsOnlyOriginal{"MirrorExpand.OffModeReturnsOnlyOriginal", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Off});
    expect(fatal(eq(urls.size(), 1u)));
    expect(eq(urls[0], "https://github.com/x/y/releases/download/v1/asset.tar.gz"));
}};

// ============================================================
// expand() — Auto mode
// ============================================================
UTest MirrorExpand__AutoModeOriginalIsFirst{"MirrorExpand.AutoModeOriginalIsFirst", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Auto});
    expect(fatal(!static_cast<bool>(urls.empty())));
    expect(eq(urls[0], "https://github.com/x/y/releases/download/v1/asset.tar.gz"));
    expect(gt(urls.size(), 1u)) << "Auto mode should produce mirror fallbacks";
}};

UTest MirrorExpand__AutoModeProducesPrefixMirror{"MirrorExpand.AutoModeProducesPrefixMirror", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Auto});
    expect(static_cast<bool>(any_starts_with(urls, "https://ghfast.top/")));
}};

UTest MirrorExpand__AutoModeProducesHostReplaceMirror{"MirrorExpand.AutoModeProducesHostReplaceMirror", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Auto});
    expect(static_cast<bool>(any_starts_with(urls, "https://kkgithub.com/")));
}};

UTest MirrorExpand__RawUrlGetsJsdelivrMirror{"MirrorExpand.RawUrlGetsJsdelivrMirror", [] {
    auto urls = expand("https://raw.githubusercontent.com/x/y/main/file.txt",
                       {.type = ResourceType::Raw, .mode = Mode::Auto});
    expect(static_cast<bool>(any_starts_with(urls, "https://cdn.jsdelivr.net/gh/")));
}};

UTest MirrorExpand__GitTypeGetsGitMirrors{"MirrorExpand.GitTypeGetsGitMirrors", [] {
    auto urls = expand("https://github.com/x/y.git",
                       {.type = ResourceType::Git, .mode = Mode::Auto});
    // jsdelivr does NOT support git; only prefix + host-replace mirrors.
    expect(!static_cast<bool>(any_starts_with(urls, "https://cdn.jsdelivr.net/")));
    expect(static_cast<bool>(any_starts_with(urls, "https://ghfast.top/")));
}};

UTest MirrorExpand__GitTypeFiltersOutJsdelivr{"MirrorExpand.GitTypeFiltersOutJsdelivr", [] {
    // Even for a raw-shaped URL, if caller says it's git, jsdelivr is excluded
    // (jsdelivr doesn't handle git).
    auto urls = expand("https://github.com/x/y",
                       {.type = ResourceType::Git, .mode = Mode::Auto});
    expect(!static_cast<bool>(any_starts_with(urls, "https://cdn.jsdelivr.net/")));
}};

// ============================================================
// expand() — Force mode
// ============================================================
UTest MirrorExpand__ForceModeSkipsOriginal{"MirrorExpand.ForceModeSkipsOriginal", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Force});
    expect(!static_cast<bool>(urls.empty()));
    expect(ne(urls[0], "https://github.com/x/y/releases/download/v1/asset.tar.gz"));
}};

// ============================================================
// expand() — non-GitHub passthrough
// ============================================================
UTest MirrorExpand__GiteeUrlIsNotExpanded{"MirrorExpand.GiteeUrlIsNotExpanded", [] {
    auto urls = expand("https://gitee.com/owner/repo/releases/download/v1/asset.tar.gz",
                       {.mode = Mode::Auto});
    expect(fatal(eq(urls.size(), 1u)));
    expect(eq(urls[0], "https://gitee.com/owner/repo/releases/download/v1/asset.tar.gz"));
}};

UTest MirrorExpand__CustomHostIsNotExpanded{"MirrorExpand.CustomHostIsNotExpanded", [] {
    auto urls = expand("https://internal.corp.com/foo.tar.gz",
                       {.mode = Mode::Auto});
    expect(fatal(eq(urls.size(), 1u)));
}};

UTest MirrorExpand__EmptyUrlReturnsEmpty{"MirrorExpand.EmptyUrlReturnsEmpty", [] {
    auto urls = expand("", {.mode = Mode::Auto});
    expect(static_cast<bool>(urls.empty()));
}};

// ============================================================
// expand() — Unknown type doesn't expand
// ============================================================
UTest MirrorExpand__UnknownTypeReturnsOnlyOriginal{"MirrorExpand.UnknownTypeReturnsOnlyOriginal", [] {
    // Bare github.com URL with no hint → classify returns Unknown.
    auto urls = expand("https://github.com/x/y", {.mode = Mode::Auto});
    expect(fatal(eq(urls.size(), 1u)));
    expect(eq(urls[0], "https://github.com/x/y"));
}};

// ============================================================
// expand() — file size filtering
// ============================================================
UTest MirrorExpand__LargeFileFiltersOutJsdelivr{"MirrorExpand.LargeFileFiltersOutJsdelivr", [] {
    // jsdelivr has limit_bytes = 50 MB. A 60 MB raw file should not include it.
    auto urls = expand("https://raw.githubusercontent.com/x/y/main/big.bin",
                       {.type = ResourceType::Raw,
                        .mode = Mode::Auto,
                        .expected_size = 60u * 1024u * 1024u});
    expect(!static_cast<bool>(any_starts_with(urls, "https://cdn.jsdelivr.net/")));
}};

UTest MirrorExpand__SmallFileIncludesJsdelivr{"MirrorExpand.SmallFileIncludesJsdelivr", [] {
    // 1 MB file is well under jsdelivr's 50 MB cap.
    auto urls = expand("https://raw.githubusercontent.com/x/y/main/small.txt",
                       {.type = ResourceType::Raw,
                        .mode = Mode::Auto,
                        .expected_size = 1024u * 1024u});
    expect(static_cast<bool>(any_starts_with(urls, "https://cdn.jsdelivr.net/")));
}};

UTest MirrorExpand__UnknownSizeIncludesAllMirrors{"MirrorExpand.UnknownSizeIncludesAllMirrors", [] {
    // expected_size = 0 means "unknown" — we must not filter by limit_bytes.
    auto urls = expand("https://raw.githubusercontent.com/x/y/main/file.txt",
                       {.type = ResourceType::Raw,
                        .mode = Mode::Auto,
                        .expected_size = 0});
    expect(static_cast<bool>(any_starts_with(urls, "https://cdn.jsdelivr.net/")));
}};

// ============================================================
// expand() — host-replace path rewriting for raw URLs
// ============================================================
UTest MirrorExpand__HostReplaceRewritesRawPath{"MirrorExpand.HostReplaceRewritesRawPath", [] {
    auto urls = expand("https://raw.githubusercontent.com/x/y/main/path/file.txt",
                       {.type = ResourceType::Raw, .mode = Mode::Auto});
    // kkgithub host-replace must inject "/raw/" between repo and ref.
    auto kk_it = std::ranges::find_if(urls, [](const auto& u) {
        return u.starts_with("https://kkgithub.com/");
    });
    expect(fatal(ne(kk_it, urls.end()))) << "kkgithub mirror missing";
    expect(eq(*kk_it, "https://kkgithub.com/x/y/raw/main/path/file.txt"));
}};

UTest MirrorExpand__JsdelivrRewriteShape{"MirrorExpand.JsdelivrRewriteShape", [] {
    auto urls = expand("https://raw.githubusercontent.com/x/y/main/path/file.txt",
                       {.type = ResourceType::Raw, .mode = Mode::Auto});
    auto js_it = std::ranges::find_if(urls, [](const auto& u) {
        return u.starts_with("https://cdn.jsdelivr.net/");
    });
    expect(fatal(ne(js_it, urls.end())));
    expect(eq(*js_it, "https://cdn.jsdelivr.net/gh/x/y@main/path/file.txt"));
}};

UTest MirrorExpand__PrefixRewriteShape{"MirrorExpand.PrefixRewriteShape", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Auto});
    auto pref_it = std::ranges::find_if(urls, [](const auto& u) {
        return u.starts_with("https://ghfast.top/");
    });
    expect(fatal(ne(pref_it, urls.end())));
    expect(eq(*pref_it, "https://ghfast.top/https://github.com/x/y/releases/download/v1/asset.tar.gz"));
}};

// ============================================================
// expand() — no duplicates
// ============================================================
UTest MirrorExpand__NoDuplicateUrls{"MirrorExpand.NoDuplicateUrls", [] {
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz",
                       {.type = ResourceType::Release, .mode = Mode::Auto});
    std::set<std::string> uniq(urls.begin(), urls.end());
    expect(eq(uniq.size(), urls.size())) << "expand() returned duplicate URLs";
}};

// ============================================================
// expand() — defaults (no opts) classify automatically
// ============================================================
UTest MirrorExpand__AutoClassifiesReleaseUrl{"MirrorExpand.AutoClassifiesReleaseUrl", [] {
    set_mode(Mode::Auto);
    auto urls = expand("https://github.com/x/y/releases/download/v1/asset.tar.gz");
    expect(fatal(!static_cast<bool>(urls.empty())));
    expect(eq(urls[0], "https://github.com/x/y/releases/download/v1/asset.tar.gz"));
    expect(gt(urls.size(), 1u));
}};

// ============================================================
// Mode setter (test affordance)
// ============================================================
UTest MirrorMode__SetModeAffectsCurrentMode{"MirrorMode.SetModeAffectsCurrentMode", [] {
    auto saved = current_mode();
    set_mode(Mode::Off);
    expect(eq(current_mode(), Mode::Off));
    set_mode(Mode::Force);
    expect(eq(current_mode(), Mode::Force));
    set_mode(saved);
}};
