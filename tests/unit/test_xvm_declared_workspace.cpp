import std;
import nlohmann.json;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.inspect;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace xvm = xlings::xvm;

// A declaration names packages; the workspace names programs, and a version of another index carries the index
// (design 2026-12-15 D115, D116).

namespace {

xvm::VersionDB db_with_fixture_swept() {
    xvm::VersionDB db;
    xvm::add_version(db, "swept", "1.0.0", "/store/fixture-x-swept/1.0.0/bin", "program", "swept", "", "fixture", "");
    return db;
}

bool active_missing_(const xvm::VersionDB& db, const xvm::Workspace& ws) {
    const auto findings = xvm::inspect_binding_state(db, ws);
    return std::ranges::any_of(findings, [](const xvm::BindingFinding& f) { return f.code == "xvm-active-version-missing"; });
}

}  // namespace

UTest XvmDeclaredWorkspace__APackageOfAnotherIndexIsAProgramWhoseVersionNamesTheIndex{"XvmDeclaredWorkspace.APackageOfAnotherIndexIsAProgramWhoseVersionNamesTheIndex", tag{"area:xvm"}, clause{"SCOPE-ENVS"}, [] {
    const auto ws = xvm::workspace_from_json({{"fixture:swept", "1.0.0"}, {"gcc", "^16"}, {"xim:cmake", "^4"}});
    expect(eq(ws.at("swept"), "fixture:1.0.0"));
    expect(eq(ws.at("gcc"), "^16"));
    expect(eq(ws.at("cmake"), "xim:^4"));
    expect(eq(ws.size(), 3u));
    const auto db = db_with_fixture_swept();
    expect(eq(xvm::match_version(db, "swept", ws.at("swept")), "fixture:1.0.0"));
}};

UTest XvmDeclaredWorkspace__ANameTheIndexKeysSelectsNothingByItself{"XvmDeclaredWorkspace.ANameTheIndexKeysSelectsNothingByItself", tag{"area:xvm"}, clause{"SCOPE-ENVS"}, [] {
    for (const auto* name : {"lts", "latest", "fixture:lts", "stable-2"}) expect(static_cast<bool>(xvm::names_a_version(name))) << name;
    for (const auto* version : {"1.0.0", "^16", "~16.1", ">=1 <2", "16", "fixture:1.0.0", "2.*", "2026.12.15.1", "16.1.0-musl",
                                "1.0.0-rc1", "3.0.0-alpha.2", "0.0.1.3", "1.0", "v1.2.3", "1.2.3+build5"})
        expect(!static_cast<bool>(xvm::names_a_version(version))) << version << " is a version";
    const auto db = db_with_fixture_swept();
    expect(static_cast<bool>(xvm::declaration_selects(db, "swept", "lts", "1.0.0")));
    expect(!static_cast<bool>(xvm::declaration_selects(db, "swept", "2.0.0", "1.0.0")));
}};

UTest XvmDeclaredWorkspace__AConstraintNamesARegisteredVersionWhenOneMeetsIt{"XvmDeclaredWorkspace.AConstraintNamesARegisteredVersionWhenOneMeetsIt", tag{"area:xvm"}, clause{"SCOPE-ENVS"}, [] {
    const auto db = db_with_fixture_swept();
    expect(!static_cast<bool>(active_missing_(db, {{"swept", "fixture:1.0.0"}})));
    expect(!static_cast<bool>(active_missing_(db, {{"swept", "1.0.0"}}))) << "a record kept under its index";
    expect(!static_cast<bool>(active_missing_(db, {{"swept", "^1"}})));
    expect(static_cast<bool>(active_missing_(db, {{"swept", "9.9.9"}})));
}};
