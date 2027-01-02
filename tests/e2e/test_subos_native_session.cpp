// A native SubOS on macOS and Windows under the same contract as Linux
// (SubOS design part 3 §6.3): on macOS the home redirect runs under the
// supervisor -- start, join, stop, --timeout, the exit-code table; on Windows
// its command runs in a Job Object -- the whole tree ends at --timeout (124)
// and the exit code is the command's.
import luban.testkit;
import std;
import luban.subos.caps;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.spec;
import luban.subos.backend;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

struct Box {
    tk::Home home = tk::Home::isolated("native");
    Box() {
        auto r = home.xlings({"subos", "new", "box"});
        if (r.exit_code != 0) expect(false) << r.transcript();
    }
    tk::RunResult exec(std::vector<std::string> args) const {
        std::vector<std::string> a{"subos", "exec", "box", "--sandbox"};
        a.insert(a.end(), args.begin(), args.end());
        return home.xlings(a);
    }
};

}  // namespace

E2E NativeSession__TheHomeRedirectLaunchesAsTheSupervisorsSessionInit{"NativeSession.TheHomeRedirectLaunchesAsTheSupervisorsSessionInit", tag{"area:subos"}, clause{"SESSION-NATIVE-SUPERVISED"}, [] {
    // The mechanism the macOS supervisor stands on, on any host: a home
    // redirect is started as this binary's __session-init with its command
    // after it -- the same entry a Linux sandbox's supervisor starts.
    namespace sp = luban::subos::spec;
    luban::subos::caps::Caps mac;
    mac.platform = "macos";
    sp::Request r;
    r.instance = "box";
    r.instance_dir = "/h/subos/box";
    r.user = "u";
    r.argv = {"/bin/echo", "hi"};
    auto compiled = luban::subos::backend::compile(luban::subos::policy::legacy(), luban::subos::HomeView{"/h"}, mac, r);
    expect(fatal(static_cast<bool>(compiled)));
    expect(eq(compiled->backend, sp::Backend::HomeRedirect));
    auto launched = *compiled;
    launched.argv = {"/run/xlings/xlings", "__session-init", "--", "/bin/echo", "hi"};
    expect(eq(luban::subos::backend::launch_argv(launched, "/Applications/x/bin/xlings"), (std::vector<std::string>{"/Applications/x/bin/xlings", "__session-init", "--", "/bin/echo", "hi"})));
}};

E2E NativeSession__MacosRunsTheHomeRedirectUnderTheSupervisor{"NativeSession.MacosRunsTheHomeRedirectUnderTheSupervisor", tag{"area:subos"}, tag{"medium"}, clause{"SESSION-NATIVE-SUPERVISED"}, only{mcpplibs::mtest::platform::macos}, cap::xlings_bin, cap::native_xlings, [] {
    Box box;
    expect(eq(box.exec({"--", "/bin/sh", "-c", "exit 3"}).exit_code, 3));
    expect(eq(box.exec({"--", "no-such-program"}).exit_code, 127));
    expect(eq(box.exec({"--timeout", "1", "--", "/bin/sleep", "30"}).exit_code, 124));
    expect(eq(box.exec({"--", "/bin/sh", "-c", "kill -TERM $$"}).exit_code, 128 + 15));
    // A hot session: what the first command leaves, the second -- joining --
    // sees; its home is the instance's (the redirect).
    auto started = box.home.xlings({"subos", "start", "box", "--ttl", "60"});
    expect(fatal(eq(started.exit_code, 0))) << started.transcript();
    expect(static_cast<bool>(fs::exists(box.home.dir() / "run" / "subos" / "box" / "session.json")));
    expect(eq(box.exec({"--", "/bin/sh", "-c", "echo hot > \"$HOME/state\""}).exit_code, 0));
    auto r = box.exec({"--", "/bin/sh", "-c", "cat \"$HOME/state\"; echo \"$HOME\""});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.out.find("hot\n"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find((box.home.dir() / "subos" / "box").string()), std::string::npos)) << r.transcript();
    expect(eq(box.home.xlings({"subos", "stop", "box", "-y"}).exit_code, 0));
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "run" / "subos" / "box" / "session.json")));
}};

E2E NativeSession__WindowsRunsTheCommandInAJobAndEndsTheWholeTreeAtTheTimeout{"NativeSession.WindowsRunsTheCommandInAJobAndEndsTheWholeTreeAtTheTimeout", tag{"area:subos"}, tag{"medium"}, clause{"SESSION-NATIVE-SUPERVISED"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    Box box;
    expect(eq(box.exec({"--", "cmd.exe", "/c", "exit 3"}).exit_code, 3));
    const auto started = std::chrono::steady_clock::now();
    // cmd starts ping: a tree, not one process -- the job ends both.
    expect(eq(box.exec({"--timeout", "2", "--", "cmd.exe", "/c", "ping -n 30 127.0.0.1 >NUL"}).exit_code, 124));
    expect(lt(std::chrono::steady_clock::now() - started, std::chrono::seconds(20)));
}};
