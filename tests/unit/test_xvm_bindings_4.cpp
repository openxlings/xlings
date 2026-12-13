// tests/unit/test_xvm_bindings_4.cpp — the version database and the binding tree (part 4 of 6):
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

UTest XvmExactRemovalTest__UnpairedIncomingEdgeFailsWithoutMutation{"XvmExactRemovalTest.UnpairedIncomingEdgeFailsWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    db["a"].versions["repo:a-1"].path = "/pkg/a";
    db["b"].versions["repo:b-1"].path = "/pkg/b";
    db["b"].bindings["a"]["repo:b-1"] = "repo:a-1";
    const auto before = xlings::xvm::versions_to_json(db);

    auto result =
        xlings::xvm::remove_version(db, "a", "repo:a-1");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AsymmetricEdge));
    expect(eq(result.error().target, "a"));
    expect(eq(result.error().version, "repo:a-1"));
    expect(eq(result.error().peerTarget, "b"));
    expect(eq(result.error().peerVersion, "repo:b-1"));
    expect(eq(xlings::xvm::versions_to_json(db), before));
}};

// ── Group-coherent reactivation after removal ────────────────────────
//
// Removing the active release has to leave the workspace coherent: every
// member of a toolchain either moves to the same surviving release together,
// or the whole group goes inactive. Picking a replacement per target is how
// `gcc` ends up on GCC 15 while `g++` lands on musl's 15 -- the mixed state
// the whole binding-group model exists to prevent, reintroduced at the moment
// of removal.

namespace {

// Register `members` as one provider release, rooted at the first entry.
void add_provider_group_(xlings::xvm::VersionDB& db,
                         std::string_view provider,
                         std::string_view providerVersion,
                         std::string_view group,
                         const std::vector<std::pair<std::string, std::string>>& members) {
    const auto& [rootTarget, rootVersion] = members.front();
    const xlings::xvm::BindingGroupRef ref{
        .provider = std::string(provider),
        .providerVersion = std::string(providerVersion),
        .group = std::string(group),
        .rootTarget = rootTarget,
        .rootVersion = rootVersion,
    };
    std::map<std::string, std::string> manifest;
    for (const auto& [target, version] : members) manifest[target] = version;

    for (const auto& [target, version] : members) {
        auto& info = db[target];
        if (info.type.empty()) info.type = "program";
        auto& data = info.versions[version];
        data.path = std::string("/pkg/") + std::string(provider);
        data.kind = "program";
        data.sourceName = target;
        data.destinationName = target;
        data.bindingGroup = ref;
    }
    auto& root = db[rootTarget].versions[rootVersion];
    root.bindingMembers = manifest;
    root.bindingMembersDeclared = true;
}

}  // namespace

// A recipe's removal list is derived from the payload on disk, and the payload
// does not have to have been produced on this platform. A Windows llvm payload
// sitting in a Linux home makes `uninstall()` ask for `clang++.exe`; nothing
// registered that name here, and refusing it used to take the whole batch down
// -- so the package could be neither installed nor removed.
UTest XvmRemovalSelectionTest__UnregisteredRecipeTargetIsANoOp{"XvmRemovalSelectionTest.UnregisteredRecipeTargetIsANoOp", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:llvm", "20.1.7", "llvm",
                        {{"llvm", "20.1.7"}, {"clang", "20.1.7"}});
    xlings::xvm::Workspace workspace{{"llvm", "20.1.7"}, {"clang", "20.1.7"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"llvm", {"20.1.7"}}, {"clang", {"20.1.7"}}};
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "llvm", .version = "20.1.7"},
        {.op = "remove", .name = "clang++.exe", .version = ""},
    };
    auto context = xlings::xvm::snapshot_removal_context(db, "llvm", "20.1.7");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.contains("llvm")));
    expect(!static_cast<bool>(db.contains("clang")));
}};

// The protection that matters is that another package's entry SURVIVES, and
// the selection filter is what delivers it -- not the refusal. llvm's recipe
// names `cc` unconditionally; gcc registered it. Skipping the op leaves gcc
// intact and lets llvm come out, which refusing did not.
UTest XvmRemovalSelectionTest__RegisteredOutOfSelectionTargetIsSkipped{"XvmRemovalSelectionTest.RegisteredOutOfSelectionTargetIsSkipped", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:llvm", "20.1.7", "llvm",
                        {{"llvm", "20.1.7"}, {"clang", "20.1.7"}});
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"gcc", "15.1.0"}});
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "llvm", .version = "20.1.7"},
        {.op = "remove", .name = "gcc", .version = "15.1.0"},
    };
    auto context = xlings::xvm::snapshot_removal_context(db, "llvm", "20.1.7");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.contains("llvm"))) << "the release being removed survived";
    expect(static_cast<bool>(db.contains("gcc"))) << "another package's entry was deleted";
    expect(static_cast<bool>(db.at("gcc").versions.contains("15.1.0")));
}};

UTest XvmRemovalFallbackTest__IncoherentSurvivorDeactivatesTheWholeGroup{"XvmRemovalFallbackTest.IncoherentSurvivorDeactivatesTheWholeGroup", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:gcc", "16.1.0", "gcc",
                        {{"gcc", "16.1.0"}, {"g++", "16.1.0"}});
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    // musl also provides a `g++`. It is installed, but its own group is not
    // complete here -- only the g++ member of it is present.
    add_provider_group_(db, "pkgindex:musl", "1.2.5", "musl",
                        {{"g++", "musl:15.1.0"}});

    xlings::xvm::Workspace workspace{{"gcc", "16.1.0"}, {"g++", "16.1.0"}};
    // g++ lists the musl build last on purpose: an insertion-order-driven
    // fallback picks it, which is exactly the bug.
    xlings::xvm::WorkspaceInstalled installed{
        {"gcc", {"15.1.0", "16.1.0"}},
        {"g++", {"15.1.0", "16.1.0", "musl:15.1.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "gcc", .version = "16.1.0"},
        {.op = "remove", .name = "g++", .version = "16.1.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    expect(fatal(static_cast<bool>(workspace.contains("gcc"))));
    expect(fatal(static_cast<bool>(workspace.contains("g++"))));
    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"))
        << "g++ fell back to a different provider than gcc";
}};

UTest XvmRemovalFallbackTest__CoherentSurvivingGroupIsActivatedWholesale{"XvmRemovalFallbackTest.CoherentSurvivingGroupIsActivatedWholesale", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:gcc", "16.1.0", "gcc",
                        {{"gcc", "16.1.0"}, {"g++", "16.1.0"}, {"gcc-ar", "16.1.0"}});
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}, {"gcc-ar", "15.1.0"}});
    xlings::xvm::Workspace workspace{
        {"gcc", "16.1.0"}, {"g++", "16.1.0"}, {"gcc-ar", "16.1.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"gcc", {"15.1.0", "16.1.0"}},
        {"g++", {"15.1.0", "16.1.0"}},
        {"gcc-ar", {"15.1.0", "16.1.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "gcc", .version = "16.1.0"},
        {.op = "remove", .name = "g++", .version = "16.1.0"},
        {.op = "remove", .name = "gcc-ar", .version = "16.1.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"));
    expect(eq(workspace.at("gcc-ar"), "15.1.0"));
}};

UTest XvmRemovalFallbackTest__NoCompleteSurvivorLeavesEveryMemberInactive{"XvmRemovalFallbackTest.NoCompleteSurvivorLeavesEveryMemberInactive", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:gcc", "16.1.0", "gcc",
                        {{"gcc", "16.1.0"}, {"g++", "16.1.0"}});
    // 15 is only half installed: its manifest names gcc and g++, but only
    // g++ is registered. Rooted at g++ so the manifest survives the gap.
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"g++", "15.1.0"}, {"gcc", "15.1.0"}});
    db.at("gcc").versions.erase("15.1.0");
    xlings::xvm::Workspace workspace{{"gcc", "16.1.0"}, {"g++", "16.1.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"gcc", {"16.1.0"}},
        {"g++", {"15.1.0", "16.1.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "gcc", .version = "16.1.0"},
        {.op = "remove", .name = "g++", .version = "16.1.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    // g++ 15 survives on disk, but activating it alone would leave a `g++`
    // with no matching `gcc`. Better inactive than incoherent.
    expect(!static_cast<bool>(workspace.contains("gcc")));
    expect(!static_cast<bool>(workspace.contains("g++")))
        << "a lone member was activated without the rest of its group";
}};

UTest XvmRemovalFallbackTest__ResultDoesNotDependOnInstalledOrder{"XvmRemovalFallbackTest.ResultDoesNotDependOnInstalledOrder", [] {
    const auto run = [](std::vector<std::string> gccOrder) {
        xlings::xvm::VersionDB db;
        for (const auto* v : {"14.1.0", "15.1.0", "16.1.0"}) {
            add_provider_group_(db, "pkgindex:gcc", v, "gcc",
                                {{"gcc", v}, {"g++", v}});
        }
        xlings::xvm::Workspace workspace{{"gcc", "16.1.0"}, {"g++", "16.1.0"}};
        xlings::xvm::WorkspaceInstalled installed{
            {"gcc", gccOrder},
            {"g++", {"14.1.0", "15.1.0", "16.1.0"}},
        };
        const std::vector<xlings::xvm::RemovalOperation> operations{
            {.op = "remove", .name = "gcc", .version = "16.1.0"},
            {.op = "remove", .name = "g++", .version = "16.1.0"},
        };
        auto result = xlings::xvm::apply_removal_batch(
            db, workspace, installed, operations, {});
        expect(static_cast<bool>(result.has_value()));
        return workspace;
    };

    // installed[] is append-ordered by whatever the user happened to install
    // first. The surviving release must not depend on it.
    const auto ascending = run({"14.1.0", "15.1.0", "16.1.0"});
    const auto descending = run({"16.1.0", "15.1.0", "14.1.0"});
    expect(eq(ascending, descending));
    expect(eq(ascending.at("gcc"), "15.1.0")) << "expected the highest survivor";
}};

UTest XvmRemovalFallbackTest__UngroupedLegacyTargetStillFallsBack{"XvmRemovalFallbackTest.UngroupedLegacyTargetStillFallsBack", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1.0.0"].path = "/pkg/tool";
    db["tool"].versions["2.0.0"].path = "/pkg/tool";
    xlings::xvm::Workspace workspace{{"tool", "2.0.0"}};
    xlings::xvm::WorkspaceInstalled installed{{"tool", {"1.0.0", "2.0.0"}}};
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "tool", .version = "2.0.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    // A target with no group is a group of one, so it can always fall back.
    expect(eq(workspace.at("tool"), "1.0.0"));
}};

UTest XvmRemovalBatchTest__RawEmptyOperationNeverMeansAllVersions{"XvmRemovalBatchTest.RawEmptyOperationNeverMeansAllVersions", [] {
    xlings::xvm::VersionDB db;
    db["sibling"].versions["repo-a:1.0.0"].path = "/pkg/a";
    db["sibling"].versions["repo-b:1.0.0"].path = "/pkg/b";
    xlings::xvm::Workspace workspace{
        {"sibling", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"sibling", {"repo-a:1.0.0", "repo-b:1.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "sibling",
            .version = "",
        },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AmbiguousVersion));
    expect(eq(result.error().target, "sibling"));
    expect(static_cast<bool>(result.error().version.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));

    // With exactly ONE record there is no "all versions" for the empty
    // operation to mean, and refusing it made the ordinary uninstall idiom
    // (`xvm.remove("fd")`) fail on the very state it exists for (#578). The
    // sole record is the answer; two records above are still ambiguous.
    db["sibling"].versions.erase("repo-b:1.0.0");
    workspace = {{"sibling", "repo-a:1.0.0"}};
    installed = {{"sibling", {"repo-a:1.0.0"}}};

    result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.contains("sibling")
                 && db["sibling"].versions.contains("repo-a:1.0.0")))
        << "the sole record is what a versionless removal removes";
}};

UTest XvmRemovalBatchTest__LegacySnapshotRemovesTransformedNamespacedMembersExactly{"XvmRemovalBatchTest.LegacySnapshotRemovesTransformedNamespacedMembersExactly", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain-15",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain-15",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::add_version(
        db, "toolchain", "14.2.0", "/pkg/toolchain-14",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-14.2.0", "/pkg/toolchain-14",
        "program", "cc-14", "cc", "repo-a",
        "toolchain@14.2.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {
            "toolchain",
            {"repo-a:14.2.0", "repo-a:15.1.0"},
        },
        {
            "cc",
            {"repo-a:gcc-14.2.0", "repo-a:gcc-15.1.0"},
        },
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "toolchain",
            .version = "",
        },
    };

    auto context = xlings::xvm::snapshot_removal_context(
        db, "toolchain", "repo-a:15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(fatal(static_cast<bool>(context->hasSelection)));
    expect(static_cast<bool>(context->provider.empty()));

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "toolchain"));
    expect(eq(result->removed[0].version, "repo-a:15.1.0"));
    expect(eq(result->removed[1].target, "cc"));
    expect(eq(result->removed[1].version, "repo-a:gcc-15.1.0"));

    expect(fatal(static_cast<bool>(db.contains("toolchain"))));
    expect(eq(db.at("toolchain").versions.size(), 1u));
    expect(static_cast<bool>(db.at("toolchain").versions.contains("repo-a:14.2.0")));
    expect(fatal(static_cast<bool>(db.at("toolchain").bindings.contains("cc"))));
    expect(eq(db.at("toolchain").bindings.at("cc").size(), 1u));
    expect(eq(db.at("toolchain").bindings.at("cc").at("repo-a:14.2.0"), "repo-a:gcc-14.2.0"));

    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(eq(db.at("cc").versions.size(), 1u));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-a:gcc-14.2.0")));
    expect(fatal(static_cast<bool>(db.at("cc").bindings.contains("toolchain"))));
    expect(eq(db.at("cc").bindings.at("toolchain").size(), 1u));
    expect(eq(db.at("cc").bindings.at("toolchain").at(
            "repo-a:gcc-14.2.0"), "repo-a:14.2.0"));

    expect(eq(workspace.at("toolchain"), "repo-a:14.2.0"));
    expect(eq(workspace.at("cc"), "repo-a:gcc-14.2.0"));
    expect(eq(installed.at("toolchain"), (std::vector<std::string>{"repo-a:14.2.0"})));
    expect(eq(installed.at("cc"), (std::vector<std::string>{"repo-a:gcc-14.2.0"})));
}};

UTest XvmRemovalBatchTest__ProviderRootOperationRemovesWholeOwnedReleaseOnly{"XvmRemovalBatchTest.ProviderRootOperationRemovesWholeOwnedReleaseOnly", [] {
    xlings::xvm::VersionDB db;
    auto addRelease = [&](const std::string& release,
                          const std::string& rootVersion,
                          const std::string& memberVersion) {
        const auto group = make_binding_group_ref(
            "repo-a:toolchain", release, "compiler",
            "toolchain", rootVersion);
        auto& root = add_provider_group_member(
            db, "toolchain", rootVersion, group, "group");
        root.bindingMembers = {
            {"cc", memberVersion},
            {"toolchain", rootVersion},
        };
        add_provider_group_member(
            db, "cc", memberVersion, group,
            "program", "cc-a", "cc");
    };
    addRelease("1.0.0", "repo-a:1.0.0", "repo-a:gcc-1.0.0");
    addRelease("2.0.0", "repo-a:2.0.0", "repo-a:gcc-2.0.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:1.0.0"},
        {"cc", "repo-a:gcc-1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:1.0.0", "repo-a:2.0.0"}},
        {"cc", {"repo-a:gcc-1.0.0", "repo-a:gcc-2.0.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "toolchain",
        },
    };
    auto context = xlings::xvm::snapshot_removal_context(
        db, "toolchain", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(eq(result->removed.size(), 2u));
    expect(!static_cast<bool>(db.at("toolchain").versions.contains("repo-a:1.0.0")));
    expect(static_cast<bool>(db.at("toolchain").versions.contains("repo-a:2.0.0")));
    expect(!static_cast<bool>(db.at("cc").versions.contains("repo-a:gcc-1.0.0")));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-a:gcc-2.0.0")));
    expect(eq(workspace.at("toolchain"), "repo-a:2.0.0"));
    expect(eq(workspace.at("cc"), "repo-a:gcc-2.0.0"));
}};

UTest XvmRemovalBatchTest__RemoveAllDeletesOnlyExecutingProviderAcrossReleases{"XvmRemovalBatchTest.RemoveAllDeletesOnlyExecutingProviderAcrossReleases", [] {
    xlings::xvm::VersionDB db;
    auto& providerA1 = db["cc"].versions["repo-a:1.0.0"];
    providerA1.path = "/pkg/a/1";
    providerA1.kind = "program";
    providerA1.bindingGroup = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "cc-a-1",
        "root-a-1", "repo-a:1.0.0");
    auto& providerA2 = db["cc"].versions["repo-a:2.0.0"];
    providerA2.path = "/pkg/a/2";
    providerA2.kind = "program";
    providerA2.bindingGroup = make_binding_group_ref(
        "repo-a:provider", "2.0.0", "cc-a-2",
        "root-a-2", "repo-a:2.0.0");
    auto& providerB = db["cc"].versions["repo-b:9.0.0"];
    providerB.path = "/pkg/b/9";
    providerB.kind = "program";
    // Self-rooted, with a manifest. This entry is the one the workspace is
    // expected to fall back to, and reactivation now requires the candidate's
    // group to actually resolve -- a group whose root is not registered is
    // exactly the dangling state that used to get written into the active
    // workspace. The other entries stay minimal: they are only ever removal
    // subjects here, never fallback candidates.
    providerB.bindingGroup = make_binding_group_ref(
        "repo-b:provider", "9.0.0", "cc-b-9",
        "cc", "repo-b:9.0.0");
    providerB.bindingMembers = {{"cc", "repo-b:9.0.0"}};
    providerB.bindingMembersDeclared = true;
    db["cc"].versions["legacy:0.9.0"].path = "/pkg/legacy";

    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:2.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {
            "cc",
            {
                "legacy:0.9.0",
                "repo-b:9.0.0",
                "repo-a:1.0.0",
                "repo-a:2.0.0",
            },
        },
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove_all",
            .name = "cc",
            .version = "",
        },
    };
    const xlings::xvm::RemovalContext context{
        .provider = "repo-a:provider",
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:1.0.0"));
    expect(eq(result->removed[1].target, "cc"));
    expect(eq(result->removed[1].version, "repo-a:2.0.0"));

    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(eq(db.at("cc").versions.size(), 2u));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-b:9.0.0")));
    expect(static_cast<bool>(db.at("cc").versions.contains("legacy:0.9.0")));
    expect(eq(workspace.at("cc"), "repo-b:9.0.0"));
    expect(eq(installed.at("cc"), (std::vector<std::string>{
            "legacy:0.9.0",
            "repo-b:9.0.0",
        })));
}};

UTest XvmRemovalBatchTest__RemoveAllRejectsMissingProviderContext{"XvmRemovalBatchTest.RemoveAllRejectsMissingProviderContext", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["cc"].versions["repo-a:1.0.0"];
    data.path = "/pkg/a/1";
    data.kind = "program";
    data.bindingGroup = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "cc-a",
        "root-a", "repo-a:1.0.0");
    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-a:1.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove_all",
            .name = "cc",
            .version = "",
        },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::ProviderRequired));
    expect(eq(result.error().target, "cc"));
    expect(static_cast<bool>(result.error().version.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XvmRemovalBatchTest__RemoveAllRejectsNoOwnedMatchingVersion{"XvmRemovalBatchTest.RemoveAllRejectsNoOwnedMatchingVersion", [] {
    xlings::xvm::VersionDB db;
    auto& providerB = db["cc"].versions["repo-b:9.0.0"];
    providerB.path = "/pkg/b/9";
    providerB.kind = "program";
    providerB.bindingGroup = make_binding_group_ref(
        "repo-b:provider", "9.0.0", "cc-b",
        "root-b", "repo-b:9.0.0");
    db["cc"].versions["legacy:0.9.0"].path = "/pkg/legacy";
    xlings::xvm::Workspace workspace{
        {"cc", "repo-b:9.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"legacy:0.9.0", "repo-b:9.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove_all",
            .name = "cc",
            .version = "",
        },
    };
    const xlings::xvm::RemovalContext context{
        .provider = "repo-a:provider",
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, context);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::ProviderVersionNotFound));
    expect(eq(result.error().target, "cc"));
    expect(static_cast<bool>(result.error().version.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XvmRemovalBatchTest__ProviderSnapshotRejectsRecipeVersionOutsideOwnedSelection{"XvmRemovalBatchTest.ProviderSnapshotRejectsRecipeVersionOutsideOwnedSelection", [] {
    xlings::xvm::VersionDB db;
    const auto groupA = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "group-a",
        "root-a", "repo-a:1.0.0");
    auto& rootA = add_provider_group_member(
        db, "root-a", "repo-a:1.0.0", groupA, "group");
    rootA.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
        {"root-a", "repo-a:1.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:1.0.0", groupA,
        "program", "cc-a", "cc");

    const auto groupB = make_binding_group_ref(
        "repo-b:provider", "2.0.0", "group-b",
        "root-b", "repo-b:2.0.0");
    auto& rootB = add_provider_group_member(
        db, "root-b", "repo-b:2.0.0", groupB, "group");
    rootB.bindingMembers = {
        {"cc", "repo-b:2.0.0"},
        {"root-b", "repo-b:2.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-b:2.0.0", groupB,
        "program", "cc-b", "cc");

    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-a:1.0.0", "repo-b:2.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "cc",
            .version = "repo-b:2.0.0",
        },
    };
    auto context = xlings::xvm::snapshot_removal_context(
        db, "root-a", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->provider, "repo-a:provider"));

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::VersionMismatch));
    expect(eq(result.error().target, "cc"));
    expect(eq(result.error().version, "repo-b:2.0.0"));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XvmRemovalBatchTest__ProviderSnapshotIncludesEveryGroupOwnedByTheRelease{"XvmRemovalBatchTest.ProviderSnapshotIncludesEveryGroupOwnedByTheRelease", [] {
    xlings::xvm::VersionDB db;
    const auto compilerGroup = make_binding_group_ref(
        "repo-a:toolchain", "1.0.0", "compiler",
        "compiler-root", "repo-a:1.0.0");
    auto& compilerRoot = add_provider_group_member(
        db, "compiler-root", "repo-a:1.0.0",
        compilerGroup, "group");
    compilerRoot.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
        {"compiler-root", "repo-a:1.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:1.0.0",
        compilerGroup, "program", "cc-a", "cc");

    const auto toolsGroup = make_binding_group_ref(
        "repo-a:toolchain", "1.0.0", "tools",
        "tools-root", "repo-a:tools-1.0.0");
    auto& toolsRoot = add_provider_group_member(
        db, "tools-root", "repo-a:tools-1.0.0",
        toolsGroup, "group");
    toolsRoot.bindingMembers = {
        {"ar", "repo-a:tools-1.0.0"},
        {"tools-root", "repo-a:tools-1.0.0"},
    };
    add_provider_group_member(
        db, "ar", "repo-a:tools-1.0.0",
        toolsGroup, "program", "ar-a", "ar");

    auto context = xlings::xvm::snapshot_removal_context(
        db, "cc", "repo-a:1.0.0");

    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->provider, "repo-a:toolchain"));
    expect(eq(context->members, (std::map<std::string, std::string>{
            {"ar", "repo-a:tools-1.0.0"},
            {"cc", "repo-a:1.0.0"},
            {"compiler-root", "repo-a:1.0.0"},
            {"tools-root", "repo-a:tools-1.0.0"},
        })));
}};

UTest XimXvmRegistrationAdapterTest__RootAfterChildProducesOneExactProviderGroup{"XimXvmRegistrationAdapterTest.RootAfterChildProducesOneExactProviderGroup", [] {
    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "15.1.0";
    provider.namespaceName = "repo-a";
    provider.canonicalName = "repo-a:toolchain";
    provider.storeRoot = "/store";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "cc",
            .version = "gcc-15.1.0",
            .bindir = "/payload/bin",
            .type = "program",
            .filename = "cc-real",
            .binding = "toolchain@15.1.0",
        },
        {
            .op = "add",
            .name = "toolchain",
            .version = "15.1.0",
            .type = "group",
        },
    };

    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo-a", "/data", false);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(eq(plan->batch.provider, "repo-a:toolchain"));
    expect(eq(plan->batch.providerVersion, "15.1.0"));
    expect(fatal(eq(plan->batch.nodes.size(), 2u)));
    expect(eq(plan->batch.nodes[0].target, "cc"));
    expect(eq(plan->batch.nodes[0].version, "repo-a:gcc-15.1.0"));
    expect(fatal(static_cast<bool>(plan->batch.nodes[0].binding.has_value())));
    expect(eq(plan->batch.nodes[0].binding->rootTarget, "toolchain"));
    expect(eq(plan->batch.nodes[0].binding->rootVersion, "repo-a:15.1.0"));
    expect(eq(plan->batch.nodes[1].target, "toolchain"));
    expect(eq(plan->batch.nodes[1].version, "repo-a:15.1.0"));

    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& root =
        db.at("toolchain").versions.at("repo-a:15.1.0");
    const auto& child =
        db.at("cc").versions.at("repo-a:gcc-15.1.0");
    expect(fatal(static_cast<bool>(root.bindingGroup.has_value())));
    expect(fatal(static_cast<bool>(child.bindingGroup.has_value())));
    expect(eq(root.bindingGroup->provider, "repo-a:toolchain"));
    expect(eq(root.bindingGroup->providerVersion, "15.1.0"));
    expect(eq(root.bindingGroup->group, "toolchain"));
    expect(eq(child.bindingGroup->provider, root.bindingGroup->provider));
    expect(eq(child.bindingGroup->providerVersion, root.bindingGroup->providerVersion));
    expect(eq(child.bindingGroup->group, root.bindingGroup->group));
    expect(eq(child.bindingGroup->rootTarget, root.bindingGroup->rootTarget));
    expect(eq(child.bindingGroup->rootVersion, root.bindingGroup->rootVersion));
    expect(eq(root.bindingMembers, (std::map<std::string, std::string>{
            {"cc", "repo-a:gcc-15.1.0"},
            {"toolchain", "repo-a:15.1.0"},
        })));
    expect(eq(installed.at("cc"), (std::vector<std::string>{"repo-a:gcc-15.1.0"})));
    expect(eq(installed.at("toolchain"), (std::vector<std::string>{"repo-a:15.1.0"})));
}};

UTest XimXvmRegistrationAdapterTest__NormalizesVersionNamespaceExactlyOnceAndRejectsConflicts{"XimXvmRegistrationAdapterTest.NormalizesVersionNamespaceExactlyOnceAndRejectsConflicts", [] {
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo-a";
    const auto makeAdd = [](std::string version) {
        return std::vector<mcpplibs::xpkg::XvmOp>{
            {
                .op = "add",
                .name = "tool",
                .version = std::move(version),
            },
        };
    };

    auto matching = xlings::xim::normalize_xpkg_registration_plan(
        provider, makeAdd("repo-a:tool-1.0.0"),
        "repo-a", "/data", false);
    expect(fatal(static_cast<bool>(matching.has_value()))) << matching.error().message;
    expect(fatal(eq(matching->batch.nodes.size(), 1u)));
    expect(eq(matching->batch.nodes[0].version, "repo-a:tool-1.0.0"));

    struct InvalidCase {
        std::string expectedNamespace;
        std::string version;
    };
    const std::array<InvalidCase, 3> invalidCases{
        InvalidCase{"repo-a", "repo-b:tool-1.0.0"},
        InvalidCase{"", "repo-a:tool-1.0.0"},
        InvalidCase{"repo-a", "repo-a:repo-a:tool-1.0.0"},
    };
    for (const auto& testCase : invalidCases) {
        mcpplibs::mtest::test(std::format("{}", testCase.version)) = [&] {
        auto result = xlings::xim::normalize_xpkg_registration_plan(
            provider, makeAdd(testCase.version),
            testCase.expectedNamespace, "/data", false);

        expect(fatal(!static_cast<bool>(result.has_value())));
        expect(eq(result.error().kind, xlings::xim::XpkgRegistrationErrorKind::InvalidVersion));
        expect(eq(result.error().operationIndex, 0u));
        expect(eq(result.error().target, "tool"));
        expect(eq(result.error().version, testCase.version));
        expect(!static_cast<bool>(result.error().message.empty()));
    };
    }
}};

UTest XimXvmRegistrationAdapterTest__RejectsMalformedLegacyBindingBeforeRegistration{"XimXvmRegistrationAdapterTest.RejectsMalformedLegacyBindingBeforeRegistration", [] {
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo-a";
    const std::array<std::string, 4> invalidBindings{
        "root",
        "@1.0.0",
        "root@",
        "root@1.0.0@extra",
    };

    for (const auto& binding : invalidBindings) {
        mcpplibs::mtest::test(std::format("{}", binding)) = [&] {
        const std::vector<mcpplibs::xpkg::XvmOp> operations{
            {
                .op = "add",
                .name = "child",
                .binding = binding,
            },
        };
        auto result = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo-a", "/data", false);

        expect(fatal(!static_cast<bool>(result.has_value())));
        expect(eq(result.error().kind, xlings::xim::XpkgRegistrationErrorKind::InvalidBinding));
        expect(eq(result.error().operationIndex, 0u));
        expect(eq(result.error().target, "child"));
        expect(eq(result.error().version, binding));
        expect(!static_cast<bool>(result.error().message.empty()));
    };
    }
}};

UTest XimXvmRegistrationAdapterTest__DeduplicatesEqualEnvironmentAndRejectsConflictingDuplicate{"XimXvmRegistrationAdapterTest.DeduplicatesEqualEnvironmentAndRejectsConflictingDuplicate", [] {
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> equalOperations{
        {
            .op = "add",
            .name = "tool",
            .envs = {
                {"MODE", "release"},
                {"MODE", "release"},
            },
        },
    };
    auto equal = xlings::xim::normalize_xpkg_registration_plan(
        provider, equalOperations, "", "/data", false);

    expect(fatal(static_cast<bool>(equal.has_value()))) << equal.error().message;
    expect(fatal(eq(equal->batch.nodes.size(), 1u)));
    expect(eq(equal->batch.nodes[0].envs, (std::map<std::string, std::string>{
            {"MODE", "release"},
        })));

    const std::vector<mcpplibs::xpkg::XvmOp> conflictOperations{
        {
            .op = "add",
            .name = "tool",
            .envs = {
                {"MODE", "release"},
                {"MODE", "debug"},
            },
        },
    };
    auto conflict = xlings::xim::normalize_xpkg_registration_plan(
        provider, conflictOperations, "", "/data", false);

    expect(fatal(!static_cast<bool>(conflict.has_value())));
    expect(eq(conflict.error().kind, xlings::xim::XpkgRegistrationErrorKind::ConflictingEnvironment));
    expect(eq(conflict.error().operationIndex, 0u));
    expect(eq(conflict.error().target, "tool"));
    expect(eq(conflict.error().version, "MODE"));
    expect(!static_cast<bool>(conflict.error().message.empty()));
}};

UTest XimXvmRegistrationAdapterTest__CanonicalProviderAndVersionPayloadDriveDeferredEffects{"XimXvmRegistrationAdapterTest.CanonicalProviderAndVersionPayloadDriveDeferredEffects", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-name";
    provider.version = "2.0.0";
    provider.namespaceName = "repo-a";
    provider.canonicalName = "canonical:provider";
    provider.storeRoot = "/store";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "cc",
            .alias = "--driver",
            .envs = {
                {"CC_MODE", "strict"},
            },
        },
        {
            .op = "add",
            .name = "compiler-runtime",
            .version = "runtime-2.0.0",
            .bindir = "/payload/lib",
            .type = "lib",
            .filename = "libcompiler.so.2",
        },
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
    };

    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo-a", "/data", true);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(eq(plan->batch.provider, "canonical:provider"));
    expect(eq(plan->batch.providerVersion, "2.0.0"));
    expect(static_cast<bool>(plan->batch.useAfterInstall));
    expect(fatal(eq(plan->batch.nodes.size(), 3u)));

    const auto& program = plan->batch.nodes[0];
    expect(eq(program.target, "cc"));
    expect(eq(program.version, "repo-a:2.0.0"));
    // Built as a filesystem path, so compare as one: on Windows the
    // separators are backslashes and a POSIX literal never matches.
    expect(eq(program.path, (std::filesystem::path("/store") / "repo-a-x-recipe-name" / "2.0.0")
            .string()));
    expect(eq(program.kind, "program"));
    expect(eq(program.sourceName, "cc"));
    expect(eq(program.destinationName, "cc"));
    expect(eq(program.alias, (std::vector<std::string>{"--driver"})));
    expect(eq(program.envs, (std::map<std::string, std::string>{
            {"CC_MODE", "strict"},
        })));

    const auto& library = plan->batch.nodes[1];
    expect(eq(library.target, "compiler-runtime"));
    expect(eq(library.version, "repo-a:runtime-2.0.0"));
    expect(eq(library.path, "/payload/lib"));
    expect(eq(library.kind, "lib"));
    expect(eq(library.sourceName, "libcompiler.so.2"));
    expect(eq(library.destinationName, "libcompiler.so.2"));

    const auto& group = plan->batch.nodes[2];
    expect(eq(group.target, "toolchain"));
    expect(eq(group.version, "repo-a:2.0.0"));
    expect(eq(group.kind, "group"));
    expect(static_cast<bool>(group.sourceName.empty()));
    expect(static_cast<bool>(group.destinationName.empty()));

    expect(fatal(eq(plan->effects.size(), 2u)));
    expect(eq(plan->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::ProgramShim));
    expect(eq(plan->effects[0].target, "cc"));
    expect(eq(plan->effects[0].version, "repo-a:2.0.0"));
    expect(eq(plan->effects[1].kind, xlings::xim::XpkgFilesystemEffectKind::Library));
    expect(eq(plan->effects[1].target, "compiler-runtime"));
    expect(eq(plan->effects[1].version, "repo-a:runtime-2.0.0"));
}};

UTest XimXvmRegistrationAdapterTest__UngroupedHeaderRoutesToOnlyRootWithoutPhantomProviderTarget{"XimXvmRegistrationAdapterTest.UngroupedHeaderRoutesToOnlyRootWithoutPhantomProviderTarget", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo-a";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
        {
            .op = "headers",
            .includedir = "/payload/include",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo-a", "/data", false);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(fatal(eq(plan->batch.headers.size(), 1u)));
    expect(eq(plan->batch.headers[0].sourceDir, "/payload/include"));
    expect(static_cast<bool>(plan->batch.headers[0].destinationPrefix.empty()));
    expect(static_cast<bool>(plan->batch.headers[0].group.empty()));
    expect(fatal(eq(plan->effects.size(), 1u)));
    expect(eq(plan->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::InstallHeaders));
    expect(eq(plan->effects[0].sourceDir, "/payload/include"));

    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(static_cast<bool>(db.contains("toolchain"))));
    expect(!static_cast<bool>(db.contains("recipe-provider")));
    const auto& root =
        db.at("toolchain").versions.at("repo-a:1.0.0");
    expect(fatal(eq(root.bindingHeaders.size(), 1u)));
    expect(eq(root.bindingHeaders[0].sourceDir, "/payload/include"));
    expect(static_cast<bool>(root.bindingHeaders[0].destinationPrefix.empty()));
}};

// The shape this actually unblocks: a package that registers a program and a
// library under no binding, then declares headers. Both nodes become
// singleton groups, so before the primaryTarget tie-break this recipe failed
// to install outright. Goes through the normalizer, so it also covers the
// wiring -- that the batch carries the package's own name as the hint.
UTest XimXvmRegistrationAdapterTest__UngroupedHeaderRoutesToThePackagesOwnTarget{"XimXvmRegistrationAdapterTest.UngroupedHeaderRoutesToThePackagesOwnTarget", [] {
    xlings::xim::PlanNode provider;
    provider.name = "openssl";
    provider.version = "3.1.5";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {.op = "add", .name = "openssl"},
        {.op = "add", .name = "libssl", .type = "lib", .filename = "libssl.so"},
        {.op = "headers", .includedir = "/payload/include"},
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(eq(plan->batch.primaryTarget, "openssl"));

    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& owner = db.at("openssl").versions.at("3.1.5");
    expect(fatal(eq(owner.bindingHeaders.size(), 1u)));
    expect(eq(owner.bindingHeaders[0].sourceDir, "/payload/include"));
    expect(static_cast<bool>(db.at("libssl").versions.at("3.1.5").bindingHeaders.empty()));
}};

UTest XimXvmRegistrationAdapterTest__UngroupedHeaderRejectsMultipleGroupsWithoutMutation{"XimXvmRegistrationAdapterTest.UngroupedHeaderRejectsMultipleGroupsWithoutMutation", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-provider";
    provider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "compiler",
            .type = "group",
        },
        {
            .op = "add",
            .name = "tools",
            .version = "tools-1.0.0",
            .type = "group",
        },
        {
            .op = "headers",
            .includedir = "/payload/include",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "", "/data", false);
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
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

UTest XimXvmRegistrationAdapterTest__RemoveHeadersProducesOnlyADeferredCompatibilityEffect{"XimXvmRegistrationAdapterTest.RemoveHeadersProducesOnlyADeferredCompatibilityEffect", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-provider";
    provider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove_headers",
            .includedir = "/payload/include",
        },
    };

    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "", "/data", false);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(static_cast<bool>(plan->batch.nodes.empty()));
    expect(static_cast<bool>(plan->batch.headers.empty()));
    expect(fatal(eq(plan->effects.size(), 1u)));
    expect(eq(plan->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::RemoveHeaders));
    expect(eq(plan->effects[0].sourceDir, "/payload/include"));
}};

UTest XimXvmMetadataBatchTest__LateRegistrationConflictPreservesCallerStateAndArtifact{"XimXvmMetadataBatchTest.LateRegistrationConflictPreservesCallerStateAndArtifact", [] {
    xlings::xvm::VersionDB db;
    auto& oldVersion = db["old-tool"].versions["repo:old-1.0.0"];
    oldVersion.path = "/old/tool";
    oldVersion.kind = "program";
    oldVersion.sourceName = "old-tool";
    oldVersion.destinationName = "old-tool";

    auto& conflict = db["new-tool"].versions["repo:new-1.0.0"];
    conflict.path = "/other/tool";
    conflict.kind = "program";
    conflict.sourceName = "other-tool";
    conflict.destinationName = "new-tool";
    conflict.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "other:provider",
        .providerVersion = "1.0.0",
        .group = "new-tool",
        .rootTarget = "new-tool",
        .rootVersion = "repo:new-1.0.0",
    };
    conflict.bindingMembers = {
        {"new-tool", "repo:new-1.0.0"},
    };
    conflict.bindingMembersDeclared = true;

    xlings::xvm::Workspace workspace{
        {"old-tool", "repo:old-1.0.0"},
        {"new-tool", "repo:new-1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"old-tool", {"repo:old-1.0.0"}},
        {"new-tool", {"repo:new-1.0.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = "old-tool",
            .version = "repo:old-1.0.0",
        },
        {
            .op = "add",
            .name = "new-tool",
            .version = "repo:new-1.0.0",
            .bindir = "/new/tool",
        },
    };
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:provider";
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        provider.canonicalName, provider.version);
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const auto artifactDir =
        std::filesystem::temp_directory_path()
        / std::format(
            "xlings-xvm-metadata-batch-sentinel-{}",
            std::chrono::steady_clock::now()
                .time_since_epoch()
                .count());
    std::filesystem::create_directories(artifactDir);
    const auto artifact = artifactDir / "keep";
    {
        std::ofstream output(artifact);
        output << "unchanged";
    }

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations, *context, *plan);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(fatal(static_cast<bool>(std::holds_alternative<xlings::xvm::RegistrationError>(
        result.error()))));
    expect(eq(std::get<xlings::xvm::RegistrationError>(result.error()).kind, xlings::xvm::RegistrationErrorKind::OwnershipConflict));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
    expect(fatal(static_cast<bool>(std::filesystem::exists(artifact))));
    std::ifstream input(artifact);
    std::string artifactContents;
    input >> artifactContents;
    expect(eq(artifactContents, "unchanged"));
    // Non-throwing: Windows refuses to delete a file that is still open,
    // and a cleanup failure here says nothing about what was tested.
    std::error_code cleanupEc;
    std::filesystem::remove_all(artifactDir, cleanupEc);
}};
