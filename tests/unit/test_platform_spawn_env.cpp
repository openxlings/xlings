// The programs xlings starts see its environment as it is now (PLATFORM-SPAWN-LIVE-ENV): mcpplibs.os
// gives a started program the environment this one was started with unless told otherwise, and
// xlings sets variables (GIT_SSL_CAINFO, PATH, ...) before it runs a command.
import std;
import xlings.platform;
import xlings.test.support;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = xlings::test;

namespace {

// Started with XTEST_SPAWN_PROBE set, this binary only runs `cmd /c exit 3' as the doctor's entry
// probe does and exits with what that returned: run from under cmd.exe, it has cmd's "=C:"
// records in its environment.
[[maybe_unused]] const bool kSpawnProbe = [] {
    const char* probe = std::getenv("XTEST_SPAWN_PROBE");
    if (!probe || !*probe) return false;
    std::fflush(nullptr);
    std::_Exit(xlings::platform::run_argv_with_timeout({"cmd", "/c", "exit 3"}, std::chrono::minutes(1)));
}();

// A command that prints the variable's value and a marker on its error stream.
std::string print_variable(std::string_view name) {
    if constexpr (tk::is_windows) return std::format("echo [%{}%] & echo on-stderr 1>&2", name);
    else return std::format("echo \"[${}]\"; echo on-stderr >&2", name);
}

}  // namespace

Suite PlatformSpawnEnv__CapturedCommandSeesWhatWasSetSinceStart{"PlatformSpawnEnv.CapturedCommandSeesWhatWasSetSinceStart", tag{"area:platform"}, clause{"PLATFORM-SPAWN-LIVE-ENV"}, [] {
    xlings::platform::set_env_variable("XLINGS_TEST_LIVE_ENV", "set-after-start");
    const auto [code, out] = xlings::platform::run_command_capture(print_variable("XLINGS_TEST_LIVE_ENV"));
    xlings::platform::unset_env_variable("XLINGS_TEST_LIVE_ENV");
    expect(eq(code, 0)) << out;
    expect(ne(out.find("[set-after-start]"), std::string::npos)) << out;
    expect(ne(out.find("on-stderr"), std::string::npos)) << "the error stream is in the output: " << out;
}};

Suite PlatformSpawnEnv__CancellableCommandSeesWhatWasSetSinceStart{"PlatformSpawnEnv.CancellableCommandSeesWhatWasSetSinceStart", tag{"area:platform"}, clause{"PLATFORM-SPAWN-LIVE-ENV"}, [] {
    xlings::platform::set_env_variable("XLINGS_TEST_LIVE_ENV", "set-after-start");
    auto child = xlings::platform::spawn_command(print_variable("XLINGS_TEST_LIVE_ENV"));
    xlings::platform::unset_env_variable("XLINGS_TEST_LIVE_ENV");
    expect(fatal(gt(child.pid, 0)));
    const auto [code, out] = xlings::platform::wait_or_kill(child, nullptr, std::chrono::seconds(30));
    expect(eq(code, 0)) << out;
    expect(ne(out.find("[set-after-start]"), std::string::npos)) << out;
}};

// A program named without a place is found on PATH as it is now, which Windows spells `Path' (the
// doctor's entry probe, `cmd /c exit 0', read as not found there), with and without a deadline.
Suite PlatformSpawnEnv__AProgramNamedWithoutAPlaceIsFoundOnPath{"PlatformSpawnEnv.AProgramNamedWithoutAPlaceIsFoundOnPath", tag{"area:platform"}, clause{"PROCESS-RUN-BY-NAME"}, [] {
    const std::vector<std::string> argv = tk::is_windows
        ? std::vector<std::string>{"cmd", "/c", "exit 3"}
        : std::vector<std::string>{"sh", "-c", "exit 3"};
    expect(eq(xlings::platform::run_argv(argv), 3));
    expect(eq(xlings::platform::run_argv_with_timeout(argv, std::chrono::minutes(1)), 3));
    expect(eq(xlings::platform::run_argv_with_timeout(argv, std::chrono::milliseconds::max()), 3));
    expect(eq(xlings::platform::run_argv({"xlings-no-such-program-here"}), 127));
}};

// A bare name that PATH resolves to a command script (PATHEXT has .CMD) runs through the system's
// cmd.exe under the same rule as a named script: an argument cmd reads as syntax is refused and
// nothing runs (the class of CVE-2024-24576).
Suite PlatformSpawnEnv__AScriptABareNameResolvesToIsHeldToTheScriptRule{"PlatformSpawnEnv.AScriptABareNameResolvesToIsHeldToTheScriptRule", tag{"area:platform"}, clause{"PROCESS-SCRIPT-BY-NAME"}, only{mcpplibs::mtest::platform::windows}, [] {
    const auto dir = std::filesystem::temp_directory_path() / std::format("xlings-script-{:x}", std::random_device{}());
    std::filesystem::create_directories(dir);
    const auto out = dir / "out.txt";
    tk::write_file(dir / "xlingsprobe.cmd", "@echo off\r\n>\"" + out.string() + "\" echo [%~1]\r\nexit /b 7\r\n");
    std::string path;   // Windows' names have no case
    for (const auto& [name, value] : xlings::platform::environment())
        if (std::ranges::equal(name, std::string_view("PATH"), [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; }))
            path = value;
    expect(fatal(!path.empty())) << "the process has a PATH";
    xlings::platform::set_env_variable("Path", dir.string() + ";" + path);
    const int plain = xlings::platform::run_argv({"xlingsprobe", "plain"});
    const int refused = xlings::platform::run_argv({"xlingsprobe", "a&echo injected>" + (dir / "marker").string()});
    xlings::platform::set_env_variable("Path", path);
    expect(eq(plain, 7));
    expect(static_cast<bool>(std::filesystem::exists(out)));
    expect(eq(refused, 126));
    expect(!static_cast<bool>(std::filesystem::exists(dir / "marker"))) << "text after `&` ran as a command";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}};

// A program cmd.exe started carries cmd's "=C:=C:\\dir" records, which are not variables; what it
// starts gets its environment without them (openkal refuses such a name: the doctor's entry probe
// read "invalid argument").
Suite PlatformSpawnEnv__AProgramStartedByCmdStartsAnother{"PlatformSpawnEnv.AProgramStartedByCmdStartsAnother", tag{"area:platform"}, clause{"PROCESS-RUN-BY-NAME"}, only{mcpplibs::mtest::platform::windows}, [] {
    const auto self = xlings::platform::get_executable_path();
    xlings::platform::set_env_variable("XTEST_SPAWN_PROBE", "1");
    // One argument, quoted whole by the C runtime's rules, which cmd strips (no quotes inside it:
    // cmd does not read a backslash before one).
    expect(fatal(eq(self.string().find(' '), std::string::npos))) << "the test binary's path has no space";
    const int rc = xlings::platform::run_argv({"cmd", "/d", "/c", "cd /d %TEMP% && " + self.string()});
    xlings::platform::unset_env_variable("XTEST_SPAWN_PROBE");
    expect(eq(rc, 3)) << "the program cmd started started its own";
}};
