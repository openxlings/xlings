// Derived state -- shims, generations, cached tables -- takes no part in deciding what is in effect,
// and any flow rebuilds it from the declarations, the selections and the store (opensubos §3,
// AGENTS.md "a SubOS's home is user data; derived state may be rebuilt by any flow").
import luban.testkit;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

E2E DerivedState__ItDecidesNothingAndARepairRebuildsIt{"DerivedState.ItDecidesNothingAndARepairRebuildsIt", tag{"area:xvm"}, tag{"medium"}, clause{"DERIVED-REBUILD"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("derived-rebuild");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto bin = home.dir() / "subos/default/bin";
    expect(fatal(static_cast<bool>(fs::exists(fs::symlink_status(bin / "fixture-tool")))));

    // What is derived goes away or goes wrong: the program's shim, a stray route, the generations.
    fs::remove(bin / "fixture-tool");
    fs::create_symlink("../../../bin/xlings", bin / "stray-tool");
    std::error_code ec;
    fs::remove_all(home.dir() / "subos/default/content", ec);
    fs::remove_all(home.dir() / "subos/default/generations", ec);

    // What is in effect is still answered from the selections and the store.
    auto info = home.xlings({"info", "fixture-tool"});
    expect(eq(info.exit_code, 0)) << info.transcript();
    expect(ne(info.transcript().find("1.0.0"), std::string::npos)) << info.transcript();
    auto list = home.xlings({"list"});
    expect(ne(list.transcript().find("fixture-tool"), std::string::npos)) << list.transcript();

    // A repair rebuilds the routes from them: the program's shim is back, the stray one is gone.
    auto fixed = home.xlings({"self", "doctor", "--fix", "-y"});
    expect(lt(fixed.exit_code, 2)) << fixed.transcript();
    expect(static_cast<bool>(fs::exists(fs::symlink_status(bin / "fixture-tool")))) << fixed.transcript();
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(bin / "stray-tool")))) << fixed.transcript();
    auto ran = tk::run({.argv = {(bin / "fixture-tool").string()}, .env = home.env()});
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    expect(ne(ran.out.find("fixture-tool"), std::string::npos)) << ran.transcript();
}};
