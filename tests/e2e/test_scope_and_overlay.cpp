// The scope a command acts on is one value, a write makes it observed, a
// removal works from what the home recorded, the overlay's recipes are taken
// or refused by one decision, and a "not found" says how old the index is
// (design 2026-11-27 §21; #747, #748, #749, #750, #751).
import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

namespace {

const char* const kExe = tk::is_windows ? ".cmd" : "";

// A package whose program prints its own name.
std::string recipe(std::string_view name, std::string_view ns = {}, std::string_view extra = {}) {
    const auto nsLine = ns.empty() ? std::string{} : std::format("namespace = '{}',", ns);
    return std::format(R"LUA(
        -- {3}
        package = {{
            spec = '1', name = '{0}', {1} type = 'package', archs = {{'x86_64', 'aarch64'}},
            programs = {{'{0}'}},
            xpm = {{linux = {{['1.0.0'] = {{}}}}, macosx = {{['1.0.0'] = {{}}}}, windows = {{['1.0.0'] = {{}}}}}}
        }}
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            local dir = path.join(pkginfo.install_dir(), 'bin')
            os.mkdir(dir)
            if os.host() == 'windows' then
                io.writefile(path.join(dir, '{0}{2}'), '@echo {0}\r\n')
            else
                io.writefile(path.join(dir, '{0}'), '#!/bin/sh\necho {0}\n')
                os.exec('chmod +x ' .. path.join(dir, '{0}'))
            end
            return true
        end
        function config()
            xvm.add('{0}', {{bindir = path.join(pkginfo.install_dir(), 'bin')}})
            return true
        end
        function uninstall()
            xvm.remove('{0}')
            return true
        end
    )LUA", name, nsLine, kExe, extra);
}

// A home whose indexes are a fixture: `xim` (empty, `index-compat.json`
// reserving `subos`) and `fixture`. `init` = false leaves the home as a
// package manager leaves it: the binary, the configuration, nothing laid out.
tk::Home fixture_home(std::string_view name, std::vector<std::string> packages, bool init = true) {
    auto home = tk::Home::isolated(name);
    const auto primary = home.root() / "primary";
    fs::create_directories(primary / "pkgs");
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(primary / "index-compat.json", R"({"namespaces": {"reserved": ["subos"]}})");
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    for (const auto& p : packages) tk::write_file(repo / "pkgs" / p.substr(0, 1) / (p + ".lua"), recipe(p));
    const nlohmann::json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array({
            {{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}},
            {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    fs::copy_file(tk::xlings_binary(), home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    if (init) expect(eq(home.xlings({"self", "init"}).exit_code, 0));
    return home;
}

fs::path shim(const tk::Home& home, std::string_view subos, std::string_view program) {
    return home.dir() / "subos" / subos / "bin" / (std::string(program) + (tk::is_windows ? ".exe" : ""));
}

tk::RunResult in_dir(const tk::Home& home, const fs::path& cwd, std::vector<std::string> args) {
    return home.xlings(tk::RunOptions{.argv = std::move(args), .cwd = cwd});
}

nlohmann::json read_json(const fs::path& file) {
    expect(static_cast<bool>(fs::exists(file))) << file;
    return nlohmann::json::parse(tk::read_file(file), nullptr, false);
}

}  // namespace

// #749: inside a project, a removal of a package that only the home's subos has
// acts on that subos -- its workspace, its shim table -- and leaves the
// project's file and every other program's shim alone. The project's file holds
// what the project installed, not a copy of the home's database.
Suite ScopeOneAnswer__ARemovalInsideAProjectActsOnTheSubosThatHasThePackage{"ScopeOneAnswer.ARemovalInsideAProjectActsOnTheSubosThatHasThePackage", tag{"area:xim"}, clause{"SCOPE-ONE-ANSWER"}, cap::xlings_bin, [] {
    auto home = fixture_home("scope-one-answer", {"tool", "other", "projtool"});
    for (const auto* t : {"fixture:tool", "fixture:other"})
        expect(fatal(eq(home.xlings({"install", t, "-y"}).exit_code, 0))) << t;
    const auto project = home.root() / "project";
    tk::write_file(project / ".xlings.json", R"({"workspace": {}})");
    auto installed = in_dir(home, project, {"install", "fixture:projtool", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto projectState = project / ".xlings" / ".xlings.json";
    const auto versions = read_json(projectState).value("versions", nlohmann::json::object());
    expect(static_cast<bool>(versions.contains("projtool"))) << versions.dump();
    expect(!static_cast<bool>(versions.contains("other"))) << "the home's registrations are not copied into the project: " << versions.dump();

    auto removed = in_dir(home, project, {"remove", "fixture:tool", "-y"});
    const auto out = removed.transcript();
    expect(fatal(eq(removed.exit_code, 0))) << out;
    expect(ne(out.find("subos: default"), std::string::npos)) << out;
    const auto ws = read_json(home.dir() / "subos" / "default" / ".xlings.json")["workspace"];
    expect(!static_cast<bool>(ws.contains("tool"))) << ws.dump();
    expect(static_cast<bool>(fs::exists(shim(home, "default", "other")))) << "another program's shim went: " << out;
    expect(!static_cast<bool>(fs::exists(shim(home, "default", "tool")))) << out;

    // `--subos _` inside the project is the project's subos.
    auto own = in_dir(home, project, {"remove", "fixture:projtool", "--subos", "_", "-y"});
    expect(eq(own.exit_code, 0)) << own.transcript();
    // An anonymous project subos keeps its workspace in the project's state file.
    const auto projectWs = read_json(projectState).value("workspace", nlohmann::json::object());
    expect(!static_cast<bool>(projectWs.contains("projtool"))) << projectWs.dump() << own.transcript();
}};

// #748: the first install of a home nobody laid out (the binary and a
// configuration, no subos yet) makes the program's shim; a named subos that
// does not exist is not created by installing into it.
Suite ScopeOneAnswer__TheFirstInstallOfAHomeMakesItsShims{"ScopeOneAnswer.TheFirstInstallOfAHomeMakesItsShims", tag{"area:xim"}, clause{"FIRST-INSTALL-SHIM"}, cap::xlings_bin, [] {
    auto home = fixture_home("first-install-shim", {"tool"}, /*init=*/false);
    expect(fatal(!static_cast<bool>(fs::exists(home.dir() / "subos" / "default"))));
    auto first = home.xlings({"install", "fixture:tool", "-y"});
    const auto out = first.transcript();
    expect(fatal(eq(first.exit_code, 0))) << out;
    expect(eq(out.find("could not be read"), std::string::npos)) << out;
    expect(static_cast<bool>(fs::exists(shim(home, "default", "tool")))) << out;

    auto missing = home.xlings({"install", "fixture:tool", "-y"}, {{"XLINGS_ACTIVE_SUBOS", "nosuch"}});
    expect(eq(missing.exit_code, 2)) << missing.transcript();
    expect(ne(missing.transcript().find("subos 'nosuch' does not exist"), std::string::npos)) << missing.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos" / "nosuch")));
}};

// #749 (its comment): a package installed from a local recipe is removed after
// the recipe is: from the scope's record and the payload's kept recipe, not
// from an index that never had it.
Suite ScopeOneAnswer__ALocalPackageIsRemovedAfterItsRecipe{"ScopeOneAnswer.ALocalPackageIsRemovedAfterItsRecipe", tag{"area:xim"}, clause{"REMOVE-FROM-RECORDS"}, cap::xlings_bin, [] {
    auto home = fixture_home("remove-from-records", {});
    const auto file = home.root() / "mine.lua";
    tk::write_file(file, recipe("mine"));
    expect(fatal(eq(home.xlings({"config", "--add-xpkg", file.string()}).exit_code, 0)));
    auto installed = home.xlings({"install", "local:mine", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto payload = home.dir() / "data" / "xpkgs" / "local-x-mine" / "1.0.0";
    expect(fatal(static_cast<bool>(fs::exists(payload))));
    expect(fatal(eq(home.xlings({"config", "--remove-xpkg", "mine"}).exit_code, 0)));
    auto removed = home.xlings({"remove", "mine", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(eq(removed.transcript().find("not found in the synced index"), std::string::npos)) << removed.transcript();
    expect(!static_cast<bool>(fs::exists(payload))) << removed.transcript();
}};

// #750 and #747: the overlay takes a recipe or refuses it by the catalog's one
// decision; `local:<name>` is the overlay's recipe whatever namespace it
// declares, the index's copy of the same package keeps its full name.
Suite ScopeOneAnswer__TheOverlayTakesOrRefusesByTheCatalogsDecision{"ScopeOneAnswer.TheOverlayTakesOrRefusesByTheCatalogsDecision", tag{"area:xim"}, clause{"OVERLAY-ACCEPT"}, cap::xlings_bin, [] {
    auto home = fixture_home("overlay-accept", {"shared"});
    tk::write_file(home.root() / "empty.lua", "");
    auto empty = home.xlings({"config", "--add-xpkg", (home.root() / "empty.lua").string()});
    expect(eq(empty.exit_code, 2)) << empty.transcript();
    expect(ne(empty.transcript().find("declares no package"), std::string::npos)) << empty.transcript();

    tk::write_file(home.root() / "reserved.lua", recipe("reserved", "subos"));
    auto reserved = home.xlings({"config", "--add-xpkg", (home.root() / "reserved.lua").string()});
    expect(eq(reserved.exit_code, 2)) << reserved.transcript();
    expect(ne(reserved.transcript().find("the namespace 'subos'"), std::string::npos)) << reserved.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "data" / "xim-pkgindex-local" / "pkgs" / "r" / "reserved.lua")));

    // One an older client added: listed as refused, cleared as refused.
    tk::write_file(home.dir() / "data" / "xim-pkgindex-local" / "pkgs" / "r" / "reserved.lua", recipe("reserved", "subos"));
    auto listed = home.xlings({"config", "--list-xpkg"});
    expect(ne(listed.transcript().find("refused"), std::string::npos)) << listed.transcript();
    auto cleared = home.xlings({"config", "--clear-xpkg", "refused"});
    expect(eq(cleared.exit_code, 0)) << cleared.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "data" / "xim-pkgindex-local" / "pkgs" / "r" / "reserved.lua")));

    // The index's package, a changed copy in the overlay under the same
    // namespace: each reachable by its own name.
    tk::write_file(home.root() / "shared.lua", recipe("shared", "fixture", "a local change"));
    expect(fatal(eq(home.xlings({"config", "--add-xpkg", (home.root() / "shared.lua").string()}).exit_code, 0)));
    auto overlay = home.xlings({"install", "local:shared", "-y"});
    expect(eq(overlay.exit_code, 0)) << overlay.transcript();
    auto index = home.xlings({"info", "fixture:shared"});
    expect(eq(index.exit_code, 0)) << index.transcript();
    expect(eq(index.transcript().find("ambiguous"), std::string::npos)) << index.transcript();
}};

// A local recipe is in an index without libs (the overlay): one of spec 3 that
// imports a lib of the primary index at its top level is read with the primary
// index's libs, as its hooks run -- not refused as "not in an index" at the
// read while its hooks would have found them (xim-pkgindex#1477's registration
// test with 2026.12.5.1).
Suite ScopeOneAnswer__ALocalRecipeReadsThePrimaryIndexLibs{"ScopeOneAnswer.ALocalRecipeReadsThePrimaryIndexLibs", tag{"area:xim"}, clause{"OVERLAY-HOST-LIBS"}, cap::xlings_bin, [] {
    auto home = fixture_home("overlay-host-libs", {});
    tk::write_file(home.root() / "primary" / "libs" / "probelib.lua",
                   "local M = {}\nfunction M.word() return 'primary' end\nreturn M\n");
    tk::write_file(home.root() / "loose.lua", R"LUA(
package = {
    spec = "3", name = "loose", type = "package", archs = {"x86_64", "aarch64"},
    xpm = { linux = { ["1.0.0"] = {} }, macosx = { ["1.0.0"] = {} }, windows = { ["1.0.0"] = {} } },
}
import("xim.libxpkg.fs")
import("xim.libxpkg.path")
import("xim.libxpkg.pkginfo")
import("xim.pkgindex.probelib")
local word = probelib.word()
function install()
    fs.mkdir(pkginfo.install_dir())
    fs.write(path.join(pkginfo.install_dir(), "word"), probelib.word())
    return true
end
)LUA");
    auto added = home.xlings({"config", "--add-xpkg", (home.root() / "loose.lua").string()});
    expect(fatal(eq(added.exit_code, 0))) << added.transcript();
    auto installed = home.xlings({"install", "local:loose", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto word = home.dir() / "data" / "xpkgs" / "local-x-loose" / "1.0.0" / "word";
    expect(fatal(static_cast<bool>(fs::exists(word)))) << installed.transcript();
    expect(eq(tk::read_file(word), "primary"));
}};

// #751: a package the synced index does not have is answered with how old the
// snapshot is and, through a regional mirror, how to read the global one --
// never "the index is current" on the strength of a fresh fetch.
Suite ScopeOneAnswer__NotFoundSaysHowOldTheSnapshotIs{"ScopeOneAnswer.NotFoundSaysHowOldTheSnapshotIs", tag{"area:xim"}, clause{"INDEX-SNAPSHOT-AGE"}, cap::xlings_bin, [] {
    auto home = fixture_home("index-snapshot-age", {"tool"});
    expect(fatal(eq(home.xlings({"install", "fixture:tool", "-y"}).exit_code, 0)));
    const auto threeDaysAgo = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now() - std::chrono::days{3});
    const nlohmann::json facts = {{"index_version", "abc1234"}, {"generated_at", std::format("{:%FT%TZ}", threeDaysAgo)},
                                  {"mirror", "CN"}, {"frozen_since", "2026-12-03T01:24:00Z"}};
    tk::write_file(home.dir() / "data" / "xim-pkgindex" / ".xlings-index-snapshot.json", facts.dump());
    auto missing = home.xlings({"info", "nosuch-package"});
    const auto out = missing.transcript();
    expect(ne(missing.exit_code, 0)) << out;
    expect(ne(out.find("published 3 days ago (mirror CN)"), std::string::npos)) << out;
    expect(ne(out.find("held it since 2026-12-03T01:24:00Z"), std::string::npos)) << out;
    expect(eq(out.find("the index is current"), std::string::npos)) << out;
}};

// #749 (a): a project's binding written by another home (a run with
// XLINGS_HOME=<other> inside the project) runs this home's copy of the same
// payload once that home is gone, instead of a path into it.
Suite ScopeOneAnswer__ABindingAnotherHomeRecordedRunsThisHomesPayload{"ScopeOneAnswer.ABindingAnotherHomeRecordedRunsThisHomesPayload", tag{"area:xim"}, clause{"PROJECT-OTHER-HOME"}, cap::xlings_bin, only{mcpplibs::mtest::platform::linux}, [] {
    auto mine = fixture_home("other-home-mine", {"tool"});
    auto other = fixture_home("other-home-other", {"tool"});
    expect(fatal(eq(mine.xlings({"install", "fixture:tool", "-y"}).exit_code, 0)));
    const auto project = mine.root() / "project";
    tk::write_file(project / ".xlings.json", R"({"workspace": {}})");
    auto theirs = in_dir(other, project, {"install", "fixture:tool", "-y"});
    expect(fatal(eq(theirs.exit_code, 0))) << theirs.transcript();
    fs::remove_all(other.dir() / "data" / "xpkgs");
    auto ran = tk::run({.argv = {shim(mine, "default", "tool").string()}, .env = mine.env(), .cwd = project});
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    expect(ne(ran.out.find("tool"), std::string::npos)) << ran.transcript();
}};
