// tests/unit/test_xvm_doctor.cpp — what doctor can see and explain: dangling edges, binding state, error
// kinds, and the legacy header directory.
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
import xlings.core.xvm.owner;
import xlings.core.xvm.lock;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.shim;
import xlings.core.xvm.commands;
import xlings.core.xvm.materialize;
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


import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
// These fixtures store absolute payload paths, so there is no `${XLINGS_HOME}`
// to expand and the home is genuinely irrelevant here. Named rather than
// written as `{}` at 50 call sites so that "no home" reads as a decision.
constexpr std::string_view kNoHome{};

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
// Dangling legacy binding edges
//
// Found by finally running the real-toolchain check the plan had carried
// since the start and never executed. On a real installation `gcc@15.1.0`
// carries a pairwise edge to `xim-gnu-gcc@15.1.0`, an anchor registered only
// at 16.1.0. `xlings use gcc 15.1.0` works on 0.4.68 and is refused on
// 0.4.70 with "a member of this release is registered at no such version" --
// and `doctor` did not report it, `--fix` could not repair it, so reinstall
// was the only way out. For an upgrade sold as seamless, that is the
// opposite.
//
// The edge names a version that does not exist, so it cannot describe a
// member anyone could switch to. Dropping it is repair without guessing,
// which is what separates it from an incoherent release.
// ============================================================

namespace {

// gcc@15.1.0 bound to an anchor that only exists at 16.1.0 -- the shape
// found on a real machine.
xlings::xvm::VersionDB dangling_edge_db_() {
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["15.1.0"].path = "/pkg/gcc/15.1.0/bin";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["xim-gnu-gcc"].type = "program";
    db["xim-gnu-gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0";
    // Legacy pairwise edges, as registration writes them.
    db["gcc"].bindings["xim-gnu-gcc"]["15.1.0"] = "15.1.0";   // dangling
    db["gcc"].bindings["xim-gnu-gcc"]["16.1.0"] = "16.1.0";   // fine
    db["xim-gnu-gcc"].bindings["gcc"]["16.1.0"] = "16.1.0";   // fine
    return db;
}

}  // namespace

UTest XvmDanglingEdge__TheRefusalIsReproducedBeforeAnythingIsFixed{"XvmDanglingEdge.TheRefusalIsReproducedBeforeAnythingIsFixed", [] {
    const auto db = dangling_edge_db_();
    // This is the user-visible symptom: a version that resolved on 0.4.68.
    auto plan = xlings::xvm::plan_use_switch(db, {}, "gcc", "15.1.0", kNoHome);
    expect(fatal(!static_cast<bool>(plan.has_value())))
        << "the failing state under test no longer reproduces";
    expect(eq(plan.error().code, "xvm-binding-version-missing"));
}};

UTest XvmDanglingEdge__DoctorReportsIt{"XvmDanglingEdge.DoctorReportsIt", [] {
    const auto db = dangling_edge_db_();
    const auto findings = xlings::xvm::inspect_binding_state(db, {});

    const auto it = std::ranges::find_if(findings, [](const auto& f) {
        return f.code == "xvm-legacy-edge-dangling";
    });
    expect(fatal(ne(it, findings.end())))
        << "a state that blocks `use` was invisible to doctor";
    expect(eq(it->target, "gcc"));
    expect(eq(it->version, "15.1.0"));
    expect(!static_cast<bool>(it->hint.empty()))
        << "a finding the user cannot act on is not an improvement";
}};

UTest XvmDanglingEdge__PruningDropsOnlyTheEdgeThatNamesNothing{"XvmDanglingEdge.PruningDropsOnlyTheEdgeThatNamesNothing", [] {
    auto db = dangling_edge_db_();
    const auto plan = xlings::xvm::plan_dangling_edge_pruning(db);
    expect(fatal(eq(plan.edges.size(), 1u))) << "healthy edges must not be touched";
    expect(eq(plan.edges[0].target, "gcc"));
    expect(eq(plan.edges[0].version, "15.1.0"));
    expect(eq(plan.edges[0].peerTarget, "xim-gnu-gcc"));
    expect(eq(plan.edges[0].peerVersion, "15.1.0"));

    expect(eq(xlings::xvm::apply_dangling_edge_pruning(db, plan), 1u));
    // The 16.1.0 edges survive in both directions.
    expect(eq(db.at("gcc").bindings.at("xim-gnu-gcc").at("16.1.0"), "16.1.0"));
    expect(eq(db.at("xim-gnu-gcc").bindings.at("gcc").at("16.1.0"), "16.1.0"));
    expect(!static_cast<bool>(db.at("gcc").bindings.at("xim-gnu-gcc").contains("15.1.0")));
}};

UTest XvmDanglingEdge__AfterPruningTheSwitchWorksAgain{"XvmDanglingEdge.AfterPruningTheSwitchWorksAgain", [] {
    auto db = dangling_edge_db_();
    xlings::xvm::apply_dangling_edge_pruning(
        db, xlings::xvm::plan_dangling_edge_pruning(db));

    auto plan = xlings::xvm::plan_use_switch(db, {}, "gcc", "15.1.0", kNoHome);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().what;
    // gcc@15.1.0 stands alone once the edge to the missing anchor is gone --
    // which is what 0.4.68 did, and what the user expects.
    expect(eq(plan->members.size(), 1u));
    expect(eq(plan->members.at("gcc"), "15.1.0"));
    // 16.1.0 still resolves as a release, so pruning did not flatten
    // everything into standalone entries.
    auto still = xlings::xvm::plan_use_switch(db, {}, "gcc", "16.1.0", kNoHome);
    expect(fatal(static_cast<bool>(still.has_value()))) << still.error().what;
    expect(eq(still->members.size(), 2u));
}};

// An edge recorded under a version that is not registered is pruned too.
//
// This used to assert the opposite, on the reasoning that resolution always
// starts from a real (target, version) so such an edge can never be reached.
// The reasoning is wrong, and the way it is wrong is expensive: the owner
// version becomes real the moment an install registers it, and the edge is
// then walked during the batch's own validation -- which fails with "legacy
// binding source version is missing" and refuses the whole registration.
//
// Measured by differential on a real home: `xim-musl-gnu-gcc` carried five
// edges keyed at `15.1.0-musl` while only `15.1.0` was registered. Same slice,
// same command -- `xlings install xim:musl-gcc@15.1.0` failed with the edges
// present and succeeded with them removed. Nothing reported them, no repair
// touched them, and `--fix` reacted to the failing install by removing the
// package.
UTest XvmDanglingEdge__EdgesKeyedAtAnUnregisteredOwnerVersionArePruned{"XvmDanglingEdge.EdgesKeyedAtAnUnregisteredOwnerVersionArePruned", [] {
    auto db = dangling_edge_db_();
    db["gcc"].bindings["ghost"]["9.9.9"] = "9.9.9";  // owner version absent

    const auto plan = xlings::xvm::plan_dangling_edge_pruning(db);
    const auto pruned = std::ranges::any_of(plan.edges, [](const auto& edge) {
        return edge.target == "gcc" && edge.version == "9.9.9"
            && edge.peerTarget == "ghost";
    });
    expect(static_cast<bool>(pruned)) << "left an edge that blocks every future install of "
                           "its owner";

    xlings::xvm::apply_dangling_edge_pruning(db, plan);
    const auto edgeIt = db.at("gcc").bindings.find("ghost");
    expect(static_cast<bool>(edgeIt == db.at("gcc").bindings.end()
                || !edgeIt->second.contains("9.9.9")));
}};

// ...and a healthy edge under a registered owner version is untouched, so the
// widened rule cannot start eating live releases.
UTest XvmDanglingEdge__EdgesUnderARegisteredOwnerVersionSurvive{"XvmDanglingEdge.EdgesUnderARegisteredOwnerVersionSurvive", [] {
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["g++"].type = "program";
    db["g++"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["gcc"].bindings["g++"]["16.1.0"] = "16.1.0";
    db["g++"].bindings["gcc"]["16.1.0"] = "16.1.0";
    db["gcc"].versions["15.1.0"].path = "/pkg/gcc/15.1.0/bin";
    db["g++"].versions["15.1.0"].path = "/pkg/gcc/15.1.0/bin";
    db["gcc"].bindings["g++"]["15.1.0"] = "15.1.0";
    db["g++"].bindings["gcc"]["15.1.0"] = "15.1.0";

    expect(static_cast<bool>(xlings::xvm::plan_dangling_edge_pruning(db).empty()));
}};

UTest XvmDanglingEdge__AHealthyDatabaseYieldsNoPruning{"XvmDanglingEdge.AHealthyDatabaseYieldsNoPruning", [] {
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["g++"].type = "program";
    db["g++"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["gcc"].bindings["g++"]["16.1.0"] = "16.1.0";
    db["g++"].bindings["gcc"]["16.1.0"] = "16.1.0";

    expect(static_cast<bool>(xlings::xvm::plan_dangling_edge_pruning(db).empty()));
}};

// ============================================================
// inspect_binding_state — name the entry that made `use` refuse
//
// The selection layer fails closed, so a bad group makes `xlings use`
// refuse. Until doctor could name the offending entry that refusal was a
// dead end: doctor reported shims and payloads only, and the user was left
// reading versions.json by hand.

namespace {

// One provider release, rooted at the first member.
void inspect_group_(xlings::xvm::VersionDB& db,
                    std::string_view provider,
                    std::string_view providerVersion,
                    const std::vector<std::pair<std::string, std::string>>& members) {
    const auto& [rootTarget, rootVersion] = members.front();
    const xlings::xvm::BindingGroupRef ref{
        .provider = std::string(provider),
        .providerVersion = std::string(providerVersion),
        .group = std::string(provider),
        .rootTarget = rootTarget,
        .rootVersion = rootVersion,
    };
    std::map<std::string, std::string> manifest;
    for (const auto& [t, v] : members) manifest[t] = v;
    for (const auto& [t, v] : members) {
        auto& info = db[t];
        if (info.type.empty()) info.type = "program";
        auto& data = info.versions[v];
        data.path = "/pkg";
        data.kind = "program";
        data.bindingGroup = ref;
    }
    auto& root = db[rootTarget].versions[rootVersion];
    root.bindingMembers = manifest;
    root.bindingMembersDeclared = true;
}

bool has_code_(const std::vector<xlings::xvm::BindingFinding>& findings,
               std::string_view code) {
    return std::ranges::any_of(findings, [&](const auto& f) {
        return f.code == code;
    });
}

}  // namespace

UTest XvmInspect__CleanStateReportsNothing{"XvmInspect.CleanStateReportsNothing", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    const xlings::xvm::Workspace ws{{"gcc", "15.1.0"}, {"g++", "15.1.0"}};

    expect(static_cast<bool>(xlings::xvm::inspect_binding_state(db, ws).empty()));
}};

UTest XvmInspect__NamesTheCorruptFieldAndItsEntry{"XvmInspect.NamesTheCorruptFieldAndItsEntry", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0", {{"gcc", "15.1.0"}});
    db.at("gcc").versions.at("15.1.0").bindingIntegrityIssues = {
        {.code = "binding-group-field-invalid", .path = "/bindingGroup/rootVersion"},
    };

    const auto findings =
        xlings::xvm::inspect_binding_state(db, {{"gcc", "15.1.0"}});

    expect(fatal(!static_cast<bool>(findings.empty())));
    const auto& first = findings.front();
    expect(eq(first.code, "xvm-binding-metadata-corrupt"));
    expect(eq(first.target, "gcc"));
    // The JSON Pointer is the whole point: it is what turns "your state is
    // bad" into something a user can actually go and look at.
    expect(eq(first.field, "/bindingGroup/rootVersion"));
    expect(!static_cast<bool>(first.hint.empty()));
}};

UTest XvmInspect__ReportsAReleaseWithAMissingMember{"XvmInspect.ReportsAReleaseWithAMissingMember", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db.at("g++").versions.erase("15.1.0");

    const auto findings =
        xlings::xvm::inspect_binding_state(db, {{"gcc", "15.1.0"}});

    expect(static_cast<bool>(has_code_(findings, "xvm-binding-version-missing")))
        << "a dangling member must be named, not just make `use` refuse";
}};

UTest XvmInspect__ReportsAnIncoherentActiveRelease{"XvmInspect.ReportsAnIncoherentActiveRelease", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    inspect_group_(db, "pkgindex:gcc", "16.1.0",
                   {{"gcc", "16.1.0"}, {"g++", "16.1.0"}});

    // The exact state the release train exists to prevent: same names,
    // different releases, and nothing on the surface says so.
    const auto findings = xlings::xvm::inspect_binding_state(
        db, {{"gcc", "15.1.0"}, {"g++", "16.1.0"}});

    expect(static_cast<bool>(has_code_(findings, "xvm-active-group-incoherent")));
    const auto incoherent = std::ranges::find_if(findings, [](const auto& f) {
        return f.code == "xvm-active-group-incoherent";
    });
    expect(ne(incoherent->hint.find("xlings use"), std::string::npos))
        << "the hint has to name the command that fixes it";
}};

UTest XvmInspect__ReportsAnActiveVersionThatIsNotRegistered{"XvmInspect.ReportsAnActiveVersionThatIsNotRegistered", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0", {{"gcc", "15.1.0"}});

    const auto findings =
        xlings::xvm::inspect_binding_state(db, {{"gcc", "99.0.0"}});

    expect(static_cast<bool>(has_code_(findings, "xvm-active-version-missing")));
}};

// A target is a program name, not a package: the hint must not send the user
// to `xlings install c++`, which installs nothing they meant.
UTest XvmInspect__TheUnregisteredActiveHintDoesNotTreatTheTargetAsAPackage{"XvmInspect.TheUnregisteredActiveHintDoesNotTreatTheTargetAsAPackage", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:llvm", "23.1.3", {{"c++", "23.1.3"}});

    const auto findings =
        xlings::xvm::inspect_binding_state(db, {{"c++", "16.1.0"}});

    const auto missing = std::ranges::find_if(findings, [](const auto& f) {
        return f.code == "xvm-active-version-missing";
    });
    expect(fatal(ne(missing, findings.end())));
    expect(eq(missing->hint.find("xlings install c++"), std::string::npos)) << missing->hint;
    expect(ne(missing->hint.find("xlings self doctor --fix"), std::string::npos)) << missing->hint;
}};

// The user's home (mcpp design 2026-10-17): gcc's `c++@16.1.0` active and in
// installed[], its registration gone, llvm's `c++@23.1.3` registered. The
// scope repair -- doctor's and every metadata transaction's -- drops exactly
// the two references into nothing and leaves everything registered alone.
UTest XvmInspect__ScopeReferenceRepairDropsOnlyWhatHasNoRegistration{"XvmInspect.ScopeReferenceRepairDropsOnlyWhatHasNoRegistration", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:llvm", "23.1.3", {{"c++", "23.1.3"}, {"clang", "23.1.3"}});

    const xlings::xvm::Workspace active{{"c++", "16.1.0"}, {"clang", "23.1.3"}};
    const xlings::xvm::WorkspaceInstalled installed{
        {"c++", {"23.1.3", "16.1.0"}}, {"clang", {"23.1.3"}}};
    const auto plan = xlings::xvm::plan_scope_reference_repair(db, active, installed);

    expect(eq(plan.deactivate, std::vector<std::string>{"c++"}));
    expect(fatal(eq(plan.dropInstalled.size(), 1u)));
    expect(eq(plan.dropInstalled[0], std::make_pair(std::string("c++"), std::string("16.1.0"))));

    xlings::xvm::SubosWorkspace scope{.active = active, .installed = installed};
    expect(eq(xlings::xvm::apply_subos_metadata_repair(scope, plan), 2u));
    expect(!static_cast<bool>(scope.active.contains("c++")));
    expect(eq(scope.active.at("clang"), "23.1.3"));
    expect(eq(scope.installed.at("c++"), std::vector<std::string>{"23.1.3"}));

    // A coherent scope plans nothing: the normalization is free where nothing
    // is wrong.
    expect(static_cast<bool>(xlings::xvm::plan_scope_reference_repair(db, scope.active, scope.installed)
                    .deactivate.empty()));
}};

UTest XvmInspect__ABrokenReleaseIsReportedOncePerRelease{"XvmInspect.ABrokenReleaseIsReportedOncePerRelease", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}, {"gcc-ar", "15.1.0"}});
    db.at("gcc-ar").versions.erase("15.1.0");

    const auto findings = xlings::xvm::inspect_binding_state(db, {});

    // Five members short one member is one problem. Reporting it per member
    // buries everything else in the output.
    expect(eq(std::ranges::count_if(findings, [](const auto& f) {
                  return f.code == "xvm-binding-version-missing";
              }), 1));
}};

UTest XvmInspect__LegacyStateWithoutGroupsIsNotFlagged{"XvmInspect.LegacyStateWithoutGroupsIsNotFlagged", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1.0.0"].path = "/pkg";
    db["tool"].versions["1.0.0"].kind = "program";

    // Pre-0.4.70 databases carry no group metadata at all. They are not
    // broken, and doctor must not tell users otherwise.
    expect(static_cast<bool>(xlings::xvm::inspect_binding_state(db, {{"tool", "1.0.0"}}).empty()));
}};

UTest XvmInspect__DeactivationTakesDownEveryMemberOfAnIncoherentRelease{"XvmInspect.DeactivationTakesDownEveryMemberOfAnIncoherentRelease", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}, {"gcc-ar", "15.1.0"}});
    inspect_group_(db, "pkgindex:gcc", "16.1.0",
                   {{"gcc", "16.1.0"}, {"g++", "16.1.0"}, {"gcc-ar", "16.1.0"}});
    const xlings::xvm::Workspace ws{
        {"gcc", "15.1.0"}, {"g++", "16.1.0"}, {"gcc-ar", "15.1.0"}};

    const auto plan = xlings::xvm::plan_incoherent_deactivation(db, ws);

    // Leaving the agreeing members active would just swap one incoherent
    // state for another, so the whole release comes down.
    expect(static_cast<bool>(plan.targets.contains("gcc")));
    expect(static_cast<bool>(plan.targets.contains("g++")));
    expect(static_cast<bool>(plan.targets.contains("gcc-ar")));
    expect(ne(plan.targets.at("gcc").find("pkgindex:gcc@"), std::string::npos))
        << "the plan must say which release the target belonged to";
}};

UTest XvmInspect__DeactivationLeavesACoherentWorkspaceAlone{"XvmInspect.DeactivationLeavesACoherentWorkspaceAlone", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    const xlings::xvm::Workspace ws{{"gcc", "15.1.0"}, {"g++", "15.1.0"}};

    expect(static_cast<bool>(xlings::xvm::plan_incoherent_deactivation(db, ws).targets.empty()));
}};

UTest XvmInspect__DeactivationIgnoresUnresolvableReleases{"XvmInspect.DeactivationIgnoresUnresolvableReleases", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db.at("g++").versions.erase("15.1.0");

    // A release that does not resolve is a different problem, and repairing
    // it means dropping stored metadata. --fix must not do that silently.
    expect(static_cast<bool>(xlings::xvm::plan_incoherent_deactivation(db, {{"gcc", "15.1.0"}})
            .targets.empty()));
}};

UTest XvmInspect__DeactivationLeavesUngroupedTargetsAlone{"XvmInspect.DeactivationLeavesUngroupedTargetsAlone", [] {
    xlings::xvm::VersionDB db;
    inspect_group_(db, "pkgindex:gcc", "15.1.0",
                   {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db["editor"].type = "program";
    db["editor"].versions["1.0.0"].path = "/pkg";
    db["editor"].versions["1.0.0"].kind = "program";
    const xlings::xvm::Workspace ws{
        {"gcc", "15.1.0"}, {"g++", "16.1.0"}, {"editor", "1.0.0"}};

    const auto plan = xlings::xvm::plan_incoherent_deactivation(db, ws);

    // An unrelated single package must not be collateral damage.
    expect(!static_cast<bool>(plan.targets.contains("editor")));
}};

// ============================================================
// XvmUserError — every failure kind is explainable
//
// Failing closed is only useful if the person on the other side is told what
// happened and what to do. These tests hold the line that no error kind can
// reach a user as an unexplained "install failed": each maps to a stable
// code and a hint that names an action.

namespace {

template <typename Kind>
void expect_every_kind_described_(const std::vector<Kind>& kinds,
                                  std::string_view label) {
    std::set<std::string_view> codes;
    for (const auto kind : kinds) {
        const auto described = xlings::xvm::describe_kind(kind);
        expect(ne(described.code, xlings::xvm::kUnclassifiedCode))
            << label << " kind " << static_cast<int>(kind)
            << " has no user-facing description";
        expect(!static_cast<bool>(described.hint.empty()))
            << label << " kind " << static_cast<int>(kind) << " has no hint";
        expect(static_cast<bool>(described.code.starts_with("xvm-")))
            << "code should be namespaced: " << described.code;
        expect(static_cast<bool>(codes.insert(described.code).second))
            << "duplicate code " << described.code
            << " — codes are searchable identifiers and must be unique";
    }
    expect(eq(codes.size(), kinds.size()));
}

}  // namespace

UTest XvmUserError__EveryRegistrationKindHasACodeAndHint{"XvmUserError.EveryRegistrationKindHasACodeAndHint", [] {
    using K = xlings::xvm::RegistrationErrorKind;
    expect_every_kind_described_<K>(
        {K::InvalidBatchIdentity, K::InvalidNodeIdentity, K::InvalidNodePayload,
         K::InvalidBindingIdentity, K::DuplicateNode, K::RootNotInBatch,
         K::SelfBinding, K::GroupConflict, K::VersionKeySpellingConflict,
         K::TargetVersionConflict,
         K::OwnershipConflict, K::LegacyPayloadMismatch,
         K::IncompleteLegacyComponent, K::IncompleteOwnedGroup,
         K::InvalidHeader, K::HeaderGroupNotFound, K::HeaderAmbiguous,
         K::BindingValidationFailed},
        "RegistrationErrorKind");
}};

UTest XvmUserError__EveryRemovalKindHasACodeAndHint{"XvmUserError.EveryRemovalKindHasACodeAndHint", [] {
    using K = xlings::xvm::RemovalErrorKind;
    expect_every_kind_described_<K>(
        {K::VersionNotFound, K::AmbiguousVersion, K::AsymmetricEdge,
         K::SelectionInvalid, K::ProviderRequired, K::ProviderMismatch,
         K::ProviderVersionNotFound, K::VersionMismatch},
        "RemovalErrorKind");
}};

UTest XvmUserError__EveryBindingKindHasACodeAndHint{"XvmUserError.EveryBindingKindHasACodeAndHint", [] {
    using K = xlings::xvm::BindingErrorKind;
    expect_every_kind_described_<K>(
        {K::InvalidGraph, K::TargetNotFound, K::VersionNotFound,
         K::RootReferenceMismatch, K::GroupIdentityMismatch,
         K::RootMissingFromManifest, K::StartMemberMissing,
         K::MemberReferenceMismatch, K::UnsupportedKind, K::SelfEdge,
         K::AsymmetricEdge, K::ConflictingTargetVersion,
         K::PartialProviderMetadata, K::ProviderMetadataInLegacyGraph,
         K::MetadataIntegrityIssue},
        "BindingErrorKind");
}};

UTest XvmUserError__RenderCarriesEveryFieldTheUserNeeds{"XvmUserError.RenderCarriesEveryFieldTheUserNeeds", [] {
    const xlings::xvm::RegistrationError error{
        .kind = xlings::xvm::RegistrationErrorKind::OwnershipConflict,
        .path = "/nodes/2",
        .target = "gcc",
        .version = "15.1.0",
        .message = "exact registration is owned by 'pkgindex:llvm@20.1.7'",
    };

    const auto rendered = xlings::xvm::render(
        xlings::xvm::describe(error, "pkgindex:gcc@15.1.0"), true);

    expect(ne(rendered.find("owned by 'pkgindex:llvm@20.1.7'"), std::string::npos));
    expect(ne(rendered.find("xvm-ownership-conflict"), std::string::npos));
    expect(ne(rendered.find("pkgindex:gcc@15.1.0"), std::string::npos));
    expect(ne(rendered.find("gcc@15.1.0"), std::string::npos));
    expect(ne(rendered.find("/nodes/2"), std::string::npos));
    expect(ne(rendered.find("uninstall that package first"), std::string::npos));
    expect(ne(rendered.find("nothing was changed"), std::string::npos));
}};

UTest XvmUserError__NothingWasChangedIsOnlyClaimedWhenAsked{"XvmUserError.NothingWasChangedIsOnlyClaimedWhenAsked", [] {
    const xlings::xvm::RemovalError error{
        .kind = xlings::xvm::RemovalErrorKind::AmbiguousVersion,
        .target = "cc",
        .version = "1.0",
        .message = "bare removal version '1.0' matches 2 stored versions",
    };

    // The line is a promise about stored state, so it must never appear
    // unless the caller vouched for it.
    expect(eq(xlings::xvm::render(xlings::xvm::describe(error), false)
                  .find("nothing was changed"), std::string::npos));
}};

UTest XvmUserError__PeerOfAnAsymmetricEdgeIsShown{"XvmUserError.PeerOfAnAsymmetricEdgeIsShown", [] {
    const xlings::xvm::RemovalError error{
        .kind = xlings::xvm::RemovalErrorKind::AsymmetricEdge,
        .target = "gcc",
        .version = "15.1.0",
        .peerTarget = "g++",
        .peerVersion = "15.1.0",
        .message = "removal binding edge is not reciprocal",
    };

    // Without the peer the message names only one side of a two-sided
    // problem, which is not enough to go look at anything.
    expect(ne(xlings::xvm::render(xlings::xvm::describe(error), true)
                  .find("peer g++@15.1.0"), std::string::npos));
}};

// ============================================================
// attach_legacy_header_dir — keep `xlings use` able to swap headers
//
// xvm::cmd_use decides whether to swap the sysroot headers by reading
// VData::includedir of the target it was given (commands.cppm). Before the
// registration batch existed, the installer set that field directly for
// every `headers` op. The batch does not carry it, so without this the
// field stays empty on every freshly installed package and switching
// versions silently stops moving headers — the install-time copy still
// happens, so the breakage only shows up on the *second* version.
//
// Restores the field with one deliberate difference from the pre-batch
// behavior: it never brings a target or a version into existence. The old
// code used operator[] on both maps, so a `headers` op for a package that
// registers no target of its own would materialize a phantom entry with no
// path and no kind. That is exactly the class of state the binding-group
// work exists to prevent.

namespace {

xlings::xim::XpkgFilesystemEffect header_effect_(std::string sourceDir) {
    return {
        .kind = xlings::xim::XpkgFilesystemEffectKind::InstallHeaders,
        .sourceDir = std::move(sourceDir),
    };
}

xlings::xvm::VersionDB db_with_(const std::string& target,
                                const std::string& version) {
    xlings::xvm::VersionDB db;
    auto& info = db[target];
    info.type = "program";
    auto& data = info.versions[version];
    data.path = "/xpkgs/" + target + "/" + version;
    data.kind = "program";
    return db;
}

}  // namespace

UTest LegacyHeaderDir__SetsIncludedirOnThePackageVersion{"LegacyHeaderDir.SetsIncludedirOnThePackageVersion", [] {
    auto db = db_with_("gcc", "15.1.0");
    const std::vector<xlings::xim::XpkgFilesystemEffect> effects{
        header_effect_("/xpkgs/gcc/15.1.0/include"),
    };

    expect(eq(xlings::xim::attach_legacy_header_dir(db, "gcc", "15.1.0", effects), 1u));
    expect(eq(db.at("gcc").versions.at("15.1.0").includedir, "/xpkgs/gcc/15.1.0/include"));
}};

UTest LegacyHeaderDir__DoesNotCreateAPhantomTarget{"LegacyHeaderDir.DoesNotCreateAPhantomTarget", [] {
    xlings::xvm::VersionDB db;
    const std::vector<xlings::xim::XpkgFilesystemEffect> effects{
        header_effect_("/xpkgs/headers-only/1.0/include"),
    };

    expect(eq(xlings::xim::attach_legacy_header_dir(db, "headers-only", "1.0", effects), 0u));
    expect(static_cast<bool>(db.empty())) << "a headers op invented a target entry";
}};

UTest LegacyHeaderDir__DoesNotCreateAPhantomVersion{"LegacyHeaderDir.DoesNotCreateAPhantomVersion", [] {
    auto db = db_with_("gcc", "16.1.0");
    const std::vector<xlings::xim::XpkgFilesystemEffect> effects{
        header_effect_("/xpkgs/gcc/15.1.0/include"),
    };

    expect(eq(xlings::xim::attach_legacy_header_dir(db, "gcc", "15.1.0", effects), 0u));
    expect(!static_cast<bool>(db.at("gcc").versions.contains("15.1.0")))
        << "a headers op invented a version entry";
    expect(eq(db.at("gcc").versions.size(), 1u));
}};

UTest LegacyHeaderDir__LastHeadersEffectWins{"LegacyHeaderDir.LastHeadersEffectWins", [] {
    auto db = db_with_("gcc", "15.1.0");
    const std::vector<xlings::xim::XpkgFilesystemEffect> effects{
        header_effect_("/first/include"),
        header_effect_("/second/include"),
    };

    // Matches the pre-batch behavior: the installer assigned per op, so the
    // last `headers` op of a recipe was the one that stuck.
    expect(eq(xlings::xim::attach_legacy_header_dir(db, "gcc", "15.1.0", effects), 1u));
    expect(eq(db.at("gcc").versions.at("15.1.0").includedir, "/second/include"));
}};

UTest LegacyHeaderDir__IgnoresNonHeaderEffects{"LegacyHeaderDir.IgnoresNonHeaderEffects", [] {
    auto db = db_with_("gcc", "15.1.0");
    const std::vector<xlings::xim::XpkgFilesystemEffect> effects{
        {
            .kind = xlings::xim::XpkgFilesystemEffectKind::ProgramShim,
            .target = "gcc",
            .version = "15.1.0",
        },
        {
            .kind = xlings::xim::XpkgFilesystemEffectKind::RemoveHeaders,
            .sourceDir = "/stale/include",
        },
    };

    expect(eq(xlings::xim::attach_legacy_header_dir(db, "gcc", "15.1.0", effects), 0u));
    expect(static_cast<bool>(db.at("gcc").versions.at("15.1.0").includedir.empty()));
}};

// ============================================================
// Sysroot ownership: what xlings put there vs what it found
//
// Derived rather than recorded. The 0.4.70 design asks for a persisted
// ledger and in the same breath says it is derived data, kept only so the
// reconciler can skip a full scan -- and there is no reconciler yet. For a
// question that is *about* whether the filesystem matches the records, a
// second record that can drift from both is the wrong thing to add.
// ============================================================

namespace {

constexpr std::string_view kPayloadRoot = "/home/u/.xlings/data/xpkgs";

xlings::xvm::VersionDB owned_db_() {
    xlings::xvm::VersionDB db;
    auto& files = db["demo.files.1"];
    files.type = "files";
    auto& data = files.versions["1.0.0"];
    data.kind = "files";
    data.path = "/home/u/.xlings/data/xpkgs/xim-x-demo/1.0.0";
    data.fileSrc = "include/demo.h";
    data.fileDst = "usr/include/demo.h";
    return db;
}

}  // namespace

UTest XvmSysrootOwnership__ALinkIntoThePayloadStoreIsOurs{"XvmSysrootOwnership.ALinkIntoThePayloadStoreIsOurs", [] {
    const std::vector<xlings::xvm::SysrootEntry> entries{
        {.path = "usr/include/demo.h",
         .linkTarget = "/home/u/.xlings/data/xpkgs/xim-x-demo/1.0.0/include/demo.h"},
    };
    const auto findings = xlings::xvm::inspect_sysroot_ownership(
        owned_db_(), {{"demo.files.1", "1.0.0"}}, entries, kPayloadRoot);
    expect(static_cast<bool>(findings.empty()))
        << "a materialized asset was reported as someone else's";
}};

UTest XvmSysrootOwnership__ARealFileWhereALinkWasDeclaredIsDrift{"XvmSysrootOwnership.ARealFileWhereALinkWasDeclaredIsDrift", [] {
    // Declared, but what is on disk is not our link -- something replaced it.
    const std::vector<xlings::xvm::SysrootEntry> entries{
        {.path = "usr/include/demo.h", .linkTarget = ""},
    };
    const auto findings = xlings::xvm::inspect_sysroot_ownership(
        owned_db_(), {{"demo.files.1", "1.0.0"}}, entries, kPayloadRoot);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings[0].code, "xvm-sysroot-drift"));
    // Drift is actionable and current, so it is not a mere notice.
    expect(eq(findings[0].severity, xlings::xvm::BindingSeverity::Broken));
    expect(ne(findings[0].hint.find("xlings use demo.files.1"), std::string::npos));
}};

UTest XvmSysrootOwnership__AnUnclaimedEntryIsANoticeNotABreak{"XvmSysrootOwnership.AnUnclaimedEntryIsANoticeNotABreak", [] {
    const std::vector<xlings::xvm::SysrootEntry> entries{
        {.path = "usr/include/stdio.h", .linkTarget = ""},
    };
    const auto findings = xlings::xvm::inspect_sysroot_ownership(
        owned_db_(), {}, entries, kPayloadRoot);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings[0].code, "xvm-sysroot-unmanaged"));
    // The host image accounts for most of these. Counting them broken would
    // paint every installation red.
    expect(eq(findings[0].severity, xlings::xvm::BindingSeverity::Notice));
}};

UTest XvmSysrootOwnership__ALinkPointingOutsideTheStoreIsNotOurs{"XvmSysrootOwnership.ALinkPointingOutsideTheStoreIsNotOurs", [] {
    // Same shape as ours, different destination -- e.g. a hand-made alias.
    const std::vector<xlings::xvm::SysrootEntry> entries{
        {.path = "etc/ssl/cert.pem", .linkTarget = "/etc/ssl/certs/ca.crt"},
    };
    const auto findings = xlings::xvm::inspect_sysroot_ownership(
        owned_db_(), {}, entries, kPayloadRoot);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings[0].code, "xvm-sysroot-unmanaged"));
}};

UTest XvmSysrootOwnership__AnInactiveVersionDoesNotClaimTheDestination{"XvmSysrootOwnership.AnInactiveVersionDoesNotClaimTheDestination", [] {
    // Only the active selection can be drifting: an inactive version's
    // assets are not supposed to be materialized at all.
    const std::vector<xlings::xvm::SysrootEntry> entries{
        {.path = "usr/include/demo.h", .linkTarget = ""},
    };
    const auto findings = xlings::xvm::inspect_sysroot_ownership(
        owned_db_(), {}, entries, kPayloadRoot);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings[0].code, "xvm-sysroot-unmanaged"));
}};

UTest XvmSysrootOwnership__APlacedLinkIsJudgedByItsOwnTarget{"XvmSysrootOwnership.APlacedLinkIsJudgedByItsOwnTarget",
    clause{"DOCTOR-PLACED-LINK"}, except{mcpplibs::mtest::platform::windows}, [] {
    // xlings#780: a payload file that is itself a link out of the payload made the link xlings
    // placed to it look replaced (`xvm-sysroot-drift`). The placed link's own target decides,
    // one hop, with its directory canonical: a home reached through another path stays its own.
    namespace fs = std::filesystem;
    auto h = luban::testkit::Home::isolated("placed-link");
    const auto root = h.dir();
    const auto payload = root / "data/xpkgs/xim-x-demo/1.0.0";
    fs::create_directories(payload / "include");
    luban::testkit::write_file(root / "outside/demo.h", "int demo;\n");
    fs::create_symlink(root / "outside/demo.h", payload / "include/demo.h");
    const auto placed = root / "subos/default/usr/include/demo.h";
    fs::create_directories(placed.parent_path());
    const auto judge = [&] {
        const std::vector<xlings::xvm::SysrootEntry> entries{
            {.path = "usr/include/demo.h", .linkTarget = xlings::xvm::materialize::placed_target(placed).string()}};
        return xlings::xvm::inspect_sysroot_ownership(owned_db_(), {{"demo.files.1", "1.0.0"}}, entries,
                                                      fs::weakly_canonical(root / "data/xpkgs").string());
    };

    fs::create_symlink(payload / "include/demo.h", placed);
    expect(judge().empty()) << "the placed link to a payload file that links out of the payload";

    const auto alias = root.parent_path() / (root.filename().string() + "-alias");
    fs::create_directory_symlink(root, alias);
    fs::remove(placed);
    fs::create_symlink(alias / "data/xpkgs/xim-x-demo/1.0.0/include/demo.h", placed);
    expect(judge().empty()) << "the placed link written through another path to the home";

    fs::remove(placed);
    fs::create_symlink(root / "outside/demo.h", placed);
    const auto replaced = judge();
    expect(fatal(eq(replaced.size(), 1u))) << "a placed link replaced by another";
    expect(eq(replaced[0].code, "xvm-sysroot-drift"));
    fs::remove(alias);
}};

// ============================================================
// Cross-subos: whose finding is this, and what are the others pointing at
//
// The versions DB and the payload store are shared by every subos of a home;
// workspace, shims and sysroot are not. doctor checks both sides but repairs
// only the second, so the first question a broken-payload finding has to
// answer is whose it is -- a repair is an `xlings install`, and that
// registers into whichever subos is current.
// ============================================================

namespace {

xlings::xvm::VersionDB shared_db_() {
    xlings::xvm::VersionDB db;
    auto& gcc = db["gcc"];
    gcc.type = "program";
    gcc.versions["15.1.0"].path = "/home/u/.xlings/data/xpkgs/xim-x-gcc/15.1.0/bin";
    auto& node = db["node"];
    node.type = "program";
    node.versions["22.17.1"].path = "/home/u/.xlings/data/xpkgs/xim-x-node/22.17.1/bin";
    return db;
}

}  // namespace

UTest XvmSubosOwnership__ActiveHereIsOwnedHere{"XvmSubosOwnership.ActiveHereIsOwnedHere", [] {
    const xlings::xvm::Workspace here{{"gcc", "15.1.0"}};
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "build", .active = {{"gcc", "15.1.0"}}},
    };
    const auto v = xlings::xvm::subos_ownership(here, {}, others,
                                                "gcc", "15.1.0");
    expect(static_cast<bool>(v.ownedHere));
    expect(eq(v.otherSubos, std::vector<std::string>{"build"}));
}};

// installed[] is the per-subos opt-in list. A version stays this subos's
// business while some *other* version of the same target is the active one --
// otherwise `--fix` would decline to repair anything a user had switched away
// from.
UTest XvmSubosOwnership__InstalledButInactiveIsStillOwnedHere{"XvmSubosOwnership.InstalledButInactiveIsStillOwnedHere", [] {
    const xlings::xvm::Workspace here{{"gcc", "16.1.0"}};
    const xlings::xvm::WorkspaceInstalled hereInstalled{
        {"gcc", {"15.1.0", "16.1.0"}}};
    const auto v = xlings::xvm::subos_ownership(here, hereInstalled, {},
                                                "gcc", "15.1.0");
    expect(static_cast<bool>(v.ownedHere));
}};

UTest XvmSubosOwnership__AnotherSubosOwnsItAndThisOneDoesNot{"XvmSubosOwnership.AnotherSubosOwnsItAndThisOneDoesNot", [] {
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "web", .installed = {{"node", {"22.17.1"}}}},
        {.subos = "api", .active = {{"node", "22.17.1"}}},
    };
    const auto v = xlings::xvm::subos_ownership({}, {}, others,
                                                "node", "22.17.1");
    expect(!static_cast<bool>(v.ownedHere));
    // Sorted, so the reported "go fix it there" command is stable across runs.
    expect(eq(v.otherSubos, (std::vector<std::string>{"api", "web"})));
}};

// The compatibility case, and the reason "unclaimed" is not "not mine".
//
// A home written before installed[] existed has no installed[] at all, so
// every version that is not currently active comes back unclaimed by
// everyone. That cohort is precisely who the migration repair exists for; a
// judgment of "belongs to nobody, so leave it alone" would switch the whole
// feature off for them.
UTest XvmSubosOwnership__NobodyClaimsALegacyInactiveVersion{"XvmSubosOwnership.NobodyClaimsALegacyInactiveVersion", [] {
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "build", .active = {{"gcc", "16.1.0"}}},
    };
    const auto v = xlings::xvm::subos_ownership({{"gcc", "16.1.0"}}, {}, others,
                                                "gcc", "15.1.0");
    expect(!static_cast<bool>(v.ownedHere));
    expect(static_cast<bool>(v.otherSubos.empty()))
        << "an unclaimed version must not be attributed to another subos";
}};

UTest XvmSubosReferences__AnotherSubosPointingAtAnUnregisteredVersionIsReported{"XvmSubosReferences.AnotherSubosPointingAtAnUnregisteredVersionIsReported", [] {
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "build", .active = {{"gcc", "14.2.0"}}},
    };
    const auto findings =
        xlings::xvm::inspect_subos_references(shared_db_(), others);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings[0].code, "xvm-subos-active-missing"));
    expect(eq(findings[0].severity, xlings::xvm::BindingSeverity::Broken));
    // Naming the subos is the whole point: the user is standing in a
    // different one and has no other way to learn where to go.
    expect(ne(findings[0].summary.find("build"), std::string::npos));
    expect(ne(findings[0].hint.find("xlings subos use build"), std::string::npos));
}};

// Nothing dispatches through installed[], so a stale entry there does not
// break that subos. It does keep a payload pinned against removal, which is
// worth saying once and not worth painting the run red for.
UTest XvmSubosReferences__ADanglingInstalledEntryIsANoticeNotABreak{"XvmSubosReferences.ADanglingInstalledEntryIsANoticeNotABreak", [] {
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "web", .installed = {{"node", {"22.17.1", "18.0.0"}}}},
    };
    const auto findings =
        xlings::xvm::inspect_subos_references(shared_db_(), others);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings[0].code, "xvm-subos-installed-dangling"));
    expect(eq(findings[0].severity, xlings::xvm::BindingSeverity::Notice));
    expect(eq(findings[0].version, "18.0.0"));
}};

UTest XvmSubosReferences__ConsistentSubosProduceNothing{"XvmSubosReferences.ConsistentSubosProduceNothing", [] {
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "build",
         .active = {{"gcc", "15.1.0"}},
         .installed = {{"gcc", {"15.1.0"}}}},
        {.subos = "web",
         .active = {{"node", "22.17.1"}},
         .installed = {{"node", {"22.17.1"}}}},
    };
    expect(static_cast<bool>(xlings::xvm::inspect_subos_references(shared_db_(), others).empty()));
}};

// An empty active pointer is how a subos records "nothing selected". It is
// not a dangling reference, and reporting it would fire on every subos that
// has ever had a package removed.
UTest XvmSubosReferences__AnEmptyActivePointerIsNotADanglingReference{"XvmSubosReferences.AnEmptyActivePointerIsNotADanglingReference", [] {
    const std::vector<xlings::xvm::SubosRef> others{
        {.subos = "build", .active = {{"gcc", ""}}},
    };
    expect(static_cast<bool>(xlings::xvm::inspect_subos_references(shared_db_(), others).empty()));
}};

// ------------------------------------------------- reading them off disk

// The one walk of ~/.xlings/subos/*/.xlings.json. It used to be three, with
// three slightly different notions of what counts as readable, which is how a
// subos could pin a payload for the GC and be invisible to the reference
// count in the same run.
UTest SubosSnapshots__ReadsEverySubosAndSkipsWhatIsNotOne{"SubosSnapshots.ReadsEverySubosAndSkipsWhatIsNotOne", [] {
    namespace fs = std::filesystem;
    auto home = fs::temp_directory_path() / "xlings_subos_snapshot_test";
    std::error_code ec;
    fs::remove_all(home, ec);

    auto write_subos = [&](const std::string& name, std::string_view body) {
        fs::create_directories(home / "subos" / name);
        luban::platform::write_string_to_file(
            (home / "subos" / name / ".xlings.json").string(), std::string(body));
    };

    write_subos("default", R"({"workspace":{"gcc":{"active":"15.1.0","installed":["15.1.0"]}}})");
    write_subos("build",   R"({"workspace":{"node":"22.17.1"}})");
    // Legacy string form: still a workspace, still must be read.
    write_subos("broken",  R"({not json at all)");
    // A directory with no config is not a subos yet.
    fs::create_directories(home / "subos" / "empty");
    // `current` is a pointer to the active one; counting it would double every
    // reference the active subos holds.
    write_subos("current", R"({"workspace":{"gcc":"15.1.0"}})");

    const auto snapshots = xlings::profile::load_subos_snapshots(home);
    expect(fatal(eq(snapshots.size(), 2u)));
    expect(eq(snapshots[0].name, "build"));
    expect(eq(snapshots[1].name, "default"));
    expect(eq(snapshots[0].workspace.active.at("node"), "22.17.1"));
    expect(eq(snapshots[1].workspace.installed.at("gcc").front(), "15.1.0"));
    expect(eq(snapshots[1].dir, home / "subos" / "default"));

    // Both users of the walk agree, which is the property that was missing.
    const auto referencing =
        xlings::profile::find_subos_referencing(home, "gcc");
    expect(eq(referencing, std::vector<std::string>{"default"}));

    fs::remove_all(home, ec);
}};

UTest SubosSnapshots__AHomeWithNoSubosDirectoryIsEmptyNotAnError{"SubosSnapshots.AHomeWithNoSubosDirectoryIsEmptyNotAnError", [] {
    namespace fs = std::filesystem;
    auto home = fs::temp_directory_path() / "xlings_subos_snapshot_absent";
    std::error_code ec;
    fs::remove_all(home, ec);
    expect(static_cast<bool>(xlings::profile::load_subos_snapshots(home).empty()));
}};

// ============================================================
// xvm/owner — which PACKAGE does a versions-DB entry belong to
//
// A finding names an xvm target; every remedy names a package. `xlings install
// nm@20.1.7` is a command that cannot succeed -- `nm` is a program llvm
// registers. The payload path is the only candidate that answers this for the
// hard cases, because the installer wrote it.

namespace {

using xlings::xvm::coordinate_from_payload_path;

std::string coord_or_empty_(std::string_view path) {
    auto c = coordinate_from_payload_path(path);
    return c ? c->canonical() : std::string{};
}

}  // namespace

UTest XvmOwner__RecoversThePackageFromTheStoreLayout{"XvmOwner.RecoversThePackageFromTheStoreLayout", [] {
    // Every one of these is a real entry from the home this was measured on.
    expect(eq(coord_or_empty_("/h/.xlings/data/xpkgs/xim-x-llvm/20.1.7"), "xim:llvm@20.1.7"));
    expect(eq(coord_or_empty_("/h/.xlings/data/xpkgs/config-x-virtualbox/7.2.8"), "config:virtualbox@7.2.8"));
    expect(eq(coord_or_empty_("/h/.xlings/data/xpkgs/local-x-mcpp/0.0.27/bin"), "local:mcpp@0.0.27"));
    expect(eq(coord_or_empty_(
                  "/h/.xlings/data/xpkgs/fromsource-x-freetype/2.13.2"), "fromsource:freetype@2.13.2"));
    expect(eq(coord_or_empty_("/h/.xlings/data/xpkgs/xim-x-musl-gcc/15.1.0"), "xim:musl-gcc@15.1.0"));
    expect(eq(coord_or_empty_(
                  "/h/.xlings/data/xpkgs/xim-x-aarch64-linux-musl-gcc/15.1.0"), "xim:aarch64-linux-musl-gcc@15.1.0"));
}};

// The record that nothing else can identify: written on Windows, read here.
UTest XvmOwner__ReadsAPathRecordedWithForeignSeparators{"XvmOwner.ReadsAPathRecordedWithForeignSeparators", [] {
    expect(eq(coord_or_empty_("/h/.xlings\\data\\xpkgs\\xim-x-llvm\\20.1.7/bin"), "xim:llvm@20.1.7"));
    expect(eq(coord_or_empty_("C:\\Users\\me\\.xlings\\data\\xpkgs\\xim-x-gcc\\16.1.0"), "xim:gcc@16.1.0"));
}};

// A home that itself lives under a directory called `xpkgs` must not confuse
// the outer name for the store.
UTest XvmOwner__UsesTheInnermostStoreComponent{"XvmOwner.UsesTheInnermostStoreComponent", [] {
    expect(eq(coord_or_empty_("/srv/xpkgs/home/.xlings/data/xpkgs/xim-x-cmake/3.29.0"), "xim:cmake@3.29.0"));
}};

UTest XvmOwner__RefusesPathsThatAreNotStorePayloads{"XvmOwner.RefusesPathsThatAreNotStorePayloads", [] {
    expect(eq(coord_or_empty_(""), ""));
    expect(eq(coord_or_empty_("/usr/local/bin"), ""));
    expect(eq(coord_or_empty_("/h/.xlings/data/xpkgs"), ""));
    // No version component after the store dir.
    expect(eq(coord_or_empty_("/h/.xlings/data/xpkgs/xim-x-llvm"), ""));
}};

UTest XvmOwner__CandidatesPreferTheRecordedProviderThenThePayloadPath{"XvmOwner.CandidatesPreferTheRecordedProviderThenThePayloadPath", [] {
    xlings::xvm::VersionDB db;
    auto& info = db["nm"];
    info.type = "program";
    auto& data = info.versions["20.1.7"];
    data.path = "/h/.xlings/data/xpkgs/xim-x-llvm/20.1.7/bin";

    // Owner-less: the payload path is the only thing that knows the package.
    auto candidates = xlings::xvm::owner_candidates(db, "nm", "20.1.7");
    expect(fatal(!static_cast<bool>(candidates.empty())));
    expect(eq(candidates.front().canonical(), "xim:llvm@20.1.7"));

    // With a provider recorded, that wins -- it is authoritative.
    data.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "xim:llvm-tools",
        .providerVersion = "20.1.7",
        .group = "llvm-tools",
        .rootTarget = "llvm-tools",
        .rootVersion = "20.1.7",
    };
    candidates = xlings::xvm::owner_candidates(db, "nm", "20.1.7");
    expect(fatal(!static_cast<bool>(candidates.empty())));
    expect(eq(candidates.front().canonical(), "xim:llvm-tools@20.1.7"));
}};

// The namespace rides on the version key in the DB and on the front of a
// coordinate on the command line. A candidate built from the entry itself has
// to move it.
UTest XvmOwner__MovesTheNamespaceOffTheVersionKey{"XvmOwner.MovesTheNamespaceOffTheVersionKey", [] {
    xlings::xvm::VersionDB db;
    db["mcpp"].type = "program";
    db["mcpp"].versions["local:0.0.27"].path = "/somewhere/else";

    const auto candidates =
        xlings::xvm::owner_candidates(db, "mcpp", "local:0.0.27");
    const auto found = std::ranges::any_of(candidates, [](const auto& c) {
        return c.canonical() == "local:mcpp@0.0.27";
    });
    expect(static_cast<bool>(found)) << "the entry-derived candidate kept the namespace on "
                          "the version, which parses as a version nothing has";
}};
