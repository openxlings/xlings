// `subos new --offline-from <dir>` takes what the directory holds itself (design 2026-12-27 D236): each level of its
// layout is a directory, and what is inside a payload or an index is placed as it is. A directory that is anything
// else is refused as a whole, and the home stays as it was.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.subos.offline;
import xlings.runtime;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace offline = xlings::subos::offline;

namespace {

struct Bundle {
    tk::Home home;
    fs::path dir, elsewhere;

    explicit Bundle(std::string_view name) : home(tk::Home::isolated(name)), dir(home.root() / "bundle"), elsewhere(home.root() / "elsewhere") {
        tk::write_file(dir / "payloads/fixture-x-tool/1.0.0/bin/tool", "#!/bin/sh\necho tool\n");
        tk::write_file(dir / "payloads/fixture-x-tool/1.0.0/.xpkg-install.json", "{\n  \"version\": \"1.0.0\",\n  \"registered\": 1,\n  \"revision\": 0\n}\n");
        tk::write_file(dir / "index/xim-pkgindex/pkgs/t/tool.lua", "package = {}\n");
        tk::write_file(elsewhere / "1.0.0/note", "not the bundle's");
        tk::write_file(elsewhere / "pkgs/n/note", "not the bundle's");
    }
    // `level` of the bundle's layout, as a link to a directory beside the bundle.
    void link(const fs::path& level) const {
        fs::rename(dir / level, home.root() / "moved");
        std::error_code ec;
        fs::create_directory_symlink(home.root() / "moved", dir / level, ec);
        if (ec) skip("this host makes no directory links: " + ec.message());
    }
};

std::string refused_(const fs::path& dir) {
    const auto content = offline::content(dir);
    return content ? std::string("(taken)") : content.error().message;
}

}  // namespace

E2E OfflineContent__WhatTheDirectoryHoldsIsPlacedAsItIs{"OfflineContent.WhatTheDirectoryHoldsIsPlacedAsItIs", tag{"area:subos"}, clause{"OFFLINE-OWN-CONTENT"}, [] {
    const Bundle b("offline-as-it-is");
    const auto payload = b.dir / "payloads/fixture-x-tool/1.0.0";
    std::error_code ec;
    fs::create_symlink("bin/tool", payload / "inside", ec);
    if (ec) skip("this host makes no links: " + ec.message());
    fs::create_symlink(b.elsewhere / "1.0.0/note", payload / "outside");
    fs::create_symlink("nowhere", payload / "dangling");
    // A file beside the directories is no part of the layout.
    tk::write_file(b.dir / "payloads/README", "a note");

    const auto content = offline::content(b.dir);
    expect(fatal(static_cast<bool>(content))) << (content ? "" : content.error().message);
    expect(eq(content->size(), std::size_t{2}));
    const auto placed = offline::place(*content, b.home.dir());
    expect(fatal(static_cast<bool>(placed))) << (placed ? "" : placed.error());
    expect(eq(*placed, std::size_t{2}));
    const auto at = b.home.dir() / "data/xpkgs/fixture-x-tool/1.0.0";
    expect(eq(tk::read_file(at / "bin/tool"), "#!/bin/sh\necho tool\n"));
    expect(eq(fs::read_symlink(at / "inside"), fs::path("bin/tool")));
    expect(eq(fs::read_symlink(at / "outside"), b.elsewhere / "1.0.0/note"));
    expect(eq(fs::read_symlink(at / "dangling"), fs::path("nowhere")));
    // The record is this home's to complete, and what a link names is as it was.
    expect(eq(tk::read_file(at / ".xpkg-install.json").find("registered"), std::string::npos));
    expect(eq(tk::read_file(b.elsewhere / "1.0.0/note"), "not the bundle's"));
    expect(static_cast<bool>(fs::exists(b.home.dir() / "data/xim-pkgindex/pkgs/t/tool.lua")));
    // Placed once: what the home has is left.
    expect(eq(offline::place(*content, b.home.dir()).value_or(9), std::size_t{0}));
}};

E2E OfflineContent__ALevelThatIsALinkIsRefused{"OfflineContent.ALevelThatIsALinkIsRefused", tag{"area:subos"}, clause{"OFFLINE-OWN-CONTENT"}, [] {
    for (const std::string_view level : {"payloads", "payloads/fixture-x-tool", "payloads/fixture-x-tool/1.0.0", "index", "index/xim-pkgindex"}) {
        const Bundle b("offline-link");
        b.link(level);
        const auto why = refused_(b.dir);
        expect(ne(why.find("is a link"), std::string::npos)) << level << ": " << why;
        expect(ne(why.find((b.dir / level).make_preferred().string()), std::string::npos)) << "the path is named: " << why;
    }
}};

E2E OfflineContent__ANameOfTheHomesOwnIsNotAnIndex{"OfflineContent.ANameOfTheHomesOwnIsNotAnIndex", tag{"area:subos"}, clause{"OFFLINE-OWN-CONTENT"}, [] {
    for (const std::string_view name : {"xpkgs", "runtimedir", "trash", "stale", "roots", "bound", "versions.json", ".hidden"}) {
        const Bundle b("offline-name");
        tk::write_file(b.dir / "index" / name / "pkgs/a/a.lua", "package = {}\n");
        expect(ne(refused_(b.dir).find("home's own"), std::string::npos)) << name << ": " << refused_(b.dir);
    }
}};

// Through the command: refused with what to do, before anything is made.
E2E OfflineContent__TheCommandLeavesTheHomeAsItWas{"OfflineContent.TheCommandLeavesTheHomeAsItWas", tag{"area:subos"}, clause{"OFFLINE-OWN-CONTENT"}, cap::xlings_bin, [] {
    const Bundle b("offline-command");
    expect(fatal(eq(b.home.xlings({"self", "init"}).exit_code, 0)));
    b.link("payloads/fixture-x-tool/1.0.0");
    const auto made = b.home.xlings({"subos", "new", "carried", "--offline-from", b.dir.string()});
    expect(eq(made.exit_code, 1)) << made.transcript();
    expect(ne(made.transcript().find("is a link"), std::string::npos)) << made.transcript();
    expect(ne(made.transcript().find("cp -rL"), std::string::npos)) << made.transcript();
    expect(!static_cast<bool>(fs::exists(b.home.dir() / "data/xpkgs/fixture-x-tool"))) << made.transcript();
    expect(!static_cast<bool>(fs::exists(b.home.dir() / "subos/carried"))) << made.transcript();
}};
