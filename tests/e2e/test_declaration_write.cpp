// A command that installs or removes writes the environment's declaration and lock (design 2026-12-15 D117,
// D118, D119, docs/specs/xlings-toml.md, docs/specs/xlings-lock.md): the entry it adds is the package and
// the version, or the constraint typed; every other byte of the file stays; the words that say where it
// landed are said once; --no-declare, --locked and the refusals.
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
tk::RunResult program_(const tk::Home& home, const fs::path& dir, std::string_view name) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
    o.env = home.env();
    o.cwd = dir;
    return tk::run(o);
}

constexpr std::string_view kHand = R"(# the tools of app
[subos]
name = "app"

[dependencies]
# the compiler's friend
demo = "1.0.0"   # pinned for the release
)";

bool has_(const std::string& text, std::string_view piece) { return text.find(piece) != std::string::npos; }

}  // namespace

E2E DeclarationWrite__InstallAddsThePackageAndTheLockAndSaysWhereItWent{"DeclarationWrite.InstallAddsThePackageAndTheLockAndSaysWhereItWent", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, clause{"SCOPE-LOCK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-add");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kHand);
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    // A package is installed in the project: written with the version it resolved to, under the table's last entry.
    const auto added = in_(home, project, {"install", "tool@2.0.0"});
    expect(fatal(eq(added.exit_code, 0))) << added.transcript();
    expect(eq(tk::read_file(project / "xlings.toml"), std::string(kHand) + "tool = \"2.0.0\"\n"));
    // Said once, where it went and the file it wrote; nothing about a project that is absent, nothing "global".
    expect(has_(added.out, "installed in project app")) << added.transcript();
    expect(has_(added.out, "declared in xlings.toml")) << added.transcript();
    expect(!has_(added.transcript(), "global")) << added.transcript();
    expect(!has_(added.transcript(), "no project")) << added.transcript();
    // The lock holds both, as installed on this platform.
    const auto lock = tk::read_file(project / "xlings.lock");
    expect(has_(lock, "id = \"xim:demo\"")) << lock;
    expect(has_(lock, "id = \"xim:tool\"")) << lock;
    expect(has_(lock, "version = \"2.0.0\"")) << lock;
    // The same for an agent: a field a line, always.
    const auto agent = in_(home, project, {"--agent", "install", "demo@1.0.0"});
    expect(eq(agent.exit_code, 0)) << agent.transcript();
    expect(has_(agent.out, "scope: project app")) << agent.transcript();
    expect(has_(agent.out, "declared: xlings.toml  demo = \"1.0.0\"  (unchanged)")) << agent.transcript();
    // A version of what is declared changes only that line.
    const auto moved = in_(home, project, {"--agent", "install", "tool@1.0.0"});
    expect(eq(moved.exit_code, 0)) << moved.transcript();
    expect(has_(moved.out, "declared: xlings.toml  tool = \"1.0.0\"  (was \"2.0.0\")")) << moved.transcript();
    expect(eq(tk::read_file(project / "xlings.toml"), std::string(kHand) + "tool = \"1.0.0\"\n"));
}};

E2E DeclarationWrite__AConstraintIsWrittenAsTypedAndServedByTheHighestInstalled{"DeclarationWrite.AConstraintIsWrittenAsTypedAndServedByTheHighestInstalled", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, clause{"SCOPE-LOCK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-constraint");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[subos]\nname = \"app\"\n");
    expect(fatal(eq(in_(home, project, {"install", "demo@2.0.0"}).exit_code, 0)));
    expect(fatal(eq(in_(home, project, {"install", "demo@^1"}).exit_code, 0)));
    // The constraint is the declaration; the program is the highest installed version it admits, not the newest.
    expect(has_(tk::read_file(project / "xlings.toml"), "demo = \"^1\"\n")) << tk::read_file(project / "xlings.toml");
    const auto ran = program_(home, project, "demo");
    expect(has_(ran.out, "demo 1.0.0")) << ran.transcript();
    // `use` of what the declaration does not select is refused, with the one command that changes it.
    const auto use = in_(home, project, {"use", "demo", "2.0.0"});
    expect(eq(use.exit_code, 1)) << use.transcript();
    expect(has_(use.transcript(), "xvm.pinned_by_declaration") || has_(use.transcript(), "in this project's declaration")) << use.transcript();
    // Naming it again without a version is the declaration's own request: nothing is rewritten.
    expect(fatal(eq(in_(home, project, {"install", "demo"}).exit_code, 0)));
    expect(has_(tk::read_file(project / "xlings.toml"), "demo = \"^1\"\n")) << tk::read_file(project / "xlings.toml");
    // A constraint nothing meets stops before anything changes, with the newest versions.
    const auto before = tk::read_file(project / "xlings.toml");
    const auto none = in_(home, project, {"install", "demo@^9"});
    expect(eq(none.exit_code, 1)) << none.transcript();
    expect(has_(none.transcript(), "no version of demo satisfies \"^9\"")) << none.transcript();
    expect(has_(none.transcript(), "xlings install demo@2.0.0")) << none.transcript();
    expect(eq(tk::read_file(project / "xlings.toml"), before));
}};

E2E DeclarationWrite__TheScopeIsTheEnvironmentTheCommandActedOn{"DeclarationWrite.TheScopeIsTheEnvironmentTheCommandActedOn", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-scopes");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    const auto env_file = home.dir() / "subos" / "default" / "xlings.toml";
    // -g installs into the shell's home environment and declares it there, not in the project.
    const auto global = in_(home, project, {"install", "-g", "tool@1.0.0"});
    expect(fatal(eq(global.exit_code, 0))) << global.transcript();
    expect(has_(global.out, "in home environment default, not in this project")) << global.transcript();
    expect(has_(global.out, "declared in subos/default/xlings.toml")) << global.transcript();
    expect(has_(tk::read_file(env_file), "tool = \"1.0.0\"")) << tk::read_file(env_file);
    expect(eq(tk::read_file(project / "xlings.toml"), std::string("[dependencies]\n")));
    // Outside any project the target is the shell's environment, and the line says nothing of a project.
    const auto free = home.root() / "free";
    fs::create_directories(free);
    const auto plain = in_(home, free, {"install", "demo@1.0.0"});
    expect(fatal(eq(plain.exit_code, 0))) << plain.transcript();
    expect(has_(plain.out, "1 package(s) installed")) << plain.transcript();
    expect(!has_(plain.out, " in project")) << plain.transcript();
    expect(!has_(plain.transcript(), "no project")) << plain.transcript();
    expect(has_(plain.out, "declared in subos/default/xlings.toml")) << plain.transcript();
    expect(has_(tk::read_file(env_file), "demo = \"1.0.0\"")) << tk::read_file(env_file);
    // --subos names the environment, in a project or not.
    expect(fatal(eq(home.xlings({"subos", "new", "work"}).exit_code, 0)));
    const auto named = in_(home, project, {"install", "--subos", "work", "tool@2.0.0"});
    expect(fatal(eq(named.exit_code, 0))) << named.transcript();
    expect(has_(named.out, "in home environment work")) << named.transcript();
    expect(has_(tk::read_file(home.dir() / "subos" / "work" / "xlings.toml"), "tool = \"2.0.0\"")) << tk::read_file(home.dir() / "subos" / "work" / "xlings.toml");
}};

E2E DeclarationWrite__NoDeclareInstallsAndWritesNothing{"DeclarationWrite.NoDeclareInstallsAndWritesNothing", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-none");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kHand);
    const auto r = in_(home, project, {"install", "--no-declare", "tool@1.0.0"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(has_(r.out, "(not declared)")) << r.transcript();
    expect(eq(tk::read_file(project / "xlings.toml"), std::string(kHand)));
    expect(!fs::exists(project / "xlings.lock"));
    expect(!has_(r.out, "declared in")) << r.transcript();
}};

E2E DeclarationWrite__RemoveTakesTheWholePackageOutOfTheFileAndTheLock{"DeclarationWrite.RemoveTakesTheWholePackageOutOfTheFileAndTheLock", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, clause{"SCOPE-LOCK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-remove");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kHand);
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    expect(fatal(eq(in_(home, project, {"install", "tool@1.0.0"}).exit_code, 0)));
    expect(has_(tk::read_file(project / "xlings.lock"), "xim:tool"));
    const auto r = in_(home, project, {"remove", "tool", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(has_(r.out, "removed from xlings.toml")) << r.transcript();
    expect(eq(tk::read_file(project / "xlings.toml"), std::string(kHand)));
    expect(!has_(tk::read_file(project / "xlings.lock"), "xim:tool")) << tk::read_file(project / "xlings.lock");
    expect(has_(tk::read_file(project / "xlings.lock"), "xim:demo"));
    // One version of a package leaves the declaration alone.
    expect(fatal(eq(in_(home, project, {"install", "tool@1.0.0"}).exit_code, 0)));
    const auto one = in_(home, project, {"remove", "tool@2.0.0", "-y"});
    expect(has_(tk::read_file(project / "xlings.toml"), "tool = \"1.0.0\"")) << one.transcript();
}};

E2E DeclarationWrite__TheLockKeepsWhatItResolvedAndLockedRefusesWhatItDoesNotSatisfy{"DeclarationWrite.TheLockKeepsWhatItResolvedAndLockedRefusesWhatItDoesNotSatisfy", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-LOCK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-lock");
    const auto project = home.root() / "project";
    // A range that admits both versions, and a lock that says 1.0.0: the install keeps what the lock says.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \">=1\"\n");
    tk::write_file(project / "xlings.lock", "version = 1\n\n[[package]]\nid = \"xim:demo\"\nversion = \"1.0.0\"\nplatform = \"linux-x86_64\"\n");
    const auto installed = in_(home, project, {"install"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(has_(program_(home, project, "demo").out, "demo 1.0.0")) << program_(home, project, "demo").transcript();
    // --locked: the lock satisfies the declaration, so it installs; one that does not is refused with the reason.
    expect(eq(in_(home, project, {"install", "--locked"}).exit_code, 0));
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \">=1\"\ntool = \"1\"\n");
    const auto stale = in_(home, project, {"install", "--locked"});
    expect(eq(stale.exit_code, 1)) << stale.transcript();
    expect(has_(stale.transcript(), "declaration changed: tool")) << stale.transcript();
    expect(has_(stale.transcript(), "xlings install")) << stale.transcript();
    expect(!fs::exists(home.dir() / "subos" / "default" / "bin" / "tool")) << "nothing was installed";
    // --locked takes no package.
    const auto both = in_(home, project, {"install", "--locked", "tool"});
    expect(eq(both.exit_code, 2)) << both.transcript();
    // update moves a declared package within its constraint, and the lock follows.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \">=1\"\n");
    const auto updated = in_(home, project, {"update", "demo"});
    expect(eq(updated.exit_code, 0)) << updated.transcript();
    expect(has_(tk::read_file(project / "xlings.lock"), "version = \"2.0.0\"")) << tk::read_file(project / "xlings.lock");
    expect(has_(program_(home, project, "demo").out, "demo 2.0.0")) << program_(home, project, "demo").transcript();
}};

E2E DeclarationWrite__AFileThatCannotBeWrittenStopsTheInstallBeforeItStarts{"DeclarationWrite.AFileThatCannotBeWrittenStopsTheInstallBeforeItStarts", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("declare-readonly");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", kHand);
    fs::permissions(project / "xlings.toml", fs::perms::owner_read, fs::perm_options::replace);
    const auto r = in_(home, project, {"install", "tool@1.0.0"});
    fs::permissions(project / "xlings.toml", fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(has_(r.transcript(), "xlings.toml cannot be written, so nothing was installed")) << r.transcript();
    expect(has_(r.transcript(), "xlings install --no-declare tool@1.0.0")) << r.transcript();
    expect(!fs::exists(home.dir() / "subos" / "default" / "bin" / "tool")) << "nothing was installed";
    // A platform entry is the person's to rewrite: the command says the line instead.
    tk::write_file(project / "xlings.toml", "[dependencies]\ntool = { linux = \"1.0.0\", default = \"2.0.0\" }\n");
    const auto by_platform = in_(home, project, {"install", "tool@2.0.0"});
    expect(has_(by_platform.transcript(), "declared by platform")) << by_platform.transcript();
}};
