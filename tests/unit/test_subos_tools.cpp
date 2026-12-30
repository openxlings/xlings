// Every external program the SubOS code runs comes from one table
// (luban.subos.tools), and a tarball is written in-process (part 3 §6.4).
import luban.testkit;
import std;
import luban.subos.home_view;
import luban.subos.ports;
import luban.subos.tools;
import xlings.core.xim.extract;
import luban.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace tools = luban::subos::tools;
using luban::subos::HomeView;
using luban::subos::Ports;

UTest SubosTools__APayloadComesFromTheHomeAndAnUnknownNameFromNowhere{"SubosTools.APayloadComesFromTheHomeAndAnUnknownNameFromNowhere", tag{"area:subos"}, clause{"TOOL-RESOLVE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("tools-payload");
    const HomeView view{home.dir()};
    expect(static_cast<bool>(luban::subos::tools::candidates("no-such-tool", view, Ports{}).empty()));
    expect(eq(luban::subos::tools::install_hint("pasta"), "xlings install passt"));

    const auto pasta = home.dir() / "data/xpkgs/xim-x-passt/2025.01/bin/pasta";
    tk::write_file(pasta, "#!/bin/sh\n");
    auto found = luban::subos::tools::first("pasta", view, Ports{});
    expect(fatal(static_cast<bool>(found)));
    expect(eq(found->bin, pasta));
    expect(eq(found->source, luban::subos::tools::Source::Payload)) << "the home's payload before the machine's";
    expect(eq(luban::subos::tools::to_string(found->source), "payload"));

    // Of several versions the latest, by their numbers: 0.10.6 is later than 0.9.1.
    for (const auto* version : {"0.8.0", "0.10.6", "0.9.1"})
        tk::write_file(home.dir() / "data/xpkgs/xim-x-okrun" / version / "bin/okrun", "#!/bin/sh\n");
    auto okrun = luban::subos::tools::first("okrun", view, Ports{});
    expect(fatal(static_cast<bool>(okrun)));
    expect(eq(okrun->bin, home.dir() / "data/xpkgs/xim-x-okrun/0.10.6/bin/okrun"));
    expect(eq(luban::subos::tools::payload_file(view, "okrun", "bin/okrun").value_or(""), okrun->bin));

    // mkfs.ext4 lives in sbin in e2fsprogs.
    const auto mkfs = home.dir() / "data/xpkgs/xim-x-e2fsprogs/1.47/sbin/mkfs.ext4";
    tk::write_file(mkfs, "#!/bin/sh\n");
    auto fs_tool = luban::subos::tools::first("mkfs.ext4", view, Ports{});
    expect(fatal(static_cast<bool>(fs_tool)));
    expect(eq(fs_tool->bin, mkfs));

    // A tool whose program has another name in its payload: the GL qemu is
    // qemu-system-x86_64 in xim:qemu-system-gl, and only the package's.
    expect(static_cast<bool>(luban::subos::tools::candidates("qemu-system-gl", view, Ports{}).empty()));
    const auto gl = home.dir() / "data/xpkgs/xim-x-qemu-system-gl/9.2.4/bin/qemu-system-x86_64";
    tk::write_file(gl, "#!/bin/sh\n");
    auto gl_tool = luban::subos::tools::first("qemu-system-gl", view, Ports{});
    expect(fatal(static_cast<bool>(gl_tool)));
    expect(eq(gl_tool->bin, gl));
    expect(eq(gl_tool->source, luban::subos::tools::Source::Payload));
}};

UTest SubosTools__AMachineBinaryThatIsAnotherHomesShimIsNotATool{"SubosTools.AMachineBinaryThatIsAnotherHomesShimIsNotATool", tag{"area:subos"}, clause{"TOOL-RESOLVE"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("tools-shim");
    const HomeView view{home.dir()};
    auto machine = luban::subos::tools::candidates("curl", view, Ports{});
    if (machine.empty()) skip((std::ostringstream{} << "no /usr/bin/curl on this machine").str());
    expect(eq(machine.front().source, luban::subos::tools::Source::Host));
    expect(eq(luban::subos::tools::to_string(machine.front().source), "system"));
    Ports shims;
    shims.shim_owner = [](const fs::path&) -> std::optional<fs::path> { return fs::path("/elsewhere"); };
    expect(static_cast<bool>(luban::subos::tools::candidates("curl", view, shims).empty()));
}};

// The three layers (the aarch64 design §2.1): every tool is a package of the
// index unless the operating system itself is the tool, and then it says
// why; no hint ever names a machine's package manager.
UTest SubosTools__EveryToolIsAPackageOrTheOperatingSystemAndSaysWhich{"SubosTools.EveryToolIsAPackageOrTheOperatingSystemAndSaysWhich", tag{"area:subos"}, clause{"TOOLS-PROVENANCE"}, [] {
    for (const auto& tool : luban::subos::tools::known()) {
        if (tool.package.empty()) {
            expect(!static_cast<bool>(tool.os.empty())) << tool.name << ": no package and no reason the OS provides it";
            expect(static_cast<bool>(luban::subos::tools::install_hint(tool.name).empty())) << tool.name;
        } else {
            expect(static_cast<bool>(tool.os.empty())) << tool.name << ": a package and the OS's at once";
            expect(eq(luban::subos::tools::install_hint(tool.name), "xlings install " + std::string(tool.package))) << tool.name;
        }
        expect(static_cast<bool>(tool.platform.empty() || tool.platform == "linux" || tool.platform == "linux-x86_64" ||
                    tool.platform == "macos" || tool.platform == "windows")) << tool.name;
    }
    for (const auto gone : {"cp", "xorriso", "qemu-img", "mksquashfs", "xclip"})
        expect(static_cast<bool>(std::ranges::none_of(luban::subos::tools::known(), [&](const auto& t) { return t.name == gone; })))
            << gone << " is written in process, or another tool covers it";
    expect(eq(luban::subos::tools::install_hint("qemu-system-x86_64"), "xlings install qemu-system"));
    expect(eq(luban::subos::tools::install_hint("qemu-system-aarch64"), "xlings install qemu-system"));
    expect(eq(luban::subos::tools::install_hint("wl-copy"), "xlings install wl-clipboard"));
    expect(eq(luban::subos::tools::install_hint("qemu-system-gl"), "xlings install qemu-system-gl"));
}};

// What a failed relocation says (design 2026-11-27 §9.3): how to get the tool
// elfpatch names, from this table -- a package, or what macOS provides.
UTest SubosTools__TheRelocationToolsSayHowToGetThem{"SubosTools.TheRelocationToolsSayHowToGetThem", tag{"area:subos"}, clause{"ELFPATCH-OUTCOME"}, [] {
    expect(eq(luban::subos::tools::how_to_get("patchelf"), "xlings install patchelf"));
    const auto mac = luban::subos::tools::how_to_get("install_name_tool");
    expect(ne(mac.find("the operating system's"), std::string::npos)) << mac;
    expect(ne(mac.find("xcode-select --install"), std::string::npos)) << mac;
    expect(static_cast<bool>(luban::subos::tools::how_to_get("no-such-tool").empty()));
}};

UTest SubosTools__ATreeIsCopiedInProcessWithLinksModesAndTimes{"SubosTools.ATreeIsCopiedInProcessWithLinksModesAndTimes", tag{"area:subos"}, clause{"TOOLS-PROVENANCE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("tools-copy-tree");
    const auto from = home.root() / "from";
    tk::write_file(from / "usr/bin/tool", "#!/bin/sh\necho tool\n");
    fs::permissions(from / "usr/bin/tool", fs::perms::owner_all | fs::perms::group_read);
    fs::create_directory_symlink("usr/bin", from / "bin");
    tk::write_file(from / "etc/ro/file", "x");
    fs::permissions(from / "etc/ro", fs::perms::owner_read | fs::perms::owner_exec);
    const auto to = home.root() / "to";
    tk::write_file(to / "already", "kept");
    auto copied = luban::platform::copy_tree(from, to);
    fs::permissions(from / "etc/ro", fs::perms::owner_all);
    expect(fatal(static_cast<bool>(copied))) << copied.error();
    expect(eq(tk::read_file(to / "usr/bin/tool"), "#!/bin/sh\necho tool\n"));
    expect(eq(fs::status(to / "usr/bin/tool").permissions() & fs::perms::all, fs::perms::owner_all | fs::perms::group_read));
    expect(static_cast<bool>(fs::is_symlink(to / "bin")));
    expect(eq(fs::read_symlink(to / "bin"), fs::path("usr/bin")));
    expect(eq(tk::read_file(to / "already"), "kept")) << "merged into, not replaced";
    expect(eq(fs::status(to / "etc/ro").permissions() & fs::perms::owner_write, fs::perms::none))
        << "a read-only directory's mode is applied after its contents";
    fs::permissions(to / "etc/ro", fs::perms::owner_all);
}};

UTest SubosTools__ATarballIsWrittenInProcessWithLinksKeptAndRootOwnedEntries{"SubosTools.ATarballIsWrittenInProcessWithLinksKeptAndRootOwnedEntries", tag{"area:subos"}, clause{"TOOL-RESOLVE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("tools-tar");
    const auto tree = home.root() / "tree";
    tk::write_file(tree / "usr/bin/hello", "#!/bin/sh\necho hello\n");
    fs::create_directory_symlink("usr/bin", tree / "bin");
    tk::write_file(tree / "etc/hostname", "luban\n");
    const auto archive = home.root() / "out.tar.gz";
    auto written = xlings::xim::write_tar_gz(tree, archive, xlings::xim::ArchiveOwner::Root);
    expect(fatal(static_cast<bool>(written))) << written.error();

    const auto back = home.root() / "back";
    auto extracted = xlings::xim::extract_archive(archive, back);
    expect(fatal(static_cast<bool>(extracted))) << extracted.error();
    expect(eq(tk::read_file(back / "usr/bin/hello"), "#!/bin/sh\necho hello\n"));
    expect(static_cast<bool>(fs::is_symlink(back / "bin"))) << "a link is stored as a link";
    expect(eq(fs::read_symlink(back / "bin"), fs::path("usr/bin")));

    // Who the entries belong to, as the tar format records it: 0/0.
    const fs::path tar = fs::exists("/usr/bin/tar") ? "/usr/bin/tar" : "/bin/tar";
    if (fs::exists(tar)) {
        auto listed = tk::run({.argv = {tar.string(), "--numeric-owner", "-tvzf", archive.string()},
                               .env = {{"PATH", "/usr/bin:/bin"}}});
        expect(fatal(eq(listed.exit_code, 0))) << listed.transcript();
        std::istringstream lines(listed.out);
        int entries = 0;
        for (std::string line; std::getline(lines, line);) {
            if (line.empty()) continue;
            ++entries;
            // GNU tar: "-rw-r--r-- 0/0 22 ..."; bsdtar (macOS): "-rw-r--r--  0 0 0 22 ..."
            // (link count, uid, gid).
            std::istringstream fields(line);
            std::vector<std::string> f;
            for (std::string w; fields >> w && f.size() < 4;) f.push_back(w);
            expect(fatal(ge(f.size(), 3u))) << line;
            if (f[1].find('/') != std::string::npos) expect(eq(f[1], "0/0")) << line;
            else expect(static_cast<bool>(f.size() == 4 && f[2] == "0" && f[3] == "0")) << line;
        }
        expect(ge(entries, 5));
    }
}};
