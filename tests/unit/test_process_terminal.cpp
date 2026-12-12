// A child run with a deadline gets its own process group. When the caller
// holds the terminal, the child's group must hold it too while it runs:
// otherwise the kernel stops the child (SIGTTOU) the moment it touches the
// terminal, and only the deadline ends it. `subos new --from subos:luban-core`
// hung that way -- the declared-packages install probes the terminal.


import std;
import xlings.test.support;
import xlings.platform;
import xlings.platform.stream;

import xlings.test.support.sys;
import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace px = xlings::test::sys::posix;
namespace cap = xlings::test::cap;
UTest ProcessTerminal__AChildInItsOwnGroupMayUseTheTerminalAndTheTerminalComesBack{"ProcessTerminal.AChildInItsOwnGroupMayUseTheTerminalAndTheTerminalComesBack", tag{"area:platform"}, clause{"PROCESS-TERMINAL-JOB"}, except{mcpplibs::mtest::platform::windows}, [] {
    const int master = px::posix_openpt(px::o_rdwr | px::o_noctty);
    expect(fatal(ge(master, 0)));
    expect(fatal(eq(px::grantpt(master), 0)));
    expect(fatal(eq(px::unlockpt(master), 0)));
    const std::string slave = px::ptsname(master);

    const int pid = px::fork();
    expect(fatal(ge(pid, 0)));
    if (pid == 0) {
        // A session whose controlling terminal is the pty, in its foreground:
        // a user at a shell prompt.
        px::setsid();
        const int fd = px::open(slave.c_str(), px::o_rdwr);
        if (fd < 0 || px::make_controlling_terminal(fd) != 0) px::exit_now(90);
        px::dup2(fd, 0); px::dup2(fd, 1); px::dup2(fd, 2);
        const int rc = xlings::platform::run_argv_with_timeout(
            {"/bin/sh", "-c", "stty -echo && stty echo && exit 7"}, std::chrono::seconds(5));
        const bool back = px::tcgetpgrp(0) == px::getpgrp();
        if (rc != 7 || !back) px::exit_now(back ? 100 + (rc & 0x3f) : 99);
        // Without a deadline too: run_argv starts a job as a shell does (D36), so a key that
        // interrupts reaches the program and not the caller.
        const int plain = xlings::platform::run_argv({"/bin/sh", "-c", "stty -echo && stty echo && exit 7"});
        const bool again = px::tcgetpgrp(0) == px::getpgrp();
        px::exit_now(plain == 7 && again ? 0 : (again ? 100 + (plain & 0x3f) : 98));
    }
    px::close(px::open(slave.c_str(), px::o_rdwr | px::o_noctty));   // keep the pty from hanging up early
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    int status = 0;
    px::fcntl(master, px::f_setfl, px::fcntl(master, px::f_getfl) | px::o_nonblock);
    while (px::waitpid(pid, &status, px::wnohang) == 0) {
        char drain[256];
        while (px::read(master, drain, sizeof drain) > 0) {}
        if (std::chrono::steady_clock::now() > deadline) {
            px::kill(pid, px::sigkill);
            px::waitpid(pid, &status, 0);
            fail((std::ostringstream{} << "the run did not end").str());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    px::close(master);
    expect(fatal(static_cast<bool>(px::exited(status))));
    expect(eq(px::exit_status(status), 0))
        << "99/98: the terminal did not come back (with/without a deadline); 100+N: the child exited N (124: stopped until the deadline)";
}};

namespace {
// Runs `body` in a child whose controlling terminal is a fresh pty, in its
// foreground -- a person at a shell prompt -- and returns its wait status.
int at_a_terminal(const std::function<int()>& body) {
    const int master = px::posix_openpt(px::o_rdwr | px::o_noctty);
    if (master < 0 || px::grantpt(master) != 0 || px::unlockpt(master) != 0) return -1;
    const std::string slave = px::ptsname(master);
    const int pid = px::fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        px::setsid();
        const int fd = px::open(slave.c_str(), px::o_rdwr);
        if (fd < 0 || px::make_controlling_terminal(fd) != 0) px::exit_now(90);
        px::dup2(fd, 0); px::dup2(fd, 1); px::dup2(fd, 2);
        // What sudo reads a password from: here it can be opened.
        if (std::system("exec 3</dev/tty") != 0) px::exit_now(91);
        px::exit_now(body());
    }
    px::close(px::open(slave.c_str(), px::o_rdwr | px::o_noctty));   // keep the pty from hanging up early
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    int status = 0;
    px::fcntl(master, px::f_setfl, px::fcntl(master, px::f_getfl) | px::o_nonblock);
    while (px::waitpid(pid, &status, px::wnohang) == 0) {
        char drain[256];
        while (px::read(master, drain, sizeof drain) > 0) {}
        if (std::chrono::steady_clock::now() > deadline) {
            px::kill(pid, px::sigkill);
            px::waitpid(pid, &status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    px::close(master);
    return status;
}

// Exits 10 when it could open the terminal, 11 when its input is one.
constexpr const char* kAsksNobody =
    "if (exec 3</dev/tty) 2>/dev/null; then exit 10; fi; if [ -t 0 ]; then exit 11; fi; exit 0";
constexpr const char* kWhy =
    "90/91: the test's terminal is not a controlling one; 10: the child could open /dev/tty; 11: its input is a terminal";
}  // namespace

// `self doctor --fix` repairs another SubOS through a child. A recipe in it
// that runs `sudo` itself asked for a password on a terminal the child could
// not read from (`timeout` had put it in a background group), and Ctrl-C did
// nothing: the person was stuck for the child's whole half-hour bound.
UTest ProcessTerminal__AnUnattendedChildHasNoTerminalToAskOn{"ProcessTerminal.AnUnattendedChildHasNoTerminalToAskOn", tag{"area:self"}, clause{"ELEVATION-NOBODY-TO-ASK"}, except{mcpplibs::mtest::platform::windows}, [] {
    const int status = at_a_terminal([] { return xlings::platform::run_shell_unattended(kAsksNobody); });
    expect(fatal(static_cast<bool>(px::exited(status)))) << status;
    expect(eq(px::exit_status(status), 0)) << kWhy;
}};

// The same for a child whose output is read, not shown (the luban service's
// JSON calls, the Luban OS window's jobs): nobody sees a prompt it prints.
UTest ProcessTerminal__AStreamedChildHasNoTerminalToAskOn{"ProcessTerminal.AStreamedChildHasNoTerminalToAskOn", tag{"area:self"}, clause{"ELEVATION-NOBODY-TO-ASK"}, except{mcpplibs::mtest::platform::windows}, [] {
    const int status = at_a_terminal([] {
        return xlings::platform::stream::run({"/bin/sh", "-c", kAsksNobody},
                                             [](std::string_view, std::string_view) {});
    });
    expect(fatal(static_cast<bool>(px::exited(status)))) << status;
    expect(eq(px::exit_status(status), 0)) << kWhy;
}};

namespace {

// This program again as the child `name' (given `path'), started as its own image so that it takes
// its stop word over itself; its identifier, to send the request to.
int start_copy(std::string_view name, const std::filesystem::path& path) {
    const auto command = child_command(name, std::vector<std::string>{path.string()});
    const int pid = px::fork();
    if (pid == 0) {
        (void)px::exec(command.front(), command);
        px::exit_now(127);
    }
    expect(fatal(ge(pid, 0)));
    return pid;
}

}  // namespace

// A program that took its stop word over (D36): the request ends the child's unit, the run answers
// 130, and the program then ends as the request would have ended it.
child process_terminal_request_child{"process-terminal-request", [](std::vector<std::string> args) {
    xlings::platform::take_over_stop(std::nullopt);
    const int rc = xlings::platform::run_shell_unattended(
        std::format("echo $$ > '{}'; exec sleep 60", args.at(0)));
    if (rc != 130) return 80;
    xlings::platform::end_as_requested();
    return 0;   // not reached: the request ends the program
}};

// A program that took its stop word over with a grace and never finishes in order.
child process_terminal_grace_child{"process-terminal-grace", [](std::vector<std::string> args) {
    xlings::platform::take_over_stop(std::chrono::milliseconds(300));
    std::ofstream(args.at(0)) << "armed";
    std::this_thread::sleep_for(std::chrono::seconds(30));
    return 0;
}};

UTest ProcessTerminal__ARequestToEndEndsAnUnattendedChildAndThenTheCaller{"ProcessTerminal.ARequestToEndEndsAnUnattendedChildAndThenTheCaller", tag{"area:self"}, clause{"ELEVATION-NOBODY-TO-ASK"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = xlings::test::Home::isolated("unattended-ctrl-c");
    const auto started = home.dir() / "started";
    // The program is a fresh copy of this one (the child below), not a fork: a forked process keeps
    // the state of a stop word this one may already watch, without the thread that watches it. The
    // request is SIGTERM, one of the three the stop word takes (Ctrl-C, SIGTERM, the terminal
    // closing): a CI runner starts its steps with Ctrl-C ignored, and a request the starter ignored
    // stays so (openkal's take-over rule).
    const int pid = start_copy("process-terminal-request", started);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!std::filesystem::exists(started) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto pressed = std::chrono::steady_clock::now();
    px::kill(pid, px::sigterm);
    int status = 0;
    while (px::waitpid(pid, &status, px::wnohang) == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            px::kill(pid, px::sigkill);
            px::waitpid(pid, &status, 0);
            fail((std::ostringstream{} << "the request did not end the run").str());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    expect(lt(std::chrono::steady_clock::now() - pressed, std::chrono::seconds(5)));
    expect(fatal(static_cast<bool>(px::signaled(status)))) << "the caller must end as the request ends it";
    expect(eq(px::term_signal(status), px::sigterm));
}};

// A program that took its stop word over with a grace and does not finish within it is ended as
// the request would have ended it (D36): a request (SIGTERM, as above) at a command that does not
// reach a safe point.
UTest ProcessTerminal__AProgramThatDoesNotFinishIsEndedAfterItsGrace{"ProcessTerminal.AProgramThatDoesNotFinishIsEndedAfterItsGrace", tag{"area:platform"}, clause{"PROCESS-STOP-WORD"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = xlings::test::Home::isolated("stop-grace");
    const auto armed = home.dir() / "armed";
    const int pid = start_copy("process-terminal-grace", armed);   // a fresh copy, as above
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!std::filesystem::exists(armed) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto pressed = std::chrono::steady_clock::now();
    px::kill(pid, px::sigterm);
    int status = 0;
    while (px::waitpid(pid, &status, px::wnohang) == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            px::kill(pid, px::sigkill);
            px::waitpid(pid, &status, 0);
            fail((std::ostringstream{} << "the request did not end the program").str());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const auto took = std::chrono::steady_clock::now() - pressed;
    expect(ge(took, std::chrono::milliseconds(250))) << "it was given its grace";
    expect(lt(took, std::chrono::seconds(5))) << "and ended after it";
    expect(fatal(static_cast<bool>(px::signaled(status)))) << "as the request ends a program";
    expect(eq(px::term_signal(status), px::sigterm));
}};

UTest ProcessTerminal__AnUnattendedChildPastItsLimitIsEndedWhole{"ProcessTerminal.AnUnattendedChildPastItsLimitIsEndedWhole", tag{"area:self"}, clause{"ELEVATION-NOBODY-TO-ASK"}, except{mcpplibs::mtest::platform::windows}, [] {
    const auto started = std::chrono::steady_clock::now();
    const int rc = xlings::platform::run_shell_unattended("sleep 60 & sleep 60",
                                                          std::chrono::milliseconds(200));
    expect(eq(rc, 124));
    expect(lt(std::chrono::steady_clock::now() - started, std::chrono::seconds(5)));
}};

UTest ProcessTerminal__AnUnattendedChildDiesWithItsCaller{"ProcessTerminal.AnUnattendedChildDiesWithItsCaller", tag{"area:self"}, clause{"ELEVATION-NOBODY-TO-ASK"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = xlings::test::Home::isolated("unattended-orphan");
    const auto started = home.dir() / "started";
    const int caller = px::fork();
    expect(fatal(ge(caller, 0)));
    if (caller == 0) {
        (void)xlings::platform::run_shell_unattended(
            std::format("echo $$ > '{}'; exec sleep 60", started.string()));
        px::exit_now(0);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    std::string pid_text;
    while (pid_text.empty() && std::chrono::steady_clock::now() < deadline) {
        std::ifstream(started) >> pid_text;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    expect(fatal(!static_cast<bool>(pid_text.empty())));
    px::kill(caller, px::sigkill);   // no handler runs: only the kernel can end the child now
    px::waitpid(caller, nullptr, 0);
    const auto stat = std::filesystem::path("/proc") / pid_text / "stat";
    bool gone = false;
    while (!gone && std::chrono::steady_clock::now() < deadline) {
        std::string line;
        std::getline(std::ifstream(stat), line);
        const auto close = line.rfind(')');
        gone = line.empty() || (close != std::string::npos && line.size() > close + 2 && line[close + 2] == 'Z');
        if (!gone) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    expect(static_cast<bool>(gone)) << "the child outlived its caller";
}};

UTest ProcessTerminal__AJoinedCommandsTerminalFollowsTheCallersWindowSize{"ProcessTerminal.AJoinedCommandsTerminalFollowsTheCallersWindowSize", tag{"area:subos"}, clause{"SES-JOIN-TERMINAL"}, except{mcpplibs::mtest::platform::windows}, [] {
    // The caller's terminal (its master stands for the terminal emulator) and
    // the joined command's, made by session-init; the relay between them.
    auto open_pair = [](int& master, int& slave) {
        master = px::posix_openpt(px::o_rdwr | px::o_noctty);
        expect(fatal(ge(master, 0)));
        expect(fatal(eq(px::grantpt(master), 0)));
        expect(fatal(eq(px::unlockpt(master), 0)));
        slave = px::open(px::ptsname(master).c_str(), px::o_rdwr | px::o_noctty);
        expect(fatal(ge(slave, 0)));
    };
    int caller_master = -1, caller = -1;
    open_pair(caller_master, caller);
    expect(fatal(eq(px::set_window_size(caller_master, 24, 80), 0)));
    auto command = xlings::platform::open_pty(caller);
    expect(fatal(static_cast<bool>(command)));
    std::thread relay([m = (*command)[0], caller] { xlings::platform::relay_terminal(m, caller, caller); });
    auto size_of = [](int fd) { return px::window_size(fd).value_or(std::pair<unsigned short, unsigned short>{}); };
    expect(eq(size_of((*command)[1]), (std::pair<unsigned short, unsigned short>{24, 80}))) << "made at the caller's size";
    // The person resizes the window: the command's terminal follows, soon.
    expect(fatal(eq(px::set_window_size(caller_master, 50, 200), 0)));
    bool followed = false;
    for (int i = 0; i < 50 && !followed; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        followed = size_of((*command)[1]) == std::pair<unsigned short, unsigned short>{50, 200};
    }
    expect(static_cast<bool>(followed)) << "the joined command's terminal did not follow the resize within 500 ms";
    px::close((*command)[1]);   // the command ends: the relay ends
    relay.join();
    px::close((*command)[0]);
    px::close(caller);
    px::close(caller_master);
}};

// No limit is no deadline (J69): milliseconds::max() in the clock's
// nanoseconds overflowed into the past, and the child was ended at once with
// 124 -- the way a session in a private domain (subos use, a desktop) runs.
UTest ProcessTerminal__AChildWithoutALimitRunsToItsEnd{"ProcessTerminal.AChildWithoutALimitRunsToItsEnd", tag{"area:subos"}, clause{"SUBOS-DOMAIN-SESSION-UNLIMITED"}, except{mcpplibs::mtest::platform::windows}, [] {
    expect(eq(xlings::platform::run_argv_with_timeout({"/bin/sh", "-c", "sleep 1; exit 3"}, std::chrono::milliseconds::max()), 3));
    expect(eq(xlings::platform::run_argv_with_timeout({"/bin/sh", "-c", "sleep 5"}, std::chrono::milliseconds(300)), 124));
}};

// A working directory removed under the caller (a hook's directory, gone by the
// time a root's library cache is made) is no reason to refuse the start: the
// child runs in the system's root, and its program is found (it read as 127).
UTest ProcessTerminal__AChildStartsWhereTheCallersDirectoryIsGone{"ProcessTerminal.AChildStartsWhereTheCallersDirectoryIsGone", tag{"area:platform"}, clause{"PROCESS-RUN-REMOVED-CWD"}, except{mcpplibs::mtest::platform::windows}, [] {
    const auto before = std::filesystem::current_path();
    const auto gone = std::filesystem::temp_directory_path() / std::format("xlings-gone-{:x}", std::random_device{}());
    std::filesystem::create_directories(gone);
    std::filesystem::current_path(gone);
    std::filesystem::remove(gone);
    const int rc = xlings::platform::run_argv_with_timeout({"/bin/sh", "-c", "test \"$(pwd -P)\" = / && exit 3"},
                                                           std::chrono::minutes(1));
    std::filesystem::current_path(before);
    expect(eq(rc, 3)) << "the child started, in /";
}};
