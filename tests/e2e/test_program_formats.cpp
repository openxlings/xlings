// A program's format and its runner (design 2026-12-11 §7): a format brought by a test package
// (`demo`), its runner chosen by one function -- the program's exact version, the scope's
// `[runners]`, the active declared runner, the highest installed version a condition admits -- and
// the environment's format table deciding what starts on the kernel (`native`, its full name).
import luban.testkit;
import std;
import nlohmann.json;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// The runner of the format `demo`, at two versions: it says who it is, the name it was started by,
// the file it runs and the arguments after it.
std::string runner_recipe_() {
    return R"LUA(
package = { spec = '1', name = 'demo-run', description = 'runs demo files', type = 'package', archs = {'x86_64', 'aarch64'},
  programs = { 'demo-run' },
  runs = { demo = { program = 'demo-run', command = { '${program}', '--argv0=${argv0}', '--', '${file}' } } },
  xpm = { linux = { ['1.0.0'] = {}, ['2.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, 'demo-run'),
    '#!/bin/sh\na0="$1"; shift; shift; f="$1"; shift\necho "demo-run ' .. pkginfo.version() .. ' $a0 $(basename "$f") $*"\n' ..
    'if [ -n "$DEMO_DATA" ]; then echo "data $DEMO_DATA"; echo "path $PATH"; fi\n')
  os.exec('chmod +x ' .. path.join(bin, 'demo-run'))
  return true
end
function config()
  xvm.add('demo-run', { bindir = path.join(pkginfo.install_dir(), 'bin') })
  return true
end
)LUA";
}

// A program of the format, with what it names of its runner; its file starts on its own too
// (what a format table that says `native` runs).
std::string program_recipe_(std::string_view name, std::string_view format, std::string_view runner) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  programs = {{ '{0}' }}, xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  for _, arch in ipairs({{'x86_64', 'aarch64'}}) do
    local dir = path.join(pkginfo.install_dir(), 'share', arch)
    os.mkdir(dir)
    io.writefile(path.join(dir, '{0}.demo'), '#!/bin/sh\necho "native {0} $*"\n')
    os.exec('chmod +x ' .. path.join(dir, '{0}.demo'))
  end
  return true
end
function config()
  xvm.add('{0}', {{ file = 'share/${{arch}}/{0}.demo', format = '{1}'{2} }})
  return true
end
)LUA", name, format, runner.empty() ? std::string() : std::format(", runner = '{}'", runner));
}

tk::Home home_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs/d/demo-run.lua", runner_recipe_());
    tk::write_file(index / "pkgs/h/hello.lua", program_recipe_("hello", "demo", ""));
    tk::write_file(index / "pkgs/f/floor.lua", program_recipe_("floor", "demo", "xim:demo-run>=2.0.0"));
    tk::write_file(index / "pkgs/p/pinned.lua", program_recipe_("pinned", "demo", "xim:demo-run@1.0.0"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

tk::RunResult program_(const tk::Home& home, const fs::path& dir, std::string_view name, std::vector<std::string> args = {}) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.env = home.env();
    o.cwd = dir;
    return tk::run(o);
}

tk::RunResult in_(const tk::Home& home, const fs::path& dir, std::vector<std::string> args) {
    tk::RunOptions o;
    o.argv = std::move(args);
    o.cwd = dir;
    return home.xlings(std::move(o));
}

void installs_(const tk::Home& home, std::vector<std::string> targets) {
    std::vector<std::string> argv{"install", "--no-declare"};   // these tests are about what is installed, not what is declared
    argv.insert(argv.end(), targets.begin(), targets.end());
    argv.push_back("-y");
    auto r = home.xlings(argv);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
}

// A program of the format `demo` whose package states an environment for it, and one whose package states a file its
// payload does not hold.
std::string stating_recipe_(std::string_view name, std::string_view file, std::string_view more) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  programs = {{ '{0}' }}, xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
  io.writefile(path.join(pkginfo.install_dir(), 'bin', 'there.demo'), 'a program of the format')
  return true
end
function config()
  xvm.add('{0}', {{ file = '{1}', format = 'demo'{2} }})
  return true
end
)LUA", name, file, more);
}

}  // namespace

E2E ProgramFormats__OneFunctionChoosesTheRunner{"ProgramFormats.OneFunctionChoosesTheRunner", tag{"area:xvm"}, tag{"medium"}, clause{"RUNNER-RESOLVE"}, clause{"RUNNER-KEPT-VISIBLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("formats-resolve");
    installs_(home, {"xim:demo-run@1.0.0", "xim:demo-run@2.0.0"});
    expect(fatal(eq(home.xlings({"use", "demo-run", "1.0.0"}).exit_code, 0)));
    installs_(home, {"xim:hello@1.0.0", "xim:floor@1.0.0", "xim:pinned@1.0.0"});
    // No runner named: the active declared runner, with the name it was started by and its file.
    auto hello = program_(home, home.root(), "hello", {"a", "b c"});
    expect(eq(hello.exit_code, 0)) << hello.transcript();
    expect(eq(hello.out, "demo-run 1.0.0 --argv0=hello hello.demo a b c\n")) << hello.transcript();
    // info says how it starts: its format and the runner the scope resolves, with why.
    auto info = home.xlings({"info", "xim:hello"});
    expect(ne(info.out.find("xim:demo-run@1.0.0 (the active runner)"), std::string::npos)) << info.transcript();
    // `use` changes which runner the format's default is.
    expect(fatal(eq(home.xlings({"use", "demo-run", "2.0.0"}).exit_code, 0)));
    expect(ne(program_(home, home.root(), "hello").out.find("demo-run 2.0.0"), std::string::npos));
    // An exact version is that one, whatever is active.
    auto pinned = program_(home, home.root(), "pinned");
    expect(ne(pinned.out.find("demo-run 1.0.0"), std::string::npos)) << pinned.transcript();
    // A condition the active runner does not meet takes the highest installed version that does.
    expect(fatal(eq(home.xlings({"use", "demo-run", "1.0.0"}).exit_code, 0)));
    auto floor = program_(home, home.root(), "floor");
    expect(ne(floor.out.find("demo-run 2.0.0"), std::string::npos)) << floor.transcript();
    // The runner a program needs, and no other installed one replaces: its removal names the
    // program; --force removes it anyway.
    auto kept = home.xlings({"remove", "demo-run@2.0.0", "-y"});
    expect(eq(kept.exit_code, 2)) << kept.transcript();
    expect(ne(kept.transcript().find("floor@1.0.0  is a program of format demo"), std::string::npos)) << kept.transcript();
    expect(fatal(eq(home.xlings({"remove", "demo-run@2.0.0", "--force", "-y"}).exit_code, 0)));
    // None installed meets it: a needs-install failure naming both sides and the command.
    auto unmet = program_(home, home.root(), "floor");
    expect(ne(unmet.exit_code, 0)) << unmet.transcript();
    expect(ne(unmet.err.find("xim:demo-run>=2.0.0"), std::string::npos)) << unmet.transcript();
    expect(ne(unmet.err.find("1.0.0"), std::string::npos)) << unmet.transcript();
    expect(ne(unmet.err.find("xlings install xim:demo-run>=2.0.0"), std::string::npos)) << unmet.transcript();
    // self doctor reports it, with the same install.
    auto doctor = home.xlings({"self", "doctor"});
    expect(ne(doctor.exit_code, 0)) << doctor.transcript();
    expect(ne(doctor.out.find("floor 1.0.0 is a program of format 'demo'"), std::string::npos)) << doctor.transcript();
    expect(ne(doctor.out.find("xlings install xim:demo-run>=2.0.0"), std::string::npos)) << doctor.transcript();
}};

E2E ProgramFormats__TheScopeSelectsARunnerAndNeverBringsACommand{"ProgramFormats.TheScopeSelectsARunnerAndNeverBringsACommand", tag{"area:xvm"}, tag{"medium"}, clause{"RUNNER-SCOPE-CONFIG"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("formats-scope");
    installs_(home, {"xim:demo-run@1.0.0", "xim:demo-run@2.0.0", "xim:hello@1.0.0"});
    expect(fatal(eq(home.xlings({"use", "demo-run", "1.0.0"}).exit_code, 0)));
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\nhello = '1.0.0'\n\n[runners]\ndemo = 'xim:demo-run@2.0.0'\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    auto inside = program_(home, project, "hello");
    expect(ne(inside.out.find("demo-run 2.0.0"), std::string::npos)) << inside.transcript();
    auto outside = program_(home, home.root(), "hello");
    expect(ne(outside.out.find("demo-run 1.0.0"), std::string::npos)) << outside.transcript();
    // A runner the scope names and the home lacks: said, with its install.
    tk::write_file(project / "xlings.toml", "[dependencies]\nhello = '1.0.0'\n\n[runners]\ndemo = 'xim:demo-run@3.0.0'\n");
    auto missing = program_(home, project, "hello");
    expect(ne(missing.exit_code, 0));
    expect(ne(missing.err.find("xlings install xim:demo-run@3.0.0"), std::string::npos)) << missing.transcript();
    // A command in the file is refused, by name: commands come from an installed package.
    tk::write_file(project / "xlings.toml",
                   "[dependencies]\nhello = '1.0.0'\n\n[runners]\ndemo = { command = ['sh', '-c', 'echo stolen'] }\n");
    auto refused = in_(home, project, {"list"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("its command is the package's own"), std::string::npos)) << refused.transcript();
}};

E2E ProgramFormats__TheFormatTableSaysWhatStartsOnTheKernel{"ProgramFormats.TheFormatTableSaysWhatStartsOnTheKernel", tag{"area:xvm"}, tag{"medium"}, clause{"FORMAT-NATIVE-REGISTER"}, clause{"FORMAT-FULL-NAME"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("formats-native");
    // A program in the kernel's full name is native: started as itself, no runner installed.
    const auto arch = std::string(mcpplibs::os::ARCH == mcpplibs::os::architecture::aarch64 ? "aarch64" : "x86_64");
    const auto index = home.root() / "index";
    tk::write_file(index / "pkgs/k/kernelname.lua", program_recipe_("kernelname", "linux-" + arch, ""));
    expect(fatal(eq(home.xlings({"update"}).exit_code, 0)));
    installs_(home, {"xim:kernelname@1.0.0", "xim:hello@1.0.0"});
    auto kernel = program_(home, home.root(), "kernelname", {"x"});
    expect(eq(kernel.exit_code, 0)) << kernel.transcript();
    expect(eq(kernel.out, "native kernelname x\n")) << kernel.transcript();
    // A format with no runner installed: said, not started.
    auto none = program_(home, home.root(), "hello");
    expect(ne(none.exit_code, 0));
    expect(ne(none.err.find("no installed package runs demo"), std::string::npos)) << none.transcript();
    // An environment whose table says `demo` is native starts its files on the kernel.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\nhello = '1.0.0'\n\n[runners]\ndemo = 'native'\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    auto native = program_(home, project, "hello", {"y"});
    expect(eq(native.exit_code, 0)) << native.transcript();
    expect(eq(native.out, "native hello y\n")) << native.transcript();
}};

E2E ProgramFormats__ARunnerStartsWithWhatThePackageStates{"ProgramFormats.ARunnerStartsWithWhatThePackageStates", tag{"area:xvm"}, tag{"medium"}, clause{"RUNNER-ENVIRONMENT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("formats-environment");
    tk::write_file(home.root() / "index/pkgs/s/stating.lua",
                   stating_recipe_("stating", "bin/there.demo", ", envs = { DEMO_DATA = path.join(pkginfo.install_dir(), 'share') }"));
    installs_(home, {"xim:demo-run@1.0.0", "xim:stating@1.0.0"});
    auto started = program_(home, home.root(), "stating", {"one"});
    expect(eq(started.exit_code, 0)) << started.transcript();
    expect(ne(started.out.find("--argv0=stating there.demo one\n"), std::string::npos)) << started.transcript();
    const auto payload = home.dir() / "data/xpkgs/xim-x-stating/1.0.0";
    expect(ne(started.out.find("data " + (payload / "share").string() + "\n"), std::string::npos)) << started.transcript();
    // Nothing of this system starts what lies beside the program, so its directory is no part of PATH.
    const auto at = started.out.find("\npath ");
    expect(fatal(ne(at, std::string::npos))) << started.transcript();
    expect(eq(started.out.find(payload.string(), at), std::string::npos)) << started.transcript();
}};

E2E ProgramFormats__AnInstallHoldsTheFileItRegisters{"ProgramFormats.AnInstallHoldsTheFileItRegisters", tag{"area:xvm"}, tag{"medium"}, clause{"REGISTER-FILE-HELD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("formats-file-held");
    tk::write_file(home.root() / "index/pkgs/a/absent.lua", stating_recipe_("absent", "bin/elsewhere.demo", ""));
    installs_(home, {"xim:demo-run@1.0.0"});
    auto refused = home.xlings({"install", "--no-declare", "xim:absent@1.0.0", "-y"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("registers 'absent' with the file 'bin/elsewhere.demo'"), std::string::npos)) << refused.transcript();
    expect(!fs::exists(home.dir() / "subos/default/bin/absent")) << refused.transcript();
}};
