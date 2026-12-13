// What a machine boots is Luban's (design §2): xlings says where the moved
// commands went, keeps their implementation behind plumbing names, and a home
// set up when stage-0 was xlings itself boots luban-init from the next upgrade.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

E2E Layering__TheMachinesCommandsSayTheyAreLubans{"Layering.TheMachinesCommandsSayTheyAreLubans", tag{"area:subos"}, clause{"LAYER-LUBAN-OWNS-MACHINE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("layering-moved");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    // Each says the luban command that does it (`subos.luban_tier`), exit 1.
    const std::vector<std::pair<std::vector<std::string>, std::string>> moved{
        {{"subos", "boot", "box", "--once"}, "luban boot box --once"},
        {{"subos", "rollback", "box", "--to", "2"}, "luban rollback box --to 2"},
        {{"subos", "export", "box", "--iso", (home.dir() / "x.iso").string()}, "luban export"},
        {{"subos", "new", "box", "--rootfs"}, "luban new box"},
    };
    for (const auto& [argv, says] : moved) {
        auto r = home.xlings(argv);
        expect(eq(r.exit_code, 1)) << r.transcript();
        expect(ne(r.transcript().find(says), std::string::npos)) << r.transcript();
        expect(ne(r.transcript().find("with luban"), std::string::npos)) << r.transcript();
    }
}};

E2E Layering__AnOlderHomesStageZeroBecomesLubanInit{"Layering.AnOlderHomesStageZeroBecomesLubanInit", tag{"area:subos"}, clause{"LAYER-LUBAN-OWNS-MACHINE"}, clause{"HOME-FORMAT-STEPS"}, cap::xlings_bin, [] {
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
