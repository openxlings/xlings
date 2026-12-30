// A shim hands its arguments to the program as given (design mcpp
// 2026-11-15 gap supplement, X5). On Windows the shim used to pass them
// through cmd.exe: an argument holding `"` or `&` was split there and the
// text after `&` ran as a command. The program behind the shim here is this
// test binary itself, which, started with XTEST_ARGV_PROBE set, only writes
// the arguments it received (split by the system's own rules) and exits.
import luban.testkit;
import std;
import nlohmann.json;
import luban.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

// Before gtest: this binary is the program behind the shim.
[[maybe_unused]] const bool kArgvProbe = [] {
    const char* out = std::getenv("XTEST_ARGV_PROBE");
    if (!out || !*out) return false;
    auto args = tk::own_arguments();
    nlohmann::json received = nlohmann::json::array();
    for (std::size_t i = 1; i < args.size(); ++i) received.push_back(args[i]);
    tk::write_file(out, received.dump());
    std::fflush(nullptr);
    std::_Exit(0);
}();

// Before gtest: started with XTEST_WAIT_PROBE=<seconds>, this binary waits that long and exits:
// the program behind a shim that its caller ends first (SHIM-TERM-PASSED).
[[maybe_unused]] const bool kWaitProbe = [] {
    const char* seconds = std::getenv("XTEST_WAIT_PROBE");
    if (!seconds || !*seconds) return false;
    std::this_thread::sleep_for(std::chrono::seconds(std::atoi(seconds)));
    std::_Exit(0);
}();

std::string lua_string(const fs::path& p) {
    // Forward slashes: nothing in them is a Lua escape.
    return "'" + p.generic_string() + "'";
}

// An index with `argvprobe`, whose program is this binary where it is, and,
// on Windows, `scriptprobe`, a .cmd script that writes what it received.
fs::path write_index(const fs::path& root, const std::string& program, const fs::path& programDir) {
    const auto repo = root / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(repo / "pkgs" / "a" / "argvprobe.lua", std::string(R"LUA(
package = { spec = '1', name = 'argvprobe', type = 'package', archs = {'x86_64', 'aarch64'},
            programs = {')LUA") + program + R"LUA('},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    os.mkdir(pkginfo.install_dir())
    io.writefile(path.join(pkginfo.install_dir(), 'README'), 'the program is the test binary\n')
    return true
end
function config() xvm.add(')LUA" + program + "', { bindir = " + lua_string(programDir) + R"LUA( }); return true end
function uninstall() xvm.remove(')LUA" + program + R"LUA('); return true end
)LUA");
    tk::write_file(repo / "pkgs" / "s" / "scriptprobe.lua", R"LUA(
package = { spec = '1', name = 'scriptprobe', type = 'package', archs = {'x86_64', 'aarch64'},
            programs = {'scriptprobe'}, xpm = { windows = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local bin = path.join(pkginfo.install_dir(), 'bin')
    os.mkdir(bin)
    io.writefile(path.join(bin, 'scriptprobe.cmd'),
        '@echo off\r\n>"%XTEST_SCRIPT_OUT%" echo [%~1][%~2][%~3]\r\nexit /b 7\r\n')
    return true
end
function config() xvm.add('scriptprobe', { bindir = path.join(pkginfo.install_dir(), 'bin') }); return true end
function uninstall() xvm.remove('scriptprobe'); return true end
)LUA");
    return repo;
}

tk::Home probe_home(std::string_view label, const std::string& program, const fs::path& programDir) {
    auto home = tk::Home::isolated(label);
    const auto repo = write_index(home.root(), program, programDir);
    const nlohmann::json config{
        {"mirror", "GLOBAL"}, {"xim", {{"index-repo", repo.generic_string()}}},
        {"index_repos", nlohmann::json::array({{{"name", "xim"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(eq(home.xlings({"self", "init"}).exit_code, 0));
    return home;
}

// The entry a home of a release has, a loader itself: Windows' is what is under test, and a package made for Linux or
// macOS starts by a script and carries the entry beside its image. It takes the script's place, as an install puts it.
bool loader_entry(const tk::Home& home) {
    const auto entry = home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings");
    const auto is_loader = [](const fs::path& file) { return tk::read_file(file).contains("XLINGS_DOOR_LOADER_V1"); };
    if (is_loader(entry)) return true;
    std::error_code ec;
    for (const auto& of : fs::directory_iterator(home.dir() / "libexec" / "xlings", ec))
        if (const auto door = of.path() / "xlings-door"; fs::exists(door, ec) && is_loader(door)) {
            fs::copy_file(door, entry, fs::copy_options::overwrite_existing);
            return true;
        }
    return false;
}

std::optional<fs::path> find_shim(const tk::Home& home, const std::string& program) {
    const auto name = program + (tk::is_windows ? ".exe" : "");
    for (const auto& dir : {home.dir() / "subos" / "default" / "bin", home.dir() / "bin"})
        if (std::error_code ec; fs::exists(dir / name, ec)) return dir / name;
    return std::nullopt;
}

tk::RunResult run_shim(const tk::Home& home, const fs::path& shim, const std::vector<std::string>& args,
                       std::map<std::string, std::string> extra) {
    tk::RunOptions o;
    o.argv = {shim.string()};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.env = home.env();
    for (auto& [k, v] : extra) o.env[k] = v;
    o.cwd = home.root();
    return tk::run(o);
}

const std::vector<std::string> kHard{
    "plain", "two words", "", "say \"hi\"", "a&echo injected>marker", "x\" & echo injected2>marker2 & \"",
    "100%", "%PATH%", "caret^x", "trail\\", "trail space\\ \\", "back\\\\\"slash", "|<>()", "\"",
    "C:\\Program Files\\x\\", "e\xc3\xa9\xe4\xb8\xad"};

}  // namespace

E2E ShimArgv__EveryArgumentReachesTheProgramAsGiven{"ShimArgv.EveryArgumentReachesTheProgramAsGiven", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-ARGV-INTACT"}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    const auto program = self.stem().string();
    auto home = probe_home("shim-argv", program, self.parent_path());
    const auto installed = home.xlings({"install", "argvprobe@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = find_shim(home, program);
    expect(fatal(static_cast<bool>(shim))) << "no shim for " << program << "\n" << installed.transcript();

    const auto out = home.root() / "received.json";
    const auto r = run_shim(home, *shim, kHard, {{"XTEST_ARGV_PROBE", out.string()}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(fatal(static_cast<bool>(fs::exists(out)))) << "the program behind the shim did not run\n" << r.transcript();
    const auto received = nlohmann::json::parse(tk::read_file(out), nullptr, false);
    expect(fatal(static_cast<bool>(received.is_array()))) << tk::read_file(out);
    std::vector<std::string> got;
    for (const auto& a : received) got.push_back(a.get<std::string>());
    expect(eq(got, kHard));
    expect(!static_cast<bool>(fs::exists(home.root() / "marker"))) << "text after `&` ran as a command";
    expect(!static_cast<bool>(fs::exists(home.root() / "marker2"))) << "text after `&` ran as a command";

    // okrun's words are the door's own under its own names alone: through a shim, `--` and `cache`
    // first are the program's (`basename -- x`, `npm cache clean` were taken for okrun's).
    for (const std::string word : {"--", "cache", "--argv0=x", "--trust", "--debugger", "--prof=p", "--require-signature"}) {
        const auto one = home.root() / "received-word.json";
        std::error_code ec;
        fs::remove(one, ec);
        const auto w = run_shim(home, *shim, {word, "tail"}, {{"XTEST_ARGV_PROBE", one.string()}});
        expect(eq(w.exit_code, 0)) << word << "\n" << w.transcript();
        expect(fatal(static_cast<bool>(fs::exists(one)))) << word << ": the program behind the shim did not run\n" << w.transcript();
        expect(eq(tk::read_file(one), nlohmann::json::array({word, "tail"}).dump())) << word;
    }
}};

// In a SubOS `okrun` is the version its package put there, and stays so for what a person asks it. An image that starts
// another asks the loader it runs on, by that word too (openkal-run 0.9.1): a home whose okrun is an older one had the
// new image refused by it.
E2E ShimArgv__TheLoadersCommandIsTheEntrysUnderTheNameOkrun{"ShimArgv.TheLoadersCommandIsTheEntrysUnderTheNameOkrun", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-ARGV-INTACT"}, cap::xlings_bin, [] {
    const std::string exe = tk::is_windows ? ".exe" : "";
    const auto tools = tk::Home::isolated("shim-okrun-tools");
    fs::create_directories(tools.root() / "bin");
    fs::copy_file(luban::platform::get_executable_path(), tools.root() / "bin" / ("okrun" + exe));
    auto home = probe_home("shim-okrun", "okrun", tools.root() / "bin");
    if (!loader_entry(home)) skip("the entry of this form is no loader");
    const auto installed = home.xlings({"install", "argvprobe@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = find_shim(home, "okrun");
    expect(fatal(static_cast<bool>(shim))) << installed.transcript();

    const auto asked = [&](const std::vector<std::string>& args) {
        const auto out = home.root() / "received-okrun.json";
        std::error_code ec;
        fs::remove(out, ec);
        const auto r = run_shim(home, *shim, args, {{"XTEST_ARGV_PROBE", out.string()}});
        return std::pair{fs::exists(out, ec), r.transcript()};
    };
    const auto version = asked({"--version"});
    expect(version.first) << "a person's okrun is the package's\n" << version.second;
    const auto image = (home.root() / "missing.oke").string();
    const auto loaded = asked({"--argv0=hello", "--", image, "one"});
    expect(!loaded.first) << "the package's okrun was given an image of the entry's";
    expect(loaded.second.contains("missing.oke")) << loaded.second;
}};

// What an administrator does once for the starts openkal holds is asked of the loader an image runs on. This entry is
// that loader, and the program that is installed as the system's helper is the package's.
E2E ShimArgv__TheEntryHandsTheOneTimeSetupToThePackagesOkrun{"ShimArgv.TheEntryHandsTheOneTimeSetupToThePackagesOkrun", tag{"area:xvm"}, tag{"medium"}, clause{"DOC-ISOLATION"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("entry-prepare");
    const auto entry = home.dir() / "bin" / "xlings";
    fs::create_directories(entry.parent_path());
    tk::place_entry(entry);
    if (!loader_entry(home)) skip("the entry of this form is no loader");
    const auto none = run_shim(home, entry, {"--prepare"}, {});
    expect(eq(none.exit_code, 2)) << none.transcript();
    expect(none.err.contains("xlings install okrun")) << none.transcript();
    for (const auto* version : {"0.9.1", "0.10.6"}) {
        const auto okrun = home.dir() / "data/xpkgs/xim-x-okrun" / version / "bin/okrun";
        tk::write_file(okrun, std::format("#!/bin/sh\necho {} \"$@\"\n", version));
        fs::permissions(okrun, fs::perms::owner_all);
    }
    const auto asked = run_shim(home, entry, {"--unprepare"}, {});
    expect(eq(asked.exit_code, 0)) << asked.transcript();
    expect(eq(asked.out, "0.10.6 --unprepare\n")) << asked.transcript();
}};

// Started where the directory has been removed (a step's scratch directory, gone): xlings read the
// directory while it started and aborted; the shim now becomes its program with its arguments.
E2E ShimArgv__AShimStartedWhereItsDirectoryIsGoneRunsItsProgram{"ShimArgv.AShimStartedWhereItsDirectoryIsGoneRunsItsProgram", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-REMOVED-CWD"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    const auto program = self.stem().string();
    auto home = probe_home("shim-gone", program, self.parent_path());
    const auto installed = home.xlings({"install", "argvprobe@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = find_shim(home, program);
    expect(fatal(static_cast<bool>(shim))) << installed.transcript();

    const auto out = home.root() / "received-gone.json";
    const auto gone = home.root() / "gone";
    fs::create_directories(gone);
    const auto r = run_shim(home, "/bin/sh", {"-c", "cd \"$1\" && rmdir \"$1\" && exec \"$2\" one \"two words\"", "sh",
                                              gone.string(), shim->string()},
                            {{"XTEST_ARGV_PROBE", out.string()}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(fatal(static_cast<bool>(fs::exists(out)))) << "the program behind the shim did not run\n" << r.transcript();
    expect(eq(tk::read_file(out), std::string(R"(["one","two words"])"))) << r.transcript();
}};

// A request to end a shim ends its program: `timeout 3` on a shim whose program waits 60 seconds
// returns in about 3, the program's output closed. A native shim becomes its program; an image's
// runs it bound to itself and passes the request on (the candidate okb smoke states that form).
// Through 2026.12.20.2 the image's shim ended alone, and its program held the caller's pipe.
E2E ShimArgv__ARequestToEndAShimEndsItsProgram{"ShimArgv.ARequestToEndAShimEndsItsProgram", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-TERM-PASSED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    const auto program = self.stem().string();
    auto home = probe_home("shim-term", program, self.parent_path());
    const auto installed = home.xlings({"install", "argvprobe@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = find_shim(home, program);
    expect(fatal(static_cast<bool>(shim))) << installed.transcript();

    std::optional<fs::path> timeout;
    for (auto part : std::views::split(std::string_view(std::getenv("PATH") ? std::getenv("PATH") : ""), ':'))
        if (const fs::path at = fs::path(std::string_view(part.begin(), part.end())) / "timeout";
            !timeout && fs::is_regular_file(at))
            timeout = at;
    expect(fatal(static_cast<bool>(timeout))) << "no timeout program on PATH";

    const auto r = run_shim(home, *timeout, {"3", shim->string()}, {{"XTEST_WAIT_PROBE", "60"}});
    const auto waited = std::chrono::duration_cast<std::chrono::seconds>(r.elapsed).count();
    expect(eq(r.exit_code, 124)) << r.transcript();
    expect(lt(waited, 20)) << "the program behind the shim outlived timeout's TERM: " << waited
                           << " s for a 3 s limit\n" << r.transcript();
}};

E2E ShimArgv__ACommandScriptGetsPlainArgumentsAndRefusesInterpreterSyntax{"ShimArgv.ACommandScriptGetsPlainArgumentsAndRefusesInterpreterSyntax", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-SCRIPT-ARGV"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    auto home = probe_home("shim-script", self.stem().string(), self.parent_path());
    const auto installed = home.xlings({"install", "scriptprobe@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = find_shim(home, "scriptprobe");
    expect(fatal(static_cast<bool>(shim))) << installed.transcript();
    const auto out = home.root() / "script-out.txt";
    const std::map<std::string, std::string> env{{"XTEST_SCRIPT_OUT", out.string()}};

    // White space and cmd's delimiters arrive quoted, as one argument each;
    // the script's exit code is the shim's.
    const auto ok = run_shim(home, *shim, {"plain", "two words", "a=b"}, env);
    expect(eq(ok.exit_code, 7)) << ok.transcript();
    auto text = fs::exists(out) ? tk::read_file(out) : std::string("(not written)");
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    expect(eq(text, "[plain][two words][a=b]")) << ok.transcript();

    // What cmd.exe would read as its own syntax is refused, and nothing runs.
    for (const std::string bad : {"a&echo injected>marker", "100%", "say \"hi\"", "caret^x", "a|b"}) {
        std::error_code ec;
        fs::remove(out, ec);
        const auto refused = run_shim(home, *shim, {"plain", bad}, env);
        expect(eq(refused.exit_code, 126)) << bad << "\n" << refused.transcript();
        expect(ne(refused.err.find("argument 2"), std::string::npos)) << refused.transcript();
        expect(ne(refused.err.find("command script"), std::string::npos)) << refused.transcript();
        expect(!static_cast<bool>(fs::exists(out))) << bad << ": the script ran";
        expect(!static_cast<bool>(fs::exists(home.root() / "marker"))) << bad << ": text after `&` ran as a command";
    }
}};
