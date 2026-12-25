// A project's SubOSes beside one another (design 2026-12-15 D123, D124, docs/specs/xlings-toml.md): `xlings.<name>.toml`
// is built on `xlings.toml`; `install` in it writes its file and its own lock; the lock of what it is built on is where it
// starts; a conflict stops it with both files named and leaves the default working; `subos new`, `list`, `info`, `use` and
// `remove` know the project's SubOSes.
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

// A package of versions 1.0.0 and 2.0.0 whose program prints its name and version.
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
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

tk::RunResult in_(const tk::Home& home, const fs::path& dir, std::vector<std::string> args, std::map<std::string, std::string> env = {}) {
    tk::RunOptions o;
    o.argv = std::move(args);
    o.cwd = dir;
    o.env = std::move(env);
    return home.xlings(std::move(o));
}

// A program of the home, run by name from `dir` (its shim), as a shell there would.
tk::RunResult program_(const tk::Home& home, const fs::path& dir, std::string_view name, std::map<std::string, std::string> extra = {}) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
    o.env = home.env();
    for (auto& [k, v] : extra) o.env[k] = v;
    o.cwd = dir;
    return tk::run(o);
}

constexpr std::string_view kDefault = "[subos]\nname = \"app\"\n\n[dependencies]\ndemo = \"1.0.0\"\n";

bool has_(const std::string& text, std::string_view piece) { return text.find(piece) != std::string::npos; }

}  // namespace

E2E ProjectVariants__AVariantDeclaresAndLocksOnItsOwn{"ProjectVariants.AVariantDeclaresAndLocksOnItsOwn", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-VARIANT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("variant-install");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kDefault);
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    const auto made = in_(home, project, {"subos", "new", "ci", "--project"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(eq(tk::read_file(project / "xlings.ci.toml"), std::string("[subos]\nname = \"app-ci\"\n\n[dependencies]\n")));
    // What the variant installs and declares is its own: its file and its lock, the default's untouched.
    const auto added = in_(home, project, {"install", "--subos", "ci", "tool@2.0.0"});
    expect(fatal(eq(added.exit_code, 0))) << added.transcript();
    expect(has_(added.out, "installed in project app-ci")) << added.transcript();
    expect(has_(added.out, "declared in project app-ci")) << added.transcript();
    expect(eq(tk::read_file(project / "xlings.ci.toml"), std::string("[subos]\nname = \"app-ci\"\n\n[dependencies]\ntool = \"2.0.0\"\n")));
    expect(eq(tk::read_file(project / "xlings.toml"), std::string(kDefault)));
    const auto ci_lock = tk::read_file(project / "xlings.ci.lock");
    expect(has_(ci_lock, "id = \"xim:tool\"")) << ci_lock;
    expect(has_(ci_lock, "id = \"xim:demo\"")) << "the closure of the whole SubOS, what it is built on included: " << ci_lock;
    const auto lock = tk::read_file(project / "xlings.lock");
    expect(has_(lock, "id = \"xim:demo\"")) << lock;
    expect(!has_(lock, "xim:tool")) << lock;
    // Its programs run as it declares them.
    const auto tool = program_(home, project, "tool", {{"XLINGS_PROJECT_SUBOS", "ci"}});
    expect(eq(tool.exit_code, 0)) << tool.transcript();
    expect(has_(tool.out, "tool 2.0.0")) << tool.transcript();
    const auto demo = program_(home, project, "demo", {{"XLINGS_PROJECT_SUBOS", "ci"}});
    expect(has_(demo.out, "demo 1.0.0")) << "what it is built on declares: " << demo.transcript();
    // A bare install of the variant installs what it and its base declare, from its lock; the default's lock is not its own.
    const auto again = in_(home, project, {"install", "--subos", "ci", "--locked"});
    expect(eq(again.exit_code, 0)) << again.transcript();
}};


E2E ProjectVariants__AConflictStopsTheVariantWithBothFilesNamedAndTheDefaultStillWorks{"ProjectVariants.AConflictStopsTheVariantWithBothFilesNamedAndTheDefaultStillWorks", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-VARIANT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("variant-conflict");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kDefault);
    tk::write_file(project / "xlings.ci.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    const auto stopped = in_(home, project, {"install", "--subos", "ci"});
    expect(ne(stopped.exit_code, 0)) << stopped.transcript();
    for (const auto* piece : {"xlings.ci.toml is built on files that cannot both hold", "xlings.ci.toml:2", "demo is 1.0.0 in xlings.toml:5",
                              "2.0.0 in xlings.ci.toml:2", "no version satisfies both"})
        expect(has_(stopped.transcript(), piece)) << piece << " in " << stopped.transcript();
    const auto agent = in_(home, project, {"--agent", "install", "--subos", "ci"});
    expect(has_(agent.transcript(), "env.dependency_conflict")) << agent.transcript();
    // Nothing was installed or written for it; the default is a SubOS of its own and goes on.
    expect(!fs::exists(project / "xlings.ci.lock"));
    const auto fine = in_(home, project, {"install"});
    expect(eq(fine.exit_code, 0)) << fine.transcript();
    // Settled in the variant's file, it is the file that says which holds.
    tk::write_file(project / "xlings.ci.toml", "[dependencies]\ndemo = \"^1\"\n");
    const auto settled = in_(home, project, {"install", "--subos", "ci"});
    expect(eq(settled.exit_code, 0)) << settled.transcript();
    expect(has_(tk::read_file(project / "xlings.ci.lock"), "version = \"1.0.0\"")) << tk::read_file(project / "xlings.ci.lock");
}};

E2E ProjectVariants__TheProjectsSubosesAreListedInfoedEnteredAndKept{"ProjectVariants.TheProjectsSubosesAreListedInfoedEnteredAndKept", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-VARIANT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("variant-commands");
    const auto elsewhere = home.root() / "elsewhere";
    fs::create_directories(elsewhere);
    // A SubOS of a project needs the project.
    const auto lost = in_(home, elsewhere, {"subos", "new", "ci", "--project"});
    expect(ne(lost.exit_code, 0)) << lost.transcript();
    expect(has_(lost.transcript(), "is not a project yet")) << lost.transcript();
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kDefault);
    expect(eq(in_(home, project, {"subos", "new", "ci", "--project"}).exit_code, 0));
    const auto twice = in_(home, project, {"subos", "new", "ci", "--project"});
    expect(ne(twice.exit_code, 0)) << twice.transcript();
    expect(has_(twice.transcript(), "xlings.ci.toml is there already")) << twice.transcript();
    const auto odd = in_(home, project, {"subos", "new", "a.b", "--project"});
    expect(ne(odd.exit_code, 0)) << odd.transcript();
    // Listed with the project's default; said by the agent's text too.
    const auto listed = in_(home, project, {"subos", "list"});
    expect(eq(listed.exit_code, 0)) << listed.transcript();
    expect(has_(listed.out, "this project's SubOSes: the default (this one) and ci")) << listed.transcript();
    const auto agent = in_(home, project, {"--agent", "subos", "list"});
    expect(has_(agent.out, "ci (SubOS of project app, xlings.ci.toml)")) << agent.transcript();
    // Info names the project it acts on and what that is built on, not their files.
    const auto info = in_(home, project, {"subos", "info", "ci"});
    expect(eq(info.exit_code, 0)) << info.transcript();
    expect(has_(info.out, "project app-ci")) << info.transcript();
    expect(has_(info.out, "built on")) << info.transcript();
    expect(has_(info.out, "the default")) << info.transcript();
    expect(!has_(info.out, ".toml")) << info.transcript();
    // Entered, the shell carries which SubOS of the project it is in; the default carries none.
    const auto entered = in_(home, project, {"subos", "use", "ci", "--cmd", "printf '[%s]' \"$XLINGS_PROJECT_SUBOS\""});
    expect(eq(entered.exit_code, 0)) << entered.transcript();
    expect(has_(entered.out, "[ci]")) << entered.transcript();
    const auto plain = in_(home, project, {"subos", "use", "--cmd", "printf '[%s]' \"$XLINGS_PROJECT_SUBOS\""});
    expect(eq(plain.exit_code, 0)) << plain.transcript();
    expect(has_(plain.out, "[]")) << plain.transcript();
    // Commands in that shell act on it; in another project the shell walks into, the choice is not carried (its `ci` is another file).
    const auto xlings = (home.dir() / "bin" / "xlings").string();
    const auto inside = in_(home, project, {"subos", "use", "ci", "--cmd", xlings + " subos info"});
    expect(has_(inside.out, "project app-ci")) << inside.transcript();
    const auto other = home.root() / "other";
    tk::write_file(other / "xlings.toml", "[subos]\nname = \"other\"\n\n[dependencies]\n");
    tk::write_file(other / "xlings.ci.toml", "[subos]\nname = \"other-ci\"\n\n[dependencies]\n");
    const auto walked = in_(home, project, {"subos", "use", "ci", "--cmd", "cd '" + other.string() + "' && " + xlings + " subos info"});
    expect(has_(walked.out, "project other")) << walked.transcript();
    expect(!has_(walked.out, "project other-ci")) << walked.transcript();
    const auto sandboxed = in_(home, project, {"subos", "use", "ci", "--sandbox", "--cmd", "true"});
    expect(ne(sandboxed.exit_code, 0)) << sandboxed.transcript();
    expect(has_(sandboxed.transcript(), "put [policy] in xlings.ci.toml")) << sandboxed.transcript();
    // A home SubOS removal does not reach a file of the project's.
    const auto removed = in_(home, project, {"subos", "remove", "ci", "-y"});
    expect(ne(removed.exit_code, 0)) << removed.transcript();
    expect(has_(removed.transcript(), "is a SubOS of this project")) << removed.transcript();
    expect(fs::exists(project / "xlings.ci.toml"));
}};

E2E ProjectVariants__WhatTheBaseDeclaresIsRemovedFromTheBase{"ProjectVariants.WhatTheBaseDeclaresIsRemovedFromTheBase", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-VARIANT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("variant-remove");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kDefault);
    tk::write_file(project / "xlings.ci.toml", "[dependencies]\ntool = \"1.0.0\"\n");
    expect(fatal(eq(in_(home, project, {"install", "--subos", "ci"}).exit_code, 0)));
    // demo is the default's: a SubOS built on it does not take it out from under it.
    const auto refused = in_(home, project, {"remove", "--subos", "ci", "demo", "-y"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(has_(refused.transcript(), "demo is declared by xlings.toml, which app-ci is built on")) << refused.transcript();
    expect(has_(tk::read_file(project / "xlings.toml"), "demo = \"1.0.0\""));
    // What the variant declares is its own to remove, and the lock follows.
    const auto removed = in_(home, project, {"remove", "--subos", "ci", "tool", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(!has_(tk::read_file(project / "xlings.ci.toml"), "tool")) << tk::read_file(project / "xlings.ci.toml");
    expect(!has_(tk::read_file(project / "xlings.ci.lock"), "xim:tool")) << tk::read_file(project / "xlings.ci.lock");
}};

E2E ProjectVariants__AStandaloneVariantTakesNothingFromTheDefault{"ProjectVariants.AStandaloneVariantTakesNothingFromTheDefault", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-VARIANT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("variant-standalone");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kDefault);
    tk::write_file(project / "xlings.docs.toml", "[subos]\nstandalone = true\n\n[dependencies]\ntool = \"1.0.0\"\n");
    // The variant says it stands alone: its closure is its own, and what the default declares is not in it.
    const auto installed = in_(home, project, {"install", "--subos", "docs"});
    expect(eq(installed.exit_code, 0)) << installed.transcript();
    const auto lock = tk::read_file(project / "xlings.docs.lock");
    expect(has_(lock, "id = \"xim:tool\"")) << lock;
    expect(!has_(lock, "xim:demo")) << lock;
    // Its name is the project's with the variant's: said once, where it acted.
    expect(has_(installed.out, "project app-docs")) << installed.transcript();
}};
