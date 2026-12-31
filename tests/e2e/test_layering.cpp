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
        {{"subos", "boot", "box"}, "luban write box <device>"},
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

// A system its owner keeps lives in a domain of the home and has no entry in it: whatever command names it changes
// nothing and gives the owner's command for the same; the list counts it. A name nobody has is told with those there are.
E2E Layering__ASystemIsNamedWithTheCommandOfItsOwner{"Layering.ASystemIsNamedWithTheCommandOfItsOwner", tag{"area:subos"}, clause{"LAYER-LUBAN-OWNS-MACHINE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("layering-kept");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto domain = home.dir() / "domains" / "xlings" / "private";
    fs::create_directories(domain / "subos" / "box");
    fs::create_directories(domain / "subos" / "default");
    tk::write_file(domain / "config" / "subos" / "box" / "instance.json", R"({"kind":"rootfs"})");
    const std::vector<std::tuple<std::vector<std::string>, int, std::string>> asked{
        {{"install", "fd", "--subos", "box", "-y"}, 1, "luban enter box -- xlings install fd"},
        {{"remove", "fd", "--subos", "box", "-y"}, 1, "luban enter box -- xlings remove fd"},
        {{"list", "--subos", "box"}, 1, "luban enter box -- xlings list"},
        {{"subos", "exec", "box", "--", "true"}, 125, "luban enter box -- true"},
        {{"subos", "use", "box"}, 1, "luban enter box"},
        {{"subos", "stop", "box"}, 1, "luban enter box"},
        {{"subos", "log", "box"}, 1, "luban enter box"},
        {{"subos", "info", "box"}, 1, "luban status box"},
        {{"subos", "remove", "box", "-y"}, 1, "luban rm box"},
        {{"subos", "upgrade", "box"}, 1, "luban upgrade box"},
    };
    for (const auto& [argv, status, says] : asked) {
        const auto r = home.xlings(argv);
        expect(eq(r.exit_code, status)) << r.transcript();
        expect(r.transcript().contains("'box' is a system") && r.transcript().contains(says)) << r.transcript();
    }
    expect(static_cast<bool>(fs::is_directory(domain / "subos" / "box"))) << "a command of the host removed a system";
    expect(home.xlings({"subos", "list"}).out.contains("1 Luban system: luban ls")) << home.xlings({"subos", "list"}).transcript();
    for (const std::vector<std::string>& argv : {std::vector<std::string>{"install", "fd", "--subos", "nosuch", "-y"}, {"subos", "stop", "nosuch"}, {"subos", "log", "nosuch"}, {"subos", "upgrade", "nosuch"}}) {
        const auto r = home.xlings(argv);
        expect(eq(r.exit_code, 1)) << r.transcript();
        expect(r.transcript().contains("subos 'nosuch' not found") && r.transcript().contains("there are: default")) << r.transcript();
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
