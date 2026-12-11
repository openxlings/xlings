// luban (Luban OS architecture design §6): the command line, edition names,
// image formats, machine settings, the archive and the version.
import xlings.test.support;
import std;
import luban.cli;
import luban.service;
import luban.service.archive;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace cli = luban::cli;
namespace svc = luban::service;
namespace tk = xlings::test;
using V = std::vector<std::string>;

UTest LubanCli__ACommandLineIsItsWordsItsOptionsAndWhatFollowsTheDoubleDash{"LubanCli.ACommandLineIsItsWordsItsOptionsAndWhatFollowsTheDoubleDash", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CLI-MAP"}, [] {
    auto p = cli::parse(V{"new", "box", "--edition", "tiny", "--proxy=socks5h://127.0.0.1:1080"});
    expect(fatal(static_cast<bool>(p))) << p.error();
    expect(eq(p->command, "new"));
    expect(eq(p->words, (V{"box"})));
    expect(eq(p->option("--edition"), "tiny"));
    expect(eq(p->option("--proxy"), "socks5h://127.0.0.1:1080"));
    auto r = cli::parse(V{"run", "box", "--", "ls", "-l"});
    expect(fatal(static_cast<bool>(r)));
    expect(eq(r->after, (V{"ls", "-l"})));
    auto e = cli::parse(V{"enter", "box", "--mode", "machine", "--temp"});
    expect(fatal(static_cast<bool>(e)));
    expect(eq(e->option("--mode"), "machine"));
    expect(static_cast<bool>(e->flag("--temp")));
    // An edition is an option, not a second word; an unknown option is refused.
    auto unknown = cli::parse(V{"new", "box", "--from", "tiny"});
    expect(fatal(!static_cast<bool>(unknown)));
    expect(ne(unknown.error().find("--from"), std::string::npos)) << unknown.error();
    expect(!static_cast<bool>(cli::parse(V{"config", "box", "--mode"}))) << "a value is missing";
}};

UTest LubanCli__EditionsAndFormatsAreNamedTheUsersWay{"LubanCli.EditionsAndFormatsAreNamedTheUsersWay", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CLI-MAP"}, [] {
    // A system is named by its layers (design 2026-10-18 §4.5): an official
    // edition as Luban's, a community one with the edition it is built on.
    svc::Lineage official{.layers = {{"luban:desktop@2026.10.19.1", "xim", {}}}};
    expect(eq(svc::display_name(official), "Luban desktop 2026.10.19.1"));
    expect(static_cast<bool>(svc::os_release(official).empty())) << "an official edition keeps its own";
    svc::Lineage frozen{.layers = {{"subos:luban-core@2026.10.16.2", "xim", {}}}};
    expect(eq(svc::display_name(frozen), "Luban core 2026.10.16.2")) << "the published names are Luban's too";
    svc::Lineage mine{.layers = {{"awesome:myos@2026.11.1", "awesome", {{"luban", {{"os", {{"name", "MyOS"}}}}}}},
                                 {"scode:campus-base@1.4", "scode", {}},
                                 {"luban:desktop@2026.10.19.1", "xim", {}}}};
    expect(eq(svc::display_name(mine), "MyOS 2026.11.1 (Luban desktop)"));
    expect(eq(mine.base()->ref, "luban:desktop@2026.10.19.1"));
    expect(eq(mine.parent()->ref, "scode:campus-base@1.4"));
    const auto release = svc::os_release(mine);
    expect(ne(release.find("ID=myos"), std::string::npos)) << release;
    expect(ne(release.find("ID_LIKE=luban"), std::string::npos)) << release;
    expect(ne(release.find("LUBAN_BASE=\"desktop 2026.10.19.1\""), std::string::npos)) << release;
    expect(!static_cast<bool>((svc::Layer{"xim:luban-core@1", "xim", {}}.official()))) << "only the luban: namespace (and subos:luban-*)";
    expect(!static_cast<bool>((svc::Layer{"luban:core@1", "awesome", {}}.official()))) << "only from the official index";
    expect(eq(svc::export_format("box.iso"), "iso"));
    expect(eq(svc::export_format("box.img"), "img"));
    expect(eq(svc::export_format("box.qcow2"), "qcow2"));
    expect(eq(svc::export_format("box.tar.zst"), "tar"));
    expect(eq(svc::export_format("box.luban"), "luban"));
    expect(eq(svc::export_format("out/"), "dir"));
    expect(eq(svc::export_format("box.bin"), ""));
}};

UTest LubanCli__MachineSettingsAreCheckedAndEveryOtherKeySurvives{"LubanCli.MachineSettingsAreCheckedAndEveryOtherKeySurvives", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-SETTINGS"}, [] {
    auto home = tk::Home::isolated("luban-settings");
    auto defaults = svc::read_settings(home.dir(), "box");
    expect(fatal(static_cast<bool>(defaults)));
    expect(eq(defaults->mode, "sandbox"));
    expect(eq(defaults->persist, "all"));
    expect(eq(defaults->on_close, "ask"));
    expect(eq(defaults->files, "virtiofs"));
    expect(fatal(static_cast<bool>(svc::set_setting(home.dir(), "box", "mode", "machine"))));
    expect(fatal(static_cast<bool>(svc::set_setting(home.dir(), "box", "files", "9p"))));
    expect(!static_cast<bool>(svc::set_setting(home.dir(), "box", "files", "nfs"))) << "not a value it takes";
    expect(eq(svc::read_settings(home.dir(), "box")->files, "9p"));
    expect(fatal(static_cast<bool>(svc::set_setting(home.dir(), "box", "on-close", "background"))));
    expect(!static_cast<bool>(svc::set_setting(home.dir(), "box", "persist", "some"))) << "not a value it takes";
    expect(!static_cast<bool>(svc::set_setting(home.dir(), "box", "colour", "red")));
    auto doc = nlohmann::json::parse(tk::read_file(svc::settings_file(home.dir(), "box")));
    doc["future"] = "kept";
    tk::write_file(svc::settings_file(home.dir(), "box"), doc.dump());
    expect(fatal(static_cast<bool>(svc::set_setting(home.dir(), "box", "persist", "home"))));
    auto now = svc::read_settings(home.dir(), "box");
    expect(fatal(static_cast<bool>(now)));
    expect(eq(now->mode, "machine"));
    expect(eq(now->persist, "home"));
    expect(eq(now->on_close, "background"));
    expect(eq(now->document.value("future", ""), "kept"));
    tk::write_file(svc::settings_file(home.dir(), "box"), "{not json");
    expect(!static_cast<bool>(svc::read_settings(home.dir(), "box"))) << "could not read is not the defaults";
}};

UTest LubanCli__AnEditionsDefaultsAreBehindWhatTheUserSet{"LubanCli.AnEditionsDefaultsAreBehindWhatTheUserSet", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-SETTINGS"}, [] {
    auto home = tk::Home::isolated("luban-settings-edition");
    // The root an edition made: its /etc, and its defaults in /usr/share/luban.
    const auto root = home.dir() / "subos" / "desk" / "rootfs";
    tk::write_file(root / "etc/hostname", "desk\n");
    tk::write_file(root / "usr/share/luban/settings.json",
                   R"({"mode": "machine", "desktop": "labwc-desktop", "persist": "sometimes"})");
    auto s = svc::read_settings(home.dir(), "desk");
    expect(fatal(static_cast<bool>(s)));
    expect(eq(s->mode, "machine"));
    expect(eq(s->desktop, "labwc-desktop"));
    expect(eq(s->persist, "all")) << "a value the key does not take is not a default";
    expect(fatal(static_cast<bool>(svc::set_setting(home.dir(), "desk", "mode", "sandbox"))));
    expect(eq(svc::read_settings(home.dir(), "desk")->mode, "sandbox")) << "what the user set wins";
    expect(eq(svc::read_settings(home.dir(), "desk")->desktop, "labwc-desktop"));
    expect(fatal(static_cast<bool>(svc::set_setting(home.dir(), "desk", "desktop", "none"))));
    expect(eq(svc::read_settings(home.dir(), "desk")->desktop, "none"));
    // An unreadable defaults file is no defaults (the user's file is what must be read).
    tk::write_file(root / "usr/share/luban/settings.json", "{oops");
    auto again = svc::read_settings(home.dir(), "desk");
    expect(fatal(static_cast<bool>(again)));
    expect(eq(again->mode, "sandbox"));
}};

UTest LubanCli__AnArchiveCarriesTheManifestAndTheRootsStateAndNothingThatLeaves{"LubanCli.AnArchiveCarriesTheManifestAndTheRootsStateAndNothingThatLeaves", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-ARCHIVE"}, [] {
    namespace archive = luban::service::archive;
    auto home = tk::Home::isolated("luban-archive");
    const auto root = home.root() / "root";
    tk::write_file(root / "etc/hostname", "box\n");
    tk::write_file(root / "home/user/a-very-long-name-that-needs-a-pax-record-because-it-is-longer-than-one-hundred-bytes-in-all.txt", "x");
    std::filesystem::create_directories(root / "var/empty");
    std::filesystem::create_symlink("/usr/share/factory/etc/os-release", root / "etc/os-release");
    tk::write_file(root / "usr/bin/sh", "not state");
    const auto file = home.root() / "box.luban";
    auto written = archive::write(file, {{"format", std::string(archive::kFormat)}, {"version", archive::kVersion}, {"name", "box"}}, root);
    expect(fatal(static_cast<bool>(written))) << written.error();
    expect(!static_cast<bool>(archive::write(file, {}, root))) << "an existing file is not overwritten";
    const auto into = home.root() / "into";
    auto placed = archive::extract_state(file, into);
    expect(fatal(static_cast<bool>(placed))) << placed.error();
    expect(eq(tk::read_file(into / "etc/hostname"), "box\n"));
    expect(eq(std::filesystem::read_symlink(into / "etc/os-release"), "/usr/share/factory/etc/os-release"));
    expect(static_cast<bool>(std::filesystem::exists(into / "home/user/a-very-long-name-that-needs-a-pax-record-because-it-is-longer-than-one-hundred-bytes-in-all.txt")));
    expect(static_cast<bool>(std::filesystem::is_directory(into / "var/empty")));
    expect(!static_cast<bool>(std::filesystem::exists(into / "usr"))) << "/usr is not the root's state";
    auto manifest = archive::read(file);
    expect(fatal(static_cast<bool>(manifest)));
    expect(eq(manifest->value("name", ""), "box"));
    tk::write_file(home.root() / "plain.tar", std::string(1024, '\0'));
    expect(!static_cast<bool>(archive::read(home.root() / "plain.tar"))) << "no manifest, not an archive";
}};

UTest LubanCli__ADriveIsWrittenOnlyWhenItIsAWholeDriveNobodyUses{"LubanCli.ADriveIsWrittenOnlyWhenItIsAWholeDriveNobodyUses", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-WRITE-SAFE"}, [] {
    auto home = tk::Home::isolated("drives");
    const auto sys = home.root() / "sys";
    const auto block = sys / "class/block";
    auto drive = [&](std::string name, std::string sectors, std::string model, std::string serial) {
        tk::write_file(block / name / "size", sectors + "\n");
        tk::write_file(block / name / "device/model", model + "   \n");
        if (!serial.empty()) tk::write_file(block / name / "device/serial", serial + "\n");
        std::filesystem::create_directories(block / name / "holders");
    };
    drive("sdb", "62914560", "SanDisk Ultra", "4C530001");   // 32 GB stick
    drive("sda", "1953525168", "Samsung SSD", "S4EV");
    tk::write_file(block / "sda/sda2/partition", "2\n");     // its partition
    tk::write_file(block / "sda2/partition", "2\n");
    drive("loop3", "204800", "", "");
    drive("sdc", "100", "held", "X");
    tk::write_file(block / "sdc/holders/dm-0", "");
    const auto mounts = home.root() / "mounts";
    tk::write_file(mounts, "/dev/sda2 / ext4 rw 0 0\nproc /proc proc rw 0 0\n");

    auto stick = cli::inspect_drive("/dev/sdb", sys, mounts);
    expect(static_cast<bool>(stick.refused.empty())) << stick.refused;
    expect(eq(stick.bytes, 62914560ull * 512));
    expect(eq(stick.model, "SanDisk Ultra"));
    expect(eq(stick.serial, "4C530001"));
    expect(ne(cli::inspect_drive("/dev/sda", sys, mounts).refused.find("mounted"), std::string::npos))
        << "the drive this system runs from";
    expect(ne(cli::inspect_drive("/dev/sda2", sys, mounts).refused.find("partition"), std::string::npos));
    expect(ne(cli::inspect_drive("/dev/sdc", sys, mounts).refused.find("held"), std::string::npos));
    expect(ne(cli::inspect_drive("/dev/nvme9n9", sys, mounts).refused.find("not a drive"), std::string::npos));
    expect(ne(cli::inspect_drive("/tmp/sdb", sys, mounts).refused.find("not a drive"), std::string::npos));
    auto loop = cli::inspect_drive("/dev/loop3", sys, mounts);
    expect(static_cast<bool>(loop.refused.empty())) << loop.refused;
    expect(eq(loop.serial, "loop3")) << "no serial: its name is what --serial must say";
}};
