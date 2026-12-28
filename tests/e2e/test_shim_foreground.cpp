// A program started by its shim leaves the terminal with the shell that started it (design 2026-12-27 D240, #812):
// the terminal's foreground is the caller's process group before the program, while it runs and after it. Where a
// start gave the foreground to a group of its own, a shell that did not take it back was stopped at its next line.
import luban.testkit;
import luban.testkit.sys;
import std;
import mcpplibs.os;
import luban.platform;
import xlings.test.support.home_contract;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace hc = home_contract;
using namespace std::chrono_literals;

namespace {

constexpr int kStarts = 40;

// Before the cases: started on a terminal of its own with XTEST_FOREGROUND_PROBE=<file>, this binary is the shell. It
// runs the command of XTEST_FOREGROUND_RUN over and over, and writes how often it ended well and how often the
// terminal's foreground was seen to be another's meanwhile.
[[maybe_unused]] const bool kProbe = [] {
    if constexpr (!mcpplibs::os::is_windows) {
        namespace px = tk::sys::posix;
        const char* out = std::getenv("XTEST_FOREGROUND_PROBE");
        const char* command = std::getenv("XTEST_FOREGROUND_RUN");
        if (!out || !*out || !command) return false;
        const int mine = px::getpgrp();
        std::atomic<int> others{0};
        const bool held = px::tcgetpgrp(0) == mine;
        std::jthread watch([&](std::stop_token stop) {
            for (int last = mine; !stop.stop_requested();) {
                const int now = px::tcgetpgrp(0);
                if (now != std::exchange(last, now) && now != mine) ++others;
            }
        });
        int well = 0;
        for (int i = 0; i < kStarts; ++i) well += std::system(command) == 0;
        watch.request_stop();
        watch.join();
        tk::write_file(out, std::format("held {} well {} others {} held {}\n", held, well, others.load(), px::tcgetpgrp(0) == mine));
        std::fflush(nullptr);
        std::_Exit(0);
    }
    return false;
}();

}  // namespace

E2E ShimForeground__AProgramLeavesTheTerminalWithItsCaller{"ShimForeground.AProgramLeavesTheTerminalWithItsCaller", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-FOREGROUND"}, except{mcpplibs::mtest::platform::windows}, cap::pty, cap::xlings_bin, [] {
    auto home = hc::seeded("shim-foreground", {{"steady", hc::recipe({.name = "steady"})}});
    const auto installed = home.xlings({"install", "steady", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = home.dir() / "subos" / "default" / "bin" / "steady";
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    // By the scope's record, and in a project, where the program's file is found anew at each start.
    for (const auto& cwd : {home.root(), project}) {
        const auto out = home.root() / "foreground.txt";
        std::error_code ec;
        fs::remove(out, ec);
        tk::RunOptions o{.argv = {luban::platform::get_executable_path().string()}, .env = home.env(), .cwd = cwd, .timeout = 110s, .pty = true};
        o.env["XTEST_FOREGROUND_PROBE"] = out.string();
        o.env["XTEST_FOREGROUND_RUN"] = std::format("'{}' > /dev/null 2>&1", shim.string());
        const auto r = tk::run(o);
        expect(eq(r.exit_code, 0)) << r.transcript();
        expect(fatal(static_cast<bool>(fs::exists(out)))) << r.transcript();
        expect(eq(tk::read_file(out), std::format("held true well {} others 0 held true\n", kStarts))) << cwd.string() << "\n" << r.transcript();
    }
}};

// The same where nothing but the probe's own result can be written (#817): the image could not leave its request in the
// home, and started each program itself, in a group of its own that took the foreground.
E2E ShimForeground__AReadOnlyHomeKeepsIt{"ShimForeground.AReadOnlyHomeKeepsIt", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-READ-ONLY-HOME"}, only{mcpplibs::mtest::platform::linux}, cap::pty, cap::xlings_bin, [] {
    const auto bwrap = hc::bwrap_here();
    if (bwrap.empty()) skip("no bwrap that can make a root here");
    auto home = hc::seeded("shim-foreground-read-only", {{"steady", hc::recipe({.name = "steady"})}});
    const auto installed = home.xlings({"install", "steady", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = home.dir() / "subos" / "default" / "bin" / "steady";
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    const auto written = home.root() / "written";
    fs::create_directories(written);
    for (const auto& cwd : {home.root(), project}) {
        const auto out = written / "foreground.txt";
        std::error_code ec;
        fs::remove(out, ec);
        tk::RunOptions o{.argv = hc::read_only_root(bwrap, written), .env = home.env(), .cwd = cwd, .timeout = 110s, .pty = true};
        o.argv.push_back(luban::platform::get_executable_path().string());
        o.env["XTEST_FOREGROUND_PROBE"] = out.string();
        o.env["XTEST_FOREGROUND_RUN"] = std::format("'{}' > /dev/null 2>&1", shim.string());
        const auto r = tk::run(o);
        expect(eq(r.exit_code, 0)) << r.transcript();
        expect(fatal(static_cast<bool>(fs::exists(out)))) << r.transcript();
        expect(eq(tk::read_file(out), std::format("held true well {} others 0 held true\n", kStarts))) << cwd.string() << "\n" << r.transcript();
    }
}};
