// tests/unit/test_xvm_bindings_6.cpp — the version database and the binding tree (part 6 of 6):
// registration, selection, removal and the xim -> xvm adapter.
//
// Split by size alone (files under 2000 lines); section order and contents are those of the
// former single file. Each part makes its first xvm::VersionDB inside a test body: GCC 16 ICEs
// (finish_member_declaration, stl_map.h:107) when the first instantiation of
// std::map<std::string, xvm::VInfo> in a translation unit comes from a namespace-scope helper.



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
import xlings.core.xvm.materialize;
import xlings.core.xim.commands;
import xlings.core.xim.repo;
import xlings.core.xim.extract;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import xlings.core.xvm.groups;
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
// xvm types tests
// ============================================================

namespace {

xlings::xvm::BindingGroupRef make_binding_group_ref(
    std::string provider,
    std::string providerVersion,
    std::string group,
    std::string rootTarget,
    std::string rootVersion) {
    return {
        .provider = std::move(provider),
        .providerVersion = std::move(providerVersion),
        .group = std::move(group),
        .rootTarget = std::move(rootTarget),
        .rootVersion = std::move(rootVersion),
    };
}

xlings::xvm::VData& add_provider_group_member(
    xlings::xvm::VersionDB& db,
    const std::string& target,
    const std::string& version,
    const xlings::xvm::BindingGroupRef& group,
    const std::string& kind,
    const std::string& sourceName = "",
    const std::string& destinationName = "") {
    auto& data = db[target].versions[version];
    data.path = "/pkg/" + group.providerVersion;
    data.kind = kind;
    data.sourceName = sourceName;
    data.destinationName = destinationName;
    data.bindingGroup = group;
    return data;
}

void expect_binding_error(
    const std::expected<xlings::xvm::BindingSelection,
                        xlings::xvm::BindingError>& result,
    xlings::xvm::BindingErrorKind kind,
    std::string_view target,
    std::string_view version) {
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, kind));
    expect(eq(result.error().target, target));
    expect(eq(result.error().version, version));
    expect(!static_cast<bool>(result.error().message.empty()));
}

struct BindingGroupIdentityFieldCase {
    std::string_view path;
    std::string xlings::xvm::BindingGroupRef::* member;
};

const std::array<BindingGroupIdentityFieldCase, 5>
    binding_group_identity_fields{
        BindingGroupIdentityFieldCase{
            "/bindingGroup/provider",
            &xlings::xvm::BindingGroupRef::provider,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/version",
            &xlings::xvm::BindingGroupRef::providerVersion,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/group",
            &xlings::xvm::BindingGroupRef::group,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/rootTarget",
            &xlings::xvm::BindingGroupRef::rootTarget,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/rootVersion",
            &xlings::xvm::BindingGroupRef::rootVersion,
        },
    };

void expect_binding_metadata_error(
    const std::expected<xlings::xvm::BindingSelection,
                        xlings::xvm::BindingError>& result,
    std::string_view target,
    std::string_view version,
    std::string_view code,
    std::string_view path) {
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue));
    expect(eq(result.error().target, target));
    expect(eq(result.error().version, version));
    expect(ne(result.error().message.find(code), std::string::npos));
    expect(ne(result.error().message.find(path), std::string::npos));
}

}  // namespace

namespace {

int run_xvm_registration_production_child_(
        const std::filesystem::path& root) {
    namespace fs = std::filesystem;

    const auto fail = [](int code, std::string_view message) {
        std::cerr << "xvm registration production child: "
                  << message << '\n';
        return code;
    };
    const auto write_text = [&](const fs::path& path,
                                std::string_view contents) {
        fs::create_directories(path.parent_path());
        std::ofstream output(path);
        output << contents;
        return output.good();
    };

    // Compare where the paths point, not how they are spelled. The test
    // builds its expectations from fs::temp_directory_path(), while Config
    // discovers the project root by walking up from the working directory.
    // On macOS the temp dir lives under /var, which is a symlink to
    // /private/var, so the two spellings differ while naming one directory.
    const auto same_dir = [](const fs::path& lhs, const fs::path& rhs) {
        std::error_code ec;
        return fs::weakly_canonical(lhs, ec) == fs::weakly_canonical(rhs, ec);
    };

    const auto home = root / "home" / ".xlings";
    const auto project = root / "project";
    const auto payload = root / "payload";
    const auto temp = root / "tmp";
    const auto projectSubos = project / ".xlings" / "subos" / "_";
    const auto globalSubos = home / "subos" / "env-scope";
    fs::create_directories(temp);
    fs::create_directories(project);
    fs::create_directories(payload / "bin");
    fs::create_directories(globalSubos);
    if (!write_text(
            home / ".xlings.json",
            R"({"activeSubos":"persisted-scope"})")
        || !write_text(
            globalSubos / ".xlings.json",
            R"({"workspace":{}})")
        || !write_text(
            project / ".xlings.json",
            R"({"workspace":{}})")) {
        return fail(2, "failed to create isolated Config fixtures");
    }

    luban::platform::set_env_variable("HOME", (root / "home").string());
    luban::platform::set_env_variable("XLINGS_HOME", home.string());
    luban::platform::set_env_variable(
        "XLINGS_ACTIVE_SUBOS", "env-scope");
    luban::platform::set_env_variable("XLINGS_PROJECT_DIR", "");
    // The child is a fresh home's global scope, whatever SubOS the test runs
    // in: an inherited XLINGS_SUBOS_MODE reads as "entered", and the entry is
    // then (correctly) left alone -- a result about the caller, not the code.
    luban::platform::set_env_variable("XLINGS_SUBOS_MODE", "");
    luban::platform::set_env_variable(
        "XDG_CONFIG_HOME", (root / "config").string());
    luban::platform::set_env_variable(
        "XDG_CACHE_HOME", (root / "cache").string());
    luban::platform::set_env_variable(
        "XDG_DATA_HOME", (root / "data").string());
    luban::platform::set_env_variable("TMPDIR", temp.string());
    fs::current_path(project);

    constexpr std::string_view executableExtension = os::is_windows ? ".exe" : "";
    const auto bootstrap =
        home / "bin"
        / ("xlings" + std::string(executableExtension));
    if (!write_text(bootstrap, "old-bootstrap")) {
        return fail(3, "failed to seed isolated bootstrap");
    }
    fs::permissions(
        bootstrap,
        fs::perms::owner_all
            | fs::perms::group_read
            | fs::perms::group_exec
            | fs::perms::others_read
            | fs::perms::others_exec,
        fs::perm_options::replace);

    const auto write_recipe = [&](
            const fs::path& recipe,
            std::string_view target,
            std::string_view filename = {}) {
        std::ofstream output(recipe);
        output
            << "import(\"xim.libxpkg.pkginfo\")\n"
            << "import(\"xim.libxpkg.xvm\")\n"
            << "function config()\n"
            << "  xvm.add(\"" << target
            << "\", { bindir = path.join("
               "pkginfo.install_dir(), \"bin\")";
        if (!filename.empty()) {
            output << ", filename = \"" << filename << "\"";
        }
        output << " })\n  return true\nend\n";
        return output.good();
    };
    const auto run_config = [&](
            const fs::path& recipe,
            std::string name,
            std::string version,
            const fs::path& installDir,
            bool useAfterInstall,
            std::string namespaceName = {}) {
        auto executor = mcpplibs::xpkg::create_executor(recipe);
        if (!executor) {
            std::cerr << executor.error() << '\n';
            return false;
        }
        xlings::xim::PlanNode node;
        node.name = std::move(name);
        node.namespaceName = std::move(namespaceName);
        node.canonicalName = node.namespaceName.empty()
            ? node.name : node.namespaceName + ":" + node.name;
        if (!node.namespaceName.empty())
            node.storeRoot = home / "data" / "xpkgs";
        node.version = std::move(version);
        mcpplibs::xpkg::ExecutionContext context;
        context.pkg_name = node.name;
        context.version = node.version;
        context.platform = std::string(luban::platform::os_name());
        context.arch = "x86_64";
        context.install_file = recipe;
        context.install_dir = installDir;
        context.run_dir = installDir;
        context.xpkg_dir = root / "data";
        xlings::xim::detail_::
            configure_xpkg_execution_artifact_paths_(context);
        const auto expectedSubos =
            xlings::Config::xvm_artifact_subos_dir();
        if (!same_dir(context.bin_dir, expectedSubos / "bin")
            || !same_dir(context.subos_sysrootdir, expectedSubos)) {
            std::cerr
                << "execution context does not match write scope\n";
            return false;
        }
        return xlings::xim::detail_::run_config_hook_(
            node,
            root / "data",
            *executor,
            context,
            {},
            useAfterInstall);
    };

    if (!xlings::Config::has_project_config()) {
        return fail(4, "temporary project was not selected");
    }
    if (!same_dir(xlings::Config::global_subos_dir(), globalSubos)) {
        return fail(
            5,
            "global subos root ignored XLINGS_ACTIVE_SUBOS");
    }
    if (!same_dir(xlings::Config::xvm_artifact_subos_dir(), projectSubos)) {
        return fail(
            6,
            "project metadata and artifact roots disagree");
    }

    const auto projectRecipe = root / "project-provider.lua";
    if (!write_recipe(projectRecipe, "task3b-project-tool")) {
        return fail(7, "failed to write project recipe");
    }
    if (!run_config(
            projectRecipe,
            "task3b-project-provider",
            "1.0.0",
            payload / "project",
            true)) {
        return fail(8, "project-scope config hook failed");
    }
    if (!xlings::Config::project_versions().contains(
            "task3b-project-tool")
        || !xlings::Config::workspace_mut().contains(
            "task3b-project-tool")
        || !xlings::Config::workspace_installed_mut().contains(
            "task3b-project-tool")) {
        return fail(
            9,
            "project registration did not use project metadata");
    }
    // Program shims are named after the target plus the platform's
    // executable suffix, so a bare name only exists on POSIX.
    const auto shim_name = [](std::string_view target) {
        return std::string(target) + (os::is_windows ? ".exe" : "");
    };
    if (!fs::exists(
            projectSubos / "bin" / shim_name("task3b-project-tool"))) {
        return fail(
            10,
            "project registration did not use project artifact root");
    }

    xlings::Config::set_force_global_scope(true);
    if (!same_dir(xlings::Config::xvm_artifact_subos_dir(), globalSubos)) {
        return fail(
            11,
            "force-global metadata and artifact roots disagree");
    }
    const auto selfRecipe = root / "self-provider.lua";
    if (!write_recipe(
            selfRecipe, "xlings", "xlings-real")) {
        return fail(12, "failed to write self-replace recipe");
    }
    const auto selfPayload = home / "data" / "xpkgs" / "xim-x-xlings" / "2.0.0";
    const auto selfSource =
        selfPayload / "bin"
        / ("xlings-real"
           + std::string(executableExtension));
    if (!write_text(selfSource, "new-bootstrap")) {
        return fail(13, "failed to create custom self source");
    }
    fs::permissions(
        selfSource,
        fs::perms::owner_all
            | fs::perms::group_read
            | fs::perms::group_exec
            | fs::perms::others_read
            | fs::perms::others_exec,
        fs::perm_options::replace);
    // The project's subos holds the home's entry once a hook has run there
    // (a hook runs `xlings` from its bin directory); what this step must not
    // do is change it -- the force-global registration's shim belongs to the
    // global root.
    const auto projectEntry =
        projectSubos / "bin" / ("xlings" + std::string(executableExtension));
    const auto entryState = [&] {
        std::error_code sec;
        const auto st = fs::symlink_status(projectEntry, sec);
        if (!fs::exists(st)) return std::string("absent");
        if (fs::is_symlink(st)) return "link:" + fs::read_symlink(projectEntry, sec).string();
        return "file:" + std::to_string(fs::file_size(projectEntry, sec));
    };
    const auto projectEntryBefore = entryState();
    if (!run_config(
            selfRecipe,
            "xlings",
            "2.0.0",
            selfPayload,
            true,
            "xim")) {
        return fail(14, "force-global self config hook failed");
    }
    if (!xlings::Config::global_versions().contains("xlings")
        || xlings::Config::project_versions().contains("xlings")) {
        return fail(
            15,
            "force-global registration did not use global metadata");
    }
    if (!fs::exists(
            globalSubos / "bin"
            / ("xlings" + std::string(executableExtension)))
        || entryState() != projectEntryBefore) {
        return fail(
            16,
            "force-global shim was written to the wrong artifact root");
    }
    {
        std::ifstream input(bootstrap);
        std::string contents;
        input >> contents;
        if (contents != "new-bootstrap") {
            return fail(
                17,
                "self-replace ignored final exact sourceName");
        }
    }

    xlings::Config::set_force_global_scope(false);
    auto& db = xlings::Config::versions_mut();
    auto& workspace = xlings::Config::workspace_mut();
    auto& installed =
        xlings::Config::workspace_installed_mut();
    constexpr std::string_view conflictTarget =
        "task3b-conflict-tool";
    constexpr std::string_view conflictVersion = "3.0.0";
    constexpr std::string_view removedTarget =
        "task3b-removal-sentinel";
    constexpr std::string_view removedVersion = "0.1.0";
    auto& removed =
        db[std::string(removedTarget)]
            .versions[std::string(removedVersion)];
    removed.path = "/old/payload";
    removed.kind = "program";
    removed.sourceName = std::string(removedTarget);
    removed.destinationName = std::string(removedTarget);
    workspace[std::string(removedTarget)] =
        std::string(removedVersion);
    installed[std::string(removedTarget)] = {
        std::string(removedVersion),
    };
    auto& conflict =
        db[std::string(conflictTarget)]
            .versions[std::string(conflictVersion)];
    conflict.path = "/other/payload";
    conflict.kind = "program";
    conflict.sourceName = "other-tool";
    conflict.destinationName = std::string(conflictTarget);
    conflict.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "other-provider",
        .providerVersion = "9.0.0",
        .group = std::string(conflictTarget),
        .rootTarget = std::string(conflictTarget),
        .rootVersion = std::string(conflictVersion),
    };
    conflict.bindingMembers = {
        {std::string(conflictTarget),
         std::string(conflictVersion)},
    };
    conflict.bindingMembersDeclared = true;
    workspace[std::string(conflictTarget)] =
        std::string(conflictVersion);
    installed[std::string(conflictTarget)] = {
        std::string(conflictVersion),
    };
    // On the disk, as a command finds it: another xlings can change it while a hook runs.
    xlings::Config::save_versions();
    xlings::Config::save_workspace();
    xlings::Config::reload_state();
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const auto conflictShim =
        projectSubos / "bin"
        / (std::string(conflictTarget)
           + std::string(executableExtension));
    const auto removalShim =
        projectSubos / "bin"
        / (std::string(removedTarget)
           + std::string(executableExtension));
    if (fs::exists(conflictShim)) {
        return fail(18, "conflict shim unexpectedly pre-exists");
    }
    if (!write_text(removalShim, "keep-removal-shim")) {
        return fail(19, "failed to seed exact removal artifact");
    }
    const auto conflictRecipe = root / "conflict-provider.lua";
    {
        std::ofstream output(conflictRecipe);
        output
            << "import(\"xim.libxpkg.pkginfo\")\n"
            << "import(\"xim.libxpkg.xvm\")\n"
            << "function config()\n"
            << "  xvm.remove(\"" << removedTarget
            << "\", \"" << removedVersion << "\")\n"
            << "  xvm.add(\"" << conflictTarget
            << "\", { bindir = path.join("
               "pkginfo.install_dir(), \"bin\") })\n"
            << "  return true\nend\n";
        if (!output.good()) {
            return fail(20, "failed to write conflict recipe");
        }
    }
    if (run_config(
            conflictRecipe,
            "task3b-conflict-provider",
            std::string(conflictVersion),
            payload / "conflict",
            true)) {
        return fail(
            21,
            "production config hook swallowed registration failure");
    }
    if (xlings::xvm::versions_to_json(db) != dbBefore
        || workspace != workspaceBefore
        || installed != installedBefore) {
        return fail(
            22,
            "late registration conflict mutated scoped metadata");
    }
    if (fs::exists(conflictShim)) {
        return fail(
            23,
            "late registration conflict ran its exact shim effect");
    }
    {
        std::ifstream input(removalShim);
        std::string contents;
        input >> contents;
        if (contents != "keep-removal-shim") {
            return fail(
                24,
                "late conflict ran candidate removal cleanup");
        }
    }

    return 0;
}

}  // namespace

UTest XimXvmProductionPathTest__UsesMatchingScopedArtifactsAndSuppressesFailedEffects{"XimXvmProductionPathTest.UsesMatchingScopedArtifactsAndSuppressesFailedEffects", [] {
    namespace fs = std::filesystem;
    const auto root =
        fs::temp_directory_path()
        / std::format(
            "xlings-task3b-production-{}",
            std::chrono::steady_clock::now()
                .time_since_epoch()
                .count());
    fs::remove_all(root);
    fs::create_directories(root);
    std::string command;
    for (const auto& word : child_command("xvm-registration-production-child", std::vector<std::string>{root.string()}))
        command += (command.empty() ? "" : " ") + luban::platform::shell_quote(word);
    if constexpr (os::is_windows) command = "\"" + command + "\"";
    auto child = luban::platform::spawn_command(command);
    expect(fatal(gt(child.pid, 0)));
    auto [status, output] = luban::platform::wait_or_kill(
        child, nullptr, std::chrono::seconds{30});
    expect(eq(status, 0)) << output;
    std::error_code ec;
    fs::remove_all(root, ec);
}};

UTest XimXvmRemovalAdapterTest__PreSnapshotsUninstallSelectionForLaterVersionlessHookOps{"XimXvmRemovalAdapterTest.PreSnapshotsUninstallSelectionForLaterVersionlessHookOps", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:15.1.0"}},
        {"cc", {"repo-a:gcc-15.1.0"}},
    };

    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, {}, "repo-a:toolchain", "15.1.0",
        "toolchain", "repo-a:15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    const std::vector<mcpplibs::xpkg::XvmOp> hookOperations{
        {
            .op = "remove",
            .name = "cc",
        },
    };

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, hookOperations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:gcc-15.1.0"));
    expect(eq(result->removed[1].target, "toolchain"));
    expect(eq(result->removed[1].version, "repo-a:15.1.0"));
    expect(!static_cast<bool>(db.contains("toolchain")));
    expect(!static_cast<bool>(db.contains("cc")));
}};

UTest XimXvmRemovalAdapterTest__AuthoritativePurgeRemovesSnapshotWhenHookHasNoRemoveOps{"XimXvmRemovalAdapterTest.AuthoritativePurgeRemovesSnapshotWhenHookHasNoRemoveOps", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:15.1.0"}},
        {"cc", {"repo-a:gcc-15.1.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> hookOperations;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, hookOperations,
        "repo-a:toolchain", "15.1.0",
        "toolchain", "repo-a:15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, hookOperations, *context,
        xlings::xvm::RemovalBatchOptions{
            .purgeSelection = true,
        });

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(eq(result->removed.size(), 2u));
    expect(!static_cast<bool>(db.contains("toolchain")));
    expect(!static_cast<bool>(db.contains("cc")));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XimXvmRemovalAdapterTest__OperationsOnlyKeepsProviderSnapshotWhenConfigHookHasNoRemoveOps{"XimXvmRemovalAdapterTest.OperationsOnlyKeepsProviderSnapshotWhenConfigHookHasNoRemoveOps", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo-a:toolchain", "15.1.0", "compiler",
        "toolchain", "repo-a:15.1.0");
    auto& root = add_provider_group_member(
        db, "toolchain", "repo-a:15.1.0", group, "group");
    root.bindingMembers = {
        {"cc", "repo-a:gcc-15.1.0"},
        {"toolchain", "repo-a:15.1.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:gcc-15.1.0", group,
        "program", "cc-15", "cc");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:15.1.0"}},
        {"cc", {"repo-a:gcc-15.1.0"}},
    };
    // On the disk, as a command finds it: another xlings can change it while a hook runs.
    xlings::Config::save_versions();
    xlings::Config::save_workspace();
    xlings::Config::reload_state();
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<mcpplibs::xpkg::XvmOp> configOperations;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, configOperations,
        "repo-a:toolchain", "15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(fatal(static_cast<bool>(context->hasSelection)));

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, configOperations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(static_cast<bool>(result->removed.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XimXvmRemovalAdapterTest__PreSnapshotsConfigSelectionFromActiveRemovalTarget{"XimXvmRemovalAdapterTest.PreSnapshotsConfigSelectionFromActiveRemovalTarget", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-a:gcc-15.1.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = "cc",
        },
    };

    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations, "repo-a:toolchain", "15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:gcc-15.1.0"));
    expect(eq(result->removed[1].target, "toolchain"));
    expect(eq(result->removed[1].version, "repo-a:15.1.0"));
    expect(!static_cast<bool>(db.contains("toolchain")));
    expect(!static_cast<bool>(db.contains("cc")));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));

    xlings::xvm::VersionDB singletonDb;
    singletonDb["base"].versions["repo-a:1.0.0"].kind = "subos-base";
    xlings::xvm::Workspace singletonWorkspace{
        {"base", "repo-a:1.0.0"},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> singletonOperations{
        {
            .op = "remove",
            .name = "base",
        },
    };
    auto singletonContext = xlings::xim::snapshot_xpkg_removal_context(
        singletonDb, singletonWorkspace, singletonOperations,
        "repo-a:base", "1.0.0");

    expect(fatal(static_cast<bool>(singletonContext.has_value())))
        << singletonContext.error().message;
    expect(eq(singletonContext->members.at("base"), "repo-a:1.0.0"));
}};

UTest XimXvmRemovalAdapterTest__LegacyPreferredSelectionCannotAuthorizeCanonicalRemoveAll{"XimXvmRemovalAdapterTest.LegacyPreferredSelectionCannotAuthorizeCanonicalRemoveAll", [] {
    xlings::xvm::VersionDB db;
    auto& legacy = db["cc"].versions["legacy:0.9.0"];
    legacy.path = "/pkg/legacy";
    legacy.kind = "program";
    legacy.sourceName = "cc-legacy";
    legacy.destinationName = "cc";

    const auto canonicalGroup = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "compiler",
        "cc", "repo-a:1.0.0");
    auto& canonical = add_provider_group_member(
        db, "cc", "repo-a:1.0.0", canonicalGroup, "group");
    canonical.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
    };

    xlings::xvm::Workspace workspace{
        {"cc", "legacy:0.9.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"legacy:0.9.0", "repo-a:1.0.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove_all",
            .name = "cc",
        },
    };
    // On the disk, as a command finds it: another xlings can change it while a hook runs.
    xlings::Config::save_versions();
    xlings::Config::save_workspace();
    xlings::Config::reload_state();
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        "repo-a:provider", "1.0.0",
        "cc", "legacy:0.9.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(static_cast<bool>(context->provider.empty()));
    expect(eq(context->members.at("cc"), "legacy:0.9.0"));

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, *context);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::ProviderRequired));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XimXvmRemovalAdapterTest__TransportsRemoveAllAsDistinctOperation{"XimXvmRemovalAdapterTest.TransportsRemoveAllAsDistinctOperation", [] {
    xlings::xvm::VersionDB db;
    const auto groupA = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "group-a",
        "cc", "repo-a:1.0.0");
    auto& providerA = add_provider_group_member(
        db, "cc", "repo-a:1.0.0", groupA, "group");
    providerA.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
    };
    const auto groupB = make_binding_group_ref(
        "repo-b:provider", "2.0.0", "group-b",
        "cc", "repo-b:2.0.0");
    auto& providerB = add_provider_group_member(
        db, "cc", "repo-b:2.0.0", groupB, "group");
    providerB.bindingMembers = {
        {"cc", "repo-b:2.0.0"},
    };
    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-b:2.0.0", "repo-a:1.0.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove_all",
            .name = "cc",
        },
    };
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        "repo-a:provider", "1.0.0",
        "cc", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->provider, "repo-a:provider"));

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 1u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:1.0.0"));
    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(eq(db.at("cc").versions.size(), 1u));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-b:2.0.0")));
    expect(eq(workspace.at("cc"), "repo-b:2.0.0"));
}};

UTest XimXvmRemovalArtifactTest__RemovesExactLibraryDestinationBeforeReplacement{"XimXvmRemovalArtifactTest.RemovesExactLibraryDestinationBeforeReplacement", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-artifact-{}", nonce);
    const auto binDir = testRoot / "bin";
    const auto libDir = testRoot / "lib";
    const auto oldPayload = testRoot / "old";
    const auto newPayload = testRoot / "new";
    const auto unrelatedPayload = testRoot / "unrelated";
    fs::create_directories(binDir);
    fs::create_directories(libDir);
    fs::create_directories(oldPayload);
    fs::create_directories(newPayload);
    fs::create_directories(unrelatedPayload);

    const auto target = std::string{"compiler-runtime"};
    const auto destinationName = std::string{"libcompiler.so"};
    const auto oldSource = oldPayload / destinationName;
    const auto newSource = newPayload / destinationName;
    const auto unrelatedSource = unrelatedPayload / target;
    luban::platform::write_string_to_file(
        oldSource.string(), "OLD");
    luban::platform::write_string_to_file(
        newSource.string(), "NEW");
    luban::platform::write_string_to_file(
        unrelatedSource.string(), "SENTINEL");
    xlings::xvm::place_library(
        (oldPayload / destinationName).string(), destinationName, libDir);
    xlings::xvm::place_library(
        (unrelatedPayload / target).string(), target, libDir);

    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, target, "repo-a:1.0.0", oldPayload.string(),
        "lib", destinationName);
    const auto dbBefore = db;
    expect(fatal(eq(dbBefore.at(target)
            .versions.at("repo-a:1.0.0").destinationName, destinationName)));
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = target,
            .version = "repo-a:1.0.0",
        },
    };
    auto removalResult = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(removalResult.has_value())))
        << removalResult.error().message;

    const std::vector<xlings::xvm::materialize::AssetClaim> claims{
        {oldSource, libDir / destinationName}};
    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_library_artifacts(
        libDir, dbBefore, db, *removalResult, claims))));

    expect(!static_cast<bool>(fs::exists(libDir / destinationName)));
    expect(fatal(static_cast<bool>(fs::exists(libDir / target))));
    expect(eq(luban::platform::read_file_to_string(
            (libDir / target).string()), "SENTINEL"));

    xlings::xvm::add_version(
        db, target, "repo-a:2.0.0", newPayload.string(),
        "lib", destinationName);
    xlings::xvm::place_library(
        (newPayload / destinationName).string(), destinationName, libDir);
    expect(fatal(static_cast<bool>(fs::exists(libDir / destinationName))));
    expect(eq(luban::platform::read_file_to_string(
            (libDir / destinationName).string()), "NEW"));
    expect(eq(luban::platform::read_file_to_string(
            (libDir / target).string()), "SENTINEL"));

    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

UTest XimXvmRemovalArtifactTest__UsesLegacyLibraryFilenameWhenVersionDestinationIsMissing{"XimXvmRemovalArtifactTest.UsesLegacyLibraryFilenameWhenVersionDestinationIsMissing", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-legacy-lib-{}", nonce);
    const auto sourceDir = testRoot / "source";
    const auto libDir = testRoot / "lib";
    const auto filename = std::string{"liblegacy.so"};
    fs::create_directories(sourceDir);
    luban::platform::write_string_to_file(
        (sourceDir / filename).string(), "LEGACY");
    xlings::xvm::place_library(
        (sourceDir / filename).string(), filename, libDir);

    xlings::xvm::VersionDB dbBefore;
    auto& info = dbBefore["legacy-runtime"];
    info.type = "lib";
    info.filename = filename;
    auto& version = info.versions["1.0.0"];
    version.path = sourceDir.string();
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = "legacy-runtime",
                .version = "1.0.0",
            },
        },
    };

    const std::vector<xlings::xvm::materialize::AssetClaim> claims{
        {sourceDir / filename, libDir / filename}};
    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_library_artifacts(
        libDir, dbBefore, {}, removalResult, claims))));

    expect(!static_cast<bool>(fs::exists(libDir / filename)));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

UTest XimXvmRemovalArtifactTest__KeepsDestinationOwnedBySurvivingLibraryVersion{"XimXvmRemovalArtifactTest.KeepsDestinationOwnedBySurvivingLibraryVersion", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-surviving-lib-{}", nonce);
    const auto sourceDir = testRoot / "source";
    const auto libDir = testRoot / "lib";
    const auto target = std::string{"compiler-runtime"};
    const auto filename = std::string{"libcompiler.so"};
    fs::create_directories(sourceDir);
    luban::platform::write_string_to_file(
        (sourceDir / filename).string(), "SURVIVOR");
    xlings::xvm::place_library(
        (sourceDir / filename).string(), filename, libDir);

    xlings::xvm::VersionDB dbBefore;
    xlings::xvm::add_version(
        dbBefore, target, "1.0.0", "/old",
        "lib", filename);
    xlings::xvm::add_version(
        dbBefore, target, "2.0.0", sourceDir.string(),
        "lib", filename);
    auto currentDb = dbBefore;
    currentDb.at(target).versions.erase("1.0.0");
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = target,
                .version = "1.0.0",
            },
        },
    };

    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_library_artifacts(
        libDir, dbBefore, currentDb, removalResult))));

    expect(fatal(static_cast<bool>(fs::exists(libDir / filename))));
    expect(eq(luban::platform::read_file_to_string(
            (libDir / filename).string()), "SURVIVOR"));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

UTest XimXvmRemovalArtifactTest__KeepsProgramShimWhenUsableVersionSurvives{"XimXvmRemovalArtifactTest.KeepsProgramShimWhenUsableVersionSurvives", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-surviving-shim-{}", nonce);
    const auto binDir = testRoot / "bin";
    fs::create_directories(binDir);
    const auto shim = binDir / (os::is_windows ? "cc.exe" : "cc");
    luban::platform::write_string_to_file(shim.string(), "SHIM");

    xlings::xvm::VersionDB dbBefore;
    xlings::xvm::add_version(
        dbBefore, "cc", "1.0.0", "/old", "program", "cc");
    xlings::xvm::add_version(
        dbBefore, "cc", "2.0.0", "/new", "program", "cc");
    auto currentDb = dbBefore;
    currentDb.at("cc").versions.erase("1.0.0");
    const xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"2.0.0"}},
    };
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = "cc",
                .version = "1.0.0",
            },
        },
    };

    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_program_artifacts(
        binDir, dbBefore, currentDb, installed, removalResult))));

    expect(static_cast<bool>(fs::exists(shim)));
    expect(eq(luban::platform::read_file_to_string(shim.string()), "SHIM"));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

UTest XimXvmRemovalArtifactTest__VirtualGroupNeverOwnsSameNamedProgramShim{"XimXvmRemovalArtifactTest.VirtualGroupNeverOwnsSameNamedProgramShim", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-group-shim-{}", nonce);
    const auto binDir = testRoot / "bin";
    fs::create_directories(binDir);
    const auto shim = binDir / (os::is_windows ? "toolchain.exe" : "toolchain");
    luban::platform::write_string_to_file(shim.string(), "UNRELATED");

    xlings::xvm::VersionDB dbBefore;
    auto& info = dbBefore["toolchain"];
    info.type = "program";
    auto& version = info.versions["1.0.0"];
    version.kind = "group";
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = "toolchain",
                .version = "1.0.0",
            },
        },
    };

    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_program_artifacts(
        binDir, dbBefore, {}, {}, removalResult))));

    expect(static_cast<bool>(fs::exists(shim)));
    expect(eq(luban::platform::read_file_to_string(shim.string()), "UNRELATED"));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

UTest XvmDbTest__AddVersionWithBindingNamespaced{"XvmDbTest.AddVersionWithBindingNamespaced", [] {
    xlings::xvm::VersionDB db;

    // Simulate a non-primary repo with namespace
    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15", "program", "", "", "xim");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "xim", "xim-gnu-gcc@15.1.0");

    // Verify namespaced version keys in bindings
    auto* parent = xlings::xvm::get_vinfo(db, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(fatal(static_cast<bool>(parent->bindings.contains("gcc"))));
    expect(eq(parent->bindings.at("gcc").at("xim:15.1.0"), "xim:15.1.0"));

    auto* gcc_info = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("xim:15.1.0"), "xim:15.1.0"));
}};

UTest XvmDbTest__BindingTreeTraversal{"XvmDbTest.BindingTreeTraversal", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "gcc-ar", "gcc-15.1.0", "/pkg/gcc-15", "program", "gcc-ar", "gcc-ar", "", "xim-gnu-gcc@15.1.0");

    auto selection =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect(fatal(static_cast<bool>(selection.has_value()))) << selection.error().message;
    expect(eq(selection->source, xlings::xvm::BindingSource::LegacyGraph));
    expect(eq(selection->members, (std::map<std::string, std::string>{
                  {"g++", "15.1.0"},
                  {"gcc", "15.1.0"},
                  {"gcc-ar", "gcc-15.1.0"},
                  {"xim-gnu-gcc", "15.1.0"},
              })));
}};

UTest XvmDbTest__BindingJsonRoundTrip{"XvmDbTest.BindingJsonRoundTrip", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");

    // Serialize and deserialize
    auto j = xlings::xvm::versions_to_json(db);
    auto restored = xlings::xvm::versions_from_json(j);

    // Verify bindings survived round-trip
    auto* parent = xlings::xvm::get_vinfo(restored, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(eq(parent->bindings.at("gcc").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("g++").at("15.1.0"), "15.1.0"));

    auto* gcc_info = xlings::xvm::get_vinfo(restored, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("15.1.0"), "15.1.0"));
}};

// ============================================================
// A declared file asset must resolve as an effect
//
// resolve_xpkg_filesystem_effect compared the entry's kind against exactly
// two spellings -- "program" for a shim, "lib" for everything else -- so a
// FileAsset effect was matched against "lib" and never resolved. Every
// package declaring one logged "validated xvm effect target disappeared or
// changed kind" on a perfectly correct install, and the FileAsset branch of
// the caller, including its active gate, was unreachable.
//
// Only a real recipe declaring an asset surfaced it: the assets still land,
// because the activation pass places them by a different route.
// ============================================================
UTest XimXvmFileAssetEffect__ResolvesInsteadOfWarningAboutAChangedKind{"XimXvmFileAssetEffect.ResolvesInsteadOfWarningAboutAChangedKind", [] {
    xlings::xvm::VersionDB db;
    auto& info = db["demo.files.1"];
    info.type = "files";
    auto& data = info.versions["1.0.0"];
    data.kind = "files";
    data.path = "/pkg/demo/1.0.0";
    data.fileSrc = "include/demo.h";
    data.fileDst = "usr/include/demo.h";
    const xlings::xvm::Workspace workspace{{"demo.files.1", "1.0.0"}};

    const xlings::xim::XpkgFilesystemEffect effect{
        .kind = xlings::xim::XpkgFilesystemEffectKind::FileAsset,
        .target = "demo.files.1",
        .version = "1.0.0",
    };

    auto resolved =
        xlings::xim::resolve_xpkg_filesystem_effect(db, workspace, effect);
    expect(fatal(static_cast<bool>(resolved.has_value())))
        << "a declared file asset did not resolve -- this is the warning on "
           "an install that is actually fine";
    expect(eq(resolved->kind, xlings::xim::XpkgFilesystemEffectKind::FileAsset));
    expect(eq(resolved->target, "demo.files.1"));
    // The active gate is what the caller reads to decide whether to place
    // the asset; it was unreachable while this resolved to nullopt.
    expect(static_cast<bool>(resolved->active));
}};

UTest XimXvmFileAssetEffect__StillRefusesWhenTheEntryIsNotAFileAsset{"XimXvmFileAssetEffect.StillRefusesWhenTheEntryIsNotAFileAsset", [] {
    // The kind check has to keep rejecting a mismatch; widening it to three
    // spellings must not turn it into "anything goes".
    xlings::xvm::VersionDB db;
    db["demo.files.1"].type = "program";
    db["demo.files.1"].versions["1.0.0"].kind = "program";
    db["demo.files.1"].versions["1.0.0"].path = "/pkg/demo/1.0.0/bin";

    const xlings::xim::XpkgFilesystemEffect effect{
        .kind = xlings::xim::XpkgFilesystemEffectKind::FileAsset,
        .target = "demo.files.1",
        .version = "1.0.0",
    };
    expect(!static_cast<bool>(xlings::xim::resolve_xpkg_filesystem_effect(db, {}, effect)
            .has_value()));
}};

// ============================================================
// A dangling edge must not make a package unremovable
//
// Reported from the field: on a real installation `use gcc 15` refused with
// xvm-binding-version-missing, and `remove gcc 15` refused with the same
// error from the removal path -- so the user could neither switch nor take
// the package out. A dead end with no command that leads out of it.
//
// Removal does not need the release to resolve. Taking something out needs
// no understanding of what put it in, which is the same reason removal sits
// outside the xpackage spec gate.
// ============================================================
UTest XvmRemovalDangling__RemovalFallsBackToTheNamedEntry{"XvmRemovalDangling.RemovalFallsBackToTheNamedEntry", [] {
    // gcc@15.1.0 bound to an anchor registered only at 16.1.0 -- the shape
    // found on a real machine.
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["15.1.0"].path = "/pkg/gcc/15.1.0/bin";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["xim-gnu-gcc"].type = "program";
    db["xim-gnu-gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0";
    db["gcc"].bindings["xim-gnu-gcc"]["15.1.0"] = "15.1.0";   // dangling

    // Precondition: the release genuinely does not resolve, so the fallback
    // is what is under test rather than a happy path.
    expect(fatal(!static_cast<bool>(xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0")
            .has_value())));

    auto context =
        xlings::xvm::snapshot_removal_context(db, "gcc", "15.1.0");
    expect(fatal(static_cast<bool>(context.has_value())))
        << "removal refused, leaving the package unremovable: "
        << context.error().message;
    expect(fatal(eq(context->members.size(), 1u)));
    expect(eq(context->members.at("gcc"), "15.1.0"));
}};

UTest XvmRemovalDangling__AResolvableReleaseStillRemovesEveryMember{"XvmRemovalDangling.AResolvableReleaseStillRemovesEveryMember", [] {
    // The fallback must not swallow the normal case: when the release does
    // resolve, removal still takes the whole thing.
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["xim-gnu-gcc"].type = "program";
    db["xim-gnu-gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0";
    db["gcc"].bindings["xim-gnu-gcc"]["16.1.0"] = "16.1.0";
    db["xim-gnu-gcc"].bindings["gcc"]["16.1.0"] = "16.1.0";

    auto context =
        xlings::xvm::snapshot_removal_context(db, "gcc", "16.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->members.size(), 2u));
    expect(eq(context->members.at("xim-gnu-gcc"), "16.1.0"));
}};

// ============================================================

// The production-path test re-executes this binary; the child mode has to

// ── group normalization (P2.1) ─────────────────────────────────────────
//
// Three on-disk forms describe the same thing, and all three are live: a
// real installation on 2026-07-27 carried 62 `bindingGroup` entries, 7
// `bindingMembers` and 221 targets with legacy edges in one file. These
// assert they normalize to one in-memory table.

namespace {

xlings::xvm::VData make_group_root_(const std::string& provider,
                                    const std::string& providerVersion,
                                    const std::string& group,
                                    const std::string& rootTarget,
                                    const std::string& rootVersion,
                                    std::map<std::string, std::string> members) {
    xlings::xvm::VData d;
    d.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = provider, .providerVersion = providerVersion,
        .group = group, .rootTarget = rootTarget, .rootVersion = rootVersion};
    d.bindingMembers = std::move(members);
    d.bindingMembersDeclared = true;
    return d;
}

} // namespace

UTest XvmGroupNormalize__RootManifestBecomesOneGroup{"XvmGroupNormalize.RootManifestBecomesOneGroup", [] {
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}, {"libstdc++.so.6", "15.1.0"}});
    db["g++"].type = "program";
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    const auto& g = table.begin()->second;
    expect(eq(g.id, "gcc@15.1.0/toolchain"));
    expect(eq(g.provider, "gcc"));
    expect(eq(g.origin, "root-manifest"));
    expect(eq(g.members.size(), 3u));
    expect(eq(g.members.at("g++"), "15.1.0"));
}};

UTest XvmGroupNormalize__RootIsAMemberEvenIfManifestOmitsIt{"XvmGroupNormalize.RootIsAMemberEvenIfManifestOmitsIt", [] {
    // Under the old model this omission was RootMissingFromManifest. Holding
    // the manifest is itself proof of membership, so it is no longer an error.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"g++", "15.1.0"}});

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    expect(eq(table.begin()->second.members.at("gcc"), "15.1.0"));
}};

UTest XvmGroupNormalize__LegacyEdgesBecomeOneGroup{"XvmGroupNormalize.LegacyEdgesBecomeOneGroup", [] {
    // <= 0.4.69 star edges. bindings[version][peer] = peerVersion.
    // bindings[peerTarget][ownVersion] = peerVersion -- peer first. db.cppm
    // writes both directions of every edge, which is why a transposed reading
    // still walks something and still looks plausible.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = xlings::xvm::VData{};
    db["gcc"].bindings["g++"]["15.1.0"] = "15.1.0";
    db["gcc"].bindings["cpp"]["15.1.0"] = "15.1.0";
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};
    db["g++"].bindings["gcc"]["15.1.0"] = "15.1.0";
    db["cpp"].versions["15.1.0"] = xlings::xvm::VData{};
    db["cpp"].bindings["gcc"]["15.1.0"] = "15.1.0";

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    const auto& g = table.begin()->second;
    expect(eq(g.origin, "legacy-edges"));
    expect(eq(g.members.size(), 3u));
    expect(static_cast<bool>(g.members.contains("cpp")));
}};

UTest XvmGroupNormalize__LegacyComponentIdIsStableAcrossInsertionOrder{"XvmGroupNormalize.LegacyComponentIdIsStableAcrossInsertionOrder", [] {
    // The id must not depend on which member the walk happened to start from,
    // or the same component would get a different name on the next load.
    auto build = [](bool reversed) {
        xlings::xvm::VersionDB db;
        db["aaa"].versions["1"] = xlings::xvm::VData{};
        db["zzz"].versions["1"] = xlings::xvm::VData{};
        if (reversed) {
            db["zzz"].bindings["aaa"]["1"] = "1";
        } else {
            db["aaa"].bindings["zzz"]["1"] = "1";
        }
        return xlings::xvm::normalize_binding_groups(db);
    };
    auto a = build(false);
    auto b = build(true);
    expect(fatal(eq(a.size(), 1u)));
    expect(fatal(eq(b.size(), 1u)));
    expect(eq(a.begin()->first, b.begin()->first));
}};

UTest XvmGroupNormalize__NewerFormWinsOverLegacyRemnant{"XvmGroupNormalize.NewerFormWinsOverLegacyRemnant", [] {
    // An upgraded client rewrote the group in the newer form but the old
    // pairwise edges are still in the file. That is one group, not two.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db["gcc"].bindings["g++"]["15.1.0"] = "15.1.0";
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};
    db["g++"].bindings["gcc"]["15.1.0"] = "15.1.0";

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    expect(eq(table.begin()->second.origin, "root-manifest"));
}};

UTest XvmGroupNormalize__LoneEdgeIsNotAGroup{"XvmGroupNormalize.LoneEdgeIsNotAGroup", [] {
    xlings::xvm::VersionDB db;
    db["solo"].versions["1"] = xlings::xvm::VData{};
    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(static_cast<bool>(table.empty()));
}};

UTest XvmGroupNormalize__FindLocatesMemberByExactVersion{"XvmGroupNormalize.FindLocatesMemberByExactVersion", [] {
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(ne(xlings::xvm::find_binding_group(table, "g++", "15.1.0"), nullptr));
    // A different version of a member name is not in the group.
    expect(eq(xlings::xvm::find_binding_group(table, "g++", "14.0.0"), nullptr));
}};

UTest XvmGroupNormalize__TwoEntriesClaimingOneIdentityUnionRatherThanRace{"XvmGroupNormalize.TwoEntriesClaimingOneIdentityUnionRatherThanRace", [] {
    // Drift the top-level table exists to expose: keeping only whichever the
    // map iterated to first would hide half the evidence.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0", {{"g++", "15.1.0"}});
    db["clang"].versions["20.0.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0", {{"lld", "20.0.0"}});

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    const auto& m = table.begin()->second.members;
    expect(static_cast<bool>(m.contains("g++")));
    expect(static_cast<bool>(m.contains("lld")));
}};



UTest XvmGroupNormalize__TransposedEdgeNestingDoesNotFormAGroup{"XvmGroupNormalize.TransposedEdgeNestingDoesNotFormAGroup", [] {
    // Guard against the misreading that made all of the above pass while the
    // walk was wrong: with the levels swapped, "g++" is read as a version and
    // "15.1.0" as a peer target, so nothing real is reachable.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = xlings::xvm::VData{};
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};
    db["gcc"].bindings["15.1.0"]["g++"] = "15.1.0";   // transposed on purpose

    auto table = xlings::xvm::normalize_binding_groups(db);
    for (const auto& [id, g] : table) {
        expect(!static_cast<bool>(g.members.contains("g++")))
            << "transposed nesting must not resolve g++ as a member (" << id << ")";
    }
}};



UTest XvmGroupNormalize__TableAndResolverDivergeOnAOneDirectionalEdge{"XvmGroupNormalize.TableAndResolverDivergeOnAOneDirectionalEdge", [] {
    // Documented divergence, not a fix. Shape from a real database on
    // 2026-07-27:
    //     xim-musl-gnu-gcc.bindings["gcc"]["15.1.0-musl"] = "15.1.0-musl"
    //     gcc.bindings                                     -- no reverse edge
    // Both versions exist. `xlings use gcc 15.1.0-musl` is refused with
    // "legacy binding source version is missing".
    //
    // The component walk does not depend on which direction survived, so the
    // table sees a group where the resolver sees nothing. It is deliberately
    // NOT wired into resolution: a half-edge is equally readable as a stale
    // remnant of a binding a later registration removed (registration does
    // rewrite edges -- see ReplacesCurrentExactEdgesAndPreservesAnotherVersion),
    // and accepting it would resurrect the removed relationship. Four tests
    // in this file pin the refusal; they are the contract, and the state
    // alone cannot distinguish the two readings.
    //
    // Pinned so that when P2.2 makes the table load-bearing, this divergence
    // has to be decided rather than inherited.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0-musl"] = xlings::xvm::VData{};
    db["xim-musl-gnu-gcc"].versions["15.1.0-musl"] = xlings::xvm::VData{};
    db["xim-musl-gnu-gcc"].bindings["gcc"]["15.1.0-musl"] = "15.1.0-musl";

    auto sel = xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0-musl");
    expect(!static_cast<bool>(sel.has_value())) << "the resolver's refusal is the contract";

    auto table = xlings::xvm::normalize_binding_groups(db);
    const auto* g = xlings::xvm::find_binding_group(table, "gcc", "15.1.0-musl");
    expect(fatal(ne(g, nullptr)));
    expect(eq(g->members.size(), 2u));
}};

UTest XvmGroupNormalize__APeerAtAnUnregisteredVersionIsNotAMember{"XvmGroupNormalize.APeerAtAnUnregisteredVersionIsNotAMember", [] {
    // The other shape that looks like a broken edge, and must NOT become a
    // group: gcc@15.1.0 points at xim-gnu-gcc@15.1.0, which is registered
    // only at 16.1.0. The edge names something nobody can switch to, so a
    // group built around it would have a hole -- and a `use` that "succeeds"
    // onto a version that does not exist is worse than the refusal. See
    // XvmDanglingEdge in test_xvm_doctor.cpp, which pins the repair path.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = xlings::xvm::VData{};
    db["gcc"].versions["16.1.0"] = xlings::xvm::VData{};
    db["xim-gnu-gcc"].versions["16.1.0"] = xlings::xvm::VData{};
    db["gcc"].bindings["xim-gnu-gcc"]["15.1.0"] = "15.1.0";  // dangling
    db["gcc"].bindings["xim-gnu-gcc"]["16.1.0"] = "16.1.0";  // fine
    db["xim-gnu-gcc"].bindings["gcc"]["16.1.0"] = "16.1.0";

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(eq(xlings::xvm::find_binding_group(table, "gcc", "15.1.0"), nullptr))
        << "a dangling edge must not produce a group";
    const auto* good = xlings::xvm::find_binding_group(table, "gcc", "16.1.0");
    expect(fatal(ne(good, nullptr))) << "the sound edge must still produce one";
    expect(eq(good->members.size(), 2u));
}};


// live in the same translation unit as the function it calls.
child xvm_registration_production_child{"xvm-registration-production-child", [](std::vector<std::string> args) {
    if (args.size() != 1) return 64;
    return run_xvm_registration_production_child_(args[0].c_str());
}};

// ── Version-key identity ─────────────────────────────────────────────
//
// The spelling of a version key is decided once, by identity, and every
// reader/writer honours the spelling on disk. Lives in this TU for the reason
// at the top of the file: the fixtures below build a VersionDB from
// namespace-scope helpers, which is exactly the shape that ICEs GCC 16 in a
// TU of its own (measured 2026-09-02: "failed to load pendings for
// 'std::map'", blaming xvm.commands).
//
// Measured on a real home on 2026-09-02: the default index's entry had been
// moved out of `index_repos[0]`, the spelling verdict followed it, and the
// same package keyed its versions two ways on one machine. 767 targets could
// no longer be removed, 10 could no longer be installed, 240 versions were
// registered twice and `use` landed on the wrong record.
// .agents/docs/2026-09-02-version-key-namespace-flip-plan.md

namespace {

namespace fx = xlings::xvm;

constexpr std::string_view kFlipPerlPayload =
    "/home/u/.xlings/data/xpkgs/xim-x-perl/5.44.0";
constexpr std::string_view kFlipClaudePayload =
    "/home/u/.xlings/data/xpkgs/xim-x-claude/2.1.222";

// The measured shape: an owner-less record from before providers were
// recorded, and the owned one a later install wrote beside it, both naming
// the same payload directory.
fx::VersionDB flip_twin_home() {
    fx::VersionDB db;
    auto& perl = db["perl"];
    perl.type = "program";
    perl.filename = "perl";
    fx::VData legacy;
    legacy.path = std::string(kFlipPerlPayload) + "/bin";
    perl.versions["5.44.0"] = legacy;
    fx::VData owned = legacy;
    owned.kind = "program";
    owned.sourceName = "perl";
    owned.destinationName = "perl";
    owned.bindingGroup = fx::BindingGroupRef{
        .provider = "xim:perl",
        .providerVersion = "5.44.0",
        .group = "perl",
        .rootTarget = "perl",
        .rootVersion = "xim:5.44.0",
    };
    owned.bindingMembers = {{"perl", "xim:5.44.0"}};
    owned.bindingMembersDeclared = true;
    perl.versions["xim:5.44.0"] = owned;
    // A legacy edge that names the owner-less key on both ends.
    perl.bindings["perldoc"]["5.44.0"] = "5.44.0";
    db["perldoc"].bindings["perl"]["5.44.0"] = "5.44.0";
    db["perldoc"].versions["5.44.0"].path = legacy.path;
    return db;
}

// A package installed while the default index sat in position 0: bare keys,
// no provider stamp, several versions.
fx::VersionDB flip_legacy_claude() {
    fx::VersionDB db;
    auto& claude = db["claude"];
    claude.type = "program";
    claude.filename = "claude";
    for (const auto* v : {"2.1.218", "2.1.222"}) {
        fx::VData data;
        data.path = "/home/u/.xlings/data/xpkgs/xim-x-claude/" + std::string(v);
        claude.versions[v] = data;
    }
    return db;
}

fx::RegistrationNode flip_node(std::string target, std::string version,
                      std::string path, std::string kind = "program") {
    fx::RegistrationNode n;
    n.target = target;
    n.version = version;
    n.path = std::move(path);
    n.kind = std::move(kind);
    if (n.kind != "group") {
        n.sourceName = target;
        n.destinationName = target;
    }
    return n;
}

}  // namespace

// ── D1: the verdict is a function of the name, never of array position ──
UTest VersionKeyIdentity__TheDefaultIndexIsNamedNotPositioned{"VersionKeyIdentity.TheDefaultIndexIsNamedNotPositioned", [] {
    using xlings::xim::detail_::version_namespace_;
    expect(eq(std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME), "xim"));
    expect(eq(version_namespace_("xim"), ""));
    expect(eq(version_namespace_(""), ""));
    expect(eq(version_namespace_("scode"), "scode"));
    expect(eq(version_namespace_("local"), "local"));
}};

// ── D2: both spellings reach the record, and only the right ones ──
UTest VersionKeyIdentity__AQueryMayStandForTheBareSpellingOfItsVersion{"VersionKeyIdentity.AQueryMayStandForTheBareSpellingOfItsVersion", [] {
    expect(static_cast<bool>(fx::version_key_matches("2.1.222", "2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("xim:2.1.222", "2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("2.1.222", "xim:2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("2.1.222", "scode:2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("xim:2.1.222", "xim:2.1.222")));
    // Another namespace is another index's payload.
    expect(!static_cast<bool>(fx::version_key_matches("xim:2.1.222", "scode:2.1.222")));
    expect(!static_cast<bool>(fx::version_key_matches("xim:2.1.222", "2.1.223")));
}};

UTest VersionKeyIdentity__ANamespacedQueryResolvesTheBareRecord{"VersionKeyIdentity.ANamespacedQueryResolvesTheBareRecord", [] {
    const auto db = flip_legacy_claude();
    auto resolved = fx::resolve_exact_version_key(db, "claude", "xim:2.1.222");
    expect(fatal(static_cast<bool>(resolved.has_value()))) << resolved.error().message;
    expect(eq(*resolved, "2.1.222"));
    // And the bare query keeps working exactly as it did.
    resolved = fx::resolve_exact_version_key(db, "claude", "2.1.222");
    expect(fatal(static_cast<bool>(resolved.has_value())));
    expect(eq(*resolved, "2.1.222"));
}};

UTest VersionKeyIdentity__ANamespacedQueryDoesNotReachAnotherNamespace{"VersionKeyIdentity.ANamespacedQueryDoesNotReachAnotherNamespace", [] {
    fx::VersionDB db;
    db["foo"].versions["scode:1.0"].path = "/p/scode";
    const auto resolved = fx::resolve_exact_version_key(db, "foo", "xim:1.0");
    expect(fatal(!static_cast<bool>(resolved.has_value())));
    expect(eq(resolved.error().kind, fx::RemovalErrorKind::VersionNotFound));
}};

UTest VersionKeyIdentity__ABareQueryStaysAmbiguousAcrossDifferentPayloads{"VersionKeyIdentity.ABareQueryStaysAmbiguousAcrossDifferentPayloads", [] {
    fx::VersionDB db;
    db["foo"].versions["acme:1.0"].path = "/p/acme";
    db["foo"].versions["scode:1.0"].path = "/p/scode";
    const auto resolved = fx::resolve_exact_version_key(db, "foo", "1.0");
    expect(fatal(!static_cast<bool>(resolved.has_value())));
    expect(eq(resolved.error().kind, fx::RemovalErrorKind::AmbiguousVersion));
    expect(eq(fx::match_version(db, "foo", "1"), ""));
    expect(eq(fx::versions_matching(db, "foo", "1"), std::vector<std::string>{"acme:1.0", "scode:1.0"}));
    // The default index's is the one a bare version means (design 2026-12-27 §9.2, D245).
    db["foo"].versions["xim:1.0"].path = "/p/xim";
    const auto own = fx::resolve_exact_version_key(db, "foo", "1.0");
    expect(fatal(static_cast<bool>(own.has_value()))) << own.error().message;
    expect(eq(*own, "xim:1.0"));
    expect(eq(fx::match_version(db, "foo", "1"), "xim:1.0"));
}};

// ── D244: whose version a record is ──
UTest VersionKeyIdentity__ARecordSaysWhosePackageItIs{"VersionKeyIdentity.ARecordSaysWhosePackageItIs", clause{"PKG-COMMAND-FLAVOR"}, [] {
    fx::VersionDB db;
    auto& versions = db["duo"].versions;
    versions["1.0.0"].path = "/h/data/xpkgs/xim-x-duo/1.0.0/bin";
    expect(eq(fx::record_namespace("1.0.0", versions.at("1.0.0")), "xim"));
    // Another package's version of the same number is not this record.
    expect(eq(fx::match_version(db, "duo", "intel:1.0.0"), ""));
    expect(!static_cast<bool>(fx::resolve_exact_version_key(db, "duo", "intel:1.0.0").has_value()));
    expect(eq(fx::match_version(db, "duo", "xim:1"), "1.0.0"));
    // A bare key written while that index was the home's first is that index's, by where its payload is.
    versions["2.0.0"].path = "/h/data/xpkgs/scode-x-duo/2.0.0/bin";
    expect(eq(fx::record_namespace("2.0.0", versions.at("2.0.0")), "scode"));
    expect(eq(fx::match_version(db, "duo", "scode:2.0.0"), "2.0.0"));
    expect(eq(fx::match_version(db, "duo", "2.0"), "2.0.0")) << "the only one that has it";
    // A flavored key names neither the package nor its version; the record does.
    auto& flavored = versions["intel:3.0.0-intel"];
    flavored.flavor = "intel";
    flavored.path = "/h/data/xpkgs/intel-x-duo/3.0.0/bin";
    flavored.bindingGroup = fx::BindingGroupRef{.provider = "intel:duo", .providerVersion = "3.0.0"};
    const auto of = xlings::xvm::package_of(db, "duo", "intel:3.0.0-intel");
    expect(eq(of.ns, "intel"));
    expect(eq(of.version, "3.0.0"));
    expect(eq(xlings::xvm::key_of_package(db, "duo", "intel:duo", "3.0.0"), "intel:3.0.0-intel"));
    expect(eq(xlings::xvm::key_of_package(db, "duo", "duo", "3.0.0"), ""));
    expect(eq(fx::shown_version(versions, "intel:3.0.0-intel"), "3.0.0-intel"));
    expect(eq(fx::match_version(db, "duo", "3.0.0-intel"), "intel:3.0.0-intel"));
    // The packages called `duo` in a scope, the default index's first.
    const auto named = xlings::xvm::packages_named(db, {{"duo", {"1.0.0", "2.0.0", "intel:3.0.0-intel"}}}, {{"duo", "intel:3.0.0-intel"}},
                                                   {}, "duo");
    expect(fatal(eq(named.size(), 3u)));
    expect(eq(named[0].id, "duo"));
    expect(eq(named[1].id, "intel:duo"));
    expect(eq(named[1].active, "3.0.0"));
    expect(eq(xlings::xvm::bare_choice(named)->id, "duo"));
    expect(xlings::xvm::bare_choice(std::span(named).subspan(1)) == nullptr);
    expect(eq(xlings::xvm::bare_choice(std::span(named).subspan(2))->id, "scode:duo"));
}};

// ── twins: one registration written twice is one record ──
UTest VersionKeyIdentity__TwinsCollapseToTheOwnedRecord{"VersionKeyIdentity.TwinsCollapseToTheOwnedRecord", [] {
    const auto db = flip_twin_home();
    const auto twins = fx::twin_version_keys(db, "perl", "5.44.0");
    expect(fatal(eq(twins.size(), 2u)));
    expect(eq(twins[0], "5.44.0"));
    expect(eq(twins[1], "xim:5.44.0"));
    expect(eq(fx::representative_version_key(db, "perl", "5.44.0"), "xim:5.44.0"));
    expect(eq(fx::representative_version_key(db, "perl", "xim:5.44.0"), "xim:5.44.0"));

    for (const auto* query : {"5.44.0", "xim:5.44.0"}) {
        const auto resolved = fx::resolve_exact_version_key(db, "perl", query);
        expect(fatal(static_cast<bool>(resolved.has_value()))) << query;
        expect(eq(*resolved, "xim:5.44.0")) << query;
    }
    // `use perl@5.44.0` and `use perl@5.44` both land on the owned record.
    expect(eq(fx::match_version(db, "perl", "5.44.0"), "xim:5.44.0"));
    expect(eq(fx::match_version(db, "perl", "5.44"), "xim:5.44.0"));
    expect(eq(fx::match_version(db, "perl", "xim:5.44.0"), "xim:5.44.0"));
}};

UTest VersionKeyIdentity__OwnerlessTwinsStillCollapseToOneAnswer{"VersionKeyIdentity.OwnerlessTwinsStillCollapseToOneAnswer", [] {
    fx::VersionDB db;
    db["foo"].versions["1.0"].path = "/p/same";
    db["foo"].versions["xim:1.0"].path = "/p/same";
    // Neither carries a binding group: whichever twin is asked about, the
    // answer is the same one (the bare spelling, first in map order).
    expect(eq(fx::representative_version_key(db, "foo", "1.0"), "1.0"));
    expect(eq(fx::representative_version_key(db, "foo", "xim:1.0"), "1.0"));
    for (const auto* query : {"1.0", "xim:1.0"}) {
        const auto resolved = fx::resolve_exact_version_key(db, "foo", query);
        expect(fatal(static_cast<bool>(resolved.has_value()))) << query;
        expect(eq(*resolved, "1.0")) << query;
    }
    const auto merges = fx::plan_twin_merges(db);
    expect(fatal(eq(merges.size(), 1u)));
    expect(eq(merges[0].winner, "1.0"));
    expect(eq(merges[0].loser, "xim:1.0"));
}};

UTest VersionKeyIdentity__TheSamePayloadIsTheEvidenceForATwin{"VersionKeyIdentity.TheSamePayloadIsTheEvidenceForATwin", [] {
    fx::VersionDB db;
    db["foo"].versions["1.0"].path = "/p/a";
    db["foo"].versions["xim:1.0"].path = "/p/b";
    db["foo"].versions["xim:1.0"].bindingGroup = fx::BindingGroupRef{
        .provider = "xim:foo", .providerVersion = "1.0",
        .group = "foo", .rootTarget = "foo", .rootVersion = "xim:1.0"};
    // Different payloads: not twins, so neither spelling collapses into the
    // other -- an exact key stays exactly what it names.
    expect(eq(fx::twin_version_keys(db, "foo", "1.0").size(), 1u));
    expect(eq(fx::representative_version_key(db, "foo", "1.0"), "1.0"));
    auto resolved = fx::resolve_exact_version_key(db, "foo", "1.0");
    expect(fatal(static_cast<bool>(resolved.has_value())));
    expect(eq(*resolved, "1.0"));
    resolved = fx::resolve_exact_version_key(db, "foo", "xim:1.0");
    expect(fatal(static_cast<bool>(resolved.has_value())));
    expect(eq(*resolved, "xim:1.0"));
    // And `use foo@1.0` keeps the bare record too: nothing to collapse into.
    expect(eq(fx::match_version(db, "foo", "1.0"), "1.0"));
}};

UTest VersionKeyIdentity__RemovingOneTwinRemovesBoth{"VersionKeyIdentity.RemovingOneTwinRemovesBoth", [] {
    auto db = flip_twin_home();
    fx::Workspace workspace{{"perl", "5.44.0"}};
    fx::WorkspaceInstalled installed{{"perl", {"5.44.0", "xim:5.44.0"}}};

    auto context = fx::snapshot_removal_context(db, "perl", "xim:5.44.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    const std::vector<fx::RemovalOperation> ops{{"remove", "perl", ""}};
    auto result = fx::apply_removal_batch(
        db, workspace, installed, ops, *context, {.purgeSelection = true});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    std::set<std::string> removed;
    for (const auto& r : result->removed) removed.insert(r.version);
    expect(static_cast<bool>(removed.contains("5.44.0")));
    expect(static_cast<bool>(removed.contains("xim:5.44.0")));
    expect(!static_cast<bool>(db["perl"].versions.contains("5.44.0")));
    expect(!static_cast<bool>(db["perl"].versions.contains("xim:5.44.0")));
    expect(!static_cast<bool>(workspace.contains("perl")));
    expect(!static_cast<bool>(installed.contains("perl")));
}};

// ── D3: a writer reuses the spelling already on disk ──
UTest VersionKeyIdentity__RegisteredNamespaceFollowsTheRecordsOnDisk{"VersionKeyIdentity.RegisteredNamespaceFollowsTheRecordsOnDisk", [] {
    const auto twins = flip_twin_home();
    // Owned record wins, whatever spelling the owner-less twin has.
    auto ns = fx::registered_namespace_for(
        twins, "xim:perl", "5.44.0", "perl", std::string(kFlipPerlPayload));
    expect(fatal(static_cast<bool>(ns.has_value())));
    expect(eq(*ns, "xim"));

    // An owner-less record whose payload is ours is ours.
    const auto claude = flip_legacy_claude();
    ns = fx::registered_namespace_for(
        claude, "xim:claude", "2.1.222", "claude", std::string(kFlipClaudePayload));
    expect(fatal(static_cast<bool>(ns.has_value())));
    expect(eq(*ns, ""));

    // An owner-less record whose payload is NOT ours says nothing.
    ns = fx::registered_namespace_for(
        claude, "xim:claude", "2.1.222", "claude", "/somewhere/else");
    expect(!static_cast<bool>(ns.has_value()));

    // Nothing registered: the caller minds today's verdict.
    ns = fx::registered_namespace_for(
        claude, "xim:claude", "2.1.230", "claude", std::string(kFlipClaudePayload));
    expect(!static_cast<bool>(ns.has_value()));
}};

UTest VersionKeyIdentity__TheEffectiveNamespaceReusesTheBareSpelling{"VersionKeyIdentity.TheEffectiveNamespaceReusesTheBareSpelling", [] {
    const auto claude = flip_legacy_claude();
    // Today's verdict for `xim` is bare too, so this is the quiet case...
    expect(eq(xlings::xim::detail_::effective_version_namespace_(
                  claude, "xim", "claude", "xim:claude", "2.1.222",
                  std::filesystem::path(kFlipClaudePayload)), ""));
    // ...and this is the one that matters: a record written bare is reused
    // bare even by a namespace whose verdict would say otherwise.
    fx::VersionDB other;
    other["tool"].versions["1.0"].path = "/p/myrepo-x-tool/1.0";
    expect(eq(xlings::xim::detail_::effective_version_namespace_(
                  other, "myrepo", "tool", "myrepo:tool", "1.0",
                  std::filesystem::path("/p/myrepo-x-tool/1.0")), ""));
    // Nothing on disk: the verdict.
    expect(eq(xlings::xim::detail_::effective_version_namespace_(
                  other, "myrepo", "tool", "myrepo:tool", "2.0",
                  std::filesystem::path("/p/myrepo-x-tool/2.0")), "myrepo"));
}};

// ── D5: the same release under two spellings is not a recipe with two roots ──
UTest VersionKeyIdentity__ARespelledReleaseIsNamedAsSuchNotAsARecipeFault{"VersionKeyIdentity.ARespelledReleaseIsNamedAsSuchNotAsARecipeFault", [] {
    fx::VersionDB db;
    fx::Workspace workspace;
    fx::WorkspaceInstalled installed;

    fx::RegistrationBatch first;
    first.provider = "xim:libxcb";
    first.providerVersion = "1.17.0";
    first.primaryTarget = "libxcb";
    auto root = flip_node("libxcb", "1.17.0", "/p/libxcb/1.17.0", "group");
    auto lib = flip_node("libxcb-composite.so", "1.17.0", "/p/libxcb/1.17.0/lib",
                    "lib");
    lib.binding = fx::RegistrationBinding{
        .rootTarget = "libxcb", .rootVersion = "1.17.0", .group = "libxcb"};
    first.nodes = {root, lib};
    auto ok = fx::apply_registration_batch(db, workspace, installed, first, nullptr);
    expect(fatal(static_cast<bool>(ok.has_value()))) << ok.error().message;

    fx::RegistrationBatch respelled = first;
    respelled.nodes[0].version = "xim:1.17.0";
    respelled.nodes[1].version = "xim:1.17.0";
    respelled.nodes[1].binding->rootVersion = "xim:1.17.0";
    auto refused =
        fx::apply_registration_batch(db, workspace, installed, respelled, nullptr);
    expect(fatal(!static_cast<bool>(refused.has_value())));
    expect(eq(refused.error().kind, fx::RegistrationErrorKind::VersionKeySpellingConflict));
    expect(ne(refused.error().message.find("1.17.0"), std::string::npos));
    const auto described = fx::describe_kind(refused.error().kind);
    expect(eq(described.code, "xvm-version-key-spelling"));
    expect(ne(described.hint.find("self doctor --fix"), std::string::npos));
}};

// ── D6: report and repair share one predicate ──
UTest VersionKeyIdentity__TwinMergePlanNamesTheLoserAndTheRepairConverges{"VersionKeyIdentity.TwinMergePlanNamesTheLoserAndTheRepairConverges", [] {
    auto db = flip_twin_home();
    const auto merges = fx::plan_twin_merges(db);
    expect(fatal(eq(merges.size(), 1u)));
    expect(eq(merges[0].target, "perl"));
    expect(eq(merges[0].winner, "xim:5.44.0"));
    expect(eq(merges[0].loser, "5.44.0"));

    fx::Workspace active{{"perl", "5.44.0"}};
    fx::WorkspaceInstalled installed{{"perl", {"5.44.0", "xim:5.44.0"}}};
    expect(eq(fx::apply_twin_merge_to_workspace(active, installed, merges[0]), 2u));
    expect(eq(active.at("perl"), "xim:5.44.0"));
    expect(eq(installed.at("perl"), (std::vector<std::string>{"xim:5.44.0"})));
    // A workspace that never named the loser is left alone.
    fx::Workspace untouched{{"perl", "xim:5.44.0"}};
    fx::WorkspaceInstalled untouchedInstalled{{"perl", {"xim:5.44.0"}}};
    expect(eq(fx::apply_twin_merge_to_workspace(
                  untouched, untouchedInstalled, merges[0]), 0u));

    fx::apply_twin_merge_to_db(db, merges[0]);
    expect(!static_cast<bool>(db["perl"].versions.contains("5.44.0")));
    expect(static_cast<bool>(db["perl"].versions.contains("xim:5.44.0")));
    expect(static_cast<bool>(db["perl"].bindings.empty()));
    expect(static_cast<bool>(db["perldoc"].bindings.empty()));
    // Converges: a second plan finds nothing.
    expect(static_cast<bool>(fx::plan_twin_merges(db).empty()));
}};

// #578: a versionless removal with exactly one stored version and no workspace
// selection resolved to nothing -- the branch that should have picked the sole
// record did not exist, so `xvm.remove("fd")` from an uninstall hook failed
// with "removal operation has no exact version" on the very state it is
// written for. One record is not ambiguous; it is the answer.
UTest XvmExactRemovalTest__VersionlessRemovalWithASingleRecordResolvesToIt{"XvmExactRemovalTest.VersionlessRemovalWithASingleRecordResolvesToIt", [] {
    xlings::xvm::VersionDB db;
    db["fd"].versions["10.4.2"].path = "/pkg/fd/10.4.2";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        { .op = "remove", .name = "fd", .version = "" },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(static_cast<bool>(result.has_value())))
        << result.error().message << " (" << result.error().target << ")";
    expect(!static_cast<bool>(db.contains("fd") && db["fd"].versions.contains("10.4.2")))
        << "the sole record must be the one removed";
}};

// ...and two records are still refused as ambiguous, not silently picked.
UTest XvmExactRemovalTest__VersionlessRemovalWithTwoRecordsIsStillAmbiguous{"XvmExactRemovalTest.VersionlessRemovalWithTwoRecordsIsStillAmbiguous", [] {
    xlings::xvm::VersionDB db;
    db["fd"].versions["10.4.2"].path = "/pkg/fd/10.4.2";
    db["fd"].versions["10.5.0"].path = "/pkg/fd/10.5.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        { .op = "remove", .name = "fd", .version = "" },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AmbiguousVersion));
    expect(eq(db["fd"].versions.size(), 2u));
}};

UTest XimXvmMetadataBatchTest__AnActiveOnlyLegacyBindingSurvivesAnUnrelatedPublication{"XimXvmMetadataBatchTest.AnActiveOnlyLegacyBindingSurvivesAnUnrelatedPublication", [] {
    xlings::xvm::VersionDB db;
    db["gcc-specs-config"].versions["0.0.1"].path = "/shared/specs/bin";
    xlings::xvm::Workspace active{{"gcc-specs-config", "0.0.1"}};
    xlings::xvm::WorkspaceInstalled installed{{"retained", {"repo:2.0.0", "repo:1.0.0"}}};
    xlings::xim::PlanNode node;
    node.name = "unrelated";
    node.version = "1.0.0";
    node.namespaceName = "fixture";
    node.canonicalName = "fixture:unrelated";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {.op = "add", .name = "unrelated", .bindir = "/shared/unrelated/bin"}};
    const auto plan = xlings::xim::normalize_xpkg_registration_plan(
        node, operations, "fixture", "/data", false);
    expect(fatal(static_cast<bool>(plan))) << plan.error().message;
    const auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, active, installed, operations, {}, *plan);
    expect(fatal(static_cast<bool>(result)));
    expect(eq(active.at("gcc-specs-config"), "0.0.1"));
    expect(fatal(static_cast<bool>(installed.contains("gcc-specs-config"))));
    expect(eq(installed.at("gcc-specs-config"), (std::vector<std::string>{"0.0.1"})));
    expect(eq(installed.at("retained"), (std::vector<std::string>{"repo:1.0.0", "repo:2.0.0"})));
    const auto persisted = xlings::xvm::subos_workspace_from_json(
        xlings::xvm::subos_workspace_to_json({.active = active, .installed = installed}));
    expect(eq(persisted.active, active));
    expect(eq(persisted.installed, installed));
}};
