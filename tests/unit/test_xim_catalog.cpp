// tests/unit/test_xim_catalog.cpp — xim types, config, catalog, index and resolver — turning a recipe tree
// into a resolvable plan.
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
import xlings.core.notice;
import xlings.core.config;
import xlings.core.home_config;
import luban.platform;
import luban.platform.target;
import nlohmann.json;
import xlings.core.xself;
import xlings.core.profile;
import xlings.subos.gpu;
import xlings.core.xim.downloader;
import xlings.runtime;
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

xlings::xim::IndexManager make_identity_index(
    std::vector<mcpplibs::xpkg::IndexEntry> entries) {
    mcpplibs::xpkg::PackageIndex index;
    for (auto& entry : entries) {
        index.entries.emplace(entry.entryKey, std::move(entry));
    }
    xlings::xim::IndexManager manager;
    manager.merge(std::move(index));
    return manager;
}

mcpplibs::xpkg::IndexEntry identity_entry(
    std::string namespaceName, std::string name,
    std::string version, std::filesystem::path path,
    std::string ref = {}) {
    const auto canonical = namespaceName + ":" + name;
    return {
        .identity = {
            .namespaceName = std::move(namespaceName),
            .name = std::move(name),
        },
        .canonicalName = canonical,
        .entryKey = version.empty() ? canonical : canonical + "@" + version,
        .name = canonical.substr(canonical.find(':') + 1),
        .version = std::move(version),
        .path = std::move(path),
        .ref = std::move(ref),
    };
}

}  // namespace

// ============================================================
// xim types tests
// ============================================================
UTest XimTypesTest__InstallPlanEmpty{"XimTypesTest.InstallPlanEmpty", [] {
    xlings::xim::InstallPlan plan;
    expect(!static_cast<bool>(plan.has_errors()));
    expect(eq(plan.pending_count(), 0u));
}};

UTest XimTypesTest__InstallPlanWithNodes{"XimTypesTest.InstallPlanWithNodes", [] {
    xlings::xim::InstallPlan plan;
    {
        xlings::xim::PlanNode n; n.name = "gcc@15.1.0"; n.version = "15.1.0";
        plan.nodes.push_back(std::move(n));
    }
    {
        xlings::xim::PlanNode n; n.name = "glibc@2.39"; n.version = "2.39"; n.alreadyInstalled = true;
        plan.nodes.push_back(std::move(n));
    }
    {
        xlings::xim::PlanNode n; n.name = "binutils@2.42"; n.version = "2.42";
        plan.nodes.push_back(std::move(n));
    }
    expect(eq(plan.pending_count(), 2u));  // gcc + binutils (glibc already installed)
}};

UTest XimTypesTest__InstallPlanErrors{"XimTypesTest.InstallPlanErrors", [] {
    xlings::xim::InstallPlan plan;
    plan.errors.push_back("cyclic dependency detected");
    expect(static_cast<bool>(plan.has_errors()));
}};

UTest XimTypesTest__DownloadTaskInit{"XimTypesTest.DownloadTaskInit", [] {
    xlings::xim::DownloadTask task {
        .name = "gcc@15.1.0",
        .url = "https://example.com/gcc.tar.gz",
        .sha256 = "abcdef",
        .destDir = "/tmp/xim"
    };
    expect(eq(task.name, "gcc@15.1.0"));
    expect(eq(task.sha256, "abcdef"));
}};

UTest XimCatalogTest__CanonicalPackageNameAndStoreName{"XimCatalogTest.CanonicalPackageNameAndStoreName", [] {
    expect(eq(xlings::xim::canonical_package_name("xim", "gcc"), "xim:gcc"));
    expect(eq(xlings::xim::canonical_package_name("", "gcc"), "gcc"));
    expect(eq(xlings::xim::package_store_name("xim", "gcc"), "xim-x-gcc"));
    expect(eq(xlings::xim::package_store_name("", "gcc"), "gcc"));
}};

UTest XimCatalogTest__FormatAmbiguousCandidates{"XimCatalogTest.FormatAmbiguousCandidates", [] {
    std::vector<xlings::xim::PackageMatch> matches = {
        {
            .name = "gcc",
            .version = "15.1.0",
            .namespaceName = "xim",
            .canonicalName = "xim:gcc",
            .repoName = "xim",
            .scope = xlings::xim::PackageScope::Global,
        },
        {
            .name = "gcc",
            .version = "15.1.0",
            .namespaceName = "project",
            .canonicalName = "project:gcc",
            .repoName = "project",
            .scope = xlings::xim::PackageScope::Project,
        },
    };

    auto msg = xlings::xim::format_ambiguous_candidates("gcc", matches);
    expect(ne(msg.find("package 'gcc' is ambiguous"), std::string::npos));
    expect(ne(msg.find("1. xim:gcc@15.1.0"), std::string::npos));
    expect(ne(msg.find("2. project:gcc@15.1.0"), std::string::npos));
    expect(ne(msg.find("from global repo 'xim'"), std::string::npos));
    expect(ne(msg.find("from project repo 'project'"), std::string::npos));
    expect(ne(msg.find("xlings install xim:gcc@15.1.0"), std::string::npos));
}};

// A dependency the declaring index lacks and two other indexes offer. The
// message must not tell anyone to `xlings install` a candidate: that cannot
// change what a recipe's bare name resolves to, so it is advice that runs
// successfully and fixes nothing (measured on 2026.9.20.1 with xmake/ncurses).
UTest XimCatalogTest__FormatAmbiguousDependencyNamesTheRecipeNotAnInstall{"XimCatalogTest.FormatAmbiguousDependencyNamesTheRecipeNotAnInstall", [] {
    std::vector<xlings::xim::PackageMatch> matches = {
        { .name = "ncurses", .version = "6.4", .namespaceName = "scode",
          .canonicalName = "scode:ncurses", .repoName = "scode",
          .scope = xlings::xim::PackageScope::Global },
        { .name = "ncurses", .version = "6.5", .namespaceName = "extra",
          .canonicalName = "extra:ncurses", .repoName = "extra",
          .scope = xlings::xim::PackageScope::Global },
    };
    std::vector<std::string> removable{"extra"};
    auto msg = xlings::xim::format_ambiguous_dependency("ncurses", "xim", matches, removable);
    expect(ne(msg.find("dependency 'ncurses' is ambiguous"), std::string::npos)) << msg;
    expect(ne(msg.find("'xim', the index that declares it"), std::string::npos)) << msg;
    expect(ne(msg.find("1. scode:ncurses@6.4"), std::string::npos)) << msg;
    expect(ne(msg.find("2. extra:ncurses@6.5"), std::string::npos)) << msg;
    expect(ne(msg.find("xlings config --rm-index-repo extra"), std::string::npos)) << msg;
    expect(eq(msg.find("xlings install"), std::string::npos)) << msg;

    auto quiet = xlings::xim::format_ambiguous_dependency("ncurses", "xim", matches, {});
    expect(eq(quiet.find("--rm-index-repo"), std::string::npos)) << quiet;
}};

UTest ConfigTest__WorkspaceInstallTargets{"ConfigTest.WorkspaceInstallTargets", [] {
    xlings::xvm::Workspace ws;
    ws["gcc"] = "15.1.0";
    ws["node"] = "";

    auto targets = xlings::Config::workspace_install_targets(ws);
    expect(fatal(eq(targets.size(), 2u)));
    expect(eq(targets[0], "gcc@15.1.0"));
    expect(eq(targets[1], "node"));
}};

UTest ConfigTest__MergedWorkspaceAnonymousOverridesGlobal{"ConfigTest.MergedWorkspaceAnonymousOverridesGlobal", [] {
    xlings::xvm::Workspace globalWs;
    globalWs["gcc"] = "15.1.0";
    globalWs["node"] = "22.0.0";

    xlings::xvm::Workspace projectWs;
    projectWs["gcc"] = "14.2.0";
    projectWs["python"] = "3.12.0";

    auto effective = xlings::Config::merged_workspace(
        globalWs, projectWs, {}, xlings::ProjectSubosMode::Anonymous);

    expect(fatal(eq(effective.size(), 3u)));
    expect(eq(effective["gcc"], "14.2.0"));
    expect(eq(effective["node"], "22.0.0"));
    expect(eq(effective["python"], "3.12.0"));
}};

UTest ConfigTest__MergedWorkspaceNamedDoesNotInheritGlobal{"ConfigTest.MergedWorkspaceNamedDoesNotInheritGlobal", [] {
    xlings::xvm::Workspace globalWs;
    globalWs["gcc"] = "15.1.0";
    globalWs["node"] = "22.0.0";

    xlings::xvm::Workspace projectWs;
    projectWs["gcc"] = "14.2.0";

    xlings::xvm::Workspace subosWs;
    subosWs["clang"] = "18.1.0";

    auto effective = xlings::Config::merged_workspace(
        globalWs, projectWs, subosWs, xlings::ProjectSubosMode::Named);

    expect(fatal(eq(effective.size(), 2u)));
    expect(eq(effective["gcc"], "14.2.0"));
    expect(eq(effective["clang"], "18.1.0"));
    expect(!static_cast<bool>(effective.contains("node")));
}};

// Within the project's layer the declaration comes before its selections (XT-5): a `use` there
// does not outrank what the project declares.
UTest ConfigTest__TheProjectsDeclarationComesBeforeItsSelections{"ConfigTest.TheProjectsDeclarationComesBeforeItsSelections", clause{"SCOPE-PIN-PRECEDENCE"}, [] {
    xlings::xvm::Workspace globalWs{{"gcc", "15.1.0"}, {"node", "22.0.0"}};
    xlings::xvm::Workspace declared{{"gcc", "14.2.0"}};
    xlings::xvm::Workspace selected{{"gcc", "13.1.0"}, {"cmake", "3.30.0"}};
    for (const auto mode : {xlings::ProjectSubosMode::Anonymous, xlings::ProjectSubosMode::Named}) {
        auto effective = xlings::Config::merged_workspace(globalWs, declared, selected, mode);
        expect(eq(effective["gcc"], "14.2.0"));
        expect(eq(effective["cmake"], "3.30.0"));
    }
}};

UTest ConfigTest__MergedVersionsProjectOverridesGlobal{"ConfigTest.MergedVersionsProjectOverridesGlobal", [] {
    xlings::xvm::VersionDB globalDb;
    xlings::xvm::add_version(globalDb, "gcc", "15.1.0", "/global/gcc-15");
    xlings::xvm::add_version(globalDb, "node", "22.0.0", "/global/node-22");

    xlings::xvm::VersionDB projectDb;
    xlings::xvm::add_version(projectDb, "gcc", "14.2.0", "/project/gcc-14");
    xlings::xvm::add_version(projectDb, "python", "3.12.0", "/project/python-3.12");

    auto merged = xlings::Config::merged_versions(globalDb, projectDb);
    expect(fatal(eq(merged.size(), 3u)));
    expect(static_cast<bool>(xlings::xvm::has_version(merged, "gcc", "15.1.0")));
    expect(static_cast<bool>(xlings::xvm::has_version(merged, "gcc", "14.2.0")));
    expect(static_cast<bool>(xlings::xvm::has_version(merged, "node", "22.0.0")));
    expect(static_cast<bool>(xlings::xvm::has_version(merged, "python", "3.12.0")));
}};

UTest ConfigTest__ResolveRepoSourceAbsolutePath{"ConfigTest.ResolveRepoSourceAbsolutePath", [] {
    xlings::IndexRepo repo { .name = "local", .url = os::is_windows ? "C:\\tmp\\xim-pkgindex" : "/tmp/xim-pkgindex" };
    auto expected = std::filesystem::path(os::is_windows ? "C:\\tmp\\xim-pkgindex" : "/tmp/xim-pkgindex");
    auto path = xlings::Config::resolve_repo_source(repo, false);
    expect(eq(path, expected));
    expect(static_cast<bool>(xlings::Config::is_local_repo_source(repo, false)));
}};

UTest ConfigTest__ResolveRepoSourceFileScheme{"ConfigTest.ResolveRepoSourceFileScheme", [] {
    // Windows' standard file URI is file:///C:/path -- production code strips the leading /.
    xlings::IndexRepo repo { .name = "local", .url = os::is_windows ? "file:///C:/tmp/xim-pkgindex" : "file:///tmp/xim-pkgindex" };
    auto expected = std::filesystem::path(os::is_windows ? "C:\\tmp\\xim-pkgindex" : "/tmp/xim-pkgindex");
    auto path = xlings::Config::resolve_repo_source(repo, false);
    expect(eq(path, expected));
    expect(static_cast<bool>(xlings::Config::is_local_repo_source(repo, false)));
}};

UTest ConfigTest__ResolveRepoSourceRemoteUrlReturnsEmpty{"ConfigTest.ResolveRepoSourceRemoteUrlReturnsEmpty", [] {
    xlings::IndexRepo repo {
        .name = "xim",
        .url = "https://github.com/openxlings/xim-pkgindex.git"
    };
    expect(static_cast<bool>(xlings::Config::resolve_repo_source(repo, false).empty()));
    expect(!static_cast<bool>(xlings::Config::is_local_repo_source(repo, false)));
}};

// ── #377: index_repos parsing with artifact/source fields ──
UTest ConfigIndexReposTest__PlainEntryHasNoArtifact{"ConfigIndexReposTest.PlainEntryHasNoArtifact", [] {
    auto j = nlohmann::json::parse(R"({"index_repos":[
        {"name":"a","url":"https://x/a.git"}]})");
    auto repos = xlings::parse_index_repos_json(j, "");
    expect(fatal(eq(repos.size(), 1u)));
    expect(eq(repos[0].name, "a"));
    expect(eq(repos[0].url, "https://x/a.git"));
    expect(static_cast<bool>(repos[0].artifactBases.empty()));
    expect(static_cast<bool>(repos[0].source.empty()));
}};

UTest ConfigIndexReposTest__ArtifactStringTrimsTrailingSlash{"ConfigIndexReposTest.ArtifactStringTrimsTrailingSlash", [] {
    auto j = nlohmann::json::parse(R"({"index_repos":[
        {"name":"m","url":"https://x/m.git",
         "artifact":"https://github.com/xlings-res/mcpp-index/","source":"auto"}]})");
    auto repos = xlings::parse_index_repos_json(j, "");
    expect(fatal(eq(repos.size(), 1u)));
    expect(fatal(eq(repos[0].artifactBases.size(), 1u)));
    expect(eq(repos[0].artifact_base(), "https://github.com/xlings-res/mcpp-index"));
    expect(static_cast<bool>(repos[0].artifactBases[0].region.empty()));   // flat: no region
    expect(eq(repos[0].source, "auto"));
}};

// #598: the mirror decides the ORDER of the declared bases, never the set.
// This test used to assert the opposite -- that a region object resolves to
// one base -- which is exactly the behaviour that sent a 403 from one region
// to git instead of to the other region.
UTest ConfigIndexReposTest__ArtifactRegionObjectOrdersByMirrorKeepingAll{"ConfigIndexReposTest.ArtifactRegionObjectOrdersByMirrorKeepingAll", [] {
    auto j = nlohmann::json::parse(R"({"index_repos":[
        {"name":"m","url":"https://x/m.git",
         "artifact":{"GLOBAL":"https://github.com/o/r","CN":"https://gitcode.com/o/r"}}]})");

    auto cn = xlings::parse_index_repos_json(j, "CN")[0].artifactBases;
    expect(fatal(eq(cn.size(), 2u)));
    expect(eq(cn[0].url, "https://gitcode.com/o/r"));
    expect(eq(cn[0].region, "CN"));
    expect(eq(cn[1].url, "https://github.com/o/r"));
    expect(eq(cn[1].region, "GLOBAL"));

    auto global = xlings::parse_index_repos_json(j, "")[0].artifactBases;
    expect(fatal(eq(global.size(), 2u)));
    expect(eq(global[0].url, "https://github.com/o/r"));
    expect(eq(global[1].url, "https://gitcode.com/o/r"));

    // Unknown mirror: GLOBAL leads, and the rest still follow.
    auto unknown = xlings::parse_index_repos_json(j, "XX")[0].artifactBases;
    expect(fatal(eq(unknown.size(), 2u)));
    expect(eq(unknown[0].url, "https://github.com/o/r"));
    expect(eq(unknown[1].url, "https://gitcode.com/o/r"));
}};

UTest ConfigRegionChainTest__FlatStringIsOneRegionlessEntry{"ConfigRegionChainTest.FlatStringIsOneRegionlessEntry", [] {
    auto chain = xlings::parse_region_chain(nlohmann::json("https://example.com/idx/"), "CN");
    expect(fatal(eq(chain.size(), 1u)));
    expect(eq(chain[0].url, "https://example.com/idx"));   // trailing slash trimmed
    expect(static_cast<bool>(chain[0].region.empty()));
}};

UTest ConfigRegionChainTest__DuplicateUrlsAppearOnce{"ConfigRegionChainTest.DuplicateUrlsAppearOnce", [] {
    auto j = nlohmann::json::parse(
        R"({"GLOBAL":"https://github.com/o/r","CN":"https://github.com/o/r"})");
    auto chain = xlings::parse_region_chain(j, "CN");
    expect(fatal(eq(chain.size(), 1u)));
    expect(eq(chain[0].region, "CN"));   // the preferred spelling of the one location
}};

UTest ConfigRegionChainTest__ExtraRegionsFollowGlobalInDeclarationOrder{"ConfigRegionChainTest.ExtraRegionsFollowGlobalInDeclarationOrder", [] {
    auto j = nlohmann::json::parse(
        R"({"CN":"https://cn/r","GLOBAL":"https://g/r","EU":"https://eu/r"})");
    auto chain = xlings::parse_region_chain(j, "CN");
    expect(fatal(eq(chain.size(), 3u)));
    expect(eq(chain[0].url, "https://cn/r"));
    expect(eq(chain[1].url, "https://g/r"));      // GLOBAL is the canonical fallback
    expect(eq(chain[2].url, "https://eu/r"));
}};

UTest ConfigRegionChainTest__NonStringAndEmptyValuesDropped{"ConfigRegionChainTest.NonStringAndEmptyValuesDropped", [] {
    auto j = nlohmann::json::parse(R"({"GLOBAL":"","CN":"https://cn/r","X":42})");
    auto chain = xlings::parse_region_chain(j, "CN");
    expect(fatal(eq(chain.size(), 1u)));
    expect(eq(chain[0].url, "https://cn/r"));
}};

UTest ConfigIndexReposTest__MalformedEntriesSkipped{"ConfigIndexReposTest.MalformedEntriesSkipped", [] {
    auto j = nlohmann::json::parse(R"({"index_repos":[
        {"name":"a"},{"url":"u"},{"name":"b","url":"https://x/b.git"}]})");
    auto repos = xlings::parse_index_repos_json(j, "");
    expect(fatal(eq(repos.size(), 1u)));
    expect(eq(repos[0].name, "b"));
}};

UTest XimRecipeContext__NativeMetadataAndCatalogUseTheProcessArchitecture{"XimRecipeContext.NativeMetadataAndCatalogUseTheProcessArchitecture", [] {
    const auto root = std::filesystem::temp_directory_path() /
        ("xlings-native-recipe-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    } cleanup{root};
    const auto recipe = root / "native-context.lua";
    std::ofstream(recipe) << R"lua(
package = {
    spec = "1", name = "native-context", type = "script",
    description = os.host() .. ":" .. os.arch(),
    xpm = { linux = {
        ["0.0.1"] = {},
        exports = { runtime = {
            loader = "lib/loader-" .. os.arch(),
            abi = os.host() .. "-" .. os.arch(),
        } },
    } },
}
)lua";
    const auto arch = mcpplibs::xpkg::normalize_arch(
        std::string(luban::platform::build_arch()));
    const auto identity = std::string(luban::platform::build_os()) + ":" + arch;
    auto native = xlings::xim::load_native_recipe(recipe);
    expect(fatal(static_cast<bool>(native.has_value()))) << native.error();
    expect(eq(native->description, identity));
    expect(eq(native->xpm.exports.at("linux").runtime.loader, "lib/loader-" + arch));
    auto manager = make_identity_index({identity_entry(
        "fixture", "native-context", "0.0.1", recipe)});
    auto metadata = manager.load_package("fixture:native-context@0.0.1");
    expect(fatal(static_cast<bool>(metadata.has_value()))) << metadata.error();
    expect(eq(metadata->description, native->description));
    expect(eq(metadata->xpm.exports.at("linux").runtime.abi, native->xpm.exports.at("linux").runtime.abi));
}};

// ============================================================
// xim index tests (requires xim-pkgindex repo)
// ============================================================

struct XimIndexTest {
    std::filesystem::path repoDir_;

    void SetUp() {
        auto repo = find_pkgindex_repo();
        if (!repo) skip((std::ostringstream{} << "xim-pkgindex repo not found").str());
        repoDir_ = *repo;
    }
};

struct XimIndexTest__BuildIndex : XimIndexTest { void body_(); };

UTest XimIndexTest__BuildIndex_case{"XimIndexTest.BuildIndex", [] { XimIndexTest__BuildIndex f; luban::testkit::run_fixture(f); }};

void XimIndexTest__BuildIndex::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto result = mgr.rebuild();
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error();
    expect(static_cast<bool>(mgr.is_loaded()));
    expect(gt(mgr.size(), 40u));  // should have 50+ entries
}

struct XimIndexTest__SearchPackage : XimIndexTest { void body_(); };

UTest XimIndexTest__SearchPackage_case{"XimIndexTest.SearchPackage", [] { XimIndexTest__SearchPackage f; luban::testkit::run_fixture(f); }};

void XimIndexTest__SearchPackage::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto r = mgr.rebuild();
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    auto results = mgr.search("gcc");
    expect(!static_cast<bool>(results.empty()));
    // At least one result should contain "gcc"
    bool found = false;
    for (auto& name : results) {
        if (name.find("gcc") != std::string::npos) {
            found = true;
            break;
        }
    }
    expect(static_cast<bool>(found)) << "search for 'gcc' should return gcc-related packages";
}

struct XimIndexTest__MatchVersion : XimIndexTest { void body_(); };

UTest XimIndexTest__MatchVersion_case{"XimIndexTest.MatchVersion", [] { XimIndexTest__MatchVersion f; luban::testkit::run_fixture(f); }};

void XimIndexTest__MatchVersion::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto r = mgr.rebuild();
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    auto match = mgr.match_version("gcc");
    expect(static_cast<bool>(match.has_value())) << "should find a versioned gcc entry";
    if (match) {
        expect(ne(match->find("gcc"), std::string::npos));
    }
}

struct XimIndexTest__FindEntry : XimIndexTest { void body_(); };

UTest XimIndexTest__FindEntry_case{"XimIndexTest.FindEntry", [] { XimIndexTest__FindEntry f; luban::testkit::run_fixture(f); }};

void XimIndexTest__FindEntry::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto r = mgr.rebuild();
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    // Find a known package
    auto match = mgr.match_version("gcc");
    expect(fatal(static_cast<bool>(match.has_value())));
    auto* entry = mgr.find_entry(*match);
    expect(fatal(ne(entry, nullptr)));
    expect(!static_cast<bool>(entry->path.empty()));
}

struct XimIndexTest__LoadPackage : XimIndexTest { void body_(); };

UTest XimIndexTest__LoadPackage_case{"XimIndexTest.LoadPackage", [] { XimIndexTest__LoadPackage f; luban::testkit::run_fixture(f); }};

void XimIndexTest__LoadPackage::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto r = mgr.rebuild();
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    auto match = mgr.match_version("gcc");
    expect(fatal(static_cast<bool>(match.has_value())));

    auto pkg = mgr.load_package(*match);
    expect(fatal(static_cast<bool>(pkg.has_value()))) << pkg.error();
    expect(eq(pkg->name, "gcc"));
}

struct XimIndexTest__AllNames : XimIndexTest { void body_(); };

UTest XimIndexTest__AllNames_case{"XimIndexTest.AllNames", [] { XimIndexTest__AllNames f; luban::testkit::run_fixture(f); }};

void XimIndexTest__AllNames::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto r = mgr.rebuild();
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    auto names = mgr.all_names();
    expect(gt(names.size(), 40u));
    // Should be sorted
    expect(static_cast<bool>(std::is_sorted(names.begin(), names.end())));
}

struct XimIndexTest__MarkInstalled : XimIndexTest { void body_(); };

UTest XimIndexTest__MarkInstalled_case{"XimIndexTest.MarkInstalled", [] { XimIndexTest__MarkInstalled f; luban::testkit::run_fixture(f); }};

void XimIndexTest__MarkInstalled::body_() {
    xlings::xim::IndexManager mgr(repoDir_);
    auto r = mgr.rebuild();
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    auto match = mgr.match_version("gcc");
    expect(fatal(static_cast<bool>(match.has_value())));

    mgr.mark_installed(*match, true);
    auto* entry = mgr.find_entry(*match);
    expect(fatal(ne(entry, nullptr)));
    expect(static_cast<bool>(entry->installed));

    mgr.mark_installed(*match, false);
    entry = mgr.find_entry(*match);
    expect(!static_cast<bool>(entry->installed));
}

struct XimIndexTest__EmptyRepoDirFails : XimIndexTest { void body_(); };

UTest XimIndexTest__EmptyRepoDirFails_case{"XimIndexTest.EmptyRepoDirFails", [] { XimIndexTest__EmptyRepoDirFails f; luban::testkit::run_fixture(f); }};

void XimIndexTest__EmptyRepoDirFails::body_() {
    xlings::xim::IndexManager mgr;
    auto result = mgr.rebuild();
    expect(!static_cast<bool>(result.has_value()));
}

struct XimIndexTest__NonexistentRepoDirFails : XimIndexTest { void body_(); };

UTest XimIndexTest__NonexistentRepoDirFails_case{"XimIndexTest.NonexistentRepoDirFails", [] { XimIndexTest__NonexistentRepoDirFails f; luban::testkit::run_fixture(f); }};

void XimIndexTest__NonexistentRepoDirFails::body_() {
    xlings::xim::IndexManager mgr("/tmp/nonexistent_xim_repo_dir_xyz");
    auto result = mgr.rebuild();
    expect(!static_cast<bool>(result.has_value()));
}

UTest XimNamespaceIndexTest__PreservesSameNameCandidatesAndCanonicalOperations{"XimNamespaceIndexTest.PreservesSameNameCandidatesAndCanonicalOperations", [] {
    auto fixture = find_fixture_repo("index-same-name");
    expect(fatal(static_cast<bool>(fixture.has_value())));

    xlings::xim::IndexManager mgr(*fixture, "fixture-default");
    auto result = mgr.rebuild();
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error();

    expect(eq(mgr.find_candidates("demo"), (std::vector<std::string> { "alpha:demo", "beta:demo" })));
    expect(eq(mgr.find_candidates("demo", std::string_view { "alpha" }), (std::vector<std::string> { "alpha:demo" })));

    auto* alphaEntry = mgr.find_entry("alpha:demo");
    auto* betaEntry = mgr.find_entry("beta:demo");
    expect(fatal(ne(alphaEntry, nullptr)));
    expect(fatal(ne(betaEntry, nullptr)));
    expect(eq(alphaEntry->identity.namespaceName, "alpha"));
    expect(eq(betaEntry->identity.namespaceName, "beta"));

    auto alphaPackage = mgr.load_package("alpha:demo");
    auto betaPackage = mgr.load_package("beta:demo");
    expect(fatal(static_cast<bool>(alphaPackage.has_value()))) << alphaPackage.error();
    expect(fatal(static_cast<bool>(betaPackage.has_value()))) << betaPackage.error();
    expect(eq(alphaPackage->description, "Alpha namespace demo package"));
    expect(eq(betaPackage->description, "Beta namespace demo package"));

    mgr.mark_installed("alpha:demo", true);
    expect(static_cast<bool>(mgr.find_entry("alpha:demo")->installed));
    expect(!static_cast<bool>(mgr.find_entry("beta:demo")->installed));
    expect(eq(mgr.entry_path("alpha:demo"), alphaEntry->path));
}};

UTest XimNamespaceIndexTest__RejectsDuplicateEffectiveIdentityWithBothPaths{"XimNamespaceIndexTest.RejectsDuplicateEffectiveIdentityWithBothPaths", [] {
    auto fixture = find_fixture_repo("index-duplicate");
    expect(fatal(static_cast<bool>(fixture.has_value())));

    xlings::xim::IndexManager mgr(*fixture, "xim");
    auto result = mgr.rebuild();
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(ne(result.error().find("duplicate package identity 'xim:demo'"), std::string::npos));
    expect(ne(result.error().find("implicit.demo.lua"), std::string::npos));
    expect(ne(result.error().find("explicit.demo.lua"), std::string::npos));
}};

UTest XimCatalogLocalIdentityTest__VersionedOnlyAndAliasUseIndexResolutionWithoutRecipes{"XimCatalogLocalIdentityTest.VersionedOnlyAndAliasUseIndexResolutionWithoutRecipes", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-local-identity-{}",
                      std::chrono::steady_clock::now()
                          .time_since_epoch().count());
    fs::create_directories(root);
    const auto marker = root / "recipe-ran";
    const auto recipe = root / "pkg.lua";
    const auto unrelated = root / "unrelated.lua";
    luban::platform::write_string_to_file(recipe.string(),
        std::format("local f=io.open('{}','w'); f:write('pkg'); f:close()",
                    marker.string()));
    luban::platform::write_string_to_file(unrelated.string(),
        std::format("local f=io.open('{}','w'); f:write('other'); f:close()",
                    marker.string()));
    auto index = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", recipe),
        identity_entry("ns", "shortcut", {}, unrelated, "pkg"),
        identity_entry("other", "unrelated", "9.0.0", unrelated),
    });
    const xlings::xim::RepoIndexSpec spec{
        .name = "global-a",
        .scope = xlings::xim::PackageScope::Global,
    };
    const std::array views{
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = spec.name,
            .scope = spec.scope,
            .subIndex = spec.subIndex,
            .index = &index,
            .storeRoot = root / "store",
        },
    };

    const auto direct =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "ns:pkg");
    const auto alias =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "ns:shortcut");

    expect(fatal(static_cast<bool>(direct.has_value()))) << direct.error();
    expect(eq(direct->rawName, "ns:pkg@1.0.0"));
    expect(eq(direct->version, "1.0.0"));
    expect(eq(direct->pkgFile, recipe));
    expect(fatal(static_cast<bool>(alias.has_value()))) << alias.error();
    expect(eq(alias->canonicalName, "ns:pkg"));
    expect(eq(alias->rawName, "ns:pkg@1.0.0"));
    expect(eq(alias->version, "1.0.0"));
    expect(!static_cast<bool>(fs::exists(marker)));
    fs::remove_all(root);
}};

UTest XimCatalogLocalIdentityTest__DuplicateGlobalRepositoriesStayAmbiguous{"XimCatalogLocalIdentityTest.DuplicateGlobalRepositoriesStayAmbiguous", [] {
    auto first = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", "/repo-a/pkg.lua"),
    });
    auto second = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", "/repo-b/pkg.lua"),
    });
    const xlings::xim::RepoIndexSpec specA{
        .name = "global-a",
        .scope = xlings::xim::PackageScope::Global,
    };
    const xlings::xim::RepoIndexSpec specB{
        .name = "global-b",
        .scope = xlings::xim::PackageScope::Global,
    };
    const std::array views{
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = specA.name, .scope = specA.scope,
            .subIndex = specA.subIndex, .index = &first,
            .storeRoot = "/store-a"},
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = specB.name, .scope = specB.scope,
            .subIndex = specB.subIndex, .index = &second,
            .storeRoot = "/store-b"},
    };

    const auto result =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "ns:pkg");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(ne(result.error().find("ambiguous"), std::string::npos));
    expect(ne(result.error().find("global-a"), std::string::npos));
    expect(ne(result.error().find("global-b"), std::string::npos));
}};

UTest XimCatalogLocalIdentityTest__CrossRepoScopeNeverShadowsWithoutXpmVersionProof{"XimCatalogLocalIdentityTest.CrossRepoScopeNeverShadowsWithoutXpmVersionProof", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-local-scope-proof-{}",
                      std::chrono::steady_clock::now()
                          .time_since_epoch().count());
    fs::create_directories(root);
    const auto marker = root / "recipe-ran";
    const auto recipe = root / "pkg.lua";
    luban::platform::write_string_to_file(recipe.string(),
        std::format("local f=io.open('{}','w'); f:write('ran'); f:close()",
                    marker.string()));

    auto globalUnversioned = make_identity_index({
        identity_entry("ns", "pkg", {}, recipe),
    });
    auto projectUnversioned = make_identity_index({
        identity_entry("ns", "pkg", {}, recipe),
    });
    auto globalVersioned = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", recipe),
    });
    auto projectVersioned = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", recipe),
    });
    auto globalSecond = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", recipe),
    });
    auto projectSecond = make_identity_index({
        identity_entry("ns", "pkg", "1.0.0", recipe),
    });
    const xlings::xim::RepoIndexSpec globalSpec{
        .name = "global",
        .scope = xlings::xim::PackageScope::Global,
    };
    const xlings::xim::RepoIndexSpec projectSpecA{
        .name = "project-a",
        .scope = xlings::xim::PackageScope::Project,
    };
    const xlings::xim::RepoIndexSpec projectSpecB{
        .name = "project-b",
        .scope = xlings::xim::PackageScope::Project,
    };
    const std::array unversionedViews{
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = projectSpecA.name, .scope = projectSpecA.scope,
            .subIndex = projectSpecA.subIndex,
            .index = &projectUnversioned,
            .storeRoot = "/project-store-a"},
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = globalSpec.name, .scope = globalSpec.scope,
            .subIndex = globalSpec.subIndex,
            .index = &globalUnversioned,
            .storeRoot = "/global-store"},
    };
    const auto unversioned =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            unversionedViews, "ns:pkg");
    expect(!static_cast<bool>(unversioned.has_value()));

    const std::array versionedViews{
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = projectSpecA.name, .scope = projectSpecA.scope,
            .subIndex = projectSpecA.subIndex, .index = &projectVersioned,
            .storeRoot = "/project-store-a"},
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = globalSpec.name, .scope = globalSpec.scope,
            .subIndex = globalSpec.subIndex, .index = &globalVersioned,
            .storeRoot = "/global-store"},
    };
    const auto versioned =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            versionedViews, "ns:pkg");
    expect(!static_cast<bool>(versioned.has_value()));

    const std::array fourRepoViews{
        versionedViews[0],
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = projectSpecB.name, .scope = projectSpecB.scope,
            .subIndex = projectSpecB.subIndex, .index = &projectSecond,
            .storeRoot = "/project-store-b"},
        versionedViews[1],
        xlings::xim::catalog_detail::LocalIdentityRepoView{
            .repoName = "global-b",
            .scope = xlings::xim::PackageScope::Global,
            .index = &globalSecond,
            .storeRoot = "/global-store-b"},
    };
    const auto fourRepos =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            fourRepoViews, "ns:pkg");
    expect(!static_cast<bool>(fourRepos.has_value()));

    const std::array projectViews{fourRepoViews[0], fourRepoViews[1]};
    const std::array globalViews{fourRepoViews[2], fourRepoViews[3]};
    expect(!static_cast<bool>(xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            projectViews, "ns:pkg").has_value()));
    expect(!static_cast<bool>(xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            globalViews, "ns:pkg").has_value()));

    const auto projectOnly =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            std::span{versionedViews}.first(1), "ns:pkg");
    const auto globalOnly =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            std::span{versionedViews}.last(1), "ns:pkg");
    expect(fatal(static_cast<bool>(projectOnly.has_value()))) << projectOnly.error();
    expect(fatal(static_cast<bool>(globalOnly.has_value()))) << globalOnly.error();
    expect(eq(projectOnly->repoName, "project-a"));
    expect(eq(globalOnly->repoName, "global"));
    expect(!static_cast<bool>(fs::exists(marker)));
    fs::remove_all(root);
}};

// ============================================================
// xim resolver tests
// ============================================================

// The IndexManager overload of resolve() is gone: it was a second
// version-resolution path that never reached production (only these tests
// called it), and it resolved `@<hint>` by using the hint verbatim as the
// version -- so `xim:python@3` meant a literal version "3" there and a
// semver range everywhere else. Two answers to one question is what these
// tests now guard against, from the other end: pin_target_to_subos is the
// single place a target meets an already-active version.

using xlings::xim::pin_target_to_subos;

// A workspace stub: whatever the test says is active.
static auto active_map(std::map<std::string, std::string> m) {
    return [m = std::move(m)](const std::string& name) -> std::string {
        auto it = m.find(name.starts_with("xim:") ? name.substr(4) : name);
        return it == m.end() ? std::string{} : it->second;
    };
}

UTest XimPinToActive__NoCallbackLeavesTargetAlone{"XimPinToActive.NoCallbackLeavesTargetAlone", [] {
    expect(eq(pin_target_to_subos("xim:mcpp", {}), "xim:mcpp"));
}};

UTest XimPinToActive__NothingActiveLeavesTargetAlone{"XimPinToActive.NothingActiveLeavesTargetAlone", [] {
    auto active = active_map({});
    expect(eq(pin_target_to_subos("xim:mcpp", active), "xim:mcpp"));
}};

UTest XimPinToActive__UnpinnedDepTakesTheActiveVersion{"XimPinToActive.UnpinnedDepTakesTheActiveVersion", [] {
    // The whole point: `deps = {"xim:mcpp"}` must not drag in the newest
    // mcpp when a perfectly good one is already active.
    auto active = active_map({{"mcpp", "2026.7.30.2"}});
    expect(eq(pin_target_to_subos("xim:mcpp", active), "xim:mcpp@2026.7.30.2"));
}};

UTest XimPinToActive__StripsNamespaceWhenLookingUpActive{"XimPinToActive.StripsNamespaceWhenLookingUpActive", [] {
    // `xim:python` and `python` are one package; the version asked for is its.
    auto active = active_map({{"python", "3.11.4"}});
    expect(eq(pin_target_to_subos("xim:python@3", active), "xim:python@3.11.4"));
    expect(eq(pin_target_to_subos("python@3", active), "python@3.11.4"));
}};

UTest XimPinToActive__RangeConstraintUsesSemverNotPrefix{"XimPinToActive.RangeConstraintUsesSemverNotPrefix", [] {
    auto active = active_map({{"lib", "1.10.0"}});
    // `@1.1` must not be satisfied by 1.10.0 -- the bug a starts_with test has.
    expect(eq(pin_target_to_subos("lib@1.1", active), "lib@1.1"));
    expect(eq(pin_target_to_subos("lib@^1.2", active), "lib@1.10.0"));
    expect(eq(pin_target_to_subos("lib@1", active), "lib@1.10.0"));
}};

// #739 (design 2026-11-27 §7.1): an exact entry key of the index is that
// version, so a longer active one does not answer it; a range still does. And
// an active version of another index is that index's.
UTest XimPinToActive__AnExactEntryKeyIsNotAnsweredByALongerActiveVersion{"XimPinToActive.AnExactEntryKeyIsNotAnsweredByALongerActiveVersion", [] {
    auto active = active_map({{"glibc", "2.44.2"}});
    const xlings::xim::ExactKeyFn exact = [](const std::string& t) { return t.ends_with("@2.44"); };
    expect(eq(pin_target_to_subos("xim:glibc@2.44", active, exact), "xim:glibc@2.44"));
    expect(eq(pin_target_to_subos("xim:glibc@~2.44", active, exact), "xim:glibc@2.44.2"));
    // Without the index's answer: the old prefix reading.
    expect(eq(pin_target_to_subos("xim:glibc@2.44", active), "xim:glibc@2.44.2"));

    auto namespaced = active_map({{"fixture:rt", "2.44.2"}});
    expect(eq(pin_target_to_subos("fixture:rt@~2.44", namespaced), "fixture:rt@2.44.2"));
    expect(eq(pin_target_to_subos("rt@~2.44", namespaced), "rt@~2.44"));
    expect(eq(pin_target_to_subos("other:rt@~2.44", namespaced), "other:rt@~2.44"));
}};

UTest XimPinToActive__ExactPinIsNeverOverridden{"XimPinToActive.ExactPinIsNeverOverridden", [] {
    // An exact `@2.39` means 2.39. An active 2.38 does not satisfy it, so the
    // target survives untouched and the install goes ahead.
    auto active = active_map({{"glibc", "2.38"}});
    expect(eq(pin_target_to_subos("xim:glibc@2.39", active), "xim:glibc@2.39"));
    auto satisfied = active_map({{"glibc", "2.39"}});
    expect(eq(pin_target_to_subos("xim:glibc@2.39", satisfied), "xim:glibc@2.39"));
}};

// ── namespace priority: `local` ranks last ────────────────────────────────
//
// Refusing an ambiguous bare name is right where there is NO rule. `local` is
// not a peer of the maintained namespaces -- it is the side-loading one, where
// a dev script's recipe stays forever -- and the refusal had a cost measured
// on a real machine: `xlings self update` refused because `local:xlings` and
// `xim:xlings` tied, so NOTHING upgraded the entry binary, and the home spent
// weeks dispatching every shim through a June client.
//
// The rule is deliberately the smallest one that fixes that: demote `local`,
// invent no order among the others, leave explicitly-qualified targets alone,
// and NAME the loser.

namespace {
std::array<xlings::xim::catalog_detail::LocalIdentityRepoView, 1>
one_repo_view(const xlings::xim::IndexManager& index) {
    return { xlings::xim::catalog_detail::LocalIdentityRepoView{
        .repoName = "global",
        .scope = xlings::xim::PackageScope::Global,
        .subIndex = false,
        .index = &index,
        .storeRoot = "/store",
    } };
}
}  // namespace

UTest XimNamespacePriorityTest__LocalLosesABareNameAndIsNamed{"XimNamespacePriorityTest.LocalLosesABareNameAndIsNamed", [] {
    auto index = make_identity_index({
        identity_entry("xim", "xlings", "2026.8.11.1", "/repo/xim/xlings.lua"),
        identity_entry("local", "xlings", "0.4.51", "/repo/local/xlings.lua"),
    });
    const auto views = one_repo_view(index);
    const auto got =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "xlings");
    expect(fatal(static_cast<bool>(got.has_value()))) << got.error();
    expect(eq(got->canonicalName, "xim:xlings"));
    // The demotion is DATA, not just a log line: a pick nobody can see is the
    // thing this rule must not become.
    expect(fatal(eq(got->demoted.size(), 1u)));
    expect(eq(got->demoted.front().coordinate, "local:xlings@0.4.51"));
    expect(eq(got->demoted.front().version, "0.4.51"));
}};

UTest XimNamespacePriorityTest__AnExplicitlyQualifiedLocalTargetIsUntouched{"XimNamespacePriorityTest.AnExplicitlyQualifiedLocalTargetIsUntouched", [] {
    auto index = make_identity_index({
        identity_entry("xim", "xlings", "2026.8.11.1", "/repo/xim/xlings.lua"),
        identity_entry("local", "xlings", "0.4.51", "/repo/local/xlings.lua"),
    });
    const auto views = one_repo_view(index);
    const auto got =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "local:xlings");
    expect(fatal(static_cast<bool>(got.has_value()))) << got.error();
    expect(eq(got->canonicalName, "local:xlings"));
    expect(static_cast<bool>(got->demoted.empty()))
        << "the user said which one; nothing was overruled";
}};

UTest XimNamespacePriorityTest__ABareNameIsTheDefaultNamespaces{"XimNamespacePriorityTest.ABareNameIsTheDefaultNamespaces", clause{"PKG-BARE-NAME"}, [] {
    // `tool` IS `xim:tool` (design 2026-12-27 §9.2, D245): nothing was beaten, so nothing is said.
    auto index = make_identity_index({
        identity_entry("xim", "tool", "1.0.0", "/repo/xim/tool.lua"),
        identity_entry("d2x", "tool", "2.0.0", "/repo/d2x/tool.lua"),
    });
    const auto views = one_repo_view(index);
    const auto got = xlings::xim::catalog_detail::resolve_local_identity_from_repos(views, "tool");
    expect(fatal(static_cast<bool>(got.has_value()))) << got.error();
    expect(eq(got->canonicalName, "xim:tool"));
    expect(static_cast<bool>(got->demoted.empty()));
}};

UTest XimNamespacePriorityTest__TwoNonLocalNamespacesStillRefuse{"XimNamespacePriorityTest.TwoNonLocalNamespacesStillRefuse", [] {
    // Between two other publishers there IS no rule. Inventing one would be
    // exactly the silent pick the deterministic-or-refuse contract forbids.
    auto index = make_identity_index({
        identity_entry("scode", "tool", "1.0.0", "/repo/scode/tool.lua"),
        identity_entry("d2x", "tool", "2.0.0", "/repo/d2x/tool.lua"),
    });
    const auto views = one_repo_view(index);
    const auto got =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "tool");
    expect(fatal(!static_cast<bool>(got.has_value())));
    expect(ne(got.error().find("ambiguous"), std::string::npos));
}};

UTest XimNamespacePriorityTest__LocalAloneStillResolves{"XimNamespacePriorityTest.LocalAloneStillResolves", [] {
    // Demotion is a tiebreak, not an exclusion: a package only `local` has is
    // still that package.
    auto index = make_identity_index({
        identity_entry("local", "mytool", "0.1.0", "/repo/local/mytool.lua"),
    });
    const auto views = one_repo_view(index);
    const auto got =
        xlings::xim::catalog_detail::resolve_local_identity_from_repos(
            views, "mytool");
    expect(fatal(static_cast<bool>(got.has_value()))) << got.error();
    expect(eq(got->canonicalName, "local:mytool"));
    expect(static_cast<bool>(got->demoted.empty()));
}};

// ── demotion verdict: one rule, shared by the gate and the notice ─────────
//
// `detail_::demotion_verdict` is the single place that decides "is every
// demoted candidate a duplicate of the version already chosen" and builds
// the fingerprint/`losers` string from it -- both `announce_demotion_`'s
// in-process gate and `demotion_notice`'s persisted one call it rather than
// each recomputing the same three lines (review finding: they used to).
UTest XimDemotionVerdict__SameVersionIsNullopt{"XimDemotionVerdict.SameVersionIsNullopt", [] {
    xlings::xim::PackageMatch chosen;
    chosen.canonicalName = "xim:xlings";
    chosen.version = "0.4.51";
    chosen.demoted = { { "local:xlings@0.4.51", "0.4.51" } };

    expect(!static_cast<bool>(xlings::xim::detail_::demotion_verdict("xlings", chosen)
                     .has_value()))
        << "every demoted candidate is the version already chosen: nothing "
           "to verdict";
}};

UTest XimDemotionVerdict__NoDemotedCandidatesIsNullopt{"XimDemotionVerdict.NoDemotedCandidatesIsNullopt", [] {
    xlings::xim::PackageMatch chosen;
    chosen.canonicalName = "xim:xlings";
    chosen.version = "2026.8.11.1";

    expect(!static_cast<bool>(xlings::xim::detail_::demotion_verdict("xlings", chosen)
                     .has_value()));
}};

UTest XimDemotionVerdict__MixedVersionsProducesFingerprintAndLosers{"XimDemotionVerdict.MixedVersionsProducesFingerprintAndLosers", [] {
    xlings::xim::PackageMatch chosen;
    chosen.canonicalName = "xim:xlings";
    chosen.version = "2026.8.11.1";
    chosen.demoted = { { "local:xlings@0.4.51", "0.4.51" } };

    auto verdict = xlings::xim::detail_::demotion_verdict("xlings", chosen);
    expect(fatal(static_cast<bool>(verdict.has_value())));
    expect(eq(verdict->losers, "local:xlings@0.4.51"));
    expect(eq(verdict->fingerprint, "xlings\x1f" "xim:xlings\x1f" "local:xlings@0.4.51"));
}};

// ── demotion notice: a pure duplicate is not a conflict ───────────────────
//
// `local:xlings@0.4.51` sitting next to `xim:xlings@0.4.51` is the ordinary
// shape of a dev machine, not a namespace conflict: the version is
// identical, so there is nothing to pick between. `detail_::demotion_notice`
// is the free function behind `announce_demotion_`'s decision, with an
// injected `notice::Memo` so it is testable without a home -- see
// tests/unit/test_notice.cpp for the same shape of fake.

namespace {

struct CountingMemo {
    int markCalls = 0;
    std::set<std::string, std::less<>> seenKeys;

    xlings::notice::Memo memo() {
        return xlings::notice::Memo{
            .seen = [this](std::string_view id) { return seenKeys.contains(id); },
            .mark = [this](std::string_view id) {
                ++markCalls;
                seenKeys.emplace(id);
            },
        };
    }
};

}  // namespace

UTest XimDemotionNotice__DuplicateLocalCopyIsSilent{"XimDemotionNotice.DuplicateLocalCopyIsSilent", [] {
    xlings::xim::PackageMatch chosen;
    chosen.canonicalName = "xim:xlings";
    chosen.version = "0.4.51";
    chosen.demoted = { { "local:xlings@0.4.51", "0.4.51" } };

    CountingMemo counting;
    auto memo = counting.memo();

    expect(!static_cast<bool>(xlings::xim::detail_::demotion_notice("xlings", chosen, memo)))
        << "same version as the one chosen: nothing to report";
    expect(eq(counting.markCalls, 0))
        << "a pure duplicate must not even be remembered as announced";
}};

UTest XimDemotionNotice__BehindLocalCopyNotesOnce{"XimDemotionNotice.BehindLocalCopyNotesOnce", [] {
    xlings::xim::PackageMatch chosen;
    chosen.canonicalName = "xim:xlings";
    chosen.version = "2026.8.11.1";
    chosen.demoted = { { "local:xlings@0.4.51", "0.4.51" } };

    CountingMemo counting;
    auto memo = counting.memo();

    expect(static_cast<bool>(xlings::xim::detail_::demotion_notice("xlings", chosen, memo)))
        << "a real alternative (different version) is worth a word";
    expect(eq(counting.markCalls, 1));

    // Same target, same chosen, same losers -- the Memo already has this
    // fingerprint, so the second call must say nothing.
    expect(!static_cast<bool>(xlings::xim::detail_::demotion_notice("xlings", chosen, memo)));
    expect(eq(counting.markCalls, 1));
}};

// ============================================================
// #590 — a version alias is a name for another key, not a version that
// exists on disk. Range and no-hint selection must answer with the key the
// store can hold; the exact-match branch has always dereferenced it.
// ============================================================

namespace {

mcpplibs::xpkg::Package aliased_jdk_() {
    mcpplibs::xpkg::Package pkg;
    pkg.name = "jdk-temurin";
    pkg.spec = "1";
    mcpplibs::xpkg::PlatformResource real;
    real.url = "https://example.com/jdk-25.0.4+7.tar.gz";
    mcpplibs::xpkg::PlatformResource alias;
    alias.ref = "25.0.4+7";
    mcpplibs::xpkg::PlatformResource latest;
    latest.ref = "25.0.4+7";
    pkg.xpm.entries["linux"]["25.0.4+7"] = real;
    pkg.xpm.entries["linux"]["25.0.4"] = alias;
    pkg.xpm.entries["linux"]["latest"] = latest;
    return pkg;
}

}  // namespace

UTest XimSelectVersionAlias__RangeHintNeverPicksAnAliasKey{"XimSelectVersionAlias.RangeHintNeverPicksAnAliasKey", [] {
    const auto pkg = aliased_jdk_();
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", ">=11"), "25.0.4+7"));
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", "^25"), "25.0.4+7"));
}};

UTest XimSelectVersionAlias__ExactAliasHintStillDereferences{"XimSelectVersionAlias.ExactAliasHintStillDereferences", [] {
    const auto pkg = aliased_jdk_();
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", "25.0.4"), "25.0.4+7"));
}};

UTest XimSelectVersionAlias__NoHintWithoutLatestPicksAConcreteKey{"XimSelectVersionAlias.NoHintWithoutLatestPicksAConcreteKey", [] {
    mcpplibs::xpkg::Package pkg;
    pkg.name = "android-platform";
    pkg.spec = "1";
    mcpplibs::xpkg::PlatformResource real;
    real.url = "https://example.com/platform-35_r2.zip";
    mcpplibs::xpkg::PlatformResource alias;
    alias.ref = "35-r2";
    pkg.xpm.entries["linux"]["35-r2"] = real;
    pkg.xpm.entries["linux"]["35"] = alias;
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", ""), "35-r2"));
}};

UTest XimSelectVersionAlias__AnAliasToAMissingKeyStillNamesItsTarget{"XimSelectVersionAlias.AnAliasToAMissingKeyStillNamesItsTarget", [] {
    mcpplibs::xpkg::Package pkg;
    pkg.name = "x";
    pkg.spec = "1";
    mcpplibs::xpkg::PlatformResource alias;
    alias.ref = "2.0.0";
    pkg.xpm.entries["linux"]["2"] = alias;
    // The alias is the only entry; its target is what a store directory would
    // be called, so that is the answer -- never the alias string.
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", ">=1"), "2.0.0"));
}};

// 2026.9.12 F6: concrete_versions_ used to follow exactly ONE ref hop, so a
// CHAIN of aliases ("8" -> "8.0" -> "8.0.1", the real, concrete key) left
// ">=8" resolving to "8.0" -- itself just another name, never a directory
// the store created. Fixed to follow the chain to its end.
UTest XimSelectVersionAlias__ChainedAliasResolvesToItsConcreteEnd{"XimSelectVersionAlias.ChainedAliasResolvesToItsConcreteEnd", [] {
    mcpplibs::xpkg::Package pkg;
    pkg.name = "openjdk-chain";
    pkg.spec = "1";
    mcpplibs::xpkg::PlatformResource real;
    real.url = "https://example.com/jdk-8.0.1.tar.gz";
    mcpplibs::xpkg::PlatformResource middleAlias;
    middleAlias.ref = "8.0.1";
    mcpplibs::xpkg::PlatformResource headAlias;
    headAlias.ref = "8.0";
    pkg.xpm.entries["linux"]["8.0.1"] = real;
    pkg.xpm.entries["linux"]["8.0"] = middleAlias;
    pkg.xpm.entries["linux"]["8"] = headAlias;

    // A range hint that only "8"'s chain can satisfy: >=8 must land on the
    // real, concrete "8.0.1" -- not on "8.0", the middle link, which is
    // itself just another alias and was never installed on its own.
    //
    // (Exact-match hints ("8", "8.0") go through select_version_'s OWN
    // direct-lookup branch, a separate one-hop dereference this finding
    // does not touch -- concrete_versions_ backs the range/prefix branch
    // only, which is what this asserts.)
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", ">=8"), "8.0.1"));
}};

// Fix plan 2026-10-16 D4: a client older than an edition's min_client was
// refused the latest edition and stopped there, though it could use the one
// before (luban-fresh: `subos:luban-tiny needs xlings >= 2026.10.16.1, this
// is 2026.10.15.4`). With no version named it takes the newest it can use.
UTest XimSelectVersionMinClient__NoHintPassesOverAVersionThisClientCannotUse{"XimSelectVersionMinClient.NoHintPassesOverAVersionThisClientCannotUse", [] {
    mcpplibs::xpkg::Package pkg;
    pkg.name = "luban-tiny";
    pkg.spec = "1";
    mcpplibs::xpkg::PlatformResource latest, older, newest;
    latest.ref = "2026.10.16.1";
    newest.min_client = "2026.10.16.1";
    older.min_client = "2026.10.11.1";
    pkg.xpm.entries["linux"]["latest"] = latest;
    pkg.xpm.entries["linux"]["2026.10.11.1"] = older;
    pkg.xpm.entries["linux"]["2026.10.16.1"] = newest;
    std::string why;
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", "", {}, "2026.10.15.4", &why), "2026.10.11.1"));
    expect(ne(why.find("needs xlings >= 2026.10.16.1"), std::string::npos)) << why;
    expect(ne(why.find("xlings self update"), std::string::npos)) << why;
    why.clear();
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", "", {}, "2026.10.16.2", &why), "2026.10.16.1"));
    expect(static_cast<bool>(why.empty())) << why;
    // A version named is that version: the install refuses it, saying why.
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", "2026.10.16.1", {}, "2026.10.15.4"), "2026.10.16.1"));
    // Nothing this client can use: the newest stays, for the refusal to name.
    pkg.xpm.entries["linux"]["2026.10.11.1"].min_client = "2026.10.16.1";
    expect(eq(xlings::xim::detail_::select_version_(pkg, "linux", "", {}, "2026.10.15.4"), "2026.10.16.1"));
}};

// A platform's table holds every architecture's versions (xpkg §4.9): gcc on
// Windows is MinGW-w64 15.1.0 for x86_64 and Arm's 17.0.0-20261219 for
// aarch64. The selection takes among the versions that serve the architecture;
// `latest` naming one it does not have takes the newest it has, and says so; a
// version named outright stays that version, for the install to refuse.
UTest XimSelectVersionArch__TheArchitecturesVersionsAreTheCandidates{"XimSelectVersionArch.TheArchitecturesVersionsAreTheCandidates", [] {
    mcpplibs::xpkg::Package pkg;
    pkg.name = "gcc";
    pkg.spec = "1";
    mcpplibs::xpkg::PlatformResource latest, x86, arm, both;
    latest.ref = "15.1.0";
    x86.archs["x86_64"] = {};
    arm.archs["aarch64"] = {};
    pkg.xpm.entries["windows"]["latest"] = latest;
    pkg.xpm.entries["windows"]["15.1.0"] = x86;
    pkg.xpm.entries["windows"]["17.0.0-20261219"] = arm;
    namespace d = xlings::xim::detail_;
    std::string why;
    expect(eq(d::select_version_(pkg, "windows", "", "x86_64", {}, &why), "15.1.0"));
    expect(static_cast<bool>(why.empty())) << why;
    expect(eq(d::select_version_(pkg, "windows", "", "aarch64", {}, &why), "17.0.0-20261219"));
    expect(ne(why.find("gcc@latest is 15.1.0, which has no build for windows-aarch64"), std::string::npos)) << why;
    expect(eq(d::select_version_(pkg, "windows", "latest", "arm64"), "17.0.0-20261219"));
    // A range: among the architecture's versions, else among all, for the
    // refusal. Arm's snapshot is a prerelease of GCC 17: below 17.0.0, so the
    // prefix `17` does not reach it, while `>=15` does.
    expect(eq(d::select_version_(pkg, "windows", ">=15", "x86_64"), "15.1.0"));
    expect(eq(d::select_version_(pkg, "windows", ">=15", "aarch64"), "17.0.0-20261219"));
    expect(eq(d::select_version_(pkg, "windows", "^15", "aarch64"), "15.1.0"));
    expect(static_cast<bool>(d::select_version_(pkg, "windows", "17", "aarch64").empty()));
    // Named outright: that version.
    expect(eq(d::select_version_(pkg, "windows", "15.1.0", "aarch64"), "15.1.0"));
    // No architecture: every version, as before.
    expect(eq(d::select_version_(pkg, "windows", ""), "15.1.0"));
    // An entry that names no architecture serves every one; a range takes the
    // architecture's versions before the others.
    pkg.xpm.entries["windows"]["18.0.0"] = both;
    pkg.xpm.entries["windows"]["19.1.0"] = x86;
    expect(eq(d::select_version_(pkg, "windows", ">=15", "aarch64"), "18.0.0"));
    expect(eq(d::select_version_(pkg, "windows", ">=15", "x86_64"), "19.1.0"));
    pkg.xpm.entries["windows"].erase("19.1.0");
    // No version serves the architecture: the selection is the one before it.
    pkg.xpm.entries["windows"].erase("18.0.0");
    pkg.xpm.entries["windows"].erase("17.0.0-20261219");
    why.clear();
    expect(eq(d::select_version_(pkg, "windows", "", "aarch64", {}, &why), "15.1.0"));
    expect(static_cast<bool>(why.empty())) << why;
}};
