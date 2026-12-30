// A project's declaration (design 2026-12-11 §5.3, docs/specs/xlings-toml.md): xlings.toml says what
// the project stacks on (base), a person's .xlings.json keeps working and is brought forward by the
// first command that writes the project, and what cannot be read stops what acts on the project.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// A package of versions `versions` whose program of its name prints its name and version.
std::string recipe_(std::string_view name) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['1.0.0'] = {{}}, ['2.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{0}'), '#!/bin/sh\necho {0} ' .. pkginfo.version() .. '\n')
  os.exec('chmod +x ' .. path.join(bin, '{0}'))
  return true
end
function config()
  xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", name);
}

// A package whose program prints the variables the tests set.
std::string env_recipe_() {
    return R"LUA(
package = { spec = '1', name = 'showenv', description = 'showenv', type = 'package', archs = {'x86_64', 'aarch64'},
  xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, 'showenv'),
    '#!/bin/sh\necho "GREETING=$GREETING"\necho "FROMPKG=$FROMPKG"\necho "TOOLS=$TOOLS"\necho "PROJ=$PROJ"\n')
  os.exec('chmod +x ' .. path.join(bin, 'showenv'))
  return true
end
function config()
  xvm.add('showenv', { bindir = path.join(pkginfo.install_dir(), 'bin') })
  return true
end
)LUA";
}

// A home whose xlings is its own, with an index of `demo` and `tool` (1.0.0, 2.0.0).
tk::Home home_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", recipe_("demo"));
    tk::write_file(index / "pkgs" / "t" / "tool.lua", recipe_("tool"));
    tk::write_file(index / "pkgs" / "s" / "showenv.lua", env_recipe_());
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

tk::RunResult in_(const tk::Home& home, const fs::path& dir, std::vector<std::string> args) {
    tk::RunOptions o;
    o.argv = std::move(args);
    o.cwd = dir;
    return home.xlings(std::move(o));
}

// A program of the home, run by name from `dir` (its shim), as a shell there would.
tk::RunResult program_(const tk::Home& home, const fs::path& dir, std::string_view name) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
    o.env = home.env();
    o.cwd = dir;
    return tk::run(o);
}

}  // namespace

E2E ProjectDeclaration__AnUndeclaredProgramIsAmbientUntilTheScopeIsClosed{"ProjectDeclaration.AnUndeclaredProgramIsAmbientUntilTheScopeIsClosed", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-BASE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-ambient");
    // The shell's environment has tool 1.0.0; the environment `dev`, tool 2.0.0.
    expect(fatal(eq(home.xlings({"install", "tool@1.0.0", "-y"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "dev"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"install", "tool@2.0.0", "--subos", "dev", "-y"}).exit_code, 0)));
    const auto devBefore = tk::read_file(home.dir() / "subos" / "dev" / ".xlings.json");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    const auto runs = [&](std::string_view name, std::string_view says, bool closed = false) {
        tk::RunOptions o;
        o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
        o.env = home.env();
        if (closed) o.env["XLINGS_CLOSED"] = "1";
        o.cwd = project;
        const auto r = tk::run(o);
        if (says.empty()) { expect(ne(r.exit_code, 0)) << name << "\n" << r.transcript(); return; }
        expect(eq(r.exit_code, 0)) << name << "\n" << r.transcript();
        expect(ne(r.out.find(says), std::string::npos)) << r.transcript();
    };

    // What the file declares comes from the project; what it does not, from the shell's environment (ambient).
    const auto installed = in_(home, project, {"install"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    runs("demo", "demo 2.0.0");
    runs("tool", "tool 1.0.0");
    // Closed (XLINGS_CLOSED=1): only the file.
    runs("demo", "demo 2.0.0", true);
    runs("tool", "", true);   // the home's tool is not under a closed project
    // The shell's environment is read, never written by a project's install.
    const auto wrote = in_(home, project, {"install", "demo@1.0.0", "-y"});
    expect(eq(wrote.exit_code, 0)) << wrote.transcript();
    expect(eq(tk::read_file(home.dir() / "subos" / "dev" / ".xlings.json"), devBefore));
}};

E2E ProjectDeclaration__APersonsJsonWorksAndTheFirstWriteBringsItForward{"ProjectDeclaration.APersonsJsonWorksAndTheFirstWriteBringsItForward", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-LEGACY-FILE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-legacy");
    const auto project = home.root() / "project";
    tk::write_file(project / ".xlings.json", R"({"subos": "mine", "workspace": {"demo": "1.0.0"}})");
    // Read-only commands never write the project directory.
    const auto listed = in_(home, project, {"list"});
    expect(eq(listed.exit_code, 0)) << listed.transcript();
    expect(!static_cast<bool>(fs::exists(project / "xlings.toml")));
    // The first command that writes it: the project works as before, and xlings.toml is written.
    const auto first = in_(home, project, {"install"});
    expect(fatal(eq(first.exit_code, 0))) << first.transcript();
    expect(fatal(static_cast<bool>(fs::exists(project / "xlings.toml")))) << first.transcript();
    expect(ne(first.transcript().find("xlings.toml is written from .xlings.json"), std::string::npos)) << first.transcript();
    const auto toml = tk::read_file(project / "xlings.toml");
    expect(ne(toml.find("[subos]"), std::string::npos)) << toml;
    expect(ne(toml.find("name = 'mine'"), std::string::npos)) << toml;
    expect(ne(toml.find("demo = '1.0.0'"), std::string::npos)) << toml;
    expect(static_cast<bool>(fs::is_directory(project / ".xlings" / "subos" / "_")));
    expect(!static_cast<bool>(fs::exists(project / ".xlings" / "subos" / "mine")));
    const auto ran = program_(home, project, "demo");
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    expect(ne(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    // Both files: the note is not repeated while nothing differs; a difference is named once.
    const auto again = in_(home, project, {"install"});
    expect(eq(again.transcript().find("no longer read here"), std::string::npos)) << again.transcript();
    tk::write_file(project / ".xlings.json", R"({"subos": "mine", "workspace": {"demo": "2.0.0"}})");
    const auto differs = in_(home, project, {"install"});
    expect(ne(differs.transcript().find("the two workspaces differ in"), std::string::npos)) << differs.transcript();
    expect(eq(in_(home, project, {"install"}).transcript().find("no longer read here"), std::string::npos));

    // A key xlings.toml has no place for: nothing is written, the key is named.
    const auto other = home.root() / "other";
    tk::write_file(other / ".xlings.json", R"({"workspace": {"demo": "1.0.0"}, "colour": "red"})");
    const auto kept = in_(home, other, {"install"});
    expect(eq(kept.exit_code, 0)) << kept.transcript();
    expect(!static_cast<bool>(fs::exists(other / "xlings.toml")));
    expect(ne(kept.transcript().find("'colour'"), std::string::npos)) << kept.transcript();
}};

E2E ProjectDeclaration__WhatCannotBeReadStopsWhatActsOnTheProject{"ProjectDeclaration.WhatCannotBeReadStopsWhatActsOnTheProject", tag{"area:scope"}, clause{"SCOPE-LEGACY-FILE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-unreadable");
    expect(fatal(eq(home.xlings({"install", "demo@1.0.0", "-y"}).exit_code, 0)));
    const auto project = home.root() / "project";
    // A section this xlings does not know: never ignored, the program does not run in its place.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n\n[machine]\ncpus = 2\n");
    const auto install = in_(home, project, {"install"});
    expect(eq(install.exit_code, 1)) << install.transcript();
    expect(ne(install.transcript().find("xlings.toml:4"), std::string::npos)) << install.transcript();
    expect(ne(install.transcript().find("'machine' is not a table xlings.toml has"), std::string::npos)) << install.transcript();
    const auto ran = program_(home, project, "demo");
    expect(eq(ran.exit_code, 1)) << ran.transcript();
    expect(eq(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    // Not TOML: its line.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \n");
    const auto broken = in_(home, project, {"list"});
    expect(eq(broken.exit_code, 1)) << broken.transcript();
    expect(ne(broken.transcript().find("xlings.toml:2"), std::string::npos)) << broken.transcript();
}};

E2E ProjectDeclaration__TheDeclarationComesBeforeItsLayersSelections{"ProjectDeclaration.TheDeclarationComesBeforeItsLayersSelections", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-PIN-PRECEDENCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-pin");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    expect(fatal(eq(in_(home, project, {"install", "--no-declare", "demo@2.0.0", "-y"}).exit_code, 0)));
    // A selection the declaration overrides is refused, and what runs is the declared version.
    const auto use = in_(home, project, {"use", "demo", "2.0.0"});
    expect(eq(use.exit_code, 1)) << use.transcript();
    expect(ne(use.transcript().find("demo is 1.0.0 in this project's declaration"), std::string::npos)) << use.transcript();
    expect(ne(use.transcript().find("xlings use demo 2.0.0 -g"), std::string::npos)) << use.transcript();
    auto ran = program_(home, project, "demo");
    expect(ne(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    // info names where the version in effect comes from: the project, not its files (XT-8).
    const auto info = in_(home, project, {"info", "demo"});
    expect(ne(info.out.find("project project"), std::string::npos)) << info.transcript();
    expect(eq(info.out.find("xlings.toml"), std::string::npos)) << info.transcript();
    const auto listed = in_(home, project, {"list"});
    expect(ne(listed.out.find("declared"), std::string::npos)) << listed.transcript();
    // A declared version not installed in the project: no other version runs in its place (#765).
    expect(fatal(eq(in_(home, project, {"remove", "demo@2.0.0", "-y"}).exit_code, 0)));
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    ran = program_(home, project, "demo");
    expect(ne(ran.exit_code, 0)) << ran.transcript();
    expect(eq(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    expect(ne(ran.transcript().find("demo@2.0.0 is the version this project asks for"), std::string::npos)) << ran.transcript();
    expect(eq(in_(home, project, {"install"}).exit_code, 0));
    ran = program_(home, project, "demo");
    expect(ne(ran.out.find("demo 2.0.0"), std::string::npos)) << ran.transcript();
}};

E2E ProjectDeclaration__WhatTheHomeHasIsSaidOfAProjectNotSetUpAndOfAnInstallThatNeedsNone{"ProjectDeclaration.WhatTheHomeHasIsSaidOfAProjectNotSetUpAndOfAnInstallThatNeedsNone", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-PIN-PRECEDENCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-home-has");
    expect(fatal(eq(home.xlings({"install", "demo@1.0.0", "-y"}).exit_code, 0)));
    // The version is the home's, and this project has not taken it: not "not installed" beside a list that names it.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    auto ran = program_(home, project, "demo");
    expect(ne(ran.exit_code, 0)) << ran.transcript();
    expect(ran.transcript().contains("demo@1.0.0 is the version this project asks for, and it is not set up there yet, though the home has it")) << ran.transcript();
    expect(eq(in_(home, project, {"install"}).exit_code, 0));
    ran = program_(home, project, "demo");
    expect(ran.out.contains("demo 1.0.0")) << ran.transcript();
    // One the home has not is said as that.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    expect(program_(home, project, "demo").transcript().contains("and it is not installed yet"));
    // Asked for by its name alone, what is here answers, and the newer one is named.
    auto said = home.xlings({"install", "demo", "-y"});
    expect(eq(said.exit_code, 0)) << said.transcript();
    expect(said.out.contains("demo@1.0.0 is already installed") && said.out.contains("xlings update demo") && said.out.contains("2.0.0 is available")) << said.transcript();
    expect(eq(home.xlings({"update", "demo", "-y"}).exit_code, 0));
    said = home.xlings({"install", "demo", "-y"});
    expect(said.out.contains("demo@2.0.0 is already installed") && !said.out.contains("is available")) << said.transcript();
}};

E2E ProjectDeclaration__AnEnvironmentAndTheHomeDeclareTheirOwn{"ProjectDeclaration.AnEnvironmentAndTheHomeDeclareTheirOwn", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-BASE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("env-declaration");
    const auto env = home.dir() / "subos" / "default";
    // An environment's xlings.toml (XT-3): a bare install outside a project sets up what it
    // declares, and its version is the one that runs.
    tk::write_file(env / "xlings.toml", "[dependencies]\ntool = \"2.0.0\"\n");
    const auto outside = home.root();
    auto r = in_(home, outside, {"install", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(fatal(eq(home.xlings({"install", "--no-declare", "tool@1.0.0", "-y"}).exit_code, 0)));
    r = program_(home, outside, "tool");
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.out.find("tool 2.0.0"), std::string::npos)) << r.transcript();
    // A project on it reads its declaration too; the project's own comes first.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    r = program_(home, project, "tool");
    expect(ne(r.out.find("tool 2.0.0"), std::string::npos)) << r.transcript();

    // The home environment's directory is not a project, though it holds an xlings.toml.
    r = in_(home, env, {"install", "-y"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(!fs::exists(env / ".xlings")) << "the environment was taken for a project";

    // A key of another layer, or a file that is not TOML, stops what acts on the environment and
    // its programs, the line named; it is never read as empty.
    tk::write_file(env / "xlings.toml", "mirror = \"CN\"\n");
    r = home.xlings({"use", "tool", "1.0.0"});
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(ne(r.err.find("xlings.toml cannot be used"), std::string::npos)) << r.transcript();
    expect(ne(r.err.find("xlings.toml:1"), std::string::npos)) << r.transcript();
    r = program_(home, outside, "tool");
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(ne(r.err.find("xlings.toml cannot be used"), std::string::npos)) << r.transcript();
    fs::remove(env / "xlings.toml");

    // The home's xlings.toml declares its settings: they take effect, and config does not write
    // over them.
    tk::write_file(home.dir() / "xlings.toml", "[xlings]\nlang = \"zh\"\n");
    r = home.xlings({"config", "--lang", "en"});
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(ne(r.err.find("is declared in the home's xlings.toml"), std::string::npos)) << r.transcript();
    expect(eq(Json::parse(tk::read_file(home.dir() / ".xlings.json")).value("lang", ""), std::string(""))) << "config wrote over a declaration";
    tk::write_file(home.dir() / "xlings.toml", "[dependencies]\ntool = \"1.0.0\"\n");
    r = home.xlings({"config"});
    expect(ne(r.err.find("subos/<name>/xlings.toml"), std::string::npos)) << r.transcript();
}};

namespace {

// The `scope_change` record a command's interface run emitted, or null.
Json scope_change_(const tk::RunResult& r) {
    for (const auto& line : r.json_lines())
        if (line.value("kind", "") == "data" && line.value("dataKind", "") == "scope_change") return line["payload"];
    return nullptr;
}

}  // namespace

E2E ScopeTransaction__TheExitCodeIsWhatTheScopeIsAfterTheCommand{"ScopeTransaction.TheExitCodeIsWhatTheScopeIsAfterTheCommand", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-TXN-POSTCONDITION"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("scope-txn");
    // An install: in the store, registered here, serving the program nothing served -- said as one record.
    auto installed = home.xlings({"interface", "install_packages", "--args", R"({"targets":["demo@1.0.0"],"yes":true})"});
    const auto change = scope_change_(installed);
    expect(fatal(static_cast<bool>(change.is_object()))) << installed.transcript();
    expect(eq(change.value("satisfied", false), true)) << change.dump();
    expect(eq(change["scope"].value("kind", ""), "subos")) << change.dump();
    const auto& row = change["targets"][0];
    expect(eq(row.value("store", ""), "present")) << row.dump();
    expect(eq(row.value("registered", ""), "yes")) << row.dump();
    expect(eq(row["active"]["demo"].value("in_effect", ""), "1.0.0")) << row.dump();
    // `use`: the version serves the program here.
    expect(fatal(eq(home.xlings({"install", "demo@2.0.0", "-y"}).exit_code, 0)));
    auto used = home.xlings({"use", "demo", "2.0.0"});
    expect(eq(used.exit_code, 0)) << used.transcript();
    expect(ne(program_(home, home.root(), "demo").out.find("demo 2.0.0"), std::string::npos));

    // In a project whose declaration keeps 1.0.0: `install -u` of 2.0.0 puts it in the store and
    // registers it, and the command fails, because 2.0.0 is not what runs here -- with the
    // declaration's way out, and the record saying what is in effect.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    auto pinned = in_(home, project, {"install", "--no-declare", "demo@2.0.0", "-u", "-y"});
    expect(ne(pinned.exit_code, 0)) << pinned.transcript();
    expect(ne(pinned.transcript().find("demo is 1.0.0 in this project's declaration"), std::string::npos)) << pinned.transcript();
    expect(ne(program_(home, project, "demo").out.find("demo 1.0.0"), std::string::npos));
    auto viaInterface = in_(home, project, {"interface", "install_packages", "--args", R"({"targets":["demo@2.0.0"],"useAfterInstall":true,"yes":true})"});
    const auto refused = scope_change_(viaInterface);
    expect(fatal(static_cast<bool>(refused.is_object()))) << viaInterface.transcript();
    expect(eq(refused.value("satisfied", true), false)) << refused.dump();
    expect(eq(refused["scope"].value("kind", ""), "project")) << refused.dump();
    expect(eq(refused["targets"][0]["active"]["demo"].value("in_effect", ""), "1.0.0")) << refused.dump();

    // A removal: it is no longer registered here.
    auto removed = home.xlings({"interface", "remove_package", "--args", R"({"target":"demo@2.0.0","yes":true})"});
    const auto gone = scope_change_(removed);
    expect(fatal(static_cast<bool>(gone.is_object()))) << removed.transcript();
    expect(eq(gone["targets"][0].value("registered", ""), "no")) << gone.dump();
    expect(eq(gone.value("satisfied", false), true)) << gone.dump();
}};

E2E ProjectDeclaration__AProgramThatReadsTheFilesMakesTheSubOSAndWritesNeither{"ProjectDeclaration.AProgramThatReadsTheFilesMakesTheSubOSAndWritesNeither", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-LOCK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    // `install_declared` (design 2026-12-18 §5.7): the project's SubOS made what xlings.toml declares,
    // as `install` makes it, and neither file written. A lock that does not satisfy the declaration
    // is `scope.lock_stale` with `xlings install`, before anything is installed; outside a project
    // nothing is asked.
    auto home = home_("install-declared");
    const auto project = home.root() / "project";
    const std::string declaration = "[dependencies]\ndemo = \"1.0.0\"\n";
    const std::string stale = "version = 1\n\n[[package]]\nid = \"xim:demo\"\nversion = \"2.0.0\"\nplatform = \"linux-x86_64\"\n";
    tk::write_file(project / "xlings.toml", declaration);
    tk::write_file(project / "xlings.lock", stale);
    auto refused = in_(home, project, {"interface", "install_declared", "--args", "{}"});
    expect(ne(refused.transcript().find("scope.lock_stale"), std::string::npos)) << refused.transcript();
    expect(ne(refused.transcript().find("xlings install"), std::string::npos)) << refused.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "data" / "xpkgs" / "xim-x-demo" / "1.0.0"))) << "installed against a stale lock";
    expect(eq(tk::read_file(project / "xlings.lock"), stale));

    fs::remove(project / "xlings.lock");
    auto made = in_(home, project, {"interface", "install_declared", "--args", "{}"});
    const auto change = scope_change_(made);
    expect(fatal(static_cast<bool>(change.is_object()))) << made.transcript();
    expect(eq(change.value("satisfied", false), true)) << change.dump();
    expect(eq(change["scope"].value("kind", ""), "project")) << change.dump();
    expect(ne(program_(home, project, "demo").out.find("demo 1.0.0"), std::string::npos));
    expect(eq(tk::read_file(project / "xlings.toml"), declaration));
    expect(!static_cast<bool>(fs::exists(project / "xlings.lock"))) << "a lock was written";

    auto outside = home.xlings({"interface", "install_declared", "--args", "{}"});
    expect(ne(outside.transcript().find("not a project"), std::string::npos)) << outside.transcript();
}};

E2E ScopeTransaction__AStoreHitIsRegisteredAndActiveInTheScopeThatAsked{"ScopeTransaction.AStoreHitIsRegisteredAndActiveInTheScopeThatAsked", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-STORE-HIT-REGISTERS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("store-hit");
    expect(fatal(eq(home.xlings({"install", "tool@1.0.0", "-y"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    // The payload is in the store already; the other SubOS asking for it registers it there and the
    // program runs there.
    auto hit = home.xlings({"interface", "install_packages", "--args", R"({"targets":["tool@1.0.0"],"yes":true,"subos":"other"})"});
    expect(eq(hit.exit_code, 0)) << hit.transcript();
    auto listed = home.xlings({"list", "--json"}, {{"XLINGS_ACTIVE_SUBOS", "other"}});
    const auto doc = Json::parse(listed.out, nullptr, false);
    expect(fatal(static_cast<bool>(doc.is_object()))) << listed.transcript();
    const auto row = std::ranges::find_if(doc["packages"], [](const Json& p) { return p.value("name", "") == "tool"; });
    expect(fatal(ne(row, doc["packages"].end()))) << doc.dump();
    expect(static_cast<bool>(std::ranges::contains((*row)["subos"], Json("other")))) << row->dump();
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "other" / "bin" / "tool").string()};
    o.env = home.env();
    auto ran = tk::run(o);
    expect(ne(ran.out.find("tool 1.0.0"), std::string::npos)) << ran.transcript();
}};

E2E ScopeTransaction__DoctorChecksTheScopeItNames{"ScopeTransaction.DoctorChecksTheScopeItNames", tag{"area:self"}, tag{"medium"}, clause{"DOCTOR-SCOPE-REACH"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("doctor-scope");
    expect(fatal(eq(home.xlings({"install", "demo@1.0.0", "-y"}).exit_code, 0)));
    // The home environment: its OK line names it.
    auto here = home.xlings({"self", "doctor"});
    expect(eq(here.exit_code, 0)) << here.transcript();
    expect(ne(here.out.find("OK — subos default: workspace, shims, and payloads are all consistent"), std::string::npos))
        << here.transcript();
    // A project: the project and what it stacks on.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    auto there = in_(home, project, {"self", "doctor"});
    expect(eq(there.exit_code, 0)) << there.transcript();
    expect(ne(there.out.find("OK — project "), std::string::npos)) << there.transcript();
    expect(ne(there.out.find("(over default)"), std::string::npos)) << there.transcript();
    // A program of the content table with no route to it (F4) is a finding of that scope.
    fs::remove(home.dir() / "subos" / "default" / "bin" / "demo");
    auto broken = home.xlings({"self", "doctor"});
    expect(ne(broken.exit_code, 0)) << broken.transcript();
    expect(eq(broken.out.find("OK — "), std::string::npos)) << broken.transcript();
    expect(ne(broken.out.find("demo"), std::string::npos)) << broken.transcript();
}};

E2E ScopeEnvs__OneTableAppliedThroughAShimAsThroughSubosUse{"ScopeEnvs.OneTableAppliedThroughAShimAsThroughSubosUse", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-ENVS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("scope-vars");
    expect(fatal(eq(home.xlings({"install", "showenv@1.0.0", "-y"}).exit_code, 0)));
    // A package's declared variables (as its config records them in the environment's content).
    const auto file = home.dir() / "subos" / "default" / ".xlings.json";
    auto doc = Json::parse(tk::read_file(file), nullptr, false);
    expect(fatal(static_cast<bool>(doc.is_object())));
    doc["subos_info"]["envs"]["showenv@1.0.0"] = Json::array(
        {{{"var", "FROMPKG"}, {"op", "set"}, {"value", "package"}}, {{"var", "GREETING"}, {"op", "set"}, {"value", "package"}}});
    doc["workspace"]["showenv"] = {{"active", "1.0.0"}};
    tk::write_file(file, doc.dump(2));
    // A person's, through the command.
    expect(fatal(eq(home.xlings({"config", "--env", "GREETING=hello"}).exit_code, 0)));
    auto prepended = home.xlings({"config", "--prepend-env", "TOOLS=/opt/front"});
    expect(fatal(eq(prepended.exit_code, 0))) << prepended.transcript();
    expect(ne(prepended.out.find("in subos default"), std::string::npos)) << prepended.transcript();

    // Through the shim: a person's value over the process's, a package's set only where nothing is,
    // a prepend in front.
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / "showenv").string()};
    o.env = home.env();
    o.env["GREETING"] = "from-the-shell";
    o.env["TOOLS"] = "/usr/bin";
    auto ran = tk::run(o);
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    expect(ne(ran.out.find("GREETING=hello"), std::string::npos)) << ran.transcript();
    expect(ne(ran.out.find("FROMPKG=package"), std::string::npos)) << ran.transcript();
    expect(ne(ran.out.find("TOOLS=/opt/front:/usr/bin"), std::string::npos)) << ran.transcript();
    // A package's set yields to the process's value.
    o.env["FROMPKG"] = "mine";
    ran = tk::run(o);
    expect(ne(ran.out.find("FROMPKG=mine"), std::string::npos)) << ran.transcript();

    // The same table through `subos use --shell` (what an activated shell gets).
    auto shell = home.xlings({"subos", "use", "default", "--shell", "sh"});
    expect(eq(shell.exit_code, 0)) << shell.transcript();
    expect(ne(shell.out.find("export GREETING=\"hello\""), std::string::npos)) << shell.out;
    expect(ne(shell.out.find("FROMPKG"), std::string::npos)) << shell.out;
    // And the interface says each with its source.
    auto listed = home.xlings({"interface", "scope_envs", "--args", "{}"});
    bool user = false, package = false;
    for (const auto& line : listed.json_lines())
        if (line.value("dataKind", "") == "scope_envs")
            for (const auto& v : line["payload"]["envs"]) {
                user = user || (v.value("var", "") == "GREETING" && v.value("source", "") == "user");
                package = package || (v.value("var", "") == "FROMPKG" && v.value("source", "") == "package");
            }
    expect(static_cast<bool>(user && package)) << listed.transcript();
    expect(fatal(eq(home.xlings({"config", "--unset-env", "GREETING"}).exit_code, 0)));
    o.env.erase("GREETING");
    ran = tk::run(o);
    expect(ne(ran.out.find("GREETING=package"), std::string::npos)) << ran.transcript();
}};

E2E ScopeEnvs__AProjectsEnvsReachItsProgramsOnlyAfterInstall{"ScopeEnvs.AProjectsEnvsReachItsProgramsOnlyAfterInstall", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-ENVS-PROJECT-INSTALL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-vars");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\nshowenv = \"1.0.0\"\n\n[envs]\nPROJ = \"${projectdir}/one\"\n");
    const auto show = [&] {
        tk::RunOptions o;
        o.argv = {(home.dir() / "subos" / "default" / "bin" / "showenv").string()};
        o.env = home.env();
        o.cwd = project;
        return tk::run(o);
    };
    // Cloned, not installed: nothing of its [envs] reaches a program (the program is not there yet).
    auto installed = in_(home, project, {"install"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(ne(installed.out.find("this project sets PROJ"), std::string::npos)) << installed.transcript();
    auto ran = show();
    expect(ne(ran.out.find("PROJ=" + (project / "one").string()), std::string::npos)) << ran.transcript();
    // The declaration changes: the last install's value stays, said once.
    tk::write_file(project / "xlings.toml", "[dependencies]\nshowenv = \"1.0.0\"\n\n[envs]\nPROJ = \"two\"\n");
    ran = show();
    expect(ne(ran.out.find("PROJ=" + (project / "one").string()), std::string::npos)) << ran.transcript();
    expect(ne(ran.err.find("[envs] changed since its last install"), std::string::npos)) << ran.transcript();
    expect(ne(ran.err.find("xlings install"), std::string::npos)) << ran.transcript();
    ran = show();
    expect(eq(ran.err.find("[envs] changed"), std::string::npos)) << ran.transcript();
    // Its install takes them.
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    ran = show();
    expect(ne(ran.out.find("PROJ=two"), std::string::npos)) << ran.transcript();
    // A command does not write the declaration.
    auto refused = in_(home, project, {"config", "--env", "PROJ=three"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("xlings.toml ([envs])"), std::string::npos)) << refused.transcript();
}};
