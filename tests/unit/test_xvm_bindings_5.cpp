// tests/unit/test_xvm_bindings_5.cpp — the version database and the binding tree (part 5 of 6):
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

xlings::xvm::RegistrationNode make_registration_node(
    std::string target,
    std::string version,
    std::string kind = "program") {
    return {
        .target = std::move(target),
        .version = std::move(version),
        .path = "/pkg/provider/1.0.0",
        .kind = std::move(kind),
        .sourceName = "payload",
        .destinationName = "tool",
    };
}

xlings::xvm::RegistrationBinding make_registration_binding(
    std::string rootTarget,
    std::string rootVersion,
    std::string group = {}) {
    return {
        .rootTarget = std::move(rootTarget),
        .rootVersion = std::move(rootVersion),
        .group = std::move(group),
    };
}

xlings::xvm::RegistrationBatch make_registration_batch(
    std::vector<xlings::xvm::RegistrationNode> nodes) {
    return {
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .nodes = std::move(nodes),
    };
}

void expect_registration_error(
    const std::expected<
        std::vector<xlings::xvm::RegisteredMember>,
        xlings::xvm::RegistrationError>& result,
    xlings::xvm::RegistrationErrorKind kind,
    std::string_view path,
    std::string_view target = {},
    std::string_view version = {}) {
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, kind));
    expect(eq(result.error().path, path));
    expect(eq(result.error().target, target));
    expect(eq(result.error().version, version));
    expect(!static_cast<bool>(result.error().message.empty()));
}

void expect_registration_state_unchanged(
    const xlings::xvm::VersionDB& db,
    const xlings::xvm::Workspace& workspace,
    const xlings::xvm::WorkspaceInstalled& installed,
    const nlohmann::json& dbBefore,
    const xlings::xvm::Workspace& workspaceBefore,
    const xlings::xvm::WorkspaceInstalled& installedBefore) {
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}

}  // namespace

namespace {

void seed_complete_legacy_registration_group(
    xlings::xvm::VersionDB& db) {
    auto& rootInfo = db["legacy-root"];
    rootInfo.type = "program";
    rootInfo.filename = "legacy-root-real";
    auto& root = rootInfo.versions["repo:1.0.0"];
    root.path = "/pkg/provider/1.0.0";
    root.alias = {"root-alias"};
    root.envs = {{"ROOT_ENV", "root"}};

    auto& childInfo = db["tool"];
    childInfo.type = "program";
    childInfo.filename = "tool-real";
    auto& child = childInfo.versions["repo:tool-1.0.0"];
    child.path = "/pkg/provider/1.0.0";
    child.alias = {"tool-alias"};
    child.envs = {{"TOOL_ENV", "tool"}};

    rootInfo.bindings["tool"]["repo:1.0.0"] =
        "repo:tool-1.0.0";
    childInfo.bindings["legacy-root"]["repo:tool-1.0.0"] =
        "repo:1.0.0";
}

xlings::xvm::RegistrationBatch complete_legacy_adoption_batch() {
    auto root =
        make_registration_node("legacy-root", "repo:1.0.0");
    root.sourceName = "legacy-root-real";
    root.destinationName = "legacy-root";
    root.alias = {"root-alias"};
    root.envs = {{"ROOT_ENV", "root"}};
    auto child =
        make_registration_node("tool", "repo:tool-1.0.0");
    child.sourceName = "tool-real";
    child.destinationName = "tool";
    child.alias = {"tool-alias"};
    child.envs = {{"TOOL_ENV", "tool"}};
    child.binding = make_registration_binding(
        "legacy-root", "repo:1.0.0");
    return make_registration_batch({child, root});
}

}  // namespace

UTest XimXvmMetadataBatchTest__RemoveOldAddNewCommitsAndPreservesAnotherProviderRelease{"XimXvmMetadataBatchTest.RemoveOldAddNewCommitsAndPreservesAnotherProviderRelease", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const auto seedRelease = [&](
            const std::string& release,
            bool useAfterInstall) {
        xlings::xim::PlanNode provider;
        provider.name = "toolchain";
        provider.version = release;
        provider.namespaceName = "repo";
        provider.canonicalName = "repo:toolchain";
        const std::vector<mcpplibs::xpkg::XvmOp> operations{
            {
                .op = "add",
                .name = "cc",
                .version = "cc-" + release,
                .bindir = "/payload/" + release + "/bin",
                .binding = "toolchain@" + release,
            },
            {
                .op = "add",
                .name = "compiler-runtime",
                .version = "runtime-" + release,
                .bindir = "/payload/" + release + "/lib",
                .type = "lib",
                .filename = "libcompiler.so",
                .binding = "toolchain@" + release,
            },
            {
                .op = "add",
                .name = "toolchain",
                .type = "group",
            },
        };
        auto plan = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo", "/data", useAfterInstall);
        expect(static_cast<bool>(plan.has_value()));
        if (!plan) return;
        auto result = xlings::xvm::apply_registration_batch(
            db, workspace, installed, plan->batch);
        expect(static_cast<bool>(result.has_value()));
    };
    seedRelease("0.9.0", false);
    seedRelease("1.0.0", true);
    expect(fatal(eq(db.at("toolchain").versions.size(), 2u)));

    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "2.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:toolchain";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = "toolchain",
            .version = "repo:1.0.0",
        },
        {
            .op = "add",
            .name = "cc",
            .version = "cc-2.0.0",
            .bindir = "/payload/2.0.0/bin",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "compiler-runtime",
            .version = "runtime-2.0.0",
            .bindir = "/payload/2.0.0/lib",
            .type = "lib",
            .filename = "libcompiler.so",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", true);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        provider.canonicalName, provider.version);
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations, *context, *plan);

    expect(fatal(static_cast<bool>(result.has_value())));
    expect(eq(result->removal.removed.size(), 3u));
    expect(eq(result->registered.size(), 3u));
    expect(fatal(eq(result->effects.size(), 2u)));
    expect(eq(result->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::ProgramShim));
    expect(eq(result->effects[1].kind, xlings::xim::XpkgFilesystemEffectKind::Library));
    for (const auto& [target, oldVersion, otherVersion, newVersion] :
         std::array<std::array<std::string, 4>, 3>{
             std::array<std::string, 4>{
                 "toolchain", "repo:1.0.0",
                 "repo:0.9.0", "repo:2.0.0",
             },
             std::array<std::string, 4>{
                 "cc", "repo:cc-1.0.0",
                 "repo:cc-0.9.0", "repo:cc-2.0.0",
             },
             std::array<std::string, 4>{
                 "compiler-runtime", "repo:runtime-1.0.0",
                 "repo:runtime-0.9.0", "repo:runtime-2.0.0",
             },
         }) {
        mcpplibs::mtest::test(std::format("{}", target)) = [&] {
        expect(fatal(static_cast<bool>(db.contains(target))));
        expect(!static_cast<bool>(db.at(target).versions.contains(oldVersion)));
        expect(static_cast<bool>(db.at(target).versions.contains(otherVersion)));
        expect(static_cast<bool>(db.at(target).versions.contains(newVersion)));
        expect(eq(workspace.at(target), newVersion));
        expect(eq(installed.at(target), (std::vector<std::string>{otherVersion, newVersion})));
    };
    }
    const auto& newRoot =
        db.at("toolchain").versions.at("repo:2.0.0");
    expect(fatal(static_cast<bool>(newRoot.bindingGroup.has_value())));
    expect(eq(newRoot.bindingGroup->provider, "repo:toolchain"));
    expect(eq(newRoot.bindingGroup->providerVersion, "2.0.0"));
    expect(eq(newRoot.bindingMembers.size(), 3u));
}};

UTest XimXvmMetadataBatchTest__EmptyMetadataOperationsDoNotPurgeDiscoveredProviderSelection{"XimXvmMetadataBatchTest.EmptyMetadataOperationsDoNotPurgeDiscoveredProviderSelection", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:provider";
    const std::vector<mcpplibs::xpkg::XvmOp> seedOperations{
        {
            .op = "add",
            .name = "provider-root",
            .type = "group",
        },
    };
    auto seedPlan = xlings::xim::normalize_xpkg_registration_plan(
        provider, seedOperations, "repo", "/data", true);
    expect(fatal(static_cast<bool>(seedPlan.has_value()))) << seedPlan.error().message;
    auto seeded = xlings::xvm::apply_registration_batch(
        db, workspace, installed, seedPlan->batch);
    expect(fatal(static_cast<bool>(seeded.has_value()))) << seeded.error().message;

    const std::vector<mcpplibs::xpkg::XvmOp> operations;
    auto emptyPlan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(emptyPlan.has_value()))) << emptyPlan.error().message;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        provider.canonicalName, provider.version);
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(fatal(static_cast<bool>(context->hasSelection)));
    // On the disk, as a command finds it: another xlings can change it while a hook runs.
    xlings::Config::save_versions();
    xlings::Config::save_workspace();
    xlings::Config::reload_state();
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed,
        operations, *context, *emptyPlan);

    expect(fatal(static_cast<bool>(result.has_value())));
    expect(static_cast<bool>(result->removal.removed.empty()));
    expect(static_cast<bool>(result->registered.empty()));
    expect(static_cast<bool>(result->effects.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XimXvmMetadataBatchTest__RootOrderPermutationsSerializeIdenticallyThroughAdapter{"XimXvmMetadataBatchTest.RootOrderPermutationsSerializeIdenticallyThroughAdapter", [] {
    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:toolchain";
    const mcpplibs::xpkg::XvmOp root{
        .op = "add",
        .name = "toolchain",
        .type = "group",
    };
    const mcpplibs::xpkg::XvmOp child{
        .op = "add",
        .name = "cc",
        .version = "cc-1.0.0",
        .bindir = "/payload/bin",
        .filename = "cc-real",
        .binding = "toolchain@1.0.0",
    };
    const auto apply = [&](
            const std::vector<mcpplibs::xpkg::XvmOp>& operations) {
        xlings::xvm::VersionDB db;
        xlings::xvm::Workspace workspace;
        xlings::xvm::WorkspaceInstalled installed;
        auto plan = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo", "/data", false);
        expect(static_cast<bool>(plan.has_value()));
        if (!plan) {
            return std::tuple{
                nlohmann::json{},
                xlings::xvm::Workspace{},
                xlings::xvm::WorkspaceInstalled{},
            };
        }
        auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
            db, workspace, installed, operations,
            xlings::xvm::RemovalContext{}, *plan);
        expect(static_cast<bool>(result.has_value()));
        return std::tuple{
            xlings::xvm::versions_to_json(db),
            std::move(workspace),
            std::move(installed),
        };
    };

    const auto rootFirst = apply({root, child});
    const auto rootLast = apply({child, root});

    expect(eq(rootFirst, rootLast));
}};

UTest XimXvmMetadataBatchTest__PhantomAndSelfBindingsPropagateWithoutStateMutation{"XimXvmMetadataBatchTest.PhantomAndSelfBindingsPropagateWithoutStateMutation", [] {
    struct InvalidCase {
        std::string binding;
        xlings::xvm::RegistrationErrorKind expected;
    };
    const std::array<InvalidCase, 2> invalidCases{
        InvalidCase{
            "missing-root@1.0.0",
            xlings::xvm::RegistrationErrorKind::RootNotInBatch,
        },
        InvalidCase{
            "child@1.0.0",
            xlings::xvm::RegistrationErrorKind::SelfBinding,
        },
    };
    for (const auto& testCase : invalidCases) {
        mcpplibs::mtest::test(std::format("{}", testCase.binding)) = [&] {
        xlings::xim::PlanNode provider;
        provider.name = "provider";
        provider.version = "1.0.0";
        provider.namespaceName = "repo";
        provider.canonicalName = "repo:provider";
        const std::vector<mcpplibs::xpkg::XvmOp> operations{
            {
                .op = "add",
                .name = "child",
                .binding = testCase.binding,
            },
        };
        auto plan = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo", "/data", false);
        expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;

        xlings::xvm::VersionDB db;
        db["sentinel"].versions["0"].path = "/sentinel";
        xlings::xvm::Workspace workspace{{"sentinel", "0"}};
        xlings::xvm::WorkspaceInstalled installed{
            {"sentinel", {"0"}},
        };
        const auto dbBefore = xlings::xvm::versions_to_json(db);
        const auto workspaceBefore = workspace;
        const auto installedBefore = installed;

        auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
            db, workspace, installed, operations,
            xlings::xvm::RemovalContext{}, *plan);

        expect(fatal(!static_cast<bool>(result.has_value())));
        expect(fatal(static_cast<bool>(std::holds_alternative<
            xlings::xvm::RegistrationError>(result.error()))));
        expect(eq(std::get<xlings::xvm::RegistrationError>(
                result.error()).kind, testCase.expected));
        expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
        expect(eq(workspace, workspaceBefore));
        expect(eq(installed, installedBefore));
    };
    }
}};

UTest XimXvmMetadataBatchTest__AdoptsCompatibleLegacyStateAndRerunsIdempotentlyThroughAdapter{"XimXvmMetadataBatchTest.AdoptsCompatibleLegacyStateAndRerunsIdempotentlyThroughAdapter", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:provider";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "tool",
            .version = "tool-1.0.0",
            .bindir = "/pkg/provider/1.0.0",
            .alias = "tool-alias",
            .filename = "tool-real",
            .binding = "legacy-root@1.0.0",
            .envs = {
                {"TOOL_ENV", "tool"},
            },
        },
        {
            .op = "add",
            .name = "legacy-root",
            .bindir = "/pkg/provider/1.0.0",
            .alias = "root-alias",
            .filename = "legacy-root-real",
            .envs = {
                {"ROOT_ENV", "root"},
            },
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;

    auto first = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations,
        xlings::xvm::RemovalContext{}, *plan);

    expect(fatal(static_cast<bool>(first.has_value())));
    expect(fatal(static_cast<bool>(db.at("legacy-root")
            .versions.at("repo:1.0.0")
            .bindingGroup.has_value())));
    expect(eq(db.at("legacy-root")
            .versions.at("repo:1.0.0")
            .bindingGroup->provider, "repo:provider"));
    expect(eq(installed.at("legacy-root"), (std::vector<std::string>{"repo:1.0.0"})));
    expect(eq(installed.at("tool"), (std::vector<std::string>{"repo:tool-1.0.0"})));
    const auto dbAfterFirst = xlings::xvm::versions_to_json(db);
    const auto workspaceAfterFirst = workspace;
    const auto installedAfterFirst = installed;

    auto second = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations,
        xlings::xvm::RemovalContext{}, *plan);

    expect(fatal(static_cast<bool>(second.has_value())));
    expect(eq(xlings::xvm::versions_to_json(db), dbAfterFirst));
    expect(eq(workspace, workspaceAfterFirst));
    expect(eq(installed, installedAfterFirst));
}};

UTest XimXvmMetadataBatchTest__SameProviderDifferentReleaseCollisionPreservesState{"XimXvmMetadataBatchTest.SameProviderDifferentReleaseCollisionPreservesState", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    xlings::xim::PlanNode oldProvider;
    oldProvider.name = "provider";
    oldProvider.version = "0.9.0";
    oldProvider.namespaceName = "repo";
    oldProvider.canonicalName = "repo:provider";
    const std::vector<mcpplibs::xpkg::XvmOp> oldOperations{
        {
            .op = "add",
            .name = "tool",
            .version = "shared-1.0.0",
            .bindir = "/old/tool",
        },
    };
    auto oldPlan = xlings::xim::normalize_xpkg_registration_plan(
        oldProvider, oldOperations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(oldPlan.has_value()))) << oldPlan.error().message;
    auto seeded = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, oldOperations,
        xlings::xvm::RemovalContext{}, *oldPlan);
    expect(fatal(static_cast<bool>(seeded.has_value())));

    xlings::xim::PlanNode newProvider = oldProvider;
    newProvider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> newOperations{
        {
            .op = "add",
            .name = "tool",
            .version = "shared-1.0.0",
            .bindir = "/new/tool",
        },
    };
    auto newPlan = xlings::xim::normalize_xpkg_registration_plan(
        newProvider, newOperations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(newPlan.has_value()))) << newPlan.error().message;
    // On the disk, as a command finds it: another xlings can change it while a hook runs.
    xlings::Config::save_versions();
    xlings::Config::save_workspace();
    xlings::Config::reload_state();
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, newOperations,
        xlings::xvm::RemovalContext{}, *newPlan);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(fatal(static_cast<bool>(std::holds_alternative<
        xlings::xvm::RegistrationError>(result.error()))));
    expect(eq(std::get<xlings::xvm::RegistrationError>(
            result.error()).kind, xlings::xvm::RegistrationErrorKind::OwnershipConflict));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XimXvmMetadataBatchTest__ResolvesDeferredEffectsFromFinalExactMetadata{"XimXvmMetadataBatchTest.ResolvesDeferredEffectsFromFinalExactMetadata", [] {
    xlings::xvm::VersionDB db;
    auto& oldProgram = db["cc"].versions["repo:cc-1.0.0"];
    oldProgram.path = "/old/bin";
    oldProgram.kind = "program";
    oldProgram.sourceName = "old-cc";
    oldProgram.destinationName = "cc";
    auto& oldLibrary =
        db["compiler-runtime"].versions["repo:runtime-1.0.0"];
    oldLibrary.path = "/old/lib";
    oldLibrary.kind = "lib";
    oldLibrary.sourceName = "libold.so";
    oldLibrary.destinationName = "libold.so";
    xlings::xvm::Workspace workspace{
        {"cc", "repo:cc-1.0.0"},
        {"compiler-runtime", "repo:runtime-1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo:cc-1.0.0"}},
        {"compiler-runtime", {"repo:runtime-1.0.0"}},
    };
    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "2.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:toolchain";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "cc",
            .version = "cc-2.0.0",
            .bindir = "/final/bin",
            .filename = "cc-real",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "compiler-runtime",
            .version = "runtime-2.0.0",
            .bindir = "/final/lib",
            .type = "lib",
            .filename = "libcompiler.so.2",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", true);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    auto applied = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations,
        xlings::xvm::RemovalContext{}, *plan);
    expect(fatal(static_cast<bool>(applied.has_value())));
    expect(fatal(eq(applied->effects.size(), 2u)));

    auto program = xlings::xim::resolve_xpkg_filesystem_effect(
        db, workspace, applied->effects[0]);
    auto library = xlings::xim::resolve_xpkg_filesystem_effect(
        db, workspace, applied->effects[1]);

    expect(fatal(static_cast<bool>(program.has_value())));
    expect(eq(program->kind, xlings::xim::XpkgFilesystemEffectKind::ProgramShim));
    expect(eq(program->target, "cc"));
    expect(eq(program->version, "repo:cc-2.0.0"));
    expect(eq(program->path, "/final/bin"));
    expect(eq(program->sourceName, "cc-real"));
    expect(eq(program->destinationName, "cc"));
    expect(static_cast<bool>(program->active));
    expect(fatal(static_cast<bool>(library.has_value())));
    expect(eq(library->kind, xlings::xim::XpkgFilesystemEffectKind::Library));
    expect(eq(library->target, "compiler-runtime"));
    expect(eq(library->version, "repo:runtime-2.0.0"));
    expect(eq(library->path, "/final/lib"));
    expect(eq(library->sourceName, "libcompiler.so.2"));
    expect(eq(library->destinationName, "libcompiler.so.2"));
    expect(static_cast<bool>(library->active));
    expect(!static_cast<bool>(std::ranges::any_of(
        applied->effects,
        [](const auto& effect) {
            return effect.target == "toolchain";
        })));
}};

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
