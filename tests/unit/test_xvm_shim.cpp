// tests/unit/test_xvm_shim.cpp — shim creation, shim env, and the filesystem header symlink farm.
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
import xlings.core.xvm.materialize;
import xlings.core.compact;
import xlings.core.config;
import xlings.core.home_config;
import luban.platform;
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

}  // namespace

// ============================================================
// xvm shim tests
// ============================================================

// ── shim env merge: scalar vars must not be blindly PATH-appended (#378) ──
UTest XvmShimEnvTest__EmptyExistingUsesExpanded{"XvmShimEnvTest.EmptyExistingUsesExpanded", [] {
    auto v = xlings::xvm::merge_shim_env_value("/etc/ssl/certs/ca.crt", "");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(*v, "/etc/ssl/certs/ca.crt"));
}};

UTest XvmShimEnvTest__IdenticalExistingIsNoop{"XvmShimEnvTest.IdenticalExistingIsNoop", [] {
    // Both the caller (compact::git CA pin) and the shim's lua envs resolve
    // the same path; re-appending would corrupt it into "x:x".
    auto v = xlings::xvm::merge_shim_env_value("/etc/ssl/certs/ca.crt",
                                               "/etc/ssl/certs/ca.crt");
    expect(!static_cast<bool>(v.has_value()));
}};

UTest XvmShimEnvTest__ComponentAlreadyPresentIsNoop{"XvmShimEnvTest.ComponentAlreadyPresentIsNoop", [] {
    std::string existing = std::string("/a/lib") + luban::platform::path_separator() + "/b/lib";
    expect(!static_cast<bool>(xlings::xvm::merge_shim_env_value("/b/lib", existing).has_value()));
}};

UTest XvmShimEnvTest__NewComponentPrepends{"XvmShimEnvTest.NewComponentPrepends", [] {
    auto v = xlings::xvm::merge_shim_env_value("/new/lib", "/old/lib");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(*v, std::string("/new/lib") + luban::platform::path_separator() + "/old/lib"));
}};

UTest XvmShimTest__ExtractProgramName{"XvmShimTest.ExtractProgramName", [] {
    expect(eq(xlings::xvm::extract_program_name("/usr/bin/gcc"), "gcc"));
    expect(eq(xlings::xvm::extract_program_name("./gcc"), "gcc"));
    expect(eq(xlings::xvm::extract_program_name("gcc"), "gcc"));
    expect(eq(xlings::xvm::extract_program_name("/home/user/.xlings/subos/default/bin/node"), "node"));
    expect(eq(xlings::xvm::extract_program_name("/path/to/xlings"), "xlings"));
}};

UTest XvmShimTest__ResolveExecutableFindsProgram{"XvmShimTest.ResolveExecutableFindsProgram", [] {
    // resolve_executable only looks up program_name as a file.
    // Alias handling is done separately in shim_dispatch via platform::exec.
    namespace fs = std::filesystem;
    auto testDir = fs::temp_directory_path() / "xlings_env_alias_test";
    fs::remove_all(testDir);
    fs::create_directories(testDir / "bin");

    // Create a "gcc" binary but no "cc"
    auto gcc_path = testDir / "bin" / "gcc";
    luban::platform::write_string_to_file(gcc_path.string(), "#!/bin/sh\n");

    // "cc" does not exist as a file → empty
    auto result1 = xlings::xvm::resolve_executable("cc", testDir.string(), "");
    expect(static_cast<bool>(result1.empty()));

    // "gcc" exists under bin/ → found
    auto result2 = xlings::xvm::resolve_executable("gcc", testDir.string(), "");
    expect(!static_cast<bool>(result2.empty()));
    expect(eq(result2, testDir / "bin" / "gcc"));

    fs::remove_all(testDir);
}};

UTest XvmShimTest__IsXlingsBinary{"XvmShimTest.IsXlingsBinary", [] {
    // 0.4.8 collapsed the multicall surface to a single canonical name.
    // {xim, xvm, xself, xsubos, xinstall} are deprecated aliases that
    // main.cpp short-circuits to a migration error — they must NOT be
    // recognized as xlings here, otherwise they'd skip the error path.
    expect(static_cast<bool>(xlings::xvm::is_xlings_binary("xlings")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("xim")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("xvm")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("xself")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("gcc")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("node")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("g++")));
    expect(!static_cast<bool>(xlings::xvm::is_xlings_binary("")));
}};

UTest XvmShimTest__ResolveAliasCommandToFullPath{"XvmShimTest.ResolveAliasCommandToFullPath", [] {
    // Test: alias command's first word resolves to full path
    namespace fs = std::filesystem;
    auto testDir = fs::temp_directory_path() / "xlings_alias_resolve_test";
    fs::remove_all(testDir);
    fs::create_directories(testDir / "bin");

    // Create a real gcc binary file
    auto gcc_path = testDir / "bin" / "gcc";
    luban::platform::write_string_to_file(gcc_path.string(), "#!/bin/sh\n");

    // resolve_executable should find bin/gcc
    auto result = xlings::xvm::resolve_executable("gcc", testDir.string(), "");
    expect(!static_cast<bool>(result.empty()));
    expect(eq(result, testDir / "bin" / "gcc"));

    // Non-existent binary returns empty path
    auto result2 = xlings::xvm::resolve_executable("not-exist", testDir.string(), "");
    expect(static_cast<bool>(result2.empty()));

    fs::remove_all(testDir);
}};

UTest XvmShimTest__ResolveAliasDirectPath{"XvmShimTest.ResolveAliasDirectPath", [] {
    // Test: when path root directly contains the binary (no bin/ subdir)
    namespace fs = std::filesystem;
    auto testDir = fs::temp_directory_path() / "xlings_alias_direct_test";
    fs::remove_all(testDir);
    fs::create_directories(testDir);

    // Create binary directly in path root
    auto gcc_path = testDir / "gcc";
    luban::platform::write_string_to_file(gcc_path.string(), "#!/bin/sh\n");

    // resolve_executable should find path/gcc directly
    auto result = xlings::xvm::resolve_executable("gcc", testDir.string(), "");
    expect(!static_cast<bool>(result.empty()));
    expect(eq(result, testDir / "gcc"));

    fs::remove_all(testDir);
}};

// ============================================================
// alias resolution — the four tiers the runtime actually searches
// ============================================================
//
// The alias branch of shim_dispatch prepends `<payload>`, `<payload>/bin` and
// the subos bin dir to PATH and hands the command to a shell, so an alias can
// legitimately resolve at any of four places. `self doctor` used to ask
// resolve_executable, which knows only the first two, and reported the other
// two as broken — thirty-four false warnings on one measured home, with a
// genuinely unresolvable alias indistinguishable among them.

namespace {

struct AliasFixture {
    std::filesystem::path root;
    std::filesystem::path payload;
    std::filesystem::path subosBin;
    std::filesystem::path hostBin;

    explicit AliasFixture(std::string_view name) {
        namespace fs = std::filesystem;
        root = fs::temp_directory_path() / name;
        fs::remove_all(root);
        payload  = root / "payload";
        subosBin = root / "subos" / "bin";
        hostBin  = root / "host" / "bin";
        fs::create_directories(payload / "bin");
        fs::create_directories(subosBin);
        fs::create_directories(hostBin);
    }
    ~AliasFixture() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    void put(const std::filesystem::path& dir, std::string_view name) const {
        luban::platform::write_string_to_file(
            (dir / name).string(), "#!/bin/sh\n");
    }
};

}  // namespace

UTest AliasResolutionTest__ItsOwnPayloadWins{"AliasResolutionTest.ItsOwnPayloadWins", [] {
    AliasFixture fx{"xlings_alias_tier_payload"};
    fx.put(fx.payload / "bin", "tool");
    fx.put(fx.subosBin, "tool");

    const auto r = xlings::xvm::resolve_alias_program(
        "tool", fx.payload.string(), "", fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::Payload));
    expect(eq(r.path, fx.payload / "bin" / "tool"));
}};

// The `madd` → `mcpp` case, and the reason thirty of the measured warnings
// existed: the package that registers the short commands ships no payload at
// all, and every one of its aliases names a program another package
// installed.
UTest AliasResolutionTest__ASiblingShimInTheSubosResolves{"AliasResolutionTest.ASiblingShimInTheSubosResolves", [] {
    AliasFixture fx{"xlings_alias_tier_sibling"};
    fx.put(fx.subosBin, "mcpp");

    const auto r = xlings::xvm::resolve_alias_program(
        "mcpp", fx.payload.string(), "", fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::SubosBin));
    expect(eq(r.path, fx.subosBin / "mcpp"));
}};

UTest AliasResolutionTest__AHostCommandIsFoundAndNamedAsSuch{"AliasResolutionTest.AHostCommandIsFoundAndNamedAsSuch", [] {
    AliasFixture fx{"xlings_alias_tier_host"};
    fx.put(fx.hostBin, "sh");

    const auto r = xlings::xvm::resolve_alias_program(
        "sh", fx.payload.string(), "", fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::SystemPath));
    expect(eq(r.path, fx.hostBin / "sh"));
}};

UTest AliasResolutionTest__TheSubosComesBeforeTheHost{"AliasResolutionTest.TheSubosComesBeforeTheHost", [] {
    // Order matters: the runtime PREPENDS the subos bin dir, so a name that
    // exists in both is xlings's, not the host's. Getting this backwards
    // would report a working sibling command as a portability problem.
    AliasFixture fx{"xlings_alias_tier_order"};
    fx.put(fx.subosBin, "git");
    fx.put(fx.hostBin, "git");

    const auto r = xlings::xvm::resolve_alias_program(
        "git", fx.payload.string(), "", fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::SubosBin));
}};

UTest AliasResolutionTest__NothingAnywhereIsNowhere{"AliasResolutionTest.NothingAnywhereIsNowhere", [] {
    AliasFixture fx{"xlings_alias_tier_nowhere"};

    const auto r = xlings::xvm::resolve_alias_program(
        "absent", fx.payload.string(), "", fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::Nowhere));
    expect(static_cast<bool>(r.path.empty()));
}};

// An absolute alias is a pinned path, not a host command. The measured home
// had five `claude` entries whose alias is a full path into xlings's own
// payload store; calling those "satisfied by the host" inverts the
// portability fact they represent.
UTest AliasResolutionTest__AnAbsolutePathThatExistsIsItsOwnAnswer{"AliasResolutionTest.AnAbsolutePathThatExistsIsItsOwnAnswer", [] {
    AliasFixture fx{"xlings_alias_tier_abs"};
    fx.put(fx.payload, "pinned");

    const auto r = xlings::xvm::resolve_alias_program(
        (fx.payload / "pinned").string(), fx.payload.string(), "",
        fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::Absolute));
}};

// ...and the shape doctor could never report before, because it skipped
// absolute aliases without looking at them.
UTest AliasResolutionTest__AnAbsolutePathThatIsGoneIsNowhere{"AliasResolutionTest.AnAbsolutePathThatIsGoneIsNowhere", [] {
    AliasFixture fx{"xlings_alias_tier_abs_gone"};

    const auto r = xlings::xvm::resolve_alias_program(
        (fx.payload / "vanished").string(), fx.payload.string(), "",
        fx.subosBin, fx.hostBin.string());
    expect(eq(r.origin, xlings::xvm::AliasOrigin::Nowhere));
}};

// A caller that cannot see a representative PATH must not conclude the alias
// is broken on the strength of its own stripped environment.
UTest AliasResolutionTest__AnEmptySearchPathIsNotSearched{"AliasResolutionTest.AnEmptySearchPathIsNotSearched", [] {
    AliasFixture fx{"xlings_alias_tier_nopath"};
    fx.put(fx.hostBin, "tool");

    const auto r = xlings::xvm::resolve_alias_program(
        "tool", fx.payload.string(), "", fx.subosBin, "");
    expect(eq(r.origin, xlings::xvm::AliasOrigin::Nowhere));
}};

// ============================================================
// xvm config integration tests (filesystem-based)
// ============================================================

struct XvmConfigTest {
    std::filesystem::path testDir_;

    void SetUp() {
        namespace fs = std::filesystem;
        testDir_ = fs::temp_directory_path() / "xlings_xvm_test";
        fs::remove_all(testDir_);
        fs::create_directories(testDir_);
    }

    void TearDown() {
        std::filesystem::remove_all(testDir_);
    }
};

struct XvmConfigTest__WriteAndReadGlobalConfig : XvmConfigTest { void body_(); };

UTest XvmConfigTest__WriteAndReadGlobalConfig_case{"XvmConfigTest.WriteAndReadGlobalConfig", [] { XvmConfigTest__WriteAndReadGlobalConfig f; luban::testkit::run_fixture(f); }};

void XvmConfigTest__WriteAndReadGlobalConfig::body_() {
    namespace fs = std::filesystem;

    // Build a VersionDB
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin", "program", "gcc");
    xlings::xvm::add_version(db, "gcc", "14.2.0", "${XLINGS_HOME}/data/xpkgs/gcc/14.2.0/bin", "program", "gcc");
    db["gcc"].bindings["g++"]["15.1.0"] = "g++-15";
    db["gcc"].bindings["g++"]["14.2.0"] = "g++-14";

    // Build a config JSON
    nlohmann::json config;
    config["lang"] = "en";
    config["mirror"] = "GLOBAL";
    config["activeSubos"] = "default";
    config["versions"] = xlings::xvm::versions_to_json(db);
    config["subos"] = nlohmann::json::object();
    config["subos"]["default"] = nlohmann::json::object();

    // Write to file
    auto configPath = testDir_ / ".xlings.json";
    luban::platform::write_string_to_file(configPath.string(), config.dump(2));

    expect(fatal(static_cast<bool>(fs::exists(configPath))));

    // Read back and verify
    auto content = luban::platform::read_file_to_string(configPath.string());
    auto parsed = nlohmann::json::parse(content);

    expect(eq(parsed["lang"].get<std::string>(), "en"));
    expect(eq(parsed["mirror"].get<std::string>(), "GLOBAL"));
    expect(eq(parsed["activeSubos"].get<std::string>(), "default"));

    auto restored_db = xlings::xvm::versions_from_json(parsed["versions"]);
    expect(eq(restored_db.size(), 1u));
    expect(static_cast<bool>(xlings::xvm::has_version(restored_db, "gcc", "15.1.0")));
    expect(static_cast<bool>(xlings::xvm::has_version(restored_db, "gcc", "14.2.0")));
    expect(eq(xlings::xvm::get_binding(restored_db, "gcc", "g++", "15.1.0"), "g++-15"));
}

struct XvmConfigTest__WriteAndReadSubosWorkspace : XvmConfigTest { void body_(); };

UTest XvmConfigTest__WriteAndReadSubosWorkspace_case{"XvmConfigTest.WriteAndReadSubosWorkspace", [] { XvmConfigTest__WriteAndReadSubosWorkspace f; luban::testkit::run_fixture(f); }};

void XvmConfigTest__WriteAndReadSubosWorkspace::body_() {
    namespace fs = std::filesystem;

    // Create subos directory
    auto subosDir = testDir_ / "subos" / "default";
    fs::create_directories(subosDir);

    // Write workspace
    xlings::xvm::Workspace ws;
    ws["gcc"] = "15.1.0";
    ws["node"] = "22.0.0";

    nlohmann::json subosConfig;
    subosConfig["workspace"] = xlings::xvm::workspace_to_json(ws);

    auto configPath = subosDir / ".xlings.json";
    luban::platform::write_string_to_file(configPath.string(), subosConfig.dump(2));
    expect(fatal(static_cast<bool>(fs::exists(configPath))));

    // Read back
    auto content = luban::platform::read_file_to_string(configPath.string());
    auto parsed = nlohmann::json::parse(content);
    auto restored_ws = xlings::xvm::workspace_from_json(parsed["workspace"]);

    expect(eq(restored_ws.size(), 2u));
    expect(eq(restored_ws["gcc"], "15.1.0"));
    expect(eq(restored_ws["node"], "22.0.0"));
}

struct XvmConfigTest__ProjectConfigOverridesWorkspace : XvmConfigTest { void body_(); };

UTest XvmConfigTest__ProjectConfigOverridesWorkspace_case{"XvmConfigTest.ProjectConfigOverridesWorkspace", [] { XvmConfigTest__ProjectConfigOverridesWorkspace f; luban::testkit::run_fixture(f); }};

void XvmConfigTest__ProjectConfigOverridesWorkspace::body_() {
    // Simulate: subos workspace has gcc=15.1.0, project has gcc=14.2.0
    xlings::xvm::Workspace subosWs;
    subosWs["gcc"] = "15.1.0";
    subosWs["node"] = "22.0.0";

    xlings::xvm::Workspace projectWs;
    projectWs["gcc"] = "14.2.0";

    // Manual merge (simulating Config::effective_workspace logic)
    xlings::xvm::Workspace effective = subosWs;
    for (auto it = projectWs.begin(); it != projectWs.end(); ++it) {
        effective[it->first] = it->second;
    }

    expect(eq(effective["gcc"], "14.2.0"));   // project overrides
    expect(eq(effective["node"], "22.0.0"));  // subos preserved
}

struct XvmConfigTest__CreateSubosDirectoryStructure : XvmConfigTest { void body_(); };

UTest XvmConfigTest__CreateSubosDirectoryStructure_case{"XvmConfigTest.CreateSubosDirectoryStructure", [] { XvmConfigTest__CreateSubosDirectoryStructure f; luban::testkit::run_fixture(f); }};

void XvmConfigTest__CreateSubosDirectoryStructure::body_() {
    namespace fs = std::filesystem;

    auto subosDir = testDir_ / "subos" / "dev";
    fs::create_directories(subosDir / "bin");
    fs::create_directories(subosDir / "lib");
    fs::create_directories(subosDir / "usr");
    fs::create_directories(subosDir / "generations");

    // Write empty workspace
    nlohmann::json subosConfig;
    subosConfig["workspace"] = nlohmann::json::object();
    auto configPath = subosDir / ".xlings.json";
    luban::platform::write_string_to_file(configPath.string(), subosConfig.dump(2));

    expect(static_cast<bool>(fs::exists(subosDir / "bin")));
    expect(static_cast<bool>(fs::exists(subosDir / "lib")));
    expect(static_cast<bool>(fs::exists(subosDir / "usr")));
    expect(static_cast<bool>(fs::exists(subosDir / "generations")));
    expect(static_cast<bool>(fs::exists(configPath)));

    // Verify config content
    auto content = luban::platform::read_file_to_string(configPath.string());
    auto parsed = nlohmann::json::parse(content);
    expect(static_cast<bool>(parsed.contains("workspace")));
    expect(static_cast<bool>(parsed["workspace"].is_object()));
    expect(static_cast<bool>(parsed["workspace"].empty()));
}

// ============================================================
// xvm header symlink tests (filesystem-based)
// ============================================================

struct XvmHeaderSymlinkTest {
    std::filesystem::path testDir_;

    void SetUp() {
        namespace fs = std::filesystem;
        testDir_ = fs::temp_directory_path() / "xlings_xvm_header_test";
        fs::remove_all(testDir_);
        fs::create_directories(testDir_);
    }

    void TearDown() {
        std::filesystem::remove_all(testDir_);
    }
};

struct XvmHeaderSymlinkTest__InstallAndRemoveHeaders : XvmHeaderSymlinkTest { void body_(); };

UTest XvmHeaderSymlinkTest__InstallAndRemoveHeaders_case{"XvmHeaderSymlinkTest.InstallAndRemoveHeaders", [] { XvmHeaderSymlinkTest__InstallAndRemoveHeaders f; luban::testkit::run_fixture(f); }};

void XvmHeaderSymlinkTest__InstallAndRemoveHeaders::body_() {
    namespace fs = std::filesystem;

    // Create a fake include directory with headers
    auto srcInclude = testDir_ / "pkg" / "include";
    fs::create_directories(srcInclude / "bits");
    luban::platform::write_string_to_file((srcInclude / "stdio.h").string(), "/* stdio */");
    luban::platform::write_string_to_file((srcInclude / "bits" / "types.h").string(), "/* types */");

    // Install headers
    auto sysrootInclude = testDir_ / "sysroot" / "usr" / "include";
    auto installed = xlings::xvm::install_headers(srcInclude.string(), sysrootInclude);
    expect(fatal(static_cast<bool>(installed))) << installed.error();
    std::vector<xlings::xvm::materialize::AssetClaim> claims;
    for (const auto& proof : *installed) claims.push_back({proof.source, proof.destination});

    // Verify links created (symlinks on Unix, hard links/copies on Windows)
    expect(static_cast<bool>(fs::exists(sysrootInclude / "stdio.h")));
    expect(static_cast<bool>(fs::exists(sysrootInclude / "bits")));
    if constexpr (!os::is_windows) {
        expect(static_cast<bool>(fs::is_symlink(sysrootInclude / "stdio.h")));
        expect(eq(fs::read_symlink(sysrootInclude / "stdio.h").string(), (srcInclude / "stdio.h").string()));
    }

    // Remove headers
    auto removed = xlings::xvm::remove_headers(srcInclude.string(), sysrootInclude, claims);
    expect(fatal(static_cast<bool>(removed))) << removed.error();

    // Verify links removed
    expect(!static_cast<bool>(fs::exists(sysrootInclude / "stdio.h")));
    expect(!static_cast<bool>(fs::exists(sysrootInclude / "bits")));
}

// The out-of-home guard warns; it does NOT refuse.
//
// Deliberate, and easy to mistake for an unfinished change. What it exists to
// catch is a run whose payload store and whose sysroot belong to DIFFERENT
// homes -- measured: an isolated run with a `/tmp` store materialized headers
// into the user's real `subos/dev-hello`, and when the run's store went away
// the links stayed, pointing at nothing. But a recipe may legitimately expose
// headers from outside the store (a wrapper around system headers is the
// obvious one), so refusing would break packages that work today.
//
// This test pins BOTH halves. Without the second EXPECT it would pass on a
// version that started refusing, and the packages that break would only be
// discovered by their users.
struct XvmHeaderSymlinkTest__AnOutOfHomeSourceWarnsAndStillLinks : XvmHeaderSymlinkTest { void body_(); };

                                                   
  
                                                                              
                                                                           
                                                                              
                                                                             
                                                                              
                                                                         
                                                                  
  
                                                                           
                                                                           
                             
UTest XvmHeaderSymlinkTest__AnOutOfHomeSourceWarnsAndStillLinks_case{"XvmHeaderSymlinkTest.AnOutOfHomeSourceWarnsAndStillLinks", [] { XvmHeaderSymlinkTest__AnOutOfHomeSourceWarnsAndStillLinks f; luban::testkit::run_fixture(f); }};

                                                   
  
                                                                              
                                                                           
                                                                              
                                                                             
                                                                              
                                                                         
                                                                  
  
                                                                           
                                                                           
                             
void XvmHeaderSymlinkTest__AnOutOfHomeSourceWarnsAndStillLinks::body_() {
    namespace fs = std::filesystem;

    // testDir_ is under the system temp dir, which is outside any xlings
    // home -- exactly the shape the guard reports.
    auto srcInclude = testDir_ / "foreign" / "include";
    fs::create_directories(srcInclude);
    luban::platform::write_string_to_file(
        (srcInclude / "outside.h").string(), "/* outside */");
    auto sysrootInclude = testDir_ / "sysroot" / "usr" / "include";

    // A warning is written at level warn outside a TUI: what another case of this program left
    // set (the level, the TUI mode) is not this case's.
    const auto level = xlings::log::get_level();
    const bool tui = luban::platform::is_tui_mode();
    xlings::log::set_level(xlings::log::Level::Warn);
    luban::platform::set_tui_mode(false);
    luban::testkit::capture_stderr();
    xlings::xvm::install_headers(srcInclude.string(), sysrootInclude);
    const auto warnings = luban::testkit::captured_stderr();
    xlings::log::set_level(level);
    luban::platform::set_tui_mode(tui);

    expect(ne(warnings.find("outside this home"), std::string::npos))
        << "the guard said nothing; stderr was:\n" << warnings;
    expect(static_cast<bool>(fs::exists(sysrootInclude / "outside.h")))
        << "the guard refused instead of warning -- that breaks every recipe "
           "that legitimately exposes headers from outside the store";
}

struct XvmHeaderSymlinkTest__InstallHeadersOverwrite : XvmHeaderSymlinkTest { void body_(); };

UTest XvmHeaderSymlinkTest__InstallHeadersOverwrite_case{"XvmHeaderSymlinkTest.InstallHeadersOverwrite", [] { XvmHeaderSymlinkTest__InstallHeadersOverwrite f; luban::testkit::run_fixture(f); }};

void XvmHeaderSymlinkTest__InstallHeadersOverwrite::body_() {
    namespace fs = std::filesystem;

    auto srcInclude1 = testDir_ / "pkg1" / "include";
    auto srcInclude2 = testDir_ / "pkg2" / "include";
    fs::create_directories(srcInclude1);
    fs::create_directories(srcInclude2);
    luban::platform::write_string_to_file((srcInclude1 / "common.h").string(), "/* v1 */");
    luban::platform::write_string_to_file((srcInclude2 / "common.h").string(), "/* v2 */");

    auto sysrootInclude = testDir_ / "sysroot" / "usr" / "include";

    // Install first, then overwrite with second
    auto first = xlings::xvm::install_headers(srcInclude1.string(), sysrootInclude);
    expect(fatal(static_cast<bool>(first))) << first.error();
    std::vector<xlings::xvm::materialize::AssetClaim> claims;
    for (const auto& proof : *first) claims.push_back({proof.source, proof.destination});
    expect(static_cast<bool>(fs::exists(sysrootInclude / "common.h")));
    if constexpr (!os::is_windows) {
        expect(static_cast<bool>(fs::is_symlink(sysrootInclude / "common.h")));
        expect(eq(fs::read_symlink(sysrootInclude / "common.h").string(), (srcInclude1 / "common.h").string()));
    }

    expect(fatal(static_cast<bool>(xlings::xvm::install_headers(srcInclude2.string(), sysrootInclude, claims))));
    expect(static_cast<bool>(fs::exists(sysrootInclude / "common.h")));
    if constexpr (!os::is_windows) {
        expect(static_cast<bool>(fs::is_symlink(sysrootInclude / "common.h")));
        expect(eq(fs::read_symlink(sysrootInclude / "common.h").string(), (srcInclude2 / "common.h").string()));
    }
}

struct XvmHeaderSymlinkTest__RemoveHeadersNonexistentDir : XvmHeaderSymlinkTest { void body_(); };

UTest XvmHeaderSymlinkTest__RemoveHeadersNonexistentDir_case{"XvmHeaderSymlinkTest.RemoveHeadersNonexistentDir", [] { XvmHeaderSymlinkTest__RemoveHeadersNonexistentDir f; luban::testkit::run_fixture(f); }};

void XvmHeaderSymlinkTest__RemoveHeadersNonexistentDir::body_() {
    namespace fs = std::filesystem;
    auto sysrootInclude = testDir_ / "sysroot" / "usr" / "include";
    // Should not crash with nonexistent source dir
    xlings::xvm::remove_headers("/tmp/nonexistent_dir_xyz_999", sysrootInclude);
    xlings::xvm::remove_headers("", sysrootInclude);
}

// A header asset's destination prefix decides the subdirectory it appears
// under. The source directory's own name is not always the name the compiler
// looks for: a toolchain's `include/c++/15.1.0` has to show up as
// `c++/15.1.0`, not as its contents flattened into the include root.
//
// No recipe can set the prefix today -- libxpkg's `xvm.setup` takes a bare
// `includedir` -- but the field is serialized and round-trips through the
// version database, so materialization honoring it is what keeps it from
// being another persisted-and-ignored value.
struct XvmHeaderSymlinkTest__ADestinationPrefixDecidesWhereHeadersLand : XvmHeaderSymlinkTest { void body_(); };

                                                                          
                                                                             
                                                                  
                                                                     
  
                                                                           
                                                                          
                                                                         
                                             
UTest XvmHeaderSymlinkTest__ADestinationPrefixDecidesWhereHeadersLand_case{"XvmHeaderSymlinkTest.ADestinationPrefixDecidesWhereHeadersLand", [] { XvmHeaderSymlinkTest__ADestinationPrefixDecidesWhereHeadersLand f; luban::testkit::run_fixture(f); }};

                                                                          
                                                                             
                                                                  
                                                                     
  
                                                                           
                                                                          
                                                                         
                                             
void XvmHeaderSymlinkTest__ADestinationPrefixDecidesWhereHeadersLand::body_() {
    namespace fs = std::filesystem;

    auto srcInclude = testDir_ / "pkg" / "include" / "c++" / "15.1.0";
    fs::create_directories(srcInclude);
    luban::platform::write_string_to_file(
        (srcInclude / "vector").string(), "/* vector */");

    auto sysrootInclude = testDir_ / "sysroot" / "usr" / "include";
    const xlings::xvm::HeaderAsset asset{
        .sourceDir = srcInclude.string(),
        .destinationPrefix = "c++/15.1.0",
    };

    auto installed = xlings::xvm::install_headers(asset, sysrootInclude);
    expect(fatal(static_cast<bool>(installed))) << installed.error();
    std::vector<xlings::xvm::materialize::AssetClaim> claims;
    for (const auto& proof : *installed) claims.push_back({proof.source, proof.destination});
    expect(static_cast<bool>(fs::exists(sysrootInclude / "c++" / "15.1.0" / "vector")));
    expect(!static_cast<bool>(fs::exists(sysrootInclude / "vector")))
        << "the prefix was ignored and the headers were flattened into the "
           "include root";

    expect(fatal(static_cast<bool>(xlings::xvm::remove_headers(asset, sysrootInclude, claims))));
    expect(!static_cast<bool>(fs::exists(sysrootInclude / "c++" / "15.1.0" / "vector")));
    // A leaf proof cannot prove ownership of a pre-existing directory.
    expect(static_cast<bool>(fs::exists(sysrootInclude / "c++" / "15.1.0")));
}

struct XvmHeaderSymlinkTest__APrefixDirectoryWithOtherContentSurvivesRemoval : XvmHeaderSymlinkTest { void body_(); };

UTest XvmHeaderSymlinkTest__APrefixDirectoryWithOtherContentSurvivesRemoval_case{"XvmHeaderSymlinkTest.APrefixDirectoryWithOtherContentSurvivesRemoval", [] { XvmHeaderSymlinkTest__APrefixDirectoryWithOtherContentSurvivesRemoval f; luban::testkit::run_fixture(f); }};

void XvmHeaderSymlinkTest__APrefixDirectoryWithOtherContentSurvivesRemoval::body_() {
    namespace fs = std::filesystem;

    auto srcInclude = testDir_ / "pkg" / "include";
    fs::create_directories(srcInclude);
    luban::platform::write_string_to_file(
        (srcInclude / "vector").string(), "/* vector */");

    auto sysrootInclude = testDir_ / "sysroot" / "usr" / "include";
    const xlings::xvm::HeaderAsset asset{
        .sourceDir = srcInclude.string(),
        .destinationPrefix = "c++",
    };
    auto installed = xlings::xvm::install_headers(asset, sysrootInclude);
    expect(fatal(static_cast<bool>(installed))) << installed.error();
    std::vector<xlings::xvm::materialize::AssetClaim> claims;
    for (const auto& proof : *installed) claims.push_back({proof.source, proof.destination});

    // Something else lives under the same prefix -- another package's
    // headers, or a file the user put there.
    luban::platform::write_string_to_file(
        (sysrootInclude / "c++" / "keep.h").string(), "/* not ours */");

    expect(fatal(static_cast<bool>(xlings::xvm::remove_headers(asset, sysrootInclude, claims))));
    expect(!static_cast<bool>(fs::exists(sysrootInclude / "c++" / "vector")));
    expect(static_cast<bool>(fs::exists(sysrootInclude / "c++" / "keep.h")))
        << "removing a header asset deleted a directory it did not own";
}

// ============================================================
// create_shim / is_builtin_shim tests
// ============================================================

struct ShimCreateTest {
    std::filesystem::path testDir_;

    void SetUp() {
        namespace fs = std::filesystem;
        testDir_ = fs::temp_directory_path() / "xlings_shim_create_test";
        fs::remove_all(testDir_);
        fs::create_directories(testDir_ / "src");
        fs::create_directories(testDir_ / "dst");
        // Create a small source file to act as the "binary"
        luban::platform::write_string_to_file(
            (testDir_ / "src" / "xlings").string(), "fake-binary-content");
    }

    void TearDown() {
        std::filesystem::remove_all(testDir_);
    }
};

struct ShimCreateTest__CreatesShimOnUnix : ShimCreateTest { void body_(); };

UTest ShimCreateTest__CreatesShimOnUnix_case{"ShimCreateTest.CreatesShimOnUnix", [] { ShimCreateTest__CreatesShimOnUnix f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__CreatesShimOnUnix::body_() {
    namespace fs = std::filesystem;
    auto src = testDir_ / "src" / "xlings";
    auto dst = testDir_ / "dst" / "gcc";
    auto result = xlings::xself::create_shim(src, dst);
    if constexpr (!os::is_windows) {
        expect(eq(result, xlings::xself::LinkResult::Symlink));
        expect(static_cast<bool>(fs::is_symlink(dst)));
    } else {
        // On Windows: hardlink or copy
        expect(static_cast<bool>(result == xlings::xself::LinkResult::Hardlink ||
                    result == xlings::xself::LinkResult::Copy));
        expect(static_cast<bool>(fs::exists(dst)));
    }
}

struct ShimCreateTest__SymlinkIsRelative : ShimCreateTest { void body_(); };

UTest ShimCreateTest__SymlinkIsRelative_case{"ShimCreateTest.SymlinkIsRelative", [] { ShimCreateTest__SymlinkIsRelative f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__SymlinkIsRelative::body_() {
    namespace fs = std::filesystem;
    auto src = testDir_ / "src" / "xlings";
    auto dst = testDir_ / "dst" / "gcc";
    auto result = xlings::xself::create_shim(src, dst);
    if constexpr (!os::is_windows) {
        expect(fatal(eq(result, xlings::xself::LinkResult::Symlink)));
        auto link_target = fs::read_symlink(dst);
        expect(static_cast<bool>(link_target.is_relative()))
            << "symlink should be relative, got: " << link_target;
    }
}

struct ShimCreateTest__OverwritesExisting : ShimCreateTest { void body_(); };

UTest ShimCreateTest__OverwritesExisting_case{"ShimCreateTest.OverwritesExisting", [] { ShimCreateTest__OverwritesExisting f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__OverwritesExisting::body_() {
    namespace fs = std::filesystem;
    auto src = testDir_ / "src" / "xlings";
    auto dst = testDir_ / "dst" / "gcc";
    // Create an existing file at dst
    luban::platform::write_string_to_file(dst.string(), "old-content");
    expect(fatal(static_cast<bool>(fs::exists(dst))));

    auto result = xlings::xself::create_shim(src, dst);
    expect(ne(result, xlings::xself::LinkResult::Failed));
    if constexpr (!os::is_windows) {
        expect(static_cast<bool>(fs::is_symlink(dst)));
    } else {
        expect(static_cast<bool>(fs::exists(dst)));
    }
}

struct ShimCreateTest__OverwritesExistingSymlink : ShimCreateTest { void body_(); };

UTest ShimCreateTest__OverwritesExistingSymlink_case{"ShimCreateTest.OverwritesExistingSymlink", [] { ShimCreateTest__OverwritesExistingSymlink f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__OverwritesExistingSymlink::body_() {
    namespace fs = std::filesystem;
    auto src = testDir_ / "src" / "xlings";
    auto dst = testDir_ / "dst" / "gcc";
    if constexpr (!os::is_windows) {
        // Create a dangling symlink at dst
        fs::create_symlink("/nonexistent/path", dst);
        expect(fatal(static_cast<bool>(fs::is_symlink(dst))));

        auto result = xlings::xself::create_shim(src, dst);
        expect(eq(result, xlings::xself::LinkResult::Symlink));
        // Should now point to the real source
        expect(static_cast<bool>(fs::exists(dst)));
    }
}

struct ShimCreateTest__SourceNotExistReturnsFailed : ShimCreateTest { void body_(); };

UTest ShimCreateTest__SourceNotExistReturnsFailed_case{"ShimCreateTest.SourceNotExistReturnsFailed", [] { ShimCreateTest__SourceNotExistReturnsFailed f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__SourceNotExistReturnsFailed::body_() {
    auto dst = testDir_ / "dst" / "gcc";
    auto result = xlings::xself::create_shim(testDir_ / "nonexistent", dst);
    expect(eq(result, xlings::xself::LinkResult::Failed));
    expect(!static_cast<bool>(std::filesystem::exists(dst)));
}

struct ShimCreateTest__IsBuiltinShimCoversAll : ShimCreateTest { void body_(); };

UTest ShimCreateTest__IsBuiltinShimCoversAll_case{"ShimCreateTest.IsBuiltinShimCoversAll", [] { ShimCreateTest__IsBuiltinShimCoversAll f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__IsBuiltinShimCoversAll::body_() {
    // 0.4.8: only the canonical `xlings` is a builtin shim. The legacy
    // aliases (xim/xinstall/xsubos/xself) were removed.
    expect(static_cast<bool>(xlings::xself::is_builtin_shim("xlings")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("xim")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("xvm")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("xinstall")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("xsubos")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("xself")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("xmake")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("gcc")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("node")));
    expect(!static_cast<bool>(xlings::xself::is_builtin_shim("")));
}

struct ShimCreateTest__EnsureSubosShimsCreatesAll : ShimCreateTest { void body_(); };

UTest ShimCreateTest__EnsureSubosShimsCreatesAll_case{"ShimCreateTest.EnsureSubosShimsCreatesAll", [] { ShimCreateTest__EnsureSubosShimsCreatesAll f; luban::testkit::run_fixture(f); }};

void ShimCreateTest__EnsureSubosShimsCreatesAll::body_() {
    namespace fs = std::filesystem;
    auto src = testDir_ / "src" / "xlings";
    auto binDir = testDir_ / "dst";

    xlings::xself::ensure_subos_shims(binDir, src, fs::path{});

    // 0.4.8: only the canonical `xlings` shim is created.
    auto xlings_shim = binDir / "xlings";
    expect(static_cast<bool>(fs::exists(xlings_shim)));
    if constexpr (!os::is_windows) {
        expect(static_cast<bool>(fs::is_symlink(xlings_shim)));
    }

    // Legacy alias shims must NOT be created.
    for (auto name : {"xim", "xvm", "xinstall", "xsubos", "xself"}) {
        expect(!static_cast<bool>(fs::exists(binDir / name)))
            << "legacy alias shim '" << name << "' should not be created in 0.4.8+";
    }
}

// COMPAT(0.4.8 → drop in 0.6.0): tests for xself::compat::cleanup_legacy_alias_shims.
// Delete this whole TEST_F block when the compat module is removed.
struct ShimCreateTest__CleanupLegacyAliasShimsRemovesOnlyMatchingSymlinks : ShimCreateTest { void body_(); };

                                                                                      
                                                                    
UTest ShimCreateTest__CleanupLegacyAliasShimsRemovesOnlyMatchingSymlinks_case{"ShimCreateTest.CleanupLegacyAliasShimsRemovesOnlyMatchingSymlinks", [] { ShimCreateTest__CleanupLegacyAliasShimsRemovesOnlyMatchingSymlinks f; luban::testkit::run_fixture(f); }};

                                                                                      
                                                                    
void ShimCreateTest__CleanupLegacyAliasShimsRemovesOnlyMatchingSymlinks::body_() {
    if constexpr (os::is_windows) {
        skip((std::ostringstream{} << "symlink semantics differ on Windows").str());
    } else {
        namespace fs = std::filesystem;
        auto src = testDir_ / "src" / "xlings";
        auto binDir = testDir_ / "dst";
        fs::create_directories(binDir);

        // Layout under test:
        //   xvm, xself, xsubos, xinstall — symlinks → bootstrap (must be removed)
        //   xim                          — regular user file with colliding name
        //                                  (must survive — gate is "is symlink")
        for (auto name : {"xvm", "xself", "xsubos", "xinstall"}) {
            fs::create_symlink(src, binDir / name);
        }
        auto userFile = binDir / "xim";
        std::ofstream(userFile) << "user data\n";

        xlings::xself::compat::v0_4_8::cleanup_legacy_alias_shims(binDir, src);

        // Regular user file with a colliding name must survive.
        expect(static_cast<bool>(fs::exists(userFile)));
        expect(!static_cast<bool>(fs::is_symlink(userFile)));

        // Matching symlinks must be removed.
        for (auto name : {"xvm", "xself", "xsubos", "xinstall"}) {
            expect(!static_cast<bool>(fs::exists(binDir / name)))
                << "legacy alias symlink '" << name << "' should have been removed";
        }
    }
}

// ── subos path normalization (2026-07-30) ────────────────────────────
//
// An install-time absolute subos path baked into an alias survives every
// `subos use`, because the versions DB is shared by the whole home and nothing
// rewrites it: the user switches to `default` and their g++ keeps compiling
// against `dev-hello`. These pin the rewrite that happens at exec time.

namespace {
std::string norm(const std::string& text,
                 const std::string& home,
                 const std::string& active) {
    return xlings::xvm::normalize_subos_paths(text, home, active);
}
}  // namespace

UTest SubosPathNormalizeTest__RewritesBakedSysrootToActiveSubos{"SubosPathNormalizeTest.RewritesBakedSysrootToActiveSubos", [] {
    expect(eq(norm("g++ --sysroot=/home/u/.xlings/subos/dev-hello",
                   "/home/u/.xlings", "/home/u/.xlings/subos/default"), "g++ --sysroot=/home/u/.xlings/subos/default"));
}};

UTest SubosPathNormalizeTest__KeepsSuffixAfterSubosName{"SubosPathNormalizeTest.KeepsSuffixAfterSubosName", [] {
    expect(eq(norm("cc -I/home/u/.xlings/subos/dev/usr/include -O2",
                   "/home/u/.xlings", "/home/u/.xlings/subos/default"), "cc -I/home/u/.xlings/subos/default/usr/include -O2"));
}};

UTest SubosPathNormalizeTest__LeavesForeignSubosPathsAlone{"SubosPathNormalizeTest.LeavesForeignSubosPathsAlone", [] {
    // A user's own /opt/subos/... is not ours. Byte-identical passthrough.
    const std::string cmd = "tool --root=/opt/subos/foo/bar";
    expect(eq(norm(cmd, "/home/u/.xlings", "/home/u/.xlings/subos/default"), cmd));
}};

UTest SubosPathNormalizeTest__AcceptsProjectSubosByDotXlingsSuffix{"SubosPathNormalizeTest.AcceptsProjectSubosByDotXlingsSuffix", [] {
    // Project mode bakes <projectDir>/.xlings/subos/<name>, which is not under
    // homeDir at all -- the `.xlings` suffix rule is what catches it.
    expect(eq(norm("g++ --sysroot=/w/proj/.xlings/subos/anon",
                   "/home/u/.xlings", "/w/proj/.xlings/subos/dev"), "g++ --sysroot=/w/proj/.xlings/subos/dev"));
}};

UTest SubosPathNormalizeTest__IsIdempotent{"SubosPathNormalizeTest.IsIdempotent", [] {
    const std::string cmd = "g++ --sysroot=/home/u/.xlings/subos/default";
    auto once = norm(cmd, "/home/u/.xlings", "/home/u/.xlings/subos/default");
    expect(eq(once, cmd));
    expect(eq(norm(once, "/home/u/.xlings", "/home/u/.xlings/subos/default"), cmd));
}};

UTest SubosPathNormalizeTest__RewritesEveryOccurrence{"SubosPathNormalizeTest.RewritesEveryOccurrence", [] {
    expect(eq(norm("g++ --sysroot=/h/.xlings/subos/a -B/h/.xlings/subos/a/usr/lib",
                   "/h/.xlings", "/h/.xlings/subos/b"), "g++ --sysroot=/h/.xlings/subos/b -B/h/.xlings/subos/b/usr/lib"));
}};

UTest SubosPathNormalizeTest__EmptyActiveDirIsNoOp{"SubosPathNormalizeTest.EmptyActiveDirIsNoOp", [] {
    // Never rewrite to nothing: an unresolvable active subos must leave the
    // alias as it was, so any failure names the real path.
    const std::string cmd = "g++ --sysroot=/h/.xlings/subos/a";
    expect(eq(norm(cmd, "/h/.xlings", ""), cmd));
}};

UTest SubosPathNormalizeTest__HandlesPathListSeparators{"SubosPathNormalizeTest.HandlesPathListSeparators", [] {
    // A colon-separated list is two tokens, and only the ours-prefixed one
    // may move.
    expect(eq(norm("/h/.xlings/subos/a/bin:/opt/subos/x/bin",
                   "/h/.xlings", "/h/.xlings/subos/b"), "/h/.xlings/subos/b/bin:/opt/subos/x/bin"));
}};

UTest SubosPathNormalizeTest__HandlesWindowsSeparators{"SubosPathNormalizeTest.HandlesWindowsSeparators", [] {
    // The drive letter must survive: ':' is a token boundary, so without the
    // drive-letter step-back the prefix would be `\Users\u\.xlings` and the
    // result would splice a second drive spec onto the surviving `C:`.
    expect(eq(norm("g++ --sysroot=C:\\Users\\u\\.xlings\\subos\\dev",
                   "C:\\Users\\u\\.xlings", "C:\\Users\\u\\.xlings\\subos\\default"), "g++ --sysroot=C:\\Users\\u\\.xlings\\subos\\default"));
}};

UTest SubosPathNormalizeTest__LeavesTrailingSubosMarkerAlone{"SubosPathNormalizeTest.LeavesTrailingSubosMarkerAlone", [] {
    // A path that ends at the marker has no name segment to replace.
    const std::string cmd = "tool --dir=/h/.xlings/subos/";
    expect(eq(norm(cmd, "/h/.xlings", "/h/.xlings/subos/b"), cmd));
}};

// ── The portable spelling: `<home>/subos/current` ────────────────────
//
// `self init` creates that symlink and `subos use --global` maintains it, so a
// recipe that writes `<home>/subos/current/...` has recorded a path that
// already follows the user: an old client (no exec-time normalization)
// follows the link instead of freezing at install time, and a current client
// normalizes it exactly like any other subos path.
//
// `xlings self doctor` tells the two spellings apart by normalizing TOWARDS
// `current` -- a value that pins a concrete subos changes, one already spelled
// `current` does not. Normalizing towards the *active* subos cannot: it
// rewrites both, which is why every gcc install carried a standing
// `subos path` warning it could do nothing about.

// ── Pinning a subos path to the placeholder ──────────────────────────
//
// A recipe that needs the ACTIVE subos writes `${XLINGS_DYNAMIC_SUBOS_DIR}`;
// the shim -- the only layer that knows which subos the calling process
// resolved to -- substitutes it at exec time. The core knows that marker and
// nothing else: not `--sysroot`, not `-isysroot`, not `--gcc-toolchain=`. How
// a tool wants to be told is the recipe's business.
//
// `pin_subos_paths` is the REPAIR direction, used by `self doctor --fix` and
// by the detection that decides whether a repair is needed. Registration
// stores what the recipe wrote, verbatim -- the core does not rewrite recipe
// values.

namespace {
std::string pin(std::string_view text, std::string_view home) {
    return xlings::xvm::pin_subos_paths(std::string(text), std::string(home));
}
std::string unpin(std::string_view text, std::string_view subos) {
    return xlings::xvm::expand_subos_placeholder(std::string(text),
                                                 std::string(subos));
}
}  // namespace

UTest SubosPlaceholderTest__PinsAnAliasSysroot{"SubosPlaceholderTest.PinsAnAliasSysroot", [] {
    expect(eq(pin("g++ --sysroot=/home/u/.xlings/subos/default", "/home/u/.xlings"), "g++ --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}"));
}};

UTest SubosPlaceholderTest__PinsAFlagSpellingTheCoreHasNeverHeardOf{"SubosPlaceholderTest.PinsAFlagSpellingTheCoreHasNeverHeardOf", [] {
    // The whole point: the core substitutes a value, so the argument syntax is
    // the recipe's business. None of these spellings appear anywhere in xlings.
    expect(eq(pin("clang -isysroot /home/u/.xlings/subos/dev", "/home/u/.xlings"), "clang -isysroot ${XLINGS_DYNAMIC_SUBOS_DIR}"));
    expect(eq(pin("clang --gcc-toolchain=/home/u/.xlings/subos/dev/usr",
                  "/home/u/.xlings"), "clang --gcc-toolchain=${XLINGS_DYNAMIC_SUBOS_DIR}/usr"));
}};

UTest SubosPlaceholderTest__PinsAnEnvValue{"SubosPlaceholderTest.PinsAnEnvValue", [] {
    // envs were unreachable when this was a flag -- there is no `--sysroot` to
    // recognise in a PKG_CONFIG_PATH.
    expect(eq(pin("/home/u/.xlings/subos/dev/usr/lib/pkgconfig", "/home/u/.xlings"), "${XLINGS_DYNAMIC_SUBOS_DIR}/usr/lib/pkgconfig"));
}};

UTest SubosPlaceholderTest__PinsEveryOccurrence{"SubosPlaceholderTest.PinsEveryOccurrence", [] {
    expect(eq(pin("-I/home/u/.xlings/subos/a/usr/include "
                  "-L/home/u/.xlings/subos/a/lib", "/home/u/.xlings"), "-I${XLINGS_DYNAMIC_SUBOS_DIR}/usr/include -L${XLINGS_DYNAMIC_SUBOS_DIR}/lib"));
}};

UTest SubosPlaceholderTest__PinsAProjectSubosToo{"SubosPlaceholderTest.PinsAProjectSubosToo", [] {
    // <projectDir>/.xlings/subos/<n> is not under the home and is still ours.
    expect(eq(pin("g++ --sysroot=/w/proj/.xlings/subos/pa", "/home/u/.xlings"), "g++ --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}"));
}};

UTest SubosPlaceholderTest__LeavesAPayloadPathAlone{"SubosPlaceholderTest.LeavesAPayloadPathAlone", [] {
    // A path inside the payload store is already correct from every subos.
    const std::string cmd =
        "g++ --sysroot=/home/u/.xlings/data/xpkgs/xim-x-gcc/15.1.0";
    expect(eq(pin(cmd, "/home/u/.xlings"), cmd));
}};

UTest SubosPlaceholderTest__LeavesAForeignPathAlone{"SubosPlaceholderTest.LeavesAForeignPathAlone", [] {
    const std::string cmd = "g++ --sysroot=/opt/toolchain/sysroot";
    expect(eq(pin(cmd, "/home/u/.xlings"), cmd));
}};

UTest SubosPlaceholderTest__IsIdempotent{"SubosPlaceholderTest.IsIdempotent", [] {
    const auto once = pin("g++ --sysroot=/home/u/.xlings/subos/default",
                          "/home/u/.xlings");
    expect(eq(pin(once, "/home/u/.xlings"), once));
}};

UTest SubosPlaceholderTest__ExpandsBackToTheActiveSubos{"SubosPlaceholderTest.ExpandsBackToTheActiveSubos", [] {
    expect(eq(unpin("g++ --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}", "/home/u/.xlings/subos/dev"), "g++ --sysroot=/home/u/.xlings/subos/dev"));
}};

UTest SubosPlaceholderTest__RoundTripsToWhicheverSubosIsActive{"SubosPlaceholderTest.RoundTripsToWhicheverSubosIsActive", [] {
    // The property that matters: what was recorded in one subos comes back
    // correct in another, with no migration and no repair.
    const auto stored = pin("g++ --sysroot=/home/u/.xlings/subos/default",
                            "/home/u/.xlings");
    expect(eq(unpin(stored, "/home/u/.xlings/subos/dev"), "g++ --sysroot=/home/u/.xlings/subos/dev"));
    expect(eq(unpin(stored, "/w/proj/.xlings/subos/pa"), "g++ --sysroot=/w/proj/.xlings/subos/pa"));
}};

UTest SubosPlaceholderTest__ExpandingWithNoActiveSubosLeavesTheMarker{"SubosPlaceholderTest.ExpandingWithNoActiveSubosLeavesTheMarker", [] {
    // Better a visible marker than a path built from an empty string.
    const std::string cmd = "g++ --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}";
    expect(eq(unpin(cmd, ""), cmd));
}};

UTest SubosPathNormalizeTest__TheCurrentSpellingStillNormalizesAtExecTime{"SubosPathNormalizeTest.TheCurrentSpellingStillNormalizesAtExecTime", [] {
    // It has to. `current` tracks the GLOBAL selection only, so under
    // XLINGS_ACTIVE_SUBOS or a project subos it is the wrong directory.
    expect(eq(norm("g++ --sysroot=/home/u/.xlings/subos/current/usr",
                   "/home/u/.xlings", "/home/u/.xlings/subos/dev"), "g++ --sysroot=/home/u/.xlings/subos/dev/usr"));
}};

UTest SubosPathNormalizeTest__NormalizingTowardsCurrentLeavesTheCurrentSpelling{"SubosPathNormalizeTest.NormalizingTowardsCurrentLeavesTheCurrentSpelling", [] {
    // The doctor probe: unchanged => nothing is pinned => no finding.
    const std::string cmd = "g++ --sysroot=/home/u/.xlings/subos/current/usr";
    expect(eq(norm(cmd, "/home/u/.xlings", "/home/u/.xlings/subos/current"), cmd));
}};

UTest SubosPathNormalizeTest__NormalizingTowardsCurrentStillMovesAPinnedSubos{"SubosPathNormalizeTest.NormalizingTowardsCurrentStillMovesAPinnedSubos", [] {
    // ...and the same probe still catches the spelling that froze.
    expect(eq(norm("g++ --sysroot=/home/u/.xlings/subos/dev-hello/usr",
                   "/home/u/.xlings", "/home/u/.xlings/subos/current"), "g++ --sysroot=/home/u/.xlings/subos/current/usr"));
}};

// ── A `${XLINGS_*}` that would reach a shell and expand to nothing ─────
//
// The failure this refuses: a record written by a NEWER index reaches an older
// client, which passes the marker through, and `sh` turns an unset variable
// into the empty string. `gcc --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}` became
// `--sysroot=`, which gcc accepts and reads as "the host root" -- every build
// in the home silently stopped being self-contained and the first symptom was
// `cannot find crt1.o`, three layers away.
//
// The predicate is "would this vanish", NOT "is this one of our markers".
// A name list is wrong in both directions: it cannot contain the name that
// caused the outage (that name was invented after the client shipped), and it
// would reject `${XLINGS_SUBOS_LIB}`, which a recipe may defer to on purpose.

namespace {
std::optional<std::string> vanishing(std::string_view text) {
    return xlings::xvm::vanishing_xlings_reference(text);
}
}  // namespace

UTest VanishingMarker__AnUnexpandedMarkerIsCaught{"VanishingMarker.AnUnexpandedMarkerIsCaught", [] {
    ScopedEnvVar unset("XLINGS_DYNAMIC_SUBOS_DIR", "");
    auto v = vanishing("gcc --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(*v, "XLINGS_DYNAMIC_SUBOS_DIR"));
}};

UTest VanishingMarker__AMarkerThisClientHasNeverHeardOfIsCaught{"VanishingMarker.AMarkerThisClientHasNeverHeardOfIsCaught", [] {
    // The whole point. No dictionary could contain this name, because the
    // failure mode is a name a newer index invents after this binary ships.
    ScopedEnvVar unset("XLINGS_SOMETHING_FROM_2027", "");
    auto v = vanishing("cc --future=${XLINGS_SOMETHING_FROM_2027}/lib");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(*v, "XLINGS_SOMETHING_FROM_2027"));
}};

UTest VanishingMarker__AVariableThatIsActuallySetIsLetThrough{"VanishingMarker.AVariableThatIsActuallySetIsLetThrough", [] {
    // `ld` reads XLINGS_SUBOS_LIB deliberately; a recipe deferring to a value
    // xlings exports is doing the right thing and must not be refused.
    ScopedEnvVar e("XLINGS_SUBOS_LIB", "/home/u/.xlings/subos/default/lib");
    expect(!static_cast<bool>(vanishing("ld -rpath-link ${XLINGS_SUBOS_LIB}").has_value()));
}};

UTest VanishingMarker__AVariableSetButEmptyStillVanishes{"VanishingMarker.AVariableSetButEmptyStillVanishes", [] {
    // Empty is the damage, not absence -- `--sysroot=` came from a variable
    // that expanded to nothing, however it got that way.
    ScopedEnvVar e("XLINGS_SUBOS_LIB", "");
    auto v = vanishing("ld -rpath-link ${XLINGS_SUBOS_LIB}");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(*v, "XLINGS_SUBOS_LIB"));
}};

UTest VanishingMarker__ANonXlingsVariableIsNoneOfOurBusiness{"VanishingMarker.ANonXlingsVariableIsNoneOfOurBusiness", [] {
    // A recipe may reference any other shell variable and mean it. Policing
    // all of `${...}` would kill the legitimate use to catch the illegitimate.
    ScopedEnvVar unset("SOME_USER_THING", "");
    expect(!static_cast<bool>(vanishing("tool --flag=${SOME_USER_THING}").has_value()));
    expect(!static_cast<bool>(vanishing("tool --flag=$HOME/x").has_value()));
}};

UTest VanishingMarker__TheExpandedFormIsClean{"VanishingMarker.TheExpandedFormIsClean", [] {
    // After expansion there is nothing left to refuse -- otherwise this guard
    // would degenerate into "always fail", which is the other way to get it
    // wrong.
    auto expanded = unpin("g++ --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}",
                          "/home/u/.xlings/subos/default");
    expect(eq(expanded, "g++ --sysroot=/home/u/.xlings/subos/default"));
    expect(!static_cast<bool>(vanishing(expanded).has_value()));
}};

UTest VanishingMarker__AnUnterminatedReferenceIsNotJudged{"VanishingMarker.AnUnterminatedReferenceIsNotJudged", [] {
    ScopedEnvVar unset("XLINGS_NOPE", "");
    expect(!static_cast<bool>(vanishing("cc --x=${XLINGS_NOPE").has_value()));
}};
