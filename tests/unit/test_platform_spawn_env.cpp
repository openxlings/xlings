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
