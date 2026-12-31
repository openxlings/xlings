// What a person sees on a terminal of 40, 80, 120 and 200 columns that has no colour, recorded and compared as
// text (docs/specs/terminal-output.md §3 to §5; design 2026-12-25 §12.1, V15): an install of one package, of
// several and with one that fails, `info`, `update` and a search that finds nothing. A place is named by its
// SubOS or project, a row is never wider than the window, and nothing names a configuration file.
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

std::string recipe_(std::string_view name, std::string_view description, std::string_view first = "") {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{1}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['1.0.0'] = {{}}, ['2.0.0'] = {{}} }}, macosx = {{ ['1.0.0'] = {{}}, ['2.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  {2}
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{0}'), '#!/bin/sh\necho {0}\n')
  os.exec('chmod +x ' .. path.join(bin, '{0}'))
  return true
end
function config()
  xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", name, description, first);
}

tk::Home home_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua",
                   recipe_("demo", "a program that says its name, described at a length that no narrow window holds"));
    tk::write_file(index / "pkgs" / "t" / "tool.lua", recipe_("tool", "another program"));
    tk::write_file(index / "pkgs" / "a" / "alpha.lua", recipe_("alpha", "the first of several"));
    tk::write_file(index / "pkgs" / "b" / "beta.lua", recipe_("beta", "beside the one that fails"));
    tk::write_file(index / "pkgs" / "b" / "broken.lua", recipe_("broken", "one whose install fails", "error('refused by the fixture')"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

fs::path emulator_() {
    for (const auto& root : {fs::current_path(), fs::current_path() / "..", fs::current_path() / ".." / ".."})
        if (fs::exists(root / "tests" / "e2e" / "terminal.py")) return fs::absolute(root / "tests" / "e2e" / "terminal.py");
    return {};
}

// What is left on a terminal of `width` columns once the command ended, without the durations: they are the
// machine's, not the screen's.
std::string screen_(const tk::Home& home, int width, std::vector<std::string> args, int exit = 0, std::string_view typed = {}) {
    tk::RunOptions o;
    o.argv = {"python3", emulator_().string(), "--size", std::format("{}x50", width), "--screen"};
    if (!typed.empty()) o.argv.append_range(std::vector<std::string>{"--at", std::format("0.5:type:{}", typed)});
    o.argv.append_range(std::vector<std::string>{"--", tk::xlings_binary().string()});
    o.argv.append_range(args);
    o.env = home.env();
    o.env["TERM"] = "xterm-256color";
    o.env["LANG"] = "C.UTF-8";
    o.env["NO_COLOR"] = "1";
    // A terminal a person reads: no coding agent's variables, and no width but the terminal's.
    for (const auto* name : {"AI_AGENT", "CLAUDE_CODE_CHILD_SESSION", "CODEX_SANDBOX_NETWORK_DISABLED", "CURSOR_AGENT",
                             "GEMINI_CLI", "XLINGS_AGENT_MODE", "XLINGS_TERM_WIDTH", "XLINGS_PROGRESS"})
        o.env[name] = "";
    o.cwd = home.root();
    const auto ran = tk::run(o);
    expect(eq(ran.exit_code, exit)) << ran.transcript();
    std::string out, line;
    for (const auto part : std::views::split(ran.out, '\n')) {
        line = std::string_view(part);
        // " in 2 s" at the end of a conclusion.
        if (const auto at = line.rfind(" in "); at != std::string::npos && line.ends_with(" s")) {
            const auto number = std::string_view(line).substr(at + 4, line.size() - at - 6);
            if (!number.empty() && std::ranges::all_of(number, [](unsigned char c) { return std::isdigit(c); })) line.erase(line.find_last_not_of(' ', at) + 1);
        }
        out += line + "\n";
    }
    while (out.ends_with("\n\n")) out.pop_back();
    return out;
}

}  // namespace

namespace {

struct Screens { std::string one, several, failing, info, all, update, empty; };

struct Recorded { int width; std::string_view one, several, failing, info, all, update, empty; };

// The screens as recorded: the install of one package, of several, of several with one that fails; `info`,
// `info --all`, `update`, and a search that finds nothing.
constexpr std::array<Recorded, 4> kRecorded{{
    {40,
R"(
 ⠢⠊ xim:demo@2.0.0 installed
    declared in subos default
)",
R"(
 ⠢⠊ xim:alpha@2.0.0
 ⠢⠊ xim:tool@2.0.0

    2 packages installed
    declared in subos default
)",
R"(
 ⠢⠊ xim:beta@2.0.0

 ⠕⠅ broken not installed: install hook

 ⠕⠅ 1 package failed

    1 package installed
)",
R"(
    xim:demo

    a program that says its name,
    described at a length that no
    narrow window holds

    available   2.0.0  1.0.0

    active      2.0.0
                in subos default
    installed   2.0.0  1.0.0
    subos       default  work

    xlings info demo --all
      all versions, paths and bindings
)",
R"(
    xim:demo

    a program that says its name,
    described at a length that no
    narrow window holds

    available   2.0.0  1.0.0

    active      2.0.0
                in subos default
    installed   2.0.0  1.0.0
    subos       default 2.0.0
                work 1.0.0

    status      dev
    archs       x86_64 aarch64
    xpkg path
      @xlings/data/xpkgs/xim-x-demo
    shim
      @xlings/subos/default/bin/demo
)",
R"( ⠢⠊ index   up to date: xim
)",
R"(    no packages found matching 'zzzz'
)"},
    {80,
R"( ⠢⠊ xim:demo@2.0.0 installed in subos default
)",
R"(
 ⠢⠊ xim:alpha@2.0.0
 ⠢⠊ xim:tool@2.0.0

    2 packages installed in subos default
)",
R"(
 ⠢⠊ xim:beta@2.0.0

 ⠕⠅ broken not installed: install hook

 ⠕⠅ 1 package failed

    1 package installed in subos default
)",
R"(
    xim:demo

    a program that says its name, described at a length that no narrow window
    holds

    available   2.0.0  1.0.0

    active      2.0.0   in subos default
    installed   2.0.0  1.0.0
    subos       default  work

 ⠕  xlings info demo --all   all versions, paths and bindings
)",
R"(
    xim:demo

    a program that says its name, described at a length that no narrow window
    holds

    available   2.0.0  1.0.0

    active      2.0.0   in subos default
    installed   2.0.0  1.0.0
    subos       default 2.0.0  work 1.0.0

    status      dev
    archs       x86_64 aarch64
    xpkg path   @xlings/data/xpkgs/xim-x-demo
    shim        @xlings/subos/default/bin/demo
)",
R"( ⠢⠊ index   up to date: xim
)",
R"(    no packages found matching 'zzzz'
)"},
    {120,
R"( ⠢⠊ xim:demo@2.0.0 installed in subos default
)",
R"(
 ⠢⠊ xim:alpha@2.0.0
 ⠢⠊ xim:tool@2.0.0

    2 packages installed in subos default
)",
R"(
 ⠢⠊ xim:beta@2.0.0

 ⠕⠅ broken not installed: install hook

 ⠕⠅ 1 package failed

    1 package installed in subos default
)",
R"(
    xim:demo

    a program that says its name, described at a length that no narrow window holds

    available   2.0.0  1.0.0

    active      2.0.0   in subos default
    installed   2.0.0  1.0.0
    subos       default  work

 ⠕  xlings info demo --all   all versions, paths and bindings
)",
R"(
    xim:demo

    a program that says its name, described at a length that no narrow window holds

    available   2.0.0  1.0.0

    active      2.0.0   in subos default
    installed   2.0.0  1.0.0
    subos       default 2.0.0  work 1.0.0

    status      dev
    archs       x86_64 aarch64
    xpkg path   @xlings/data/xpkgs/xim-x-demo
    shim        @xlings/subos/default/bin/demo
)",
R"( ⠢⠊ index   up to date: xim
)",
R"(    no packages found matching 'zzzz'
)"},
    {200,
R"( ⠢⠊ xim:demo@2.0.0 installed in subos default
)",
R"(
 ⠢⠊ xim:alpha@2.0.0
 ⠢⠊ xim:tool@2.0.0

    2 packages installed in subos default
)",
R"(
 ⠢⠊ xim:beta@2.0.0

 ⠕⠅ broken not installed: install hook

 ⠕⠅ 1 package failed

    1 package installed in subos default
)",
R"(
    xim:demo

    a program that says its name, described at a length that no narrow window holds

    available   2.0.0  1.0.0

    active      2.0.0   in subos default
    installed   2.0.0  1.0.0
    subos       default  work

 ⠕  xlings info demo --all   all versions, paths and bindings
)",
R"(
    xim:demo

    a program that says its name, described at a length that no narrow window holds

    available   2.0.0  1.0.0

    active      2.0.0   in subos default
    installed   2.0.0  1.0.0
    subos       default 2.0.0  work 1.0.0

    status      dev
    archs       x86_64 aarch64
    xpkg path   @xlings/data/xpkgs/xim-x-demo
    shim        @xlings/subos/default/bin/demo
)",
R"( ⠢⠊ index   up to date: xim
)",
R"(    no packages found matching 'zzzz'
)"},
}};

// The failure's own report names the hook's file and log by their paths, which are this run's: its first row,
// to the hook's name, stands for it.
std::string without_paths_(const std::string& screen) {
    std::string out;
    bool inside = false;
    for (const auto part : std::views::split(screen, '\n')) {
        const std::string_view line(part);
        if (const auto at = line.find("broken not installed: install hook"); at != std::string_view::npos) {
            inside = true;
            out += std::string(line.substr(0, line.find("hook", at) + 4)) + "\n";
            continue;
        }
        if (inside && (line.starts_with(" ⠢") || line.starts_with(" ⠕"))) { inside = false; out += "\n"; }
        if (!inside) out += std::string(line) + "\n";
    }
    while (out.ends_with("\n\n")) out.pop_back();
    return out;
}

// An answer of one row stands alone, and after a region it stands under a blank line: whether there was one is
// a matter of how long the command took, which is not what is recorded here.
std::string alone_(std::string screen) {
    if (screen.starts_with('\n') && std::ranges::count(screen, '\n') == 2) screen.erase(0, 1);
    return screen;
}

Screens screens_(int width) {
    const auto home = home_(std::format("screens-{}", width));
    Screens s;
    s.one = alone_(screen_(home, width, {"install", "demo", "-y"}));
    s.several = screen_(home, width, {"install", "alpha", "tool", "-y"});
    s.failing = without_paths_(screen_(home, width, {"install", "beta", "broken", "-y"}, 1));
    expect(fatal(eq(home.xlings({"subos", "new", "work"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"install", "demo@1.0.0", "--subos", "work", "-y"}).exit_code, 0)));
    s.info = screen_(home, width, {"info", "demo"});
    s.all = screen_(home, width, {"info", "demo", "--all"});
    s.update = alone_(screen_(home, width, {"update"}));
    s.empty = alone_(screen_(home, width, {"search", "zzzz"}));
    return s;
}

}  // namespace

E2E Screens__TheRecordedScreensAtFourWidths{"Screens.TheRecordedScreensAtFourWidths", tag{"area:ui"}, tag{"medium"}, except{mcpplibs::mtest::platform::windows}, cap::pty, cap::xlings_bin, [] {
    for (const auto& recorded : kRecorded) {
        const auto s = screens_(recorded.width);
        expect(eq(s.one, std::string(recorded.one))) << recorded.width;
        expect(eq(s.several, std::string(recorded.several))) << recorded.width;
        expect(eq(s.failing, std::string(recorded.failing))) << recorded.width;
        expect(eq(s.info, std::string(recorded.info))) << recorded.width;
        expect(eq(s.all, std::string(recorded.all))) << recorded.width;
        expect(eq(s.update, std::string(recorded.update))) << recorded.width;
        expect(eq(s.empty, std::string(recorded.empty))) << recorded.width;
    }
}};

// What says no: a removal the person declines leaves the package and its declaration, a command that only holds
// others lists them, a SubOS that is not there names those that are.
E2E Screens__AnAnswerThatChangesNothing{"Screens.AnAnswerThatChangesNothing", tag{"area:ui"}, except{mcpplibs::mtest::platform::windows}, cap::pty, cap::xlings_bin, [] {
    const auto home = home_("screens-nothing");
    expect(fatal(eq(home.xlings({"install", "demo", "-y"}).exit_code, 0)));
    const auto declared = [&] { return tk::read_file(home.dir() / "subos" / "default" / "xlings.toml"); };
    const auto before = declared();
    expect(fatal(before.contains("demo"))) << before;
    expect(eq(screen_(home, 80, {"remove", "demo"}, 0, "n"),
              std::string("\n ⠕  Remove xim:demo@2.0.0 from SubOS default? [y/N] n\n\n    cancelled\n")));
    expect(eq(declared(), before)) << "a removal that was declined took the package out of the declaration";
    expect(home.xlings({"list"}).out.contains("demo"));

    const auto group = screen_(home, 60, {"self"}, 2);
    expect(group.starts_with("\n ⠕⠅ xlings self takes a command\n\n    SUBCOMMANDS\n    install    Install xlings\n")) << group;
    expect(group.ends_with("\n\n ⠕  xlings self <command> --help   what one takes\n")) << group;
    expect(eq(screen_(home, 60, {"subos", "use", "nosuch"}, 1),
              std::string("\n ⠕⠅ no SubOS is named nosuch\n    SubOSes   default\n\n ⠕  xlings subos new nosuch   create it\n")));
}};
