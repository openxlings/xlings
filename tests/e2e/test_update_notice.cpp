// `xlings config --update-notice <BOOL>` turns the newer-xlings line off and
// on (#425, design 2026-11-27 §9.2); anything but true or false is a usage
// error that names the fix.
import xlings.test.support;
import std;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;

Suite UpdateNotice__TheHomeTurnsItOffAndOn{"UpdateNotice.TheHomeTurnsItOffAndOn", tag{"area:xself"}, clause{"UPDATE-NOTICE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("update-notice-config");
    const auto off = home.xlings({"config", "--update-notice", "false"});
    expect(fatal(eq(off.exit_code, 0))) << off.transcript();
    auto json = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    expect(eq(json.value("updateNotice", true), false)) << json.dump(2);

    const auto bad = home.xlings({"config", "--update-notice", "maybe"});
    expect(eq(bad.exit_code, 2)) << bad.transcript();
    expect(ne(bad.transcript().find("xlings config --update-notice false"), std::string::npos)) << bad.transcript();

    const auto on = home.xlings({"config", "--update-notice", "true"});
    expect(fatal(eq(on.exit_code, 0))) << on.transcript();
    json = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    expect(eq(json.value("updateNotice", false), true)) << json.dump(2);
}};
