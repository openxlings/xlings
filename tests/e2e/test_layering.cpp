// What a machine boots is Luban's (design §2): xlings says where the moved
// commands went, keeps their implementation behind plumbing names, and a home
// set up when stage-0 was xlings itself boots luban-init from the next upgrade.
import xlings.test.support;
import std;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;

Suite Layering__TheMachinesCommandsSayTheyAreLubans{"Layering.TheMachinesCommandsSayTheyAreLubans", tag{"area:subos"}, clause{"LAYER-LUBAN-OWNS-MACHINE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("layering-moved");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    auto boot = home.xlings({"subos", "boot", "box", "--once"});
    expect(eq(boot.exit_code, 2)) << boot.transcript();
    expect(ne(boot.transcript().find("luban boot box --once"), std::string::npos)) << boot.transcript();
    auto iso = home.xlings({"subos", "export", "box", "--iso", (home.dir() / "x.iso").string()});
    expect(eq(iso.exit_code, 2)) << iso.transcript();
    expect(ne(iso.transcript().find("luban export"), std::string::npos)) << iso.transcript();
    // The implementation answers under its plumbing name.
    auto entries = home.xlings({"subos", "__boot"});
    expect(eq(entries.exit_code, 0)) << entries.transcript();
    expect(ne(entries.transcript().find("default"), std::string::npos)) << entries.transcript();
}};

Suite Layering__AnOlderHomesStageZeroBecomesLubanInit{"Layering.AnOlderHomesStageZeroBecomesLubanInit", tag{"area:subos"}, clause{"LAYER-LUBAN-OWNS-MACHINE"}, clause{"HOME-FORMAT-STEPS"}, cap::xlings_bin, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "stage-0 is a Linux machine's").str());
    auto home = tk::Home::isolated("layering-stage0");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    tk::write_file(home.dir() / "bin" / "luban-init", "#!/bin/sh\n");
    fs::create_directories(home.dir() / "boot");
    fs::create_symlink("../bin/xlings", home.dir() / "boot" / "xlings-init");
    auto doc = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    doc["upgrade"] = {{"to", "2026.1.1.1"}};
    tk::write_file(home.dir() / ".xlings.json", doc.dump());
    auto first = home.xlings({"subos", "new", "probe"});
    expect(eq(first.exit_code, 0)) << first.transcript();
    expect(eq(fs::read_symlink(home.dir() / "boot" / "xlings-init").filename(), "luban-init"));
}};
