// tests/unit/test_xvm_bindings_2.cpp — the version database and the binding tree (part 2 of 6):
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

UTest XvmRegistrationErrorTest__RejectsInvalidNodePayloadAtIndexedPathWithoutMutation{"XvmRegistrationErrorTest.RejectsInvalidNodePayloadAtIndexedPathWithoutMutation", [] {
    struct Case {
        xlings::xvm::RegistrationNode node;
        std::string path;
    };

    auto unsupported =
        make_registration_node("archive", "repo:archive", "archive");
    auto emptyProgramSource =
        make_registration_node("program", "repo:program", "program");
    emptyProgramSource.sourceName.clear();
    auto emptyProgramDestination =
        make_registration_node("program", "repo:program", "program");
    emptyProgramDestination.destinationName.clear();
    auto emptyLibrarySource =
        make_registration_node("library", "repo:library", "lib");
    emptyLibrarySource.sourceName.clear();
    auto emptyLibraryDestination =
        make_registration_node("library", "repo:library", "lib");
    emptyLibraryDestination.destinationName.clear();

    const std::vector<Case> cases{
        {
            std::move(unsupported),
            "/nodes/0/kind",
        },
        {
            std::move(emptyProgramSource),
            "/nodes/0/sourceName",
        },
        {
            std::move(emptyProgramDestination),
            "/nodes/0/destinationName",
        },
        {
            std::move(emptyLibrarySource),
            "/nodes/0/sourceName",
        },
        {
            std::move(emptyLibraryDestination),
            "/nodes/0/destinationName",
        },
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        db["sentinel"].versions["0"].path = "/sentinel";
        xlings::xvm::Workspace workspace{{"sentinel", "0"}};
        xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
        const auto dbBefore = xlings::xvm::versions_to_json(db);
        const auto workspaceBefore = workspace;
        const auto installedBefore = installed;

        auto result = xlings::xvm::apply_registration_batch(
            db, workspace, installed,
            make_registration_batch({testCase.node}));

        expect_registration_error(
            result,
            xlings::xvm::RegistrationErrorKind::InvalidNodePayload,
            testCase.path, testCase.node.target, testCase.node.version);
        expect_registration_state_unchanged(
            db, workspace, installed,
            dbBefore, workspaceBefore, installedBefore);
    };
    }
}};

UTest XvmRegistrationOwnershipTest__RejectsPersistedGroupLabelWithDifferentRootWithoutMutation{"XvmRegistrationOwnershipTest.RejectsPersistedGroupLabelWithDifferentRootWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef existingGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "old-root",
        .rootVersion = "repo:old-root",
    };
    auto& oldRoot = db["old-root"].versions["repo:old-root"];
    oldRoot.path = "/pkg/provider/old";
    oldRoot.kind = "group";
    oldRoot.bindingGroup = existingGroup;
    oldRoot.bindingMembers = {
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;

    auto newRoot =
        make_registration_node("new-root", "repo:new-root", "group");
    auto newTool =
        make_registration_node("new-tool", "repo:new-tool");
    newTool.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({newRoot, newTool}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::GroupConflict,
        "/nodes/1/binding/group", "new-tool", "repo:new-tool");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__RejectsPersistedGroupLabelWithDuplicateRootsWithoutMutation{"XvmRegistrationOwnershipTest.RejectsPersistedGroupLabelWithDuplicateRootsWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef oldGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "old-root",
        .rootVersion = "repo:old-root",
    };
    auto& oldRoot = db["old-root"].versions["repo:old-root"];
    oldRoot.path = "/pkg/provider/old";
    oldRoot.kind = "group";
    oldRoot.bindingGroup = oldGroup;
    oldRoot.bindingMembers = {
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;

    const xlings::xvm::BindingGroupRef otherGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "other-root",
        .rootVersion = "repo:other-root",
    };
    auto& otherRoot = db["other-root"].versions["repo:other-root"];
    otherRoot.path = "/pkg/provider/other";
    otherRoot.kind = "group";
    otherRoot.bindingGroup = otherGroup;
    otherRoot.bindingMembers = {
        {"other-root", "repo:other-root"},
    };
    otherRoot.bindingMembersDeclared = true;

    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("fresh", "repo:fresh"),
        }));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::GroupConflict,
        "/bindingGroups/shared", "other-root", "repo:other-root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__MissingPersistedRootStillRequiresEveryOwnedMemberWithoutMutation{"XvmRegistrationOwnershipTest.MissingPersistedRootStillRequiresEveryOwnedMemberWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef existingGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "root",
        .rootVersion = "repo:root",
    };
    auto& oldMember = db["old-member"].versions["repo:old-member"];
    oldMember.path = "/pkg/provider/old";
    oldMember.kind = "program";
    oldMember.sourceName = "old-member";
    oldMember.destinationName = "old-member";
    oldMember.bindingGroup = existingGroup;

    auto root = make_registration_node("root", "repo:root", "group");
    auto newMember =
        make_registration_node("new-member", "repo:new-member");
    newMember.binding =
        make_registration_binding("root", "repo:root", "shared");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root, newMember}));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteOwnedGroup,
        "/nodes/1/binding/group",
        "old-member", "repo:old-member");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__MissingPersistedRootRejectsDifferentIncomingGroupWithoutMutation{"XvmRegistrationOwnershipTest.MissingPersistedRootRejectsDifferentIncomingGroupWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const auto oldGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "old-group",
        "shared-root", "repo:root");
    add_provider_group_member(
        db, "old-member", "repo:old-member", oldGroup,
        "program", "old-member", "old-member");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto root =
        make_registration_node("shared-root", "repo:root", "group");
    auto newMember =
        make_registration_node("new-member", "repo:new-member");
    newMember.binding = make_registration_binding(
        "shared-root", "repo:root", "new-group");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root, newMember}));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/bindingGroups/old-group", "shared-root", "repo:root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__RejectsPersistedTwoLabelsForOneRootWithoutMutation{"XvmRegistrationOwnershipTest.RejectsPersistedTwoLabelsForOneRootWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const auto alphaGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "alpha",
        "shared-root", "repo:root");
    auto& root = add_provider_group_member(
        db, "shared-root", "repo:root", alphaGroup, "group");
    root.bindingMembers = {
        {"shared-root", "repo:root"},
    };
    root.bindingMembersDeclared = true;
    const auto betaGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "beta",
        "shared-root", "repo:root");
    add_provider_group_member(
        db, "beta-member", "repo:beta", betaGroup,
        "program", "beta-member", "beta-member");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("fresh", "repo:fresh"),
        }));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/bindingGroups/beta", "shared-root", "repo:root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__CompleteSameOwnerRootMigrationIsAtomicAndOrderIndependent{"XvmRegistrationOwnershipTest.CompleteSameOwnerRootMigrationIsAtomicAndOrderIndependent", [] {
    const auto oldGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "shared",
        "old-root", "repo:old-root");
    xlings::xvm::VersionDB initialDb;
    auto& oldRoot = add_provider_group_member(
        initialDb, "old-root", "repo:old-root", oldGroup, "group");
    oldRoot.bindingMembers = {
        {"old-a", "repo:old-a"},
        {"old-b", "repo:old-b"},
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;
    oldRoot.bindingHeaders = {
        {
            .sourceDir = "/pkg/old/include",
            .destinationPrefix = "old",
        },
    };
    oldRoot.bindingHeadersDeclared = true;
    add_provider_group_member(
        initialDb, "old-a", "repo:old-a", oldGroup,
        "program", "old-a", "old-a");
    add_provider_group_member(
        initialDb, "old-b", "repo:old-b", oldGroup,
        "program", "old-b", "old-b");
    initialDb["old-root"].bindings["old-a"]["repo:old-root"] =
        "repo:old-a";
    initialDb["old-a"].bindings["old-root"]["repo:old-a"] =
        "repo:old-root";
    initialDb["old-root"].bindings["old-b"]["repo:old-root"] =
        "repo:old-b";
    initialDb["old-b"].bindings["old-root"]["repo:old-b"] =
        "repo:old-root";
    const xlings::xvm::Workspace initialWorkspace{
        {"old-a", "repo:old-a"},
        {"old-b", "repo:old-b"},
        {"old-root", "repo:old-root"},
    };
    const xlings::xvm::WorkspaceInstalled initialInstalled{
        {"old-a", {"repo:old-a"}},
        {"old-b", {"repo:old-b"}},
        {"old-root", {"repo:old-root"}},
    };

    auto newRoot =
        make_registration_node("new-root", "repo:new-root", "group");
    auto migratedOldRoot =
        make_registration_node("old-root", "repo:old-root", "group");
    migratedOldRoot.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto migratedA =
        make_registration_node("old-a", "repo:old-a");
    migratedA.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto migratedB =
        make_registration_node("old-b", "repo:old-b");
    migratedB.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto forwardBatch = make_registration_batch({
        migratedA,
        newRoot,
        migratedOldRoot,
        migratedB,
    });
    auto reverseBatch = forwardBatch;
    std::ranges::reverse(reverseBatch.nodes);

    auto forwardDb = initialDb;
    auto forwardWorkspace = initialWorkspace;
    auto forwardInstalled = initialInstalled;
    auto forward = xlings::xvm::apply_registration_batch(
        forwardDb, forwardWorkspace, forwardInstalled, forwardBatch);
    auto reverseDb = initialDb;
    auto reverseWorkspace = initialWorkspace;
    auto reverseInstalled = initialInstalled;
    auto reverse = xlings::xvm::apply_registration_batch(
        reverseDb, reverseWorkspace, reverseInstalled, reverseBatch);

    expect(fatal(static_cast<bool>(forward.has_value()))) << forward.error().message;
    expect(fatal(static_cast<bool>(reverse.has_value()))) << reverse.error().message;
    expect(eq(xlings::xvm::versions_to_json(forwardDb), xlings::xvm::versions_to_json(reverseDb)));
    expect(eq(forwardWorkspace, reverseWorkspace));
    expect(eq(forwardInstalled, reverseInstalled));

    const std::map<std::string, std::string> expectedMembers{
        {"new-root", "repo:new-root"},
        {"old-a", "repo:old-a"},
        {"old-b", "repo:old-b"},
        {"old-root", "repo:old-root"},
    };
    const auto& migratedRoot =
        forwardDb.at("new-root").versions.at("repo:new-root");
    expect(eq(migratedRoot.bindingMembers, expectedMembers));
    expect(static_cast<bool>(migratedRoot.bindingHeaders.empty()));

    for (const auto& [target, version] : expectedMembers) {
        const auto& member = forwardDb.at(target).versions.at(version);
        expect(fatal(static_cast<bool>(member.bindingGroup.has_value())));
        expect(eq(member.bindingGroup->group, "shared"));
        expect(eq(member.bindingGroup->rootTarget, "new-root"));
        expect(eq(member.bindingGroup->rootVersion, "repo:new-root"));
    }
    std::size_t sharedRefCount = 0;
    std::set<std::pair<std::string, std::string>> sharedRoots;
    for (const auto& [_, info] : forwardDb) {
        for (const auto& versionEntry : info.versions) {
            const auto& data = versionEntry.second;
            if (!data.bindingGroup
                || data.bindingGroup->provider != "repo:provider"
                || data.bindingGroup->providerVersion != "1.0.0"
                || data.bindingGroup->group != "shared") {
                continue;
            }
            ++sharedRefCount;
            sharedRoots.emplace(
                data.bindingGroup->rootTarget,
                data.bindingGroup->rootVersion);
        }
    }
    expect(eq(sharedRefCount, expectedMembers.size()));
    expect(eq(sharedRoots, (std::set<std::pair<std::string, std::string>>{
            {"new-root", "repo:new-root"},
        })));

    const auto& migratedOldRootData =
        forwardDb.at("old-root").versions.at("repo:old-root");
    expect(static_cast<bool>(migratedOldRootData.bindingMembers.empty()));
    expect(!static_cast<bool>(migratedOldRootData.bindingMembersDeclared));
    expect(static_cast<bool>(migratedOldRootData.bindingHeaders.empty()));
    expect(!static_cast<bool>(migratedOldRootData.bindingHeadersDeclared));
    expect(!static_cast<bool>(forwardDb.at("old-root").bindings.contains("old-a")));
    expect(!static_cast<bool>(forwardDb.at("old-root").bindings.contains("old-b")));
    expect(!static_cast<bool>(forwardDb.at("old-a").bindings.contains("old-root")));
    expect(!static_cast<bool>(forwardDb.at("old-b").bindings.contains("old-root")));
    expect(eq(forwardDb.at("old-root")
            .bindings.at("new-root").at("repo:old-root"), "repo:new-root"));
}};

UTest XvmRegistrationOwnershipTest__RootMigrationRejectsOmittedManifestOnlyMemberWithoutMutation{"XvmRegistrationOwnershipTest.RootMigrationRejectsOmittedManifestOnlyMemberWithoutMutation", [] {
    const auto oldGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "shared",
        "old-root", "repo:old-root");
    xlings::xvm::VersionDB db;
    auto& oldRoot = add_provider_group_member(
        db, "old-root", "repo:old-root", oldGroup, "group");
    oldRoot.bindingMembers = {
        {"manifest-only", "repo:manifest-only"},
        {"old-member", "repo:old-member"},
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;
    add_provider_group_member(
        db, "old-member", "repo:old-member", oldGroup,
        "program", "old-member", "old-member");
    auto& manifestOnly =
        db["manifest-only"].versions["repo:manifest-only"];
    manifestOnly.path = "/pkg/provider/1.0.0";
    manifestOnly.kind = "program";
    manifestOnly.sourceName = "manifest-only";
    manifestOnly.destinationName = "manifest-only";

    auto newRoot =
        make_registration_node("new-root", "repo:new-root", "group");
    auto migratedOldRoot =
        make_registration_node("old-root", "repo:old-root", "group");
    migratedOldRoot.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto migratedMember =
        make_registration_node("old-member", "repo:old-member");
    migratedMember.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            migratedOldRoot,
            migratedMember,
            newRoot,
        }));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteOwnedGroup,
        "/nodes/0", "manifest-only", "repo:manifest-only");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__RejectsOtherProviderExactCollisionWithoutMutation{"XvmRegistrationOwnershipTest.RejectsOtherProviderExactCollisionWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    auto& existing = db["tool"].versions["repo:1.0.0"];
    existing.path = "/other/tool";
    existing.kind = "program";
    existing.sourceName = "other-tool";
    existing.destinationName = "tool";
    existing.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "other:provider",
        .providerVersion = "1.0.0",
        .group = "tool",
        .rootTarget = "tool",
        .rootVersion = "repo:1.0.0",
    };
    existing.bindingMembers = {{"tool", "repo:1.0.0"}};
    existing.bindingMembersDeclared = true;
    xlings::xvm::Workspace workspace{{"tool", "repo:1.0.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"tool", {"repo:1.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("tool", "repo:1.0.0"),
        }));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::OwnershipConflict,
        "/nodes/0", "tool", "repo:1.0.0");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__RejectsSameProviderDifferentReleaseCollisionWithoutMutation{"XvmRegistrationOwnershipTest.RejectsSameProviderDifferentReleaseCollisionWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    auto& existing = db["tool"].versions["repo:1.0.0"];
    existing.path = "/provider/old";
    existing.kind = "program";
    existing.sourceName = "old-tool";
    existing.destinationName = "tool";
    existing.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "repo:provider",
        .providerVersion = "0.9.0",
        .group = "tool",
        .rootTarget = "tool",
        .rootVersion = "repo:1.0.0",
    };
    existing.bindingMembers = {{"tool", "repo:1.0.0"}};
    existing.bindingMembersDeclared = true;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const auto dbBefore = xlings::xvm::versions_to_json(db);

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("tool", "repo:1.0.0"),
        }));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::OwnershipConflict,
        "/nodes/0", "tool", "repo:1.0.0");
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationOwnershipTest__SameOwnerReregistrationIsIdempotent{"XvmRegistrationOwnershipTest.SameOwnerReregistrationIsIdempotent", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto child = make_registration_node("tool", "repo:tool-1.0.0");
    child.sourceName = "tool-real";
    child.destinationName = "tool";
    child.alias = {"--driver-mode=gcc"};
    child.envs = {{"TOOLCHAIN_ROOT", "/pkg/provider/1.0.0"}};
    child.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    const auto batch = make_registration_batch({child, root});

    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    const auto dbAfterFirst = xlings::xvm::versions_to_json(db);
    const auto workspaceAfterFirst = workspace;
    const auto installedAfterFirst = installed;

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;
    expect(eq(xlings::xvm::versions_to_json(db), dbAfterFirst));
    expect(eq(workspace, workspaceAfterFirst));
    expect(eq(installed, installedAfterFirst));
    expect(eq(db.at("root").bindings.at("tool").size(), 1u));
    expect(eq(db.at("tool").bindings.at("root").size(), 1u));
}};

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

UTest XvmRegistrationOwnershipTest__AdoptsCompatibleCompleteLegacyGroup{"XvmRegistrationOwnershipTest.AdoptsCompatibleCompleteLegacyGroup", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, complete_legacy_adoption_batch());

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    auto selection = xlings::xvm::resolve_binding_selection(
        db, "tool", "repo:tool-1.0.0");
    expect(fatal(static_cast<bool>(selection.has_value()))) << selection.error().message;
    expect(eq(selection->members, (std::map<std::string, std::string>{
            {"legacy-root", "repo:1.0.0"},
            {"tool", "repo:tool-1.0.0"},
        })));
    expect(eq(db.at("tool")
            .versions.at("repo:tool-1.0.0")
            .bindingGroup->provider, "repo:provider"));
}};

UTest XvmRegistrationOwnershipTest__AdoptsOwnerlessLegacyGroupWithNormalizedVirtualPayload{"XvmRegistrationOwnershipTest.AdoptsOwnerlessLegacyGroupWithNormalizedVirtualPayload", [] {
    xlings::xvm::VersionDB db;
    auto& info = db["virtual"];
    info.type = "group";
    auto& legacy = info.versions["repo:virtual"];
    legacy.path = "/pkg/provider/1.0.0";
    legacy.kind = "group";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto group =
        make_registration_node("virtual", "repo:virtual", "group");
    group.sourceName = "ignored-payload";
    group.destinationName = "ignored-shim";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({group}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& adopted = db.at("virtual").versions.at("repo:virtual");
    expect(static_cast<bool>(adopted.sourceName.empty()));
    expect(static_cast<bool>(adopted.destinationName.empty()));
    expect(fatal(static_cast<bool>(adopted.bindingGroup.has_value())));
    expect(eq(adopted.bindingGroup->group, "virtual"));
}};

// An owner-less entry is one an OLD client wrote, before registrations
// recorded who owns them. Refusing to overwrite it protected a claim that
// does not exist: nobody owns it, so nobody can be asked to release it. The
// refusal's own hint said "uninstall it before reinstalling", and for exactly
// these entries `remove` keeps them (#443) -- so the two ends met and the
// user's only exit was hand-editing the state file (#422).
//
// Adopting the entry in place is that exit. Measured shape from a real home:
// an llvm@20.1.7 whose recorded path used Windows backslashes ON LINUX, i.e.
// a registration that is not merely different but wrong. Refusing to replace
// it preserves the damage.
UTest XvmRegistrationOwnershipTest__AdoptsIncompatibleLegacyPayloadInPlace{"XvmRegistrationOwnershipTest.AdoptsIncompatibleLegacyPayloadInPlace", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace{{"tool", "repo:tool-1.0.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"tool", {"repo:tool-1.0.0"}},
    };
    auto batch = complete_legacy_adoption_batch();
    batch.nodes[0].path = "/different/payload";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& adopted = db.at("tool").versions.at("repo:tool-1.0.0");
    expect(eq(adopted.path, "/different/payload"));
}};

// Adoption must leave the entry OWNED. That is what makes this a repair
// rather than a hole: the next provider that tries to take the same
// name@version now meets OwnershipConflict, which the owner-less entry could
// never raise.
UTest XvmRegistrationOwnershipTest__AdoptedLegacyEntryBecomesOwned{"XvmRegistrationOwnershipTest.AdoptedLegacyEntryBecomesOwned", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes[0].path = "/different/payload";

    expect(fatal(static_cast<bool>(xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch).has_value())));

    const auto& adopted = db.at("tool").versions.at("repo:tool-1.0.0");
    expect(fatal(static_cast<bool>(adopted.bindingGroup.has_value())));
    expect(eq(adopted.bindingGroup->provider, "repo:provider"));
    expect(eq(adopted.bindingGroup->providerVersion, "1.0.0"));
}};

// Silent adoption would be its own defect -- the payload behind a name
// changed and nothing said so. The batch reports which members it took over
// and on which field they differed, so the installer can print it.
UTest XvmRegistrationOwnershipTest__ReportsWhichLegacyEntriesWereAdopted{"XvmRegistrationOwnershipTest.ReportsWhichLegacyEntriesWereAdopted", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes[0].path = "/different/payload";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    auto adopted = std::ranges::find_if(*result, [](const auto& member) {
        return member.target == "tool";
    });
    expect(fatal(ne(adopted, result->end())));
    expect(static_cast<bool>(adopted->adoptedLegacy));
    expect(eq(adopted->adoptedLegacyField, "path"));
}};

// A re-registration that changes nothing is not an adoption, and must not be
// announced as one.
UTest XvmRegistrationOwnershipTest__UnchangedLegacyEntryIsNotReportedAdopted{"XvmRegistrationOwnershipTest.UnchangedLegacyEntryIsNotReportedAdopted", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, complete_legacy_adoption_batch());

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    for (const auto& member : *result) {
        expect(!static_cast<bool>(member.adoptedLegacy)) << member.target;
    }
}};

// An omitted member that is plainly this package's own leftover is DETACHED,
// not refused over.
//
// The refusal that used to live here could not tell "the recipe on this
// platform does not produce that name" from "the batch is wrong", and the
// first is real: a home carried over from Windows records `cl`, `lib`, `link`
// and `rc` against an llvm payload that a Linux recipe never registers. With
// the refusal in place neither install nor remove could touch the package
// again. Detaching keeps the record (so nothing is destroyed here) and drops
// only its edge into this release; `self doctor` is what decides whether the
// leftover is prunable.
UTest XvmRegistrationOwnershipTest__DetachesOwnerLessLegacyMemberSharingThePayload{"XvmRegistrationOwnershipTest.DetachesOwnerLessLegacyMemberSharingThePayload", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());   // drop `tool`
    std::vector<xlings::xvm::DetachedLegacyMember> detached;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch, &detached);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(detached.size(), 1u)));
    expect(eq(detached[0].target, "tool"));
    expect(eq(detached[0].version, "repo:tool-1.0.0"));
    // The record survives -- detaching is not deleting.
    expect(fatal(static_cast<bool>(db.contains("tool"))));
    expect(static_cast<bool>(db.at("tool").versions.contains("repo:tool-1.0.0")));
    // ...but it no longer claims to be part of the release.
    expect(static_cast<bool>(db.at("tool").bindings.empty()));
    expect(!static_cast<bool>(db.at("legacy-root").bindings.contains("tool")));
}};

// A Windows-style record must be recognised as the same payload on Linux;
// otherwise the exact case this exists for -- separators from another
// platform -- falls through to the refusal.
UTest XvmRegistrationOwnershipTest__DetachesLegacyMemberRecordedWithForeignSeparators{"XvmRegistrationOwnershipTest.DetachesLegacyMemberRecordedWithForeignSeparators", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    db.at("tool").versions.at("repo:tool-1.0.0").path =
        "\\pkg\\provider\\1.0.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());
    std::vector<xlings::xvm::DetachedLegacyMember> detached;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch, &detached);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(detached.size(), 1u)));
    expect(eq(detached[0].target, "tool"));
}};

// Evidence, not resemblance: a member whose payload is somewhere else is not
// this package's leftover, so the batch is still refused whole.
UTest XvmRegistrationOwnershipTest__RejectsIncompleteLegacyComponentFromAnotherPayload{"XvmRegistrationOwnershipTest.RejectsIncompleteLegacyComponentFromAnotherPayload", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    db.at("tool").versions.at("repo:tool-1.0.0").path = "/pkg/elsewhere/1.0.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());
    const auto dbBefore = xlings::xvm::versions_to_json(db);

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteLegacyComponent,
        "/nodes/0", "tool", "repo:tool-1.0.0");
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

// An ACTIVE member is detached too, and stays active.
//
// Requiring the member to be inactive was the first shape of this and it
// vetoed the case the change exists for: on the measured home `cl`, `lib`,
// `link` and `rc` are all active, so the refusal survived intact. Detaching
// does not deregister and does not deactivate -- the shim dispatches exactly
// where it did before. Only the claim of membership in a release that no
// longer registers the name goes away.
UTest XvmRegistrationOwnershipTest__DetachesAnActiveOwnerLessLegacyMemberWithoutDeactivatingIt{"XvmRegistrationOwnershipTest.DetachesAnActiveOwnerLessLegacyMemberWithoutDeactivatingIt", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace{{"tool", "repo:tool-1.0.0"}};
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());
    std::vector<xlings::xvm::DetachedLegacyMember> detached;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch, &detached);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(detached.size(), 1u)));
    expect(eq(detached[0].target, "tool"));
    expect(static_cast<bool>(db.at("tool").versions.contains("repo:tool-1.0.0")));
    expect(fatal(static_cast<bool>(workspace.contains("tool"))));
    expect(eq(workspace.at("tool"), "repo:tool-1.0.0"));
}};

UTest XvmRegistrationOwnershipTest__RejectsIncomingOnlyLegacyEdgeWithoutMutation{"XvmRegistrationOwnershipTest.RejectsIncomingOnlyLegacyEdgeWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    auto& toolInfo = db["tool"];
    toolInfo.type = "program";
    toolInfo.filename = "payload";
    auto& tool = toolInfo.versions["repo:tool"];
    tool.path = "/pkg/provider/1.0.0";

    auto& peerInfo = db["peer"];
    peerInfo.type = "program";
    peerInfo.filename = "peer";
    peerInfo.versions["repo:peer"].path = "/pkg/peer";
    peerInfo.bindings["tool"]["repo:peer"] = "repo:tool";

    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("tool", "repo:tool"),
        }));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/nodes/0", "peer", "repo:peer");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationOwnershipTest__RejectsIncompleteSameOwnerGroupReconfiguration{"XvmRegistrationOwnershipTest.RejectsIncompleteSameOwnerGroupReconfiguration", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef group{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "toolchain",
        .rootTarget = "root",
        .rootVersion = "repo:1.0.0",
    };
    auto& root = db["root"].versions["repo:1.0.0"];
    root.path = "/pkg/provider/1.0.0";
    root.kind = "group";
    root.bindingGroup = group;
    root.bindingMembers = {
        {"root", "repo:1.0.0"},
        {"tool", "repo:tool-1.0.0"},
    };
    root.bindingMembersDeclared = true;
    auto& child = db["tool"].versions["repo:tool-1.0.0"];
    child.path = "/pkg/provider/1.0.0";
    child.kind = "program";
    child.sourceName = "tool-real";
    child.destinationName = "tool";
    child.bindingGroup = group;
    db["root"].bindings["tool"]["repo:1.0.0"] =
        "repo:tool-1.0.0";
    db["tool"].bindings["root"]["repo:tool-1.0.0"] =
        "repo:1.0.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    auto replacement =
        make_registration_node("root", "repo:1.0.0", "group");
    replacement.sourceName.clear();
    replacement.destinationName.clear();

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({replacement}));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteOwnedGroup,
        "/nodes/0", "tool", "repo:tool-1.0.0");
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationReconfigureTest__ReplacesCurrentExactEdgesAndPreservesAnotherVersion{"XvmRegistrationReconfigureTest.ReplacesCurrentExactEdgesAndPreservesAnotherVersion", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef currentGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "toolchain",
        .rootTarget = "root",
        .rootVersion = "repo:1.0.0",
    };
    auto& currentRoot = db["root"].versions["repo:1.0.0"];
    currentRoot.path = "/pkg/provider/1.0.0";
    currentRoot.kind = "group";
    currentRoot.bindingGroup = currentGroup;
    currentRoot.bindingMembers = {
        {"root", "repo:1.0.0"},
        {"tool", "repo:tool-1.0.0"},
    };
    currentRoot.bindingMembersDeclared = true;
    auto& currentTool = db["tool"].versions["repo:tool-1.0.0"];
    currentTool.path = "/pkg/provider/1.0.0";
    currentTool.kind = "program";
    currentTool.sourceName = "tool-real";
    currentTool.destinationName = "tool";
    currentTool.bindingGroup = currentGroup;
    db["root"].bindings["tool"]["repo:1.0.0"] =
        "repo:tool-1.0.0";
    db["tool"].bindings["root"]["repo:tool-1.0.0"] =
        "repo:1.0.0";

    auto& stale = db["stale"].versions["repo:stale-1.0.0"];
    stale.path = "/pkg/stale";
    stale.kind = "program";
    stale.sourceName = "stale";
    stale.destinationName = "stale";
    db["root"].bindings["stale"]["repo:1.0.0"] =
        "repo:stale-1.0.0";
    db["stale"].bindings["root"]["repo:stale-1.0.0"] =
        "repo:1.0.0";

    const xlings::xvm::BindingGroupRef oldGroup{
        .provider = "repo:provider",
        .providerVersion = "0.9.0",
        .group = "toolchain",
        .rootTarget = "root",
        .rootVersion = "repo:0.9.0",
    };
    auto& oldRoot = db["root"].versions["repo:0.9.0"];
    oldRoot.path = "/pkg/provider/0.9.0";
    oldRoot.kind = "group";
    oldRoot.bindingGroup = oldGroup;
    oldRoot.bindingMembers = {
        {"root", "repo:0.9.0"},
        {"tool", "repo:tool-0.9.0"},
    };
    oldRoot.bindingMembersDeclared = true;
    auto& oldTool = db["tool"].versions["repo:tool-0.9.0"];
    oldTool.path = "/pkg/provider/0.9.0";
    oldTool.kind = "program";
    oldTool.sourceName = "tool-old";
    oldTool.destinationName = "tool";
    oldTool.alias = {"--old"};
    oldTool.envs = {{"OLD", "1"}};
    oldTool.bindingGroup = oldGroup;
    db["root"].bindings["tool"]["repo:0.9.0"] =
        "repo:tool-0.9.0";
    db["tool"].bindings["root"]["repo:tool-0.9.0"] =
        "repo:0.9.0";
    const auto oldRootBefore = xlings::xvm::vdata_to_json(oldRoot);
    const auto oldToolBefore = xlings::xvm::vdata_to_json(oldTool);
    const auto staleBefore = xlings::xvm::vdata_to_json(stale);

    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto tool =
        make_registration_node("tool", "repo:tool-1.0.0");
    tool.sourceName = "tool-real";
    tool.destinationName = "tool";
    tool.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({tool, root}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.at("root").bindings.contains("stale")));
    expect(!static_cast<bool>(db.at("stale").bindings.contains("root")));
    expect(eq(xlings::xvm::vdata_to_json(
            db.at("root").versions.at("repo:0.9.0")), oldRootBefore));
    expect(eq(xlings::xvm::vdata_to_json(
            db.at("tool").versions.at("repo:tool-0.9.0")), oldToolBefore));
    expect(eq(xlings::xvm::vdata_to_json(
            db.at("stale").versions.at("repo:stale-1.0.0")), staleBefore));
    expect(eq(db.at("root")
            .bindings.at("tool").at("repo:0.9.0"), "repo:tool-0.9.0"));
    expect(eq(db.at("tool")
            .bindings.at("root").at("repo:tool-0.9.0"), "repo:0.9.0"));
}};

UTest XvmRegistrationTest__KeepsProviderReleaseGroupsIndependent{"XvmRegistrationTest.KeepsProviderReleaseGroupsIndependent", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto toolA = make_registration_node("tool", "repo:tool-a");
    toolA.sourceName = "tool-a";
    toolA.binding =
        make_registration_binding("root-a", "repo:a", "group-a");
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolB = make_registration_node("tool", "repo:tool-b");
    toolB.sourceName = "tool-b";
    toolB.binding =
        make_registration_binding("root-b", "repo:b", "group-b");
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({toolB, rootA, toolA, rootB}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    auto selectedA =
        xlings::xvm::resolve_binding_selection(db, "root-a", "repo:a");
    auto selectedB =
        xlings::xvm::resolve_binding_selection(db, "root-b", "repo:b");
    expect(fatal(static_cast<bool>(selectedA.has_value()))) << selectedA.error().message;
    expect(fatal(static_cast<bool>(selectedB.has_value()))) << selectedB.error().message;
    expect(eq(selectedA->members, (std::map<std::string, std::string>{
            {"root-a", "repo:a"},
            {"tool", "repo:tool-a"},
        })));
    expect(eq(selectedB->members, (std::map<std::string, std::string>{
            {"root-b", "repo:b"},
            {"tool", "repo:tool-b"},
        })));
}};

UTest XvmRegistrationTest__SameTargetIndependentGroupsIgnoreBatchNodeOrder{"XvmRegistrationTest.SameTargetIndependentGroupsIgnoreBatchNodeOrder", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto toolA =
        make_registration_node("tool", "repo:tool-a", "program");
    toolA.sourceName = "tool-a";
    toolA.destinationName = "tool";
    toolA.binding =
        make_registration_binding("root-a", "repo:a", "group-a");
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolB = make_registration_node("tool", "repo:tool-b", "lib");
    toolB.sourceName = "libtool-b.so.1";
    toolB.destinationName = "libtool.so.1";
    toolB.binding =
        make_registration_binding("root-b", "repo:b", "group-b");

    xlings::xvm::VersionDB forwardDb;
    xlings::xvm::Workspace forwardWorkspace;
    xlings::xvm::WorkspaceInstalled forwardInstalled;
    auto forward = xlings::xvm::apply_registration_batch(
        forwardDb, forwardWorkspace, forwardInstalled,
        make_registration_batch({rootA, toolA, rootB, toolB}));
    expect(fatal(static_cast<bool>(forward.has_value()))) << forward.error().message;

    xlings::xvm::VersionDB reverseDb;
    xlings::xvm::Workspace reverseWorkspace;
    xlings::xvm::WorkspaceInstalled reverseInstalled;
    auto reverse = xlings::xvm::apply_registration_batch(
        reverseDb, reverseWorkspace, reverseInstalled,
        make_registration_batch({toolB, rootB, toolA, rootA}));
    expect(fatal(static_cast<bool>(reverse.has_value()))) << reverse.error().message;

    expect(eq(xlings::xvm::versions_to_json(forwardDb), xlings::xvm::versions_to_json(reverseDb)));
    expect(eq(forwardWorkspace, reverseWorkspace));
    expect(eq(forwardInstalled, reverseInstalled));
}};

UTest XvmRegistrationHeaderTest__RoutesExplicitHeaderToNamedGroupRoot{"XvmRegistrationHeaderTest.RoutesExplicitHeaderToNamedGroupRoot", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto toolA = make_registration_node("tool-a", "repo:a");
    toolA.binding =
        make_registration_binding("root-a", "repo:a", "group-a");
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolB = make_registration_node("tool-b", "repo:b");
    toolB.binding =
        make_registration_binding("root-b", "repo:b", "group-b");
    auto batch =
        make_registration_batch({rootA, toolA, rootB, toolB});
    batch.headers = {
        {
            .sourceDir = "include/compiler",
            .destinationPrefix = "compiler",
            .group = "group-b",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(static_cast<bool>(db.at("root-a").versions.at("repo:a").bindingHeaders.empty()));
    const auto& routed =
        db.at("root-b").versions.at("repo:b").bindingHeaders;
    expect(fatal(eq(routed.size(), 1u)));
    expect(eq(routed[0].sourceDir, "include/compiler"));
    expect(eq(routed[0].destinationPrefix, "compiler"));
}};

UTest XvmRegistrationHeaderTest__AcceptsUngroupedHeaderForSingleGroup{"XvmRegistrationHeaderTest.AcceptsUngroupedHeaderForSingleGroup", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& data =
        db.at("root").versions.at("repo:1.0.0");
    expect(fatal(eq(data.bindingHeaders.size(), 1u)));
    expect(eq(data.bindingHeaders[0].sourceDir, "include"));
    expect(static_cast<bool>(data.bindingHeaders[0].destinationPrefix.empty()));
    expect(static_cast<bool>(data.bindingHeadersDeclared));
}};

// A recipe that registers several independent targets and then declares
// headers is ordinary — a package exposing both a program and a library, for
// instance. Every ungrouped node becomes its own singleton group, so the
// "exactly one candidate group" rule alone rejects those recipes outright.
// The package's own target breaks the tie: headers shipped by package `p`
// belong with `p`.
// Installing a release must not split the workspace across two of them.
// The activation decision has to be made once per release: if any member is
// already active, install leaves the whole release alone; a member that is
// new in this release must not be activated on its own.
UTest XvmRegistrationTest__InstallDoesNotSplitTheWorkspaceAcrossReleases{"XvmRegistrationTest.InstallDoesNotSplitTheWorkspaceAcrossReleases", [] {
    auto oldGcc = make_registration_node("gcc", "15.1.0");
    auto oldCxx = make_registration_node("g++", "15.1.0");
    oldCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "15.1.0"};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, make_registration_batch({oldGcc, oldCxx}));
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));
    expect(fatal(eq(workspace.at("g++"), "15.1.0")));

    // The next release adds a member the previous one did not have.
    auto newGcc = make_registration_node("gcc", "16.1.0");
    auto newCxx = make_registration_node("g++", "16.1.0");
    newCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto newAr = make_registration_node("gcc-ar", "16.1.0");
    newAr.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto batch = make_registration_batch({newGcc, newCxx, newAr});
    batch.providerVersion = "16.1.0";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    // Install without an explicit use must not change what is active.
    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"));
    expect(!static_cast<bool>(workspace.contains("gcc-ar")))
        << "a member new in 16.1.0 was activated while the rest stayed on "
           "15.1.0 — the workspace now spans two releases";
}};

// The precondition installer.cppm's ProgramShim guard is built on, pinned
// here so a future change to `activateGroup` cannot quietly turn that guard
// into dead code.
//
// A release that publishes an alternate flavor of an already-active name
// anchors it on a root of its own -- `xim-musl-gnu-gcc` for musl-gcc's
// gcc-flavor group. Nothing contests that root, but it is a member of the
// group that lost the activation vote, so it is registered as installed and
// never activated. Writing a shim for it was issue #452: the file can only
// print "no active version", `self doctor` called it an orphan, and `--fix`
// deleted a file the next install put straight back.
UTest XvmRegistrationTest__AnUncontestedRootStillLosesWithItsGroup{"XvmRegistrationTest.AnUncontestedRootStillLosesWithItsGroup", [] {
    auto glibcGcc = make_registration_node("gcc", "15.1.0");
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, make_registration_batch({glibcGcc}));
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));

    // The flavor release: a virtual root plus the same `gcc` name at a
    // suffixed version.
    auto root = make_registration_node("xim-musl-gnu-gcc", "15.1.0-musl");
    auto flavorGcc = make_registration_node("gcc", "15.1.0-musl");
    flavorGcc.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "xim-musl-gnu-gcc", .rootVersion = "15.1.0-musl"};
    auto batch = make_registration_batch({root, flavorGcc});
    batch.providerVersion = "15.1.0-musl";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"))
        << "the flavor took a name the glibc release still owns";
    expect(!static_cast<bool>(workspace.contains("xim-musl-gnu-gcc")))
        << "the root was activated on its own, splitting the release";
    const auto& rootVersions = installed.at("xim-musl-gnu-gcc");
    expect(eq(rootVersions.size(), 1u));
    expect(eq(rootVersions.front(), "15.1.0-musl"))
        << "the root must still be registered — it is what the members bind to";
    expect(static_cast<bool>(xlings::xvm::is_binding_root(
        db, "xim-musl-gnu-gcc", "15.1.0-musl")));
}};

// The measured break: `codex` reporting
// `/usr/bin/env: 'node': No such file or directory` on a home where node was
// installed, its payload intact, and its shim never written.
//
// node's release registers `node`, `npm` and `npx`. A separately installed
// npm package held `npm`. The activation vote was "is ANY member name already
// active", so one contested name suppressed the whole release and `node` --
// which nothing else on the machine provides -- came out installed and
// unreachable. Nothing reported it: `xlings list` showed the package as
// installed, and `self doctor` had no check that looked at the selection.
UTest XvmRegistrationTest__AForeignProvidersClaimDoesNotVetoItsSiblings{"XvmRegistrationTest.AForeignProvidersClaimDoesNotVetoItsSiblings", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    // A standalone npm package takes the `npm` name first.
    auto standaloneNpm = make_registration_node("npm", "11.2.0");
    auto npmBatch = make_registration_batch({standaloneNpm});
    npmBatch.provider = "xim:npm";
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, npmBatch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("npm"), "11.2.0")));

    // Then the node release arrives, which also registers `npm`.
    auto nodeRoot = make_registration_node("node", "24.15.0");
    auto nodeNpm = make_registration_node("npm", "node-24.15.0");
    nodeNpm.binding = make_registration_binding("node", "24.15.0", "node");
    auto nodeNpx = make_registration_node("npx", "node-24.15.0");
    nodeNpx.binding = make_registration_binding("node", "24.15.0", "node");
    auto nodeBatch = make_registration_batch({nodeRoot, nodeNpm, nodeNpx});
    nodeBatch.provider = "xim:node";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, nodeBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("npm"), "11.2.0"))
        << "installing node took a name another provider owns";
    expect(fatal(static_cast<bool>(workspace.contains("node"))))
        << "node is installed and unreachable: no active version, so no shim";
    expect(eq(workspace.at("node"), "24.15.0"));
    expect(fatal(static_cast<bool>(workspace.contains("npx"))))
        << "npx is uncontested too and lost the same vote";
    expect(eq(workspace.at("npx"), "node-24.15.0"));
}};

// The other side of the same rule. A contest with the SAME provider is an
// older release of this very package, and moving some names to the new one
// while the rest stay behind is the split the binding-group model exists to
// prevent. Choosing between two releases of one package is `use`, not
// install.
UTest XvmRegistrationTest__TheSameProvidersOlderReleaseStillVetoesTheGroup{"XvmRegistrationTest.TheSameProvidersOlderReleaseStillVetoesTheGroup", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto oldGcc = make_registration_node("gcc", "15.1.0");
    auto oldCxx = make_registration_node("g++", "15.1.0");
    oldCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "15.1.0"};
    auto firstBatch = make_registration_batch({oldGcc, oldCxx});
    firstBatch.provider = "xim:gcc";
    firstBatch.providerVersion = "15.1.0";
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, firstBatch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));

    // 16.1.0 from the same provider, and it adds a name 15.1.0 did not have.
    auto newGcc = make_registration_node("gcc", "16.1.0");
    auto newCxx = make_registration_node("g++", "16.1.0");
    newCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto newAr = make_registration_node("gcc-ar", "16.1.0");
    newAr.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto secondBatch = make_registration_batch({newGcc, newCxx, newAr});
    secondBatch.provider = "xim:gcc";
    secondBatch.providerVersion = "16.1.0";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, secondBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"));
    expect(!static_cast<bool>(workspace.contains("gcc-ar")))
        << "an uncontested NEW member of a same-provider release was "
           "activated on its own — the workspace now spans two releases";
}};

// #452 must not come back through the new door.
//
// A flavor release anchors itself on a virtual root: a `group` entry with no
// command behind it. When the contest is cross-provider the veto no longer
// fires, so the only thing standing between this group and activation is the
// kind check -- and activating the root would write a shim that can only
// print "no active version", which `--fix` then deletes and the next install
// recreates.
UTest XvmRegistrationTest__AGroupWhoseOnlyFreeMemberIsAnAnchorStaysInactive{"XvmRegistrationTest.AGroupWhoseOnlyFreeMemberIsAnAnchorStaysInactive", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto glibcGcc = make_registration_node("gcc", "15.1.0");
    auto glibcBatch = make_registration_batch({glibcGcc});
    glibcBatch.provider = "xim:gcc";
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, glibcBatch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));

    // musl-gcc: a DIFFERENT provider, so `gcc` does not veto. Its only other
    // member is the anchor.
    auto root = make_registration_node("xim-musl-gnu-gcc", "15.1.0-musl",
                                       "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto flavorGcc = make_registration_node("gcc", "15.1.0-musl");
    flavorGcc.binding = make_registration_binding(
        "xim-musl-gnu-gcc", "15.1.0-musl", "gcc-flavor");
    auto flavorBatch = make_registration_batch({root, flavorGcc});
    flavorBatch.provider = "xim:musl-gcc";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, flavorBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"))
        << "the flavor took a name the glibc release still owns";
    expect(!static_cast<bool>(workspace.contains("xim-musl-gnu-gcc")))
        << "a virtual anchor was activated on its own — issue #452, whose "
           "shim can only ever print \"no active version\"";
}};

// `install --use` says the user typed the switch. Taking a contested name is
// then not a surprise, it is the request.
UTest XvmRegistrationTest__UseAfterInstallStillTakesAContestedName{"XvmRegistrationTest.UseAfterInstallStillTakesAContestedName", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto standaloneNpm = make_registration_node("npm", "11.2.0");
    auto npmBatch = make_registration_batch({standaloneNpm});
    npmBatch.provider = "xim:npm";
    expect(fatal(static_cast<bool>(xlings::xvm::apply_registration_batch(
        db, workspace, installed, npmBatch).has_value())));

    auto nodeRoot = make_registration_node("node", "24.15.0");
    auto nodeNpm = make_registration_node("npm", "node-24.15.0");
    nodeNpm.binding = make_registration_binding("node", "24.15.0", "node");
    auto nodeBatch = make_registration_batch({nodeRoot, nodeNpm});
    nodeBatch.provider = "xim:node";
    nodeBatch.useAfterInstall = true;

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, nodeBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("npm"), "node-24.15.0"))
        << "--use was ignored for a contested name";
    expect(eq(workspace.at("node"), "24.15.0"));
}};

UTest XvmRegistrationHeaderTest__UngroupedHeaderFallsBackToThePrimaryTarget{"XvmRegistrationHeaderTest.UngroupedHeaderFallsBackToThePrimaryTarget", [] {
    auto program = make_registration_node("openssl", "repo:3.1.5");
    auto library = make_registration_node("libssl", "repo:3.1.5");
    library.kind = "lib";
    auto batch = make_registration_batch({program, library});
    batch.primaryTarget = "openssl";
    batch.headers = {{.sourceDir = "include"}};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& owner = db.at("openssl").versions.at("repo:3.1.5");
    expect(fatal(eq(owner.bindingHeaders.size(), 1u)));
    expect(eq(owner.bindingHeaders[0].sourceDir, "include"));
    expect(static_cast<bool>(db.at("libssl").versions.at("repo:3.1.5").bindingHeaders.empty()))
        << "headers leaked onto a group that does not own them";
}};

// The tie-break is the package's own target, not "pick the first group".
// When the package registers nothing under its own name there is genuinely
// no owner to infer, and guessing would attach headers to an arbitrary group.
UTest XvmRegistrationHeaderTest__UngroupedHeaderStaysAmbiguousWhenPrimaryTargetIsNotRegistered{"XvmRegistrationHeaderTest.UngroupedHeaderStaysAmbiguousWhenPrimaryTargetIsNotRegistered", [] {
    auto first = make_registration_node("first", "repo:first");
    auto second = make_registration_node("second", "repo:second");
    auto batch = make_registration_batch({first, second});
    batch.primaryTarget = "not-registered";
    batch.headers = {{.sourceDir = "include"}};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous,
        "/headers/0/group", "not-registered");
    expect(ne(result.error().message.find("primaryTarget"), std::string::npos))
        << "the error must say how to resolve it, got: " << result.error().message;
}};

// The same target bound into two different groups: naming it no longer
// identifies one owner, so the header is still ambiguous. (Registering one
// target at two versions *without* bindings is rejected earlier as a
// GroupConflict, so two roots are what actually reaches this branch.)
UTest XvmRegistrationHeaderTest__UngroupedHeaderStaysAmbiguousWhenPrimaryTargetSpansGroups{"XvmRegistrationHeaderTest.UngroupedHeaderStaysAmbiguousWhenPrimaryTargetSpansGroups", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolA = make_registration_node("tool", "repo:1.0.0");
    toolA.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "root-a", .rootVersion = "repo:a"};
    auto toolB = make_registration_node("tool", "repo:2.0.0");
    toolB.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "root-b", .rootVersion = "repo:b"};
    auto batch = make_registration_batch({rootA, rootB, toolA, toolB});
    batch.primaryTarget = "tool";
    batch.headers = {{.sourceDir = "include"}};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous,
        "/headers/0/group", "tool");
    expect(ne(result.error().message.find("spans"), std::string::npos))
        << result.error().message;
}};

UTest XvmRegistrationHeaderErrorTest__RejectsAmbiguousUngroupedHeaderWithoutMutation{"XvmRegistrationHeaderErrorTest.RejectsAmbiguousUngroupedHeaderWithoutMutation", [] {
    auto first = make_registration_node("first", "repo:first");
    auto second = make_registration_node("second", "repo:second");
    auto batch = make_registration_batch({first, second});
    batch.headers = {
        {
            .sourceDir = "include",
        },
    };
    xlings::xvm::VersionDB db;
    db["sentinel"].versions["0"].path = "/sentinel";
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous,
        "/headers/0/group");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationHeaderErrorTest__RejectsMissingExplicitHeaderGroupWithoutMutation{"XvmRegistrationHeaderErrorTest.RejectsMissingExplicitHeaderGroupWithoutMutation", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "include",
            .group = "missing-group",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderGroupNotFound,
        "/headers/0/group", "missing-group");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationHeaderErrorTest__RejectsEmptyHeaderSourceWithoutMutation{"XvmRegistrationHeaderErrorTest.RejectsEmptyHeaderSourceWithoutMutation", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::InvalidHeader,
        "/headers/0/sourceDir");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};
