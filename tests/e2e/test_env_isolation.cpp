// A declared isolation (xlings.toml `[policy]`, XT-20 to XT-22; design 2026-12-11 §5.8): taken by
// `xlings install`, every program of the environment then starts through the light environment's
// kit -- writing only what it declares, without the network it does not declare -- for a project as
// for a home environment; inside it no second layer; and where nothing can hold it the program does
// not start.
import luban.testkit;
import std;
import nlohmann.json;
import luban.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// `probe <inside> <outside> [next]`: where it runs (its environment, its pid namespace, its network
// interfaces), whether it writes the two directories, then the program `next` names.
std::string recipe_(std::string_view name) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{0}'), [==[#!/bin/sh
echo "{0} env=$LUBAN_ENVIRONMENT"
echo "{0} ns=$(readlink /proc/self/ns/pid)"
echo "{0} nets=$(tail -n +3 /proc/net/dev | cut -d: -f1 | tr -d ' ' | sort | tr '\n' ' ')"
if [ -n "$1" ]; then
  if echo x > "$1/written" 2>/dev/null; then echo "{0} write-in=yes"; else echo "{0} write-in=no"; fi
fi
if [ -n "$2" ]; then
  if echo x > "$2/escaped" 2>/dev/null; then echo "{0} write-out=yes"; else echo "{0} write-out=no"; fi
fi
if [ -n "$3" ]; then "$3"; fi
]==])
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
    tk::write_file(index / "pkgs/p/probe.lua", recipe_("probe"));
    tk::write_file(index / "pkgs/i/inner.lua", recipe_("inner"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

// Only the home's own tools: the bwrap the test placed there, or none.
const std::map<std::string, std::string> kHomeTools{{"XLINGS_TOOLS_SEARCH", "home"}};

tk::RunResult in_(const tk::Home& home, const fs::path& dir, std::vector<std::string> args,
                  std::map<std::string, std::string> env = kHomeTools) {
    tk::RunOptions o;
    o.argv = std::move(args);
    o.cwd = dir;
    o.env = std::move(env);
    return home.xlings(std::move(o));
}

tk::RunResult program_(const tk::Home& home, const fs::path& dir, const fs::path& shim, std::vector<std::string> args,
                       std::map<std::string, std::string> extra = kHomeTools) {
    tk::RunOptions o;
    o.argv = {shim.string()};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.env = home.env();
    for (auto& [k, v] : extra) o.env[k] = v;
    o.cwd = dir;
    return tk::run(o);
}

// A program started where no user namespace can be made: neither openkal nor a bwrap holds anything there.
child nothing_holds{"nothing-holds", [](std::vector<std::string> words) {
    if (!luban::platform::seccomp::install(luban::platform::seccomp::forbid_user_namespaces())) return 125;
    std::vector<char*> argv;
    for (auto& word : words) argv.push_back(word.data());
    argv.push_back(nullptr);
    return luban::platform::handoff_exec(words.front(), static_cast<int>(words.size()), argv.data()).value_or(126);
}};

std::string line_(const std::string& out, std::string_view key) {
    std::istringstream in(out);
    for (std::string line; std::getline(in, line);)
        if (line.starts_with(key)) return line.substr(key.size());
    return {};
}

}  // namespace

E2E EnvIsolation__ADeclaredIsolationStartsEveryProgramConfined{"EnvIsolation.ADeclaredIsolationStartsEveryProgramConfined", tag{"area:scope"}, tag{"medium"}, clause{"ENV-SANDBOX-DECLARED"}, clause{"ENV-LAYER-ONLY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, [] {
    auto home = home_("env-isolation");
    expect(fatal(home.seed_sandbox_backend()));
    const auto project = home.root() / "project";
    const auto outside = home.root() / "outside";
    fs::create_directories(outside);
    const auto bin = home.dir() / "subos" / "default" / "bin";

    // Before the install takes the declaration, the program runs as it always has.
    tk::write_file(project / "xlings.toml", "[dependencies]\nprobe = '1.0.0'\ninner = '1.0.0'\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    tk::write_file(project / "xlings.toml",
                   "[dependencies]\nprobe = '1.0.0'\ninner = '1.0.0'\n\n[policy]\nnet = 'none'\n");
    auto before = program_(home, project, bin / "probe", {project.string(), outside.string()});
    expect(eq(before.exit_code, 0)) << before.transcript();
    expect(eq(line_(before.out, "probe write-out="), "yes")) << before.transcript();
    fs::remove(outside / "escaped");

    // Taken: the project written, nothing outside it, no network but loopback.
    auto taken = in_(home, project, {"install"});
    expect(fatal(eq(taken.exit_code, 0))) << taken.transcript();
    expect(ne(taken.transcript().find("start confined"), std::string::npos)) << taken.transcript();
    auto confined = program_(home, project, bin / "probe", {project.string(), outside.string(), (bin / "inner").string()});
    expect(eq(confined.exit_code, 0)) << confined.transcript();
    expect(eq(line_(confined.out, "probe env="), project.generic_string())) << confined.transcript();
    expect(eq(line_(confined.out, "probe write-in="), "yes")) << confined.transcript();
    expect(eq(line_(confined.out, "probe write-out="), "no")) << confined.transcript();
    expect(eq(line_(confined.out, "probe nets="), "lo ")) << confined.transcript();
    expect(!static_cast<bool>(fs::exists(outside / "escaped")));
    expect(static_cast<bool>(fs::exists(project / "written")));
    // Its state is the install's, never the program's to change.
    auto state = program_(home, project, bin / "probe", {(project / ".xlings").string()});
    expect(eq(line_(state.out, "probe write-in="), "no")) << state.transcript();
    // A program of the same environment started inside it: the same namespace, no second layer.
    expect(eq(line_(confined.out, "inner env="), project.generic_string())) << confined.transcript();
    expect(eq(line_(confined.out, "inner ns="), line_(confined.out, "probe ns="))) << confined.transcript();
    expect(ne(line_(confined.out, "probe ns="), line_(before.out, "probe ns="))) << confined.transcript();

    // A home environment's declaration, the same way: its directory written by default.
    expect(fatal(eq(home.xlings({"subos", "new", "iso"}).exit_code, 0)));
    const auto iso = home.dir() / "subos" / "iso";
    tk::write_file(iso / "xlings.toml", "[dependencies]\nprobe = '1.0.0'\n\n[policy]\n");
    auto env = kHomeTools;
    env["XLINGS_ACTIVE_SUBOS"] = "iso";
    expect(fatal(eq(in_(home, home.root(), {"install"}, env).exit_code, 0)));
    auto inEnv = program_(home, home.root(), iso / "bin" / "probe", {iso.string(), outside.string()}, env);
    expect(eq(inEnv.exit_code, 0)) << inEnv.transcript();
    expect(eq(line_(inEnv.out, "probe env="), "iso")) << inEnv.transcript();
    expect(eq(line_(inEnv.out, "probe write-in="), "yes")) << inEnv.transcript();
    expect(eq(line_(inEnv.out, "probe write-out="), "no")) << inEnv.transcript();
    expect(ne(line_(inEnv.out, "probe nets="), "lo ")) << "the network, declared by default";
    // A declaration that drops [policy] takes effect through install alone.
    tk::write_file(project / "xlings.toml", "[dependencies]\nprobe = '1.0.0'\ninner = '1.0.0'\n");
    auto still = program_(home, project, bin / "probe", {});
    expect(eq(line_(still.out, "probe env="), project.generic_string())) << still.transcript();
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    auto released = program_(home, project, bin / "probe", {});
    expect(eq(line_(released.out, "probe env="), "")) << released.transcript();
}};

// A network that is set up before a program runs has no step for it here: the program does not start,
// where it was given the system's network without a word.
E2E EnvIsolation__ANetworkThatNothingSetsUpStartsNoProgram{"EnvIsolation.ANetworkThatNothingSetsUpStartsNoProgram", tag{"area:scope"}, tag{"medium"}, clause{"ENV-SANDBOX-UNAVAILABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, [] {
    auto home = home_("env-isolation-nat");
    expect(fatal(home.seed_sandbox_backend()));
    const auto project = home.root() / "project";
    for (const std::string net : {"net = 'nat'\n", "net = 'proxy'\nproxy = 'socks5h://127.0.0.1:9'\n"}) {
        tk::write_file(project / "xlings.toml", "[dependencies]\nprobe = '1.0.0'\n\n[policy]\n" + net);
        const auto taken = in_(home, project, {"install"});
        expect(fatal(eq(taken.exit_code, 0))) << taken.transcript();
        expect(ne(taken.transcript().find("none of them starts"), std::string::npos)) << taken.transcript();
        const auto refused = program_(home, project, home.dir() / "subos" / "default" / "bin" / "probe", {project.string()});
        expect(ne(refused.exit_code, 0)) << refused.transcript();
        expect(eq(line_(refused.out, "probe nets="), "")) << refused.transcript();
        expect(ne(refused.transcript().find("set up before a program runs"), std::string::npos)) << refused.transcript();
    }
}};

E2E EnvIsolation__NothingHereCanHoldItAndTheProgramDoesNotStart{"EnvIsolation.NothingHereCanHoldItAndTheProgramDoesNotStart", tag{"area:scope"}, tag{"medium"}, clause{"ENV-SANDBOX-UNAVAILABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("env-isolation-none");
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\nprobe = '1.0.0'\n\n[policy]\nmounts = ['.:rw']\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    // Where a user namespace cannot be made, neither openkal nor a bwrap holds anything: the program does not
    // start, and the way out is said.
    auto words = child_command("nothing-holds", std::vector<std::string>{(home.dir() / "subos" / "default" / "bin" / "probe").string(), project.string()});
    auto refused = program_(home, project, words.front(), {words.begin() + 1, words.end()});
    expect(eq(refused.exit_code, 1)) << refused.transcript();
    expect(eq(refused.out.find("probe env="), std::string::npos)) << "never unconfined";
    expect(ne(refused.transcript().find("an isolation nothing here can hold"), std::string::npos)) << refused.transcript();
    expect(ne(refused.transcript().find("xlings self doctor --isolation --fix"), std::string::npos)) << refused.transcript();
    expect(!static_cast<bool>(fs::exists(project / "written")));
}};
