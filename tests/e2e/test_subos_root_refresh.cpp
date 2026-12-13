import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import luban.subos.rootfs;
import luban.subos.roles;
import xlings.core.subos.root;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xvm = xlings::xvm;

E2E SubosRootRefresh__MachineLayoutFailureRestoresThePreviousProjection{"SubosRootRefresh.MachineLayoutFailureRestoresThePreviousProjection", tag{"area:subos"}, clause{"ROOT-REFRESH-FAIL"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("root-layout-rollback");
    const auto box = home.dir() / "subos/box";
    expect(fatal(static_cast<bool>(xlings::subos_root::declare_kind(home.dir(), "box", luban::subos::roles::Kind::Rootfs))));
    const auto before = luban::subos::rootfs::commit(box, {}, "prior empty projection");
    expect(fatal(static_cast<bool>(before))) << before.error();
    tk::write_file(box / "rootfs/var", "user data obstructing machine directories");
    const auto payload = home.dir() / "data/xpkgs/demo-x-probe/1/bin";
    tk::write_file(payload / "probe", "probe sentinel");
    xvm::VersionDB db;
    xvm::add_version(db, "probe", "1", payload.string());
    const auto failed = xlings::subos_root::refresh(home.dir(), "box", box,
        xvm::Workspace{{"probe", "1"}}, db, "failing machine layout");
    expect(fatal(static_cast<bool>(failed.has_value())));
    expect(fatal(!static_cast<bool>(failed->has_value())));
    expect(eq(luban::subos::rootfs::current(box), *before));
    expect(!static_cast<bool>(fs::exists(box / "root/usr/bin/probe")));
    expect(eq(tk::read_file(box / "rootfs/var"), "user data obstructing machine directories"));
}};

E2E SubosRootRefresh__UseReportsProjectionFailureAndRetryRepairsIt{"SubosRootRefresh.UseReportsProjectionFailureAndRetryRepairsIt", tag{"area:subos"}, clause{"ROOT-REFRESH-FAIL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("root-refresh");
    auto created = home.xlings({"subos", "new", "box", "--rootfs"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto payload = home.dir() / "data/xpkgs/demo-x-probe/1/bin";
    tk::write_file(payload / "probe", "#!/bin/sh\nexit 0\n");
    fs::permissions(payload / "probe", fs::perms::owner_all);
    xvm::VersionDB db;
    xvm::add_version(db, "probe", "1", payload.string());
    auto config = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["versions"] = xvm::versions_to_json(db);
    tk::write_file(home.dir() / ".xlings.json", config.dump(2));
    const auto box = home.dir() / "subos/box";
    xvm::SubosWorkspace scope;
    scope.installed["probe"] = {"1"};
    auto scope_config = nlohmann::json::parse(tk::read_file(box / ".xlings.json"));
    scope_config["workspace"] = xvm::subos_workspace_to_json(scope);
    tk::write_file(box / ".xlings.json", scope_config.dump(2));
    fs::rename(box / luban::subos::rootfs::kGenerations, box / "saved-generations");
    tk::write_file(box / luban::subos::rootfs::kGenerations, "foreign file obstructing generation storage");
    const std::map<std::string, std::string> env{{"XLINGS_ACTIVE_SUBOS", "box"}};
    auto failed = home.xlings({"use", "probe@1"}, env);
    expect(ne(failed.exit_code, 0)) << failed.transcript();
    expect(ne(failed.transcript().find("was not updated"), std::string::npos)) << failed.transcript();
    expect(eq(tk::read_file(box / luban::subos::rootfs::kGenerations), "foreign file obstructing generation storage"));
    expect(!static_cast<bool>(fs::exists(box / "root/usr/bin/probe")));
    const auto after = nlohmann::json::parse(tk::read_file(box / ".xlings.json"));
    expect(eq(after.at("workspace"), scope_config.at("workspace")));
    expect(eq(nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json")).at("versions"), config.at("versions")));

    fs::remove(box / luban::subos::rootfs::kGenerations);
    fs::rename(box / "saved-generations", box / luban::subos::rootfs::kGenerations);
    auto repaired = home.xlings({"use", "probe@1"}, env);
    expect(fatal(eq(repaired.exit_code, 0))) << repaired.transcript();
    expect(static_cast<bool>(fs::equivalent(box / "root/usr/bin/probe", payload / "probe")));
}};
