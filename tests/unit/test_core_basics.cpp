// tests/unit/test_core_basics.cpp — i18n, log, utils, cmdline and UI — leaf helpers with no xim/xvm state.
//
// Split out of the former single 12.7k-line test_main.cpp. Section order
// and contents are unchanged; only the file boundary is new.



import std;
import xlings.i18n;
import xlings.ui.i18n;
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
import xlings.core.compact;
import xlings.core.config;
import xlings.core.home_config;
import xlings.platform;
import xlings.libs.json;
import xlings.core.xself;
import xlings.core.profile;
import xlings.subos.gpu;
import xlings.core.xim.downloader;
import xlings.runtime;
import xlings.capabilities;
import xlings.libs.tinyhttps;
import xlings.libs.sha256;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import mcpplibs.cmdline;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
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
        xlings::platform::set_env_variable(name, std::string(value));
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
// i18n tests
// ============================================================

// xlings registers its catalogues in main; a test does it itself.
struct XlingsCatalogues {
    void SetUp() { xlings::ui::register_catalogues(); }
};
xlings::test::global_environment<XlingsCatalogues> kXlingsCatalogues;

Suite I18nTest__SetAndGetLanguageEn{"I18nTest.SetAndGetLanguageEn", [] {
    xlings::i18n::set_language("en");
    expect(eq(xlings::i18n::language(), "en"));
}};

Suite I18nTest__SetAndGetLanguageZh{"I18nTest.SetAndGetLanguageZh", [] {
    xlings::i18n::set_language("zh");
    expect(eq(xlings::i18n::language(), "zh"));
}};

Suite I18nTest__AutoMeansFollowTheSystem{"I18nTest.AutoMeansFollowTheSystem", [] {
    // "" and "auto" both un-pin. Spelled as two cases because `--lang auto` is
    // how a user goes back to following the system after pinning, and an
    // implementation that only cleared on "" would silently keep the pin.
    for (auto* v : { "", "auto" }) {
        xlings::i18n::set_language(v);
        const auto resolved = xlings::i18n::language();
        expect(!static_cast<bool>(resolved.empty())) << v;
        // Resolves to a language that HAS a catalogue -- never to a tag we
        // cannot serve, which would make every lookup fall through to English
        // while claiming to be something else.
        expect(static_cast<bool>(resolved == "en" || resolved == "zh")) << resolved;
    }
}};

Suite I18nTest__ChineseOverridesEnglish{"I18nTest.ChineseOverridesEnglish", [] {
    xlings::i18n::set_language("en");
    const auto en = xlings::i18n::tr("help.usage");
    xlings::i18n::set_language("zh");
    const auto zh = xlings::i18n::tr("help.usage");
    expect(eq(en, "USAGE"));
    expect(ne(zh, en)) << "zh did not override a key it defines";
}};

Suite I18nTest__MissingChineseKeyFallsBackToEnglishPerKey{"I18nTest.MissingChineseKeyFallsBackToEnglishPerKey", [] {
    // The overlay is per KEY, not per file: a language that translates some of
    // the catalogue must still render the rest, or landing a translation
    // incrementally would blank out everything not yet done.
    xlings::i18n::set_language("zh");
    // `common.builtin` is in en; whether zh has it or not, the result must be
    // non-empty and must not be the raw key.
    const auto v = xlings::i18n::tr("common.builtin");
    expect(!static_cast<bool>(v.empty()));
    expect(ne(v, "common.builtin"));
}};

Suite I18nTest__EnglishIsComplete{"I18nTest.EnglishIsComplete", [] {
    // English is the base and the last stop before a key renders as itself, so
    // an empty entry here would put a blank where a label belongs.
    xlings::i18n::set_language("en");
    for (const auto& e : xlings::i18n::english_catalogue()) {
        expect(!static_cast<bool>(e.key.empty()));
        expect(!static_cast<bool>(e.text.empty())) << e.key;
        expect(eq(xlings::i18n::tr(e.key), e.text)) << e.key;
    }
}};

Suite I18nTest__UnknownKeyRendersAsItselfNotAsBlank{"I18nTest.UnknownKeyRendersAsItselfNotAsBlank", [] {
    // A key nobody translated has to be visible and greppable. Returning ""
    // would silently delete a label and leave an empty column, which is the
    // failure mode this whole release is about.
    xlings::i18n::set_language("en");
    expect(eq(xlings::i18n::tr("nobody.defined.this"), "nobody.defined.this"));
}};

Suite I18nTest__TheFallbackChainEndsInEnglish{"I18nTest.TheFallbackChainEndsInEnglish", [] {
    using xlings::i18n::fallback_chain;
    expect(eq(fallback_chain("zh_CN.UTF-8"), (std::vector<std::string>{"zh-CN", "zh", "en"})));
    expect(eq(fallback_chain("en-GB"), (std::vector<std::string>{"en-GB", "en"})));
    expect(eq(fallback_chain("auto"), (std::vector<std::string>{"en"})));
    expect(eq(xlings::i18n::normalize("C"), "en"));
    // A region no catalogue has is served by its language.
    xlings::i18n::set_language("zh-TW");
    expect(eq(xlings::i18n::language(), "zh"));
}};

Suite I18nTest__DomainsKeepTheirOwnWordsAndAreChecked{"I18nTest.DomainsKeepTheirOwnWordsAndAreChecked", [] {
    using xlings::i18n::Entry;
    static constexpr Entry en[] = {{"test.dom.hello", "hello {}"}, {"test.dom.bye", "bye"}};
    static constexpr Entry zh[] = {{"test.dom.hello", "你好 {}"}, {"test.dom.orphan", "孤儿"}};
    xlings::i18n::register_catalogue("test.dom", "en", en);
    xlings::i18n::register_catalogue("test.dom", "zh", zh);
    xlings::i18n::set_language("zh");
    expect(eq(xlings::i18n::trf("test.dom.hello", 1), "你好 1"));
    expect(eq(xlings::i18n::tr("test.dom.bye"), "bye")) << "per key, to English";
    const auto problems = xlings::i18n::check("test.dom");
    expect(fatal(eq(problems.size(), 1u)));
    expect(ne(problems[0].find("test.dom.orphan"), std::string::npos));
    expect(static_cast<bool>(xlings::i18n::check("xlings").empty())) << xlings::i18n::check("xlings").front();
}};

Suite I18nTest__PickReadsDataAlongTheChain{"I18nTest.PickReadsDataAlongTheChain", [] {
    xlings::i18n::set_language("zh");
    expect(eq(xlings::i18n::pick({{"en", "Compositor"}, {"zh", "合成器"}}), "合成器"));
    expect(eq(xlings::i18n::pick({{"en", "Compositor"}}), "Compositor"));
    expect(eq(xlings::i18n::pick({}), ""));
    xlings::i18n::set_language("en");
    expect(eq(xlings::i18n::pick({{"zh-CN", "只有中文"}}), "只有中文")) << "any, rather than nothing";
}};

Suite I18nTest__TranslateFormat{"I18nTest.TranslateFormat", [] {
    xlings::i18n::set_language("en");
    const auto msg = xlings::i18n::trf("{} installed", std::string("gcc@15.1.0"));
    expect(ne(msg.find("gcc@15.1.0"), std::string::npos));
    expect(eq(msg.find("{}"), std::string::npos));
}};

// ============================================================
// log tests
// ============================================================
Suite LogTest__SetLevelByString{"LogTest.SetLevelByString", [] {
    // Should not crash
    xlings::log::set_level("debug");
    xlings::log::set_level("info");
    xlings::log::set_level("warn");
    xlings::log::set_level("error");
}};

Suite LogTest__SetLevelByEnum{"LogTest.SetLevelByEnum", [] {
    xlings::log::set_level(xlings::log::Level::Debug);
    xlings::log::set_level(xlings::log::Level::Error);
}};

Suite LogTest__SetAndClearContext{"LogTest.SetAndClearContext", [] {
    xlings::log::set_context("test-pkg");
    xlings::log::clear_context();
}};

Suite LogTest__LogToFile{"LogTest.LogToFile", [] {
    namespace fs = std::filesystem;
    auto tmpFile = fs::temp_directory_path() / "xlings_test_log.txt";
    // Remove if exists
    fs::remove(tmpFile);

    xlings::log::set_level(xlings::log::Level::Debug);
    xlings::log::set_file(tmpFile);
    xlings::log::info("test message {}", 42);
    xlings::log::debug("debug msg");
    xlings::log::warn("warn msg");
    xlings::log::error("error msg");

    // Close by setting to empty path
    xlings::log::set_file("");

    // Read file and verify
    std::ifstream f(tmpFile);
    expect(fatal(static_cast<bool>(f.is_open())));
    std::string content((std::istreambuf_iterator<char>(f)),
                        std::istreambuf_iterator<char>());
    f.close();

    expect(ne(content.find("test message 42"), std::string::npos));
    expect(ne(content.find("debug msg"), std::string::npos));
    expect(ne(content.find("warn msg"), std::string::npos));
    expect(ne(content.find("error msg"), std::string::npos));
    expect(ne(content.find("[xlings]"), std::string::npos));  // info prefix
    expect(ne(content.find("[error]"), std::string::npos));    // error prefix

    fs::remove(tmpFile);
    xlings::log::set_level(xlings::log::Level::Info);
}};

// ============================================================
// utils tests
// ============================================================
Suite UtilsTest__SplitString{"UtilsTest.SplitString", [] {
    auto parts = xlings::utils::split_string("a:b:c", ':');
    expect(fatal(eq(parts.size(), 3u)));
    expect(eq(parts[0], "a"));
    expect(eq(parts[1], "b"));
    expect(eq(parts[2], "c"));
}};

Suite UtilsTest__SplitStringEmpty{"UtilsTest.SplitStringEmpty", [] {
    auto parts = xlings::utils::split_string("", ',');
    // Empty string splits to 0 parts with std::views::split
    expect(eq(parts.size(), 0u));
}};

Suite UtilsTest__TrimString{"UtilsTest.TrimString", [] {
    expect(eq(xlings::utils::trim_string("  hello  "), "hello"));
    expect(eq(xlings::utils::trim_string("hello"), "hello"));
    expect(eq(xlings::utils::trim_string(""), ""));
}};

Suite UtilsTest__StripAnsi{"UtilsTest.StripAnsi", [] {
    auto cleaned = xlings::utils::strip_ansi("\x1b[31mred\x1b[0m");
    expect(eq(cleaned, "red"));
}};

Suite UtilsTest__GetEnvOrDefault{"UtilsTest.GetEnvOrDefault", [] {
    auto val = xlings::utils::get_env_or_default("XLINGS_TEST_NONEXISTENT_12345", "fallback");
    expect(eq(val, "fallback"));
}};

Suite CompactGitTest__MissingGitWithNeverInstallReturnsFalse{"CompactGitTest.MissingGitWithNeverInstallReturnsFalse", [] {
    namespace fs = std::filesystem;

    auto missingGit = fs::temp_directory_path() / "xlings_missing_git_for_compact_test" / "git";
    fs::remove_all(missingGit.parent_path());
    fs::create_directories(missingGit.parent_path());

    ScopedEnvVar gitBin("XLINGS_COMPACT_GIT_BIN", missingGit.string());
    ScopedEnvVar noAuto("XLINGS_NO_AUTO_INSTALL_GIT", "");
    ScopedEnvVar bootstrap("XLINGS_COMPACT_GIT_BOOTSTRAP", "");

    expect(!static_cast<bool>(xlings::compact::git::ensure_available(
        xlings::compact::git::EnsureMode::NeverInstall)));

    fs::remove_all(missingGit.parent_path());
}};

Suite CompactGitTest__MissingGitHonorsNoAutoInstallFlag{"CompactGitTest.MissingGitHonorsNoAutoInstallFlag", [] {
    namespace fs = std::filesystem;

    auto missingGit = fs::temp_directory_path() / "xlings_missing_git_no_auto_test" / "git";
    fs::remove_all(missingGit.parent_path());
    fs::create_directories(missingGit.parent_path());

    ScopedEnvVar gitBin("XLINGS_COMPACT_GIT_BIN", missingGit.string());
    ScopedEnvVar noAuto("XLINGS_NO_AUTO_INSTALL_GIT", "1");
    ScopedEnvVar bootstrap("XLINGS_COMPACT_GIT_BOOTSTRAP", "");

    expect(!static_cast<bool>(xlings::compact::git::ensure_available()));

    fs::remove_all(missingGit.parent_path());
}};

// ── compact::git CA bundle resolution (#378) ──
Suite CompactGitTest__CaBundleDefaultPresentReturnsEmpty{"CompactGitTest.CaBundleDefaultPresentReturnsEmpty", [] {
    auto exists = [](const std::string& p) { return p == "/etc/ssl/cert.pem"; };
    expect(eq(xlings::compact::git::resolve_ca_bundle(exists), ""));
}};

Suite CompactGitTest__CaBundleDebianLayout{"CompactGitTest.CaBundleDebianLayout", [] {
    auto exists = [](const std::string& p) {
        return p == "/etc/ssl/certs/ca-certificates.crt";
    };
    expect(eq(xlings::compact::git::resolve_ca_bundle(exists), "/etc/ssl/certs/ca-certificates.crt"));
}};

Suite CompactGitTest__CaBundleRhelLayout{"CompactGitTest.CaBundleRhelLayout", [] {
    auto exists = [](const std::string& p) {
        return p == "/etc/pki/tls/certs/ca-bundle.crt";
    };
    expect(eq(xlings::compact::git::resolve_ca_bundle(exists), "/etc/pki/tls/certs/ca-bundle.crt"));
}};

Suite CompactGitTest__CaBundleNothingFoundReturnsEmpty{"CompactGitTest.CaBundleNothingFoundReturnsEmpty", [] {
    auto exists = [](const std::string&) { return false; };
    expect(eq(xlings::compact::git::resolve_ca_bundle(exists), ""));
}};

Suite XimRepoTest__SyncWithoutGitPreservesExistingSnapshot{"XimRepoTest.SyncWithoutGitPreservesExistingSnapshot", [] {
    namespace fs = std::filesystem;

    auto root = fs::temp_directory_path() / "xlings_sync_without_git_test";
    auto repo = root / "xim-pkgindex";
    fs::remove_all(root);
    fs::create_directories(repo / "pkgs" / "p");
    auto marker = repo / "pkgs" / "p" / "patchelf.lua";
    {
        std::ofstream out(marker);
        out << "package = { name = \"patchelf\" }\n";
    }

    auto oldPath = std::string(std::getenv("PATH") ? std::getenv("PATH") : "");
    auto emptyPath = root / "empty-path";
    fs::create_directories(emptyPath);
    ScopedEnvVar gitBin("XLINGS_COMPACT_GIT_BIN", (root / "missing-git").string());
    ScopedEnvVar noAuto("XLINGS_NO_AUTO_INSTALL_GIT", "1");
    xlings::platform::set_env_variable("PATH", emptyPath.string());

    auto ok = xlings::xim::sync_repo(repo, "https://github.com/openxlings/xim-pkgindex.git", true);

    xlings::platform::set_env_variable("PATH", oldPath);
    expect(!static_cast<bool>(ok));
    expect(static_cast<bool>(fs::exists(marker)));
    expect(static_cast<bool>(fs::exists(repo / "pkgs")));
    fs::remove_all(root);
}};

// Regression guard (2026-06-30 analysis): a fallback git clone must NEVER
// destroy an artifact-managed index (pkgs/ + .xlings-index-version, no .git).
// Wiping the version marker strands the official index on git permanently.
Suite XimRepoTest__SyncPreservesArtifactManagedIndexNotDestroyed{"XimRepoTest.SyncPreservesArtifactManagedIndexNotDestroyed", [] {
    namespace fs = std::filesystem;
    auto root = fs::temp_directory_path() / "xlings_sync_preserve_artifact_test";
    auto repo = root / "xim-pkgindex";
    fs::remove_all(root);
    fs::create_directories(repo / "pkgs" / "p");
    { std::ofstream(repo / "pkgs" / "p" / "x.lua") << "package = { name = \"x\" }\n"; }
    { std::ofstream(repo / ".xlings-index-version") << "0.4.99"; }
    // No .git → without the guard this would clone + fs::remove_all(repo).
    ScopedEnvVar src("XLINGS_INDEX_SOURCE", "auto");
    // Don't let a git-unavailable test env trigger an auto-install of xim:git
    // (which re-execs the test binary and recurses); we only assert the
    // non-destruction invariant, which holds whether git is present or not.
    ScopedEnvVar noAuto("XLINGS_NO_AUTO_INSTALL_GIT", "1");

    // Whether or not git is available/reachable, the artifact marker MUST survive.
    xlings::xim::sync_repo(repo, "https://github.com/openxlings/xim-pkgindex.git", true);

    expect(static_cast<bool>(fs::exists(repo / ".xlings-index-version")))
        << "artifact version marker was destroyed by git fallback";
    expect(static_cast<bool>(fs::exists(repo / "pkgs")));
    fs::remove_all(root);
}};

// The two artifact gates (main_should_attempt_artifact,
// sub_should_attempt_artifact) and their decision tables are gone. They existed
// because the sync had a "main index" and an "others" branch, and the main one
// was chosen by array position -- which is how a sub-index listed first came to
// be fetched the OFFICIAL index into its own directory.
//
// Every entry now goes through xim::sync_one_repo under its own name, and the
// question the tables answered is asked once, of configuration:
// xim::artifact_is_declared_for. Its tests are in
// tests/unit/test_index_peer_sync.cpp.

// ============================================================
// cmdline tests
// ============================================================
Suite CmdlineTest__BasicParse{"CmdlineTest.BasicParse", [] {
    using namespace mcpplibs;
    auto app = cmdline::App("test")
        .version("1.0")
        .option("verbose").short_name('v').help("verbose")
        .subcommand("install")
            .description("install a package")
            .arg("target").required().help("target package")
            .action([](const cmdline::ParsedArgs& args) {
                expect(eq(args.positional(0), "gcc"));
            });

    auto result = app.parse_from("test install gcc");
    expect(fatal(static_cast<bool>(result.has_value())));
    expect(static_cast<bool>(result->has_subcommand()));
    expect(eq(result->subcommand_name(), "install"));
}};

Suite CmdlineTest__GlobalOptionPropagation{"CmdlineTest.GlobalOptionPropagation", [] {
    using namespace mcpplibs;
    bool actionCalled { false };
    auto app = cmdline::App("test")
        .option("yes").short_name('y').global().help("yes")
        .subcommand("install")
            .arg("target").help("pkg")
            .action([&](const cmdline::ParsedArgs& args) {
                expect(static_cast<bool>(args.is_flag_set("yes")));
                actionCalled = true;
            });

    auto result = app.parse_from("test install gcc -y");
    expect(fatal(static_cast<bool>(result.has_value())));
    app.run(*result);
    expect(static_cast<bool>(actionCalled));
}};

Suite CmdlineTest__HelpTriggersNonError{"CmdlineTest.HelpTriggersNonError", [] {
    using namespace mcpplibs;
    auto app = cmdline::App("test").version("1.0");
    auto result = app.parse_from("test --help");
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(!static_cast<bool>(result.error().is_error()));
}};

Suite CmdlineTest__UnknownOptionIsError{"CmdlineTest.UnknownOptionIsError", [] {
    using namespace mcpplibs;
    auto app = cmdline::App("test");
    auto result = app.parse_from("test --bogus");
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(static_cast<bool>(result.error().is_error()));
}};

// ============================================================
// UI tests (non-interactive only)
// ============================================================
Suite UiTest__PrintProgressNocrash{"UiTest.PrintProgressNocrash", [] {
    using namespace xlings::ui;
    std::vector<StatusEntry> entries = {
        { "glibc@2.39",    Phase::Done,        1.0f, "" },
        { "gcc@15.1.0",    Phase::Downloading, 0.45f, "" },
        { "binutils@2.42", Phase::Pending,     0.0f, "" },
    };
    // Should not crash
    print_progress(entries);
}};

Suite UiTest__PhaseLabels{"UiTest.PhaseLabels", [] {
    using namespace xlings::ui;
    expect(eq(phase_label(Phase::Pending), "pending"));
    expect(eq(phase_label(Phase::Done), "done"));
    expect(eq(phase_label(Phase::Failed), "failed"));
    expect(eq(phase_label(Phase::Downloading), "downloading"));
}};

// ============================================================
// display_path — `@xlings` in place of the home prefix
//
// Output is full of these: doctor lists payload and shim paths, config
// prints the layout, install and error hints quote destinations. An
// absolute home path is noise, and in a pasted log it is the user's
// account name.
//
// Display only. `${XLINGS_HOME}` stays the storage placeholder in the
// version database; this one is never read back.
// ============================================================
Suite DisplayPath__LeavesAPathOutsideTheHomeAlone{"DisplayPath.LeavesAPathOutsideTheHomeAlone", [] {
    // Substituting a prefix that does not apply would misstate where the
    // file is -- worse than the verbosity it saves. "Unchanged" includes the
    // separators: an earlier version normalized them and turned /usr/lib
    // into \usr\lib on Windows.
    const auto outside = std::filesystem::path("/usr/lib/libc.so.6");
    expect(eq(xlings::Config::display_path(outside), outside.string()));
}};

Suite DisplayPath__DoesNotMatchOnAPartialComponent{"DisplayPath.DoesNotMatchOnAPartialComponent", [] {
    // A sibling directory whose name merely starts with the home's is not
    // inside it: ".xlings-backup" must not become "@xlings-backup".
    const auto& home = xlings::Config::paths().homeDir;
    if (home.empty()) skip((std::ostringstream{} << "no home resolved in this environment").str());
    const auto sibling =
        std::filesystem::path(home.string() + "-backup") / "data";
    expect(eq(xlings::Config::display_path(sibling), sibling.string()));
}};

Suite DisplayPath__RewritesTheHomeAndItsChildren{"DisplayPath.RewritesTheHomeAndItsChildren", [] {
    const auto& home = xlings::Config::paths().homeDir;
    if (home.empty()) skip((std::ostringstream{} << "no home resolved in this environment").str());
    expect(eq(xlings::Config::display_path(home), "@xlings"));
    // Build the expectation as a path: a literal "@xlings/data/xpkgs" is a
    // Linux-only assertion, which is how the first version of these tests
    // failed on Windows.
    expect(eq(xlings::Config::display_path(home / "data" / "xpkgs"), (std::filesystem::path("@xlings") / "data" / "xpkgs").string()));
}};

Suite DisplayPath__NormalizesBeforeComparing{"DisplayPath.NormalizesBeforeComparing", [] {
    const auto& home = xlings::Config::paths().homeDir;
    if (home.empty()) skip((std::ostringstream{} << "no home resolved in this environment").str());
    // A path that reaches the same place by a longer route still belongs to
    // the home; saying otherwise would be inconsistent output for one place.
    expect(eq(xlings::Config::display_path(home / "data" / ".." / "data"), (std::filesystem::path("@xlings") / "data").string()));
}};
