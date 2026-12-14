// Interface B (opensubos §6.2, §6.3): a home instance whose owner names a presenter gets each change
// as a numbered generation of its content table, presented by the command an installed package
// declares for that name; a presenter that fails leaves the previous generation in effect and the
// change fails.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

// A presenter package in the store, as an install leaves one: its program and its kept recipe
// declaring `presents = { demo = ... }`. The program copies the generation it is given beside the
// scope and fails when the scope holds a file named `fail`.
void store_presenter(const fs::path& home) {
    const auto payload = home / "data/xpkgs/xim-x-demo-presenter/1.0.0";
    tk::write_file(payload / "bin/demo-present",
                   "#!/bin/sh\n"
                   "[ \"$1\" = __present ] || exit 2\n"
                   "cp \"$2/content/next.json\" \"$2/presented.json\" || exit 4\n"
                   "[ -f \"$2/fail\" ] && exit 3\n"
                   "exit 0\n");
    fs::permissions(payload / "bin/demo-present", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    tk::write_file(payload / ".xpkg/pkgs/d/demo-presenter.lua",
                   "package = {\n"
                   "    spec = \"1\",\n"
                   "    name = \"demo-presenter\",\n"
                   "    description = \"a presenter for the tests\",\n"
                   "    type = \"package\",\n"
                   "    programs = { \"demo-present\" },\n"
                   "    presents = { demo = { program = \"demo-present\", command = { \"${program}\", \"__present\", \"${scope}\" } } },\n"
                   "    xpm = { linux = { [\"1.0.0\"] = {} }, macosx = { [\"1.0.0\"] = {} } },\n"
                   "}\n");
}

void name_presenter(const fs::path& home, std::string_view instance, std::string_view presenter) {
    const auto file = home / "config/subos" / instance / "instance.json";
    nlohmann::json j = nlohmann::json::object();
    if (fs::exists(file)) j = nlohmann::json::parse(tk::read_file(file));
    j["presenter"] = presenter;
    tk::write_file(file, j.dump(2));
}

}  // namespace

E2E Presenter__AnInstancesChangeIsAGenerationItsNamedPresenterMakesCurrent{"Presenter.AnInstancesChangeIsAGenerationItsNamedPresenterMakesCurrent", tag{"area:subos"}, tag{"medium"}, clause{"PRESENTER-BY-NAME"}, clause{"PRESENT-KEEPS-PREVIOUS"}, clause{"ROOT-REFRESH-FAIL"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("presenter");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    store_presenter(home.dir());
    name_presenter(home.dir(), "box", "demo");
    const auto box = home.dir() / "subos/box";

    // A change of the instance: generation 1, presented by the package that declares `demo`.
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(fatal(static_cast<bool>(fs::exists(box / "presented.json")))) << installed.transcript();
    const auto presented = nlohmann::json::parse(tk::read_file(box / "presented.json"));
    expect(eq(presented.value("scope", std::string()), "home:box"));
    expect(eq(presented.value("generation", 0), 1));
    expect(static_cast<bool>(presented["programs"].contains("fixture-tool"))) << presented.dump();
    expect(eq(tk::read_file(box / "content/current"), "1\n"));

    // The presenter fails: the change fails, and generation 1 stays in effect.
    tk::write_file(box / "fail", "");
    auto removed = home.xlings({"remove", "xim:fixture-tool", "--subos", "box", "-y"});
    expect(ne(removed.exit_code, 0)) << removed.transcript();
    expect(ne(removed.transcript().find("stays in effect"), std::string::npos)) << removed.transcript();
    expect(eq(tk::read_file(box / "content/current"), "1\n"));
    expect(!static_cast<bool>(fs::exists(box / "content/next.json")));

    // A presenter no installed package declares is not run: the scope never brings a command.
    fs::remove(box / "fail");
    name_presenter(home.dir(), "box", "nobody");
    auto refused = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("no installed package presents 'nobody'"), std::string::npos)) << refused.transcript();
}};

E2E Presenter__ARootIsPresentedInProcessAndNoProgramIsStartedForIt{"Presenter.ARootIsPresentedInProcessAndNoProgramIsStartedForIt", tag{"area:subos"}, tag{"medium"}, tag{"gap:okb-machine-etc"}, clause{"PRESENT-IN-PROCESS"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("presenter-root");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto box = home.dir() / "subos/box";
    // The owner declares a root and names no presenter, and no package presents anything: the root is
    // made by the program that changes it.
    tk::write_file(home.dir() / "config/subos/box/instance.json", R"({"schema": 1, "kind": "rootfs", "owner": "demo"})");

    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(tk::read_file(box / "content/current"), "1\n"));
    expect(static_cast<bool>(fs::is_symlink(box / "root"))) << installed.transcript();
    expect(static_cast<bool>(fs::is_directory(box / "rootfs/usr")));
    expect(static_cast<bool>(fs::exists(box / "generations/1.content.json")));

    // A change the root cannot be laid out for fails, and generation 1 stays in effect.
    fs::remove_all(box / "rootfs/usr");
    tk::write_file(box / "rootfs/usr", "user data obstructing the root's /usr");
    auto removed = home.xlings({"remove", "xim:fixture-tool", "--subos", "box", "-y"});
    expect(ne(removed.exit_code, 0)) << removed.transcript();
    expect(ne(removed.transcript().find("stays in effect"), std::string::npos)) << removed.transcript();
    expect(eq(tk::read_file(box / "content/current"), "1\n"));
}};

E2E Presenter__ARootAnOlderLubanMadeIsPresentedInProcess{"Presenter.ARootAnOlderLubanMadeIsPresentedInProcess", tag{"area:subos"}, tag{"medium"}, tag{"gap:okb-machine-etc"}, clause{"PRESENT-IN-PROCESS"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("presenter-older-root");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto box = home.dir() / "subos/box";
    // The owner file as luban up to 2026.12.5 wrote it: it names a presenter, which was the subsystem's
    // own and which no package declares.
    tk::write_file(home.dir() / "config/subos/box/instance.json",
                   R"({"schema": 1, "kind": "rootfs", "presenter": "luban", "owner": "luban"})");

    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(tk::read_file(box / "content/current"), "1\n"));
    expect(static_cast<bool>(fs::is_symlink(box / "root"))) << installed.transcript();
    expect(static_cast<bool>(fs::is_directory(box / "rootfs/usr")));
}};

E2E Presenter__AnOwnerFileOfANewerSchemaIsRefusedNamingTheUpgrade{"Presenter.AnOwnerFileOfANewerSchemaIsRefusedNamingTheUpgrade", tag{"area:subos"}, tag{"medium"}, clause{"SHARED-FORMAT-SCHEMA"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("presenter-schema");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    store_presenter(home.dir());
    // The owner -- a newer program -- wrote its file in a schema this xlings does not read.
    const auto file = home.dir() / "config/subos/box/instance.json";
    nlohmann::json j = nlohmann::json::object();
    if (fs::exists(file)) j = nlohmann::json::parse(tk::read_file(file));
    j["presenter"] = "demo";
    j["schema"] = 99;
    tk::write_file(file, j.dump(2));

    auto refused = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("schema 99"), std::string::npos)) << refused.transcript();
    expect(ne(refused.transcript().find("xlings self update"), std::string::npos)) << refused.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box/presented.json")));
}};
