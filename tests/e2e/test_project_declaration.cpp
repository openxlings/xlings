// A project's declaration (design 2026-12-11 §5.3, docs/specs/xlings-toml.md): xlings.toml says what
// the project stacks on (base), a person's .xlings.json keeps working and is brought forward by the
// first command that writes the project, and what cannot be read stops what acts on the project.
import xlings.test.support;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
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

// A home whose xlings is its own, with an index of `demo` and `tool` (1.0.0, 2.0.0).
tk::Home home_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", recipe_("demo"));
    tk::write_file(index / "pkgs" / "t" / "tool.lua", recipe_("tool"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    fs::copy_file(tk::xlings_binary(), home.dir() / "bin" / "xlings", fs::copy_options::overwrite_existing);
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

E2E ProjectDeclaration__TheBaseSaysWhatTheProjectStacksOn{"ProjectDeclaration.TheBaseSaysWhatTheProjectStacksOn", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-BASE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-base");
    // The shell's environment has tool 1.0.0; the environment `dev`, tool 2.0.0.
    expect(fatal(eq(home.xlings({"install", "tool@1.0.0", "-y"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "dev"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"install", "tool@2.0.0", "--subos", "dev", "-y"}).exit_code, 0)));
    const auto devBefore = tk::read_file(home.dir() / "subos" / "dev" / ".xlings.json");
    const auto project = home.root() / "project";
    const auto declare = [&](std::string_view base) {
        tk::write_file(project / "xlings.toml", std::format("{}[workspace]\ndemo = \"2.0.0\"\n", base));
    };
    const auto runs = [&](std::string_view name, std::string_view says) {
        const auto r = program_(home, project, name);
        expect(eq(r.exit_code, 0)) << name << "\n" << r.transcript();
        expect(ne(r.out.find(says), std::string::npos)) << r.transcript();
    };

    // Not written: the shell's environment, under the project's own layer.
    declare("");
    const auto installed = in_(home, project, {"install"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    runs("demo", "demo 2.0.0");
    runs("tool", "tool 1.0.0");
    // "none": only the file.
    declare("base = \"none\"\n");
    runs("demo", "demo 2.0.0");
    expect(ne(program_(home, project, "tool").exit_code, 0)) << "the home's tool is not under a project of its own";
    // A named environment, whichever the shell is in.
    declare("base = \"dev\"\n");
    runs("tool", "tool 2.0.0");
    runs("demo", "demo 2.0.0");
    // The base is read, never written (XT-12).
    const auto wrote = in_(home, project, {"install", "demo@1.0.0", "-y"});
    expect(eq(wrote.exit_code, 0)) << wrote.transcript();
    expect(eq(tk::read_file(home.dir() / "subos" / "dev" / ".xlings.json"), devBefore));
    // A base that is not there is xim.subos_absent, and nothing acts on the project.
    declare("base = \"nope\"\n");
    const auto absent = in_(home, project, {"install"});
    expect(eq(absent.exit_code, 1)) << absent.transcript();
    expect(ne(absent.transcript().find("subos 'nope', this project's base, does not exist"), std::string::npos)) << absent.transcript();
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
    expect(ne(toml.find("base = 'none'"), std::string::npos)) << toml;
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
    // A section this xlings does not apply: never ignored, the program does not run in its place.
    tk::write_file(project / "xlings.toml", "[workspace]\ndemo = \"1.0.0\"\n\n[isolation]\nnetwork = false\n");
    const auto install = in_(home, project, {"install"});
    expect(eq(install.exit_code, 1)) << install.transcript();
    expect(ne(install.transcript().find("xlings.toml:4: [isolation] is not applied"), std::string::npos)) << install.transcript();
    const auto ran = program_(home, project, "demo");
    expect(eq(ran.exit_code, 1)) << ran.transcript();
    expect(eq(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    // Not TOML: its line.
    tk::write_file(project / "xlings.toml", "[workspace]\ndemo = \n");
    const auto broken = in_(home, project, {"list"});
    expect(eq(broken.exit_code, 1)) << broken.transcript();
    expect(ne(broken.transcript().find("xlings.toml:2"), std::string::npos)) << broken.transcript();
}};

E2E ProjectDeclaration__TheDeclarationComesBeforeItsLayersSelections{"ProjectDeclaration.TheDeclarationComesBeforeItsLayersSelections", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-PIN-PRECEDENCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("project-pin");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[workspace]\ndemo = \"1.0.0\"\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    expect(fatal(eq(in_(home, project, {"install", "demo@2.0.0", "-y"}).exit_code, 0)));
    // A selection the declaration overrides is refused, and what runs is the declared version.
    const auto use = in_(home, project, {"use", "demo", "2.0.0"});
    expect(eq(use.exit_code, 1)) << use.transcript();
    expect(ne(use.transcript().find("demo is 1.0.0 in this project's declaration"), std::string::npos)) << use.transcript();
    expect(ne(use.transcript().find("xlings use demo 2.0.0 -g"), std::string::npos)) << use.transcript();
    auto ran = program_(home, project, "demo");
    expect(ne(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    // info names where the version in effect comes from: the file and the key (XT-8).
    const auto info = in_(home, project, {"info", "demo"});
    expect(ne(info.out.find("./xlings.toml -> [workspace] demo"), std::string::npos)) << info.transcript();
    const auto listed = in_(home, project, {"list"});
    expect(ne(listed.out.find("declared"), std::string::npos)) << listed.transcript();
    // A declared version not installed in the project: no other version runs in its place (#765).
    expect(fatal(eq(in_(home, project, {"remove", "demo@2.0.0", "-y"}).exit_code, 0)));
    tk::write_file(project / "xlings.toml", "[workspace]\ndemo = \"2.0.0\"\n");
    ran = program_(home, project, "demo");
    expect(ne(ran.exit_code, 0)) << ran.transcript();
    expect(eq(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();
    expect(ne(ran.transcript().find("demo@2.0.0 is the version this project asks for"), std::string::npos)) << ran.transcript();
    expect(eq(in_(home, project, {"install"}).exit_code, 0));
    ran = program_(home, project, "demo");
    expect(ne(ran.out.find("demo 2.0.0"), std::string::npos)) << ran.transcript();
}};

E2E ProjectDeclaration__AnEnvironmentAndTheHomeDeclareTheirOwn{"ProjectDeclaration.AnEnvironmentAndTheHomeDeclareTheirOwn", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-BASE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("env-declaration");
    const auto env = home.dir() / "subos" / "default";
    // An environment's xlings.toml (XT-3): a bare install outside a project sets up what it
    // declares, and its version is the one that runs.
    tk::write_file(env / "xlings.toml", "[workspace]\ntool = \"2.0.0\"\n");
    const auto outside = home.root();
    auto r = in_(home, outside, {"install", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(fatal(eq(home.xlings({"install", "tool@1.0.0", "-y"}).exit_code, 0)));
    r = program_(home, outside, "tool");
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.out.find("tool 2.0.0"), std::string::npos)) << r.transcript();
    // A project on it reads its declaration too; the project's own comes first.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[workspace]\n");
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
    tk::write_file(home.dir() / "xlings.toml", "lang = \"zh\"\n");
    r = home.xlings({"config", "--lang", "en"});
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(ne(r.err.find("is declared in the home's xlings.toml"), std::string::npos)) << r.transcript();
    expect(eq(Json::parse(tk::read_file(home.dir() / ".xlings.json")).value("lang", ""), std::string(""))) << "config wrote over a declaration";
    tk::write_file(home.dir() / "xlings.toml", "[workspace]\ntool = \"1.0.0\"\n");
    r = home.xlings({"config"});
    expect(ne(r.err.find("subos/<name>/xlings.toml"), std::string::npos)) << r.transcript();
}};
