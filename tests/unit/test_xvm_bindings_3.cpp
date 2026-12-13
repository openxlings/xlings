// tests/unit/test_xvm_bindings_3.cpp — the version database and the binding tree (part 3 of 6):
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

nlohmann::json valid_binding_group_json() {
    return {
        {"provider", "repo:provider"},
        {"version", "1.0.0"},
        {"group", "provider-group"},
        {"rootTarget", "provider-root"},
        {"rootVersion", "1.0.0"},
    };
}

xlings::xvm::VData reload_vdata(const xlings::xvm::VData& data) {
    return xlings::xvm::vdata_from_json(
        xlings::xvm::vdata_to_json(data));
}

void expect_single_binding_integrity_issue(
    const xlings::xvm::VData& data,
    std::string_view code,
    std::string_view path) {
    expect(fatal(eq(data.bindingIntegrityIssues.size(), 1u)));
    expect(eq(data.bindingIntegrityIssues[0].code, code));
    expect(eq(data.bindingIntegrityIssues[0].path, path));
}

void expect_metadata_integrity_failure(
    const xlings::xvm::VData& data,
    std::string_view code,
    std::string_view path) {
    xlings::xvm::VersionDB db;
    db["subject"].type = "program";
    db["subject"].versions["1.0.0"] = data;

    auto result =
        xlings::xvm::resolve_binding_selection(db, "subject", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue));
    expect(eq(result.error().target, "subject"));
    expect(eq(result.error().version, "1.0.0"));
    expect(ne(result.error().message.find(code), std::string::npos));
    expect(ne(result.error().message.find(path), std::string::npos));
}

}  // namespace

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

UTest XvmRegistrationHeaderTest__HeaderNeverCreatesTargetOrVersion{"XvmRegistrationHeaderTest.HeaderNeverCreatesTargetOrVersion", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "phantom-header-target",
            .destinationPrefix = "sdk",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(eq(db.size(), 1u));
    expect(!static_cast<bool>(db.contains("phantom-header-target")));
    expect(eq(db.at("root")
            .versions.at("repo:1.0.0")
            .bindingHeaders.size(), 1u));
}};

UTest XvmRegistrationStateTest__RegistersEveryMemberOnceAndHonorsActivationPolicy{"XvmRegistrationStateTest.RegistersEveryMemberOnceAndHonorsActivationPolicy", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace{
        {"root", "repo:0.9.0"},
        {"tool", "repo:tool-0.9.0"},
        {"runtime", "repo:runtime-0.9.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"root", {"repo:0.9.0"}},
        {
            "tool",
            {
                "repo:tool-0.9.0",
                "repo:tool-1.0.0",
                "repo:tool-1.0.0",
            },
        },
        {"runtime", {"repo:runtime-0.9.0"}},
    };
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName = "must-not-be-a-shim";
    root.destinationName = "must-not-be-a-shim";
    auto tool =
        make_registration_node("tool", "repo:tool-1.0.0");
    tool.sourceName = "tool-real";
    tool.destinationName = "tool";
    tool.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    auto runtime = make_registration_node(
        "runtime", "repo:runtime-1.0.0", "lib");
    runtime.sourceName = "libruntime.so.1.0";
    runtime.destinationName = "libruntime.so.1";
    runtime.binding = tool.binding;
    auto batch = make_registration_batch({runtime, root, tool});

    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(eq(first->size(), 3u));
    expect(eq(workspace.at("root"), "repo:0.9.0"));
    expect(eq(workspace.at("tool"), "repo:tool-0.9.0"));
    expect(eq(workspace.at("runtime"), "repo:runtime-0.9.0"));
    expect(eq(std::ranges::count(
            installed.at("root"), "repo:1.0.0"), 1));
    expect(eq(std::ranges::count(
            installed.at("tool"), "repo:tool-1.0.0"), 1));
    expect(eq(std::ranges::count(
            installed.at("runtime"), "repo:runtime-1.0.0"), 1));

    batch.useAfterInstall = true;
    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;
    expect(eq(workspace.at("root"), "repo:1.0.0"));
    expect(eq(workspace.at("tool"), "repo:tool-1.0.0"));
    expect(eq(workspace.at("runtime"), "repo:runtime-1.0.0"));
    expect(eq(std::ranges::count(
            installed.at("tool"), "repo:tool-1.0.0"), 1));
}};

UTest XvmRegistrationStateTest__VirtualGroupRetainsEmptyPayloadAndNoSelfEdge{"XvmRegistrationStateTest.VirtualGroupRetainsEmptyPayloadAndNoSelfEdge", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName = "bogus-executable";
    root.destinationName = "bogus-shim";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& data =
        db.at("root").versions.at("repo:1.0.0");
    expect(eq(data.kind, "group"));
    expect(static_cast<bool>(data.sourceName.empty()));
    expect(static_cast<bool>(data.destinationName.empty()));
    expect(!static_cast<bool>(db.at("root").bindings.contains("root")));
    expect(eq(workspace.at("root"), "repo:1.0.0"));
    expect(eq(installed.at("root"), (std::vector<std::string>{"repo:1.0.0"})));
}};

UTest XvmRegistrationStateTest__FinalComponentValidationFailurePreservesEveryStateObject{"XvmRegistrationStateTest.FinalComponentValidationFailurePreservesEveryStateObject", [] {
    xlings::xvm::VersionDB db;
    db["sentinel"].versions["0"].path = "/sentinel";
    const auto staleGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "stale-group",
        "future-root", "repo:root");
    add_provider_group_member(
        db, "stale-member", "repo:stale-member", staleGroup,
        "program", "stale-member", "stale-member");
    xlings::xvm::Workspace workspace{
        {"future-root", "repo:previous"},
        {"sentinel", "0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"future-root", {"repo:previous"}},
        {"sentinel", {"0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto root =
        make_registration_node("future-root", "repo:root", "group");
    auto freshMember =
        make_registration_node("fresh-member", "repo:fresh-member");
    freshMember.binding = make_registration_binding(
        "future-root", "repo:root", "replacement-group");
    auto batch = make_registration_batch({root, freshMember});
    batch.useAfterInstall = true;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/bindingGroups/stale-group", "future-root", "repo:root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmBindingSelectionTest__ProviderGroupResolvesRootAndLeafExactly{"XvmBindingSelectionTest.ProviderGroupResolvesRootAndLeafExactly", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "xim-gnu-gcc",
        "xim-gnu-gcc", "xim:15.1.0");
    const std::map<std::string, std::string> expected{
        {"g++", "xim:15.1.0"},
        {"gcc", "xim:15.1.0"},
        {"gcc-ar", "xim:gcc-15.1.0"},
        {"libstdc++.so.6", "xim:gcc-15.1.0"},
        {"xim-gnu-gcc", "xim:15.1.0"},
    };

    auto& root = add_provider_group_member(
        db, "xim-gnu-gcc", "xim:15.1.0", group, "group");
    root.bindingMembers = expected;
    root.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };
    add_provider_group_member(
        db, "gcc", "xim:15.1.0", group, "program", "gcc-15", "gcc");
    add_provider_group_member(
        db, "g++", "xim:15.1.0", group, "program", "g++-15", "g++");
    add_provider_group_member(
        db, "gcc-ar", "xim:gcc-15.1.0", group,
        "program", "gcc-ar-15", "gcc-ar");
    add_provider_group_member(
        db, "libstdc++.so.6", "xim:gcc-15.1.0", group,
        "lib", "libstdc++.so.6.0.34", "libstdc++.so.6");

    auto fromLeaf = xlings::xvm::resolve_binding_selection(
        db, "gcc", "xim:15.1.0");
    expect(fatal(static_cast<bool>(fromLeaf.has_value()))) << fromLeaf.error().message;
    expect(eq(fromLeaf->source, xlings::xvm::BindingSource::ProviderGroup));
    expect(eq(fromLeaf->members, expected));

    auto fromRoot = xlings::xvm::resolve_binding_selection(
        db, "xim-gnu-gcc", "xim:15.1.0");
    expect(fatal(static_cast<bool>(fromRoot.has_value()))) << fromRoot.error().message;
    expect(eq(fromRoot->source, xlings::xvm::BindingSource::ProviderGroup));
    expect(eq(fromRoot->members, expected));
}};

UTest XvmBindingSelectionTest__ProviderScopeSeparatesGroupsForSameTarget{"XvmBindingSelectionTest.ProviderScopeSeparatesGroupsForSameTarget", [] {
    xlings::xvm::VersionDB db;
    db["cc"].type = "program";
    db["cc"].filename = "first-writer-cc";

    const auto groupA = make_binding_group_ref(
        "repo-a:toolchain", "1.0.0", "toolchain-a",
        "repo-a:root", "repo-a:1.0.0");
    auto& rootA = add_provider_group_member(
        db, "repo-a:root", "repo-a:1.0.0", groupA, "group");
    rootA.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
        {"repo-a:root", "repo-a:1.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:1.0.0", groupA,
        "program", "cc-a", "cc");

    const auto groupB = make_binding_group_ref(
        "repo-b:toolchain", "2.0.0", "toolchain-b",
        "repo-b:root", "repo-b:2.0.0");
    auto& rootB = add_provider_group_member(
        db, "repo-b:root", "repo-b:2.0.0", groupB, "group");
    rootB.bindingMembers = {
        {"cc", "repo-b:2.0.0"},
        {"repo-b:root", "repo-b:2.0.0"},
    };
    auto& ccB = add_provider_group_member(
        db, "cc", "repo-b:2.0.0", groupB,
        "lib", "libcc-b.so.2", "libcc.so");

    expect(fatal(eq(ccB.kind, "lib")));
    expect(eq(ccB.sourceName, "libcc-b.so.2"));
    expect(eq(ccB.destinationName, "libcc.so"));

    auto selectedA = xlings::xvm::resolve_binding_selection(
        db, "cc", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(selectedA.has_value()))) << selectedA.error().message;
    expect(eq(selectedA->members, (std::map<std::string, std::string>{
                  {"cc", "repo-a:1.0.0"},
                  {"repo-a:root", "repo-a:1.0.0"},
              })));

    auto selectedB = xlings::xvm::resolve_binding_selection(
        db, "cc", "repo-b:2.0.0");
    expect(fatal(static_cast<bool>(selectedB.has_value()))) << selectedB.error().message;
    expect(eq(selectedB->members, (std::map<std::string, std::string>{
                  {"cc", "repo-b:2.0.0"},
                  {"repo-b:root", "repo-b:2.0.0"},
              })));
}};

UTest XvmBindingSelectionTest__SameProviderVersionSeparatesGroupRootsAndMembers{"XvmBindingSelectionTest.SameProviderVersionSeparatesGroupRootsAndMembers", [] {
    xlings::xvm::VersionDB db;
    const auto groupA = make_binding_group_ref(
        "repo:toolchain", "1.0.0", "c-tools",
        "c-root", "repo:c-root");
    auto& rootA = add_provider_group_member(
        db, "c-root", "repo:c-root", groupA, "group");
    rootA.bindingMembers = {
        {"c-root", "repo:c-root"},
        {"cc", "repo:cc"},
    };
    add_provider_group_member(
        db, "cc", "repo:cc", groupA, "program", "cc", "cc");

    const auto groupB = make_binding_group_ref(
        "repo:toolchain", "1.0.0", "fortran-tools",
        "fortran-root", "repo:fortran-root");
    auto& rootB = add_provider_group_member(
        db, "fortran-root", "repo:fortran-root", groupB, "group");
    rootB.bindingMembers = {
        {"cc", "repo:fc"},
        {"fortran-root", "repo:fortran-root"},
    };
    add_provider_group_member(
        db, "cc", "repo:fc", groupB, "program", "fc", "fc");

    auto selectedA =
        xlings::xvm::resolve_binding_selection(db, "cc", "repo:cc");
    expect(fatal(static_cast<bool>(selectedA.has_value()))) << selectedA.error().message;
    expect(eq(selectedA->members, (std::map<std::string, std::string>{
                  {"c-root", "repo:c-root"},
                  {"cc", "repo:cc"},
              })));

    auto selectedB =
        xlings::xvm::resolve_binding_selection(db, "cc", "repo:fc");
    expect(fatal(static_cast<bool>(selectedB.has_value()))) << selectedB.error().message;
    expect(eq(selectedB->members, (std::map<std::string, std::string>{
                  {"cc", "repo:fc"},
                  {"fortran-root", "repo:fortran-root"},
              })));

    rootA.bindingMembers["cc"] = "repo:fc";
    auto crossGroup =
        xlings::xvm::resolve_binding_selection(db, "c-root", "repo:c-root");
    expect_binding_error(
        crossGroup, xlings::xvm::BindingErrorKind::MemberReferenceMismatch,
        "cc", "repo:fc");
}};

UTest XvmBindingSelectionErrorTest__RejectsBindingMembersWithoutGroup{"XvmBindingSelectionErrorTest.RejectsBindingMembersWithoutGroup", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["tool"].versions["1.0.0"];
    data.kind = "program";
    data.bindingMembers = {
        {"tool", "1.0.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::PartialProviderMetadata,
        "tool", "1.0.0");
}};

UTest XvmBindingSelectionErrorTest__RejectsBindingHeadersWithoutGroup{"XvmBindingSelectionErrorTest.RejectsBindingHeadersWithoutGroup", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["tool"].versions["1.0.0"];
    data.kind = "program";
    data.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::PartialProviderMetadata,
        "tool", "1.0.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsBindingMembersOnNonRoot{"XvmBindingSelectionErrorTest.ProviderGroupRejectsBindingMembersOnNonRoot", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
        {"tool", "1.0.0"},
    };
    auto& member = add_provider_group_member(
        db, "tool", "1.0.0", group, "program");
    member.bindingMembers = {
        {"nested-tool", "1.0.0"},
    };

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "tool", "1.0.0",
        "binding-metadata-on-non-root", "/bindingMembers");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsBindingHeadersOnNonRoot{"XvmBindingSelectionErrorTest.ProviderGroupRejectsBindingHeadersOnNonRoot", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
        {"tool", "1.0.0"},
    };
    auto& member = add_provider_group_member(
        db, "tool", "1.0.0", group, "program");
    member.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "tool", "1.0.0",
        "binding-metadata-on-non-root", "/bindingHeaders");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsPersistedEmptyNonRootMetadataFields{"XvmBindingSelectionErrorTest.ProviderGroupRejectsPersistedEmptyNonRootMetadataFields", [] {
    struct Case {
        std::string_view field;
        nlohmann::json emptyValue;
    };
    const std::array<Case, 2> cases{
        Case{"bindingMembers", nlohmann::json::object()},
        Case{"bindingHeaders", nlohmann::json::array()},
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.field)) = [&] {
        nlohmann::json memberJson{
            {"path", "/pkg/1.0.0"},
            {"kind", "program"},
            {"bindingGroup", valid_binding_group_json()},
            {std::string(testCase.field), testCase.emptyValue},
        };
        auto member = xlings::xvm::vdata_from_json(memberJson);
        auto persisted = xlings::xvm::vdata_to_json(member);
        expect(fatal(static_cast<bool>(persisted.contains(testCase.field))));
        member = reload_vdata(member);

        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        db["tool"].versions["1.0.0"] = std::move(member);

        auto result = xlings::xvm::resolve_binding_selection(
            db, "provider-root", "1.0.0");

        expect_binding_metadata_error(
            result, "tool", "1.0.0",
            "binding-metadata-on-non-root",
            "/" + std::string(testCase.field));
    };
    }
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsEmptyRootManifestTargetBeforeLookup{"XvmBindingSelectionErrorTest.ProviderGroupRejectsEmptyRootManifestTargetBeforeLookup", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"", "existing-empty-target-version"},
        {"provider-root", "1.0.0"},
    };
    add_provider_group_member(
        db, "", "existing-empty-target-version", group, "program");

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "provider-root", "1.0.0",
        "binding-member-target-empty", "/bindingMembers/");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsEmptyRootManifestVersionBeforeLookup{"XvmBindingSelectionErrorTest.ProviderGroupRejectsEmptyRootManifestVersionBeforeLookup", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
        {"tool/member~alias", ""},
    };
    add_provider_group_member(
        db, "tool/member~alias", "", group, "program");

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "provider-root", "1.0.0",
        "binding-member-version-empty",
        "/bindingMembers/tool~1member~0alias");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsEmptyRootHeaderSource{"XvmBindingSelectionErrorTest.ProviderGroupRejectsEmptyRootHeaderSource", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
    };
    root.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
        {
            .sourceDir = "",
            .destinationPrefix = "",
        },
    };

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "provider-root", "1.0.0",
        "binding-header-source-dir-empty",
        "/bindingHeaders/1/sourceDir");
}};

UTest XvmBindingSelectionErrorTest__RejectsEveryEmptyStartingGroupIdentityField{"XvmBindingSelectionErrorTest.RejectsEveryEmptyStartingGroupIdentityField", [] {
    for (const auto& testCase : binding_group_identity_fields) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        auto& start = add_provider_group_member(
            db, "tool", "1.0.0", group, "program");
        ((*start.bindingGroup).*testCase.member).clear();

        auto result = xlings::xvm::resolve_binding_selection(
            db, "tool", "1.0.0");

        expect_binding_metadata_error(
            result, "tool", "1.0.0",
            "binding-group-field-invalid", testCase.path);
    };
    }
}};

UTest XvmBindingSelectionErrorTest__RejectsEveryEmptyRootGroupIdentityField{"XvmBindingSelectionErrorTest.RejectsEveryEmptyRootGroupIdentityField", [] {
    for (const auto& testCase : binding_group_identity_fields) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        ((*root.bindingGroup).*testCase.member).clear();
        add_provider_group_member(
            db, "tool", "1.0.0", group, "program");

        auto result = xlings::xvm::resolve_binding_selection(
            db, "tool", "1.0.0");

        expect_binding_metadata_error(
            result, "provider-root", "1.0.0",
            "binding-group-field-invalid", testCase.path);
    };
    }
}};

UTest XvmBindingSelectionErrorTest__RejectsEveryEmptyMemberGroupIdentityField{"XvmBindingSelectionErrorTest.RejectsEveryEmptyMemberGroupIdentityField", [] {
    for (const auto& testCase : binding_group_identity_fields) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        auto& member = add_provider_group_member(
            db, "tool", "1.0.0", group, "program");
        ((*member.bindingGroup).*testCase.member).clear();

        auto result = xlings::xvm::resolve_binding_selection(
            db, "provider-root", "1.0.0");

        expect_binding_metadata_error(
            result, "tool", "1.0.0",
            "binding-group-field-invalid", testCase.path);
    };
    }
}};

UTest XvmBindingSelectionErrorTest__LegacyRejectsProviderAwareNodeReachedByTraversal{"XvmBindingSelectionErrorTest.LegacyRejectsProviderAwareNodeReachedByTraversal", [] {
    xlings::xvm::VersionDB db;
    db["legacy"].type = "program";
    db["legacy"].versions["1.0.0"].path = "/legacy";
    db["provider"].type = "program";
    auto& provider = db["provider"].versions["1.0.0"];
    provider.path = "/provider";
    provider.bindingGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider", "1.0.0");
    db["legacy"].bindings["provider"]["1.0.0"] = "1.0.0";
    db["provider"].bindings["legacy"]["1.0.0"] = "1.0.0";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "legacy", "1.0.0");

    expect_binding_error(
        result,
        xlings::xvm::BindingErrorKind::ProviderMetadataInLegacyGraph,
        "provider", "1.0.0");
}};

UTest XvmBindingSelectionTest__QueryContextReusesLegacyIncomingIndex{"XvmBindingSelectionTest.QueryContextReusesLegacyIncomingIndex", [] {
    xlings::xvm::VersionDB db;
    constexpr std::size_t kComponentCount = 100;
    for (std::size_t index = 0; index < kComponentCount; ++index) {
        const auto suffix = std::format("{:03}", index);
        const auto member = "member-" + suffix;
        const auto owner = "owner-" + suffix;
        db[member].type = "program";
        db[member].versions["1.0.0"].kind = "program";
        db[owner].type = "program";
        db[owner].versions["1.0.0"].kind = "program";
        db[member].bindings[owner]["1.0.0"] = "1.0.0";
        db[owner].bindings[member]["1.0.0"] = "1.0.0";
    }
    xlings::xvm::BindingSelectionResolver resolver{db};

    const auto first = resolver.resolve("member-000", "1.0.0");
    const auto last = resolver.resolve("member-099", "1.0.0");

    expect(fatal(static_cast<bool>(first.has_value())));
    expect(fatal(static_cast<bool>(last.has_value())));
    expect(eq(resolver.legacy_incoming_index_builds(), 1u));
}};

UTest XvmBindingSelectionErrorTest__ProviderResolutionRejectsPersistedIntegrityIssue{"XvmBindingSelectionErrorTest.ProviderResolutionRejectsPersistedIntegrityIssue", [] {
    auto corruptRoot = nlohmann::json::parse(R"({
        "path": "/provider",
        "kind": "group",
        "bindingGroup": {
            "provider": "repo:provider",
            "version": "1.0.0",
            "group": "provider-group",
            "rootTarget": "provider-root",
            "rootVersion": "1.0.0"
        },
        "bindingMembers": {
            "provider-root": "1.0.0",
            "tool": false
        }
    })");
    auto persisted = xlings::xvm::vdata_to_json(
        xlings::xvm::vdata_from_json(corruptRoot));
    xlings::xvm::VersionDB db;
    db["provider-root"].versions["1.0.0"] =
        xlings::xvm::vdata_from_json(persisted);

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue,
        "provider-root", "1.0.0");
    expect(ne(result.error().message.find(
                  "binding-member-version-not-string"), std::string::npos));
    expect(ne(result.error().message.find("/bindingMembers/tool"), std::string::npos));
}};

UTest XvmBindingSelectionErrorTest__LegacyResolutionRejectsPersistedIntegrityIssue{"XvmBindingSelectionErrorTest.LegacyResolutionRejectsPersistedIntegrityIssue", [] {
    auto corruptLegacy = nlohmann::json::parse(R"({
        "path": "/legacy",
        "bindingHeaders": [false]
    })");
    auto persisted = xlings::xvm::vdata_to_json(
        xlings::xvm::vdata_from_json(corruptLegacy));
    xlings::xvm::VersionDB db;
    db["legacy"].type = "program";
    db["legacy"].versions["1.0.0"] =
        xlings::xvm::vdata_from_json(persisted);

    auto result =
        xlings::xvm::resolve_binding_selection(db, "legacy", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue,
        "legacy", "1.0.0");
    expect(ne(result.error().message.find("binding-header-not-object"), std::string::npos));
    expect(ne(result.error().message.find("/bindingHeaders/0"), std::string::npos));
}};

UTest XvmBindingSelectionErrorTest__RejectsMissingStartingTarget{"XvmBindingSelectionErrorTest.RejectsMissingStartingTarget", [] {
    xlings::xvm::VersionDB db;

    auto result =
        xlings::xvm::resolve_binding_selection(db, "missing", "1.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::TargetNotFound,
        "missing", "1.0.0");
}};

UTest XvmBindingSelectionErrorTest__RejectsMissingStartingVersion{"XvmBindingSelectionErrorTest.RejectsMissingStartingVersion", [] {
    xlings::xvm::VersionDB db;
    db["tool"].versions["1.0.0"].path = "/tool";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "2.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound,
        "tool", "2.0.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsMissingRootVersion{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMissingRootVersion", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    db["root"].versions["14.2.0"].kind = "group";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound,
        "root", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRequiresRootSelfReference{"XvmBindingSelectionErrorTest.ProviderGroupRequiresRootSelfReference", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingGroup->rootTarget = "not-root";
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::RootReferenceMismatch,
        "root", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRequiresMatchingRootIdentity{"XvmBindingSelectionErrorTest.ProviderGroupRequiresMatchingRootIdentity", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto otherGroup = group;
    otherGroup.provider = "other:gcc";
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", otherGroup, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::GroupIdentityMismatch,
        "root", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRequiresRootInManifest{"XvmBindingSelectionErrorTest.ProviderGroupRequiresRootInManifest", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::RootMissingFromManifest,
        "root", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRequiresStartInManifest{"XvmBindingSelectionErrorTest.ProviderGroupRequiresStartInManifest", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::StartMemberMissing,
        "gcc", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsMissingManifestTarget{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMissingManifestTarget", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"missing", "15.1.0"},
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::TargetNotFound,
        "missing", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsMissingManifestVersion{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMissingManifestVersion", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };
    add_provider_group_member(
        db, "gcc", "14.2.0", group, "program", "gcc", "gcc");

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound,
        "gcc", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupRejectsMemberBackReference{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMemberBackReference", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };
    auto otherGroup = group;
    otherGroup.group = "other";
    add_provider_group_member(
        db, "gcc", "15.1.0", otherGroup, "program", "gcc", "gcc");

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::MemberReferenceMismatch,
        "gcc", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__ProviderGroupUsesPerVersionKind{"XvmBindingSelectionErrorTest.ProviderGroupUsesPerVersionKind", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "archive", "gcc", "gcc");
    db["gcc"].type = "program";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::UnsupportedKind,
        "gcc", "15.1.0");
}};

UTest XvmBindingSelectionErrorTest__LegacyRejectsMissingDestinationVersion{"XvmBindingSelectionErrorTest.LegacyRejectsMissingDestinationVersion", [] {
    xlings::xvm::VersionDB db;
    db["a"].type = "program";
    db["a"].versions["1"].path = "/a";
    db["b"].type = "program";
    db["b"].versions["1"].path = "/b";
    db["a"].bindings["b"]["1"] = "2";
    db["b"].bindings["a"]["2"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound, "b", "2");
}};

UTest XvmBindingSelectionErrorTest__LegacyRejectsAsymmetricEdge{"XvmBindingSelectionErrorTest.LegacyRejectsAsymmetricEdge", [] {
    xlings::xvm::VersionDB db;
    db["a"].type = "program";
    db["a"].versions["1"].path = "/a";
    db["b"].type = "program";
    db["b"].versions["1"].path = "/b";
    db["a"].bindings["b"]["1"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::AsymmetricEdge, "b", "1");
}};

UTest XvmBindingSelectionErrorTest__LegacyRejectsIncomingOnlyEdgeFromStartingNode{"XvmBindingSelectionErrorTest.LegacyRejectsIncomingOnlyEdgeFromStartingNode", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["peer"].type = "program";
    db["peer"].versions["1"].path = "/peer";
    db["peer"].bindings["tool"]["1"] = "1";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::AsymmetricEdge, "peer", "1");
}};

UTest XvmBindingSelectionErrorTest__LegacyIncomingEdgeRejectsMissingSourceVersion{"XvmBindingSelectionErrorTest.LegacyIncomingEdgeRejectsMissingSourceVersion", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["peer"].type = "program";
    db["peer"].versions["1"].path = "/peer";
    db["peer"].bindings["tool"]["2"] = "1";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound, "peer", "2");
}};

UTest XvmBindingSelectionErrorTest__LegacyIncomingEdgeReportsMismatchedReciprocalSourceExactly{"XvmBindingSelectionErrorTest.LegacyIncomingEdgeReportsMismatchedReciprocalSourceExactly", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["peer"].type = "program";
    db["peer"].versions["1"].path = "/peer/1";
    db["peer"].versions["2"].path = "/peer/2";
    db["peer"].bindings["tool"]["1"] = "1";
    db["tool"].bindings["peer"]["1"] = "2";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::AsymmetricEdge, "peer", "1");
}};

UTest XvmBindingSelectionErrorTest__LegacyRejectsSelfEdge{"XvmBindingSelectionErrorTest.LegacyRejectsSelfEdge", [] {
    xlings::xvm::VersionDB db;
    db["a"].type = "program";
    db["a"].versions["1"].path = "/a";
    db["a"].bindings["a"]["1"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::SelfEdge, "a", "1");
}};

UTest XvmBindingSelectionErrorTest__LegacyRejectsTargetVersionConflict{"XvmBindingSelectionErrorTest.LegacyRejectsTargetVersionConflict", [] {
    xlings::xvm::VersionDB db;
    for (const auto& [target, version] :
         std::vector<std::pair<std::string, std::string>>{
             {"a", "1"}, {"a", "2"}, {"b", "1"}, {"c", "1"}}) {
        db[target].type = "program";
        db[target].versions[version].path = "/" + target + "/" + version;
    }
    db["a"].bindings["b"]["1"] = "1";
    db["b"].bindings["a"]["1"] = "1";
    db["b"].bindings["c"]["1"] = "1";
    db["c"].bindings["b"]["1"] = "1";
    db["c"].bindings["a"]["1"] = "2";
    db["a"].bindings["c"]["2"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::ConflictingTargetVersion,
        "a", "2");
}};

UTest XvmBindingSelectionErrorTest__LegacyFallsBackToVInfoKind{"XvmBindingSelectionErrorTest.LegacyFallsBackToVInfoKind", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "archive";
    db["tool"].versions["1"].path = "/tool";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::UnsupportedKind,
        "tool", "1");
}};

UTest XvmBindingSelectionErrorTest__LegacyPrefersVDataKindOverVInfo{"XvmBindingSelectionErrorTest.LegacyPrefersVDataKindOverVInfo", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["tool"].versions["1"].kind = "archive";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::UnsupportedKind,
        "tool", "1");
}};

UTest XvmDbTest__AddVersionWithBinding{"XvmDbTest.AddVersionWithBinding", [] {
    xlings::xvm::VersionDB db;

    // Simulate installing gcc package: xim-gnu-gcc is the parent package,
    // gcc, g++, gcc-ar are binding targets
    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "gcc-ar", "gcc-15.1.0", "/pkg/gcc-15", "program", "gcc-ar", "gcc-ar", "", "xim-gnu-gcc@15.1.0");

    // Verify bidirectional bindings exist
    // xim-gnu-gcc should know about gcc, g++, gcc-ar
    auto* parent = xlings::xvm::get_vinfo(db, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(fatal(static_cast<bool>(parent->bindings.contains("gcc"))));
    expect(fatal(static_cast<bool>(parent->bindings.contains("g++"))));
    expect(fatal(static_cast<bool>(parent->bindings.contains("gcc-ar"))));
    expect(eq(parent->bindings.at("gcc").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("g++").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("gcc-ar").at("15.1.0"), "gcc-15.1.0"));

    // gcc should know about xim-gnu-gcc
    auto* gcc_info = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(fatal(static_cast<bool>(gcc_info->bindings.contains("xim-gnu-gcc"))));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("15.1.0"), "15.1.0"));

    // gcc-ar should know about xim-gnu-gcc with correct version mapping
    auto* ar_info = xlings::xvm::get_vinfo(db, "gcc-ar");
    expect(fatal(ne(ar_info, nullptr)));
    expect(fatal(static_cast<bool>(ar_info->bindings.contains("xim-gnu-gcc"))));
    expect(eq(ar_info->bindings.at("xim-gnu-gcc").at("gcc-15.1.0"), "15.1.0"));
}};

UTest XvmDbTest__AddVersionWithBindingMultipleVersions{"XvmDbTest.AddVersionWithBindingMultipleVersions", [] {
    xlings::xvm::VersionDB db;

    // Install gcc 15.1.0
    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");

    // Install gcc 14.2.0
    xlings::xvm::add_version(db, "xim-gnu-gcc", "14.2.0", "/pkg/gcc-14");
    xlings::xvm::add_version(db, "gcc", "14.2.0", "/pkg/gcc-14", "program", "gcc", "gcc", "", "xim-gnu-gcc@14.2.0");
    xlings::xvm::add_version(db, "g++", "14.2.0", "/pkg/gcc-14", "program", "g++", "g++", "", "xim-gnu-gcc@14.2.0");

    // Parent should have version mappings for both versions
    auto* parent = xlings::xvm::get_vinfo(db, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(eq(parent->bindings.at("gcc").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("gcc").at("14.2.0"), "14.2.0"));
    expect(eq(parent->bindings.at("g++").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("g++").at("14.2.0"), "14.2.0"));

    // Each child should map back to both parent versions
    auto* gcc_info = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("15.1.0"), "15.1.0"));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("14.2.0"), "14.2.0"));
}};

UTest XvmExactRemovalTest__RemovesOnlyExactVersionReciprocalEdges{"XvmExactRemovalTest.RemovesOnlyExactVersionReciprocalEdges", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain-15");
    xlings::xvm::add_version(
        db, "cc", "15.1.0", "/pkg/toolchain-15",
        "program", "cc-15", "cc", "", "toolchain@15.1.0");
    xlings::xvm::add_version(
        db, "toolchain", "14.2.0", "/pkg/toolchain-14");
    xlings::xvm::add_version(
        db, "cc", "14.2.0", "/pkg/toolchain-14",
        "program", "cc-14", "cc", "", "toolchain@14.2.0");

    expect(fatal(static_cast<bool>(xlings::xvm::remove_version(db, "cc", "15.1.0").has_value())));

    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(!static_cast<bool>(db.at("cc").versions.contains("15.1.0")));
    expect(static_cast<bool>(db.at("cc").versions.contains("14.2.0")));
    expect(fatal(static_cast<bool>(db.at("cc").bindings.contains("toolchain"))));
    expect(eq(db.at("cc").bindings.at("toolchain").size(), 1u));
    expect(eq(db.at("cc").bindings.at("toolchain").at("14.2.0"), "14.2.0"));

    expect(fatal(static_cast<bool>(db.at("toolchain").bindings.contains("cc"))));
    expect(eq(db.at("toolchain").bindings.at("cc").size(), 1u));
    expect(eq(db.at("toolchain").bindings.at("cc").at("14.2.0"), "14.2.0"));
}};

UTest XvmExactRemovalTest__AmbiguousBareVersionFailsWithoutMutation{"XvmExactRemovalTest.AmbiguousBareVersionFailsWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "cc", "1.0.0", "/pkg/repo-a", "program",
        "cc-a", "cc", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "1.0.0", "/pkg/repo-b", "program",
        "cc-b", "cc", "repo-b");
    const auto before = xlings::xvm::versions_to_json(db);

    auto result = xlings::xvm::remove_version(db, "cc", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AmbiguousVersion));
    expect(eq(result.error().target, "cc"));
    expect(eq(result.error().version, "1.0.0"));
    expect(static_cast<bool>(result.error().peerTarget.empty()));
    expect(static_cast<bool>(result.error().peerVersion.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), before));
}};

UTest XvmRemovalBatchTest__LateAsymmetricEdgeFailsWithoutPartialMutation{"XvmRemovalBatchTest.LateAsymmetricEdgeFailsWithoutPartialMutation", [] {
    xlings::xvm::VersionDB db;
    db["safe"].versions["repo:safe-1"].path = "/pkg/safe";
    db["a"].versions["repo:a-1"].path = "/pkg/a";
    db["b"].versions["repo:b-1"].path = "/pkg/b";
    db["a"].bindings["b"]["repo:a-1"] = "repo:b-1";
    db["b"].bindings["a"]["repo:b-1"] = "repo:wrong-a";
    xlings::xvm::Workspace workspace{
        {"safe", "repo:safe-1"},
        {"a", "repo:a-1"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"safe", {"repo:safe-1"}},
        {"a", {"repo:a-1"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "safe",
            .version = "repo:safe-1",
        },
        {
            .op = "remove",
            .name = "a",
            .version = "repo:a-1",
        },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AsymmetricEdge));
    expect(eq(result.error().target, "a"));
    expect(eq(result.error().version, "repo:a-1"));
    expect(eq(result.error().peerTarget, "b"));
    expect(eq(result.error().peerVersion, "repo:b-1"));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};
