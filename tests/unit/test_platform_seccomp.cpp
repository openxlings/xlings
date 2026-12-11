// The terminal-injection filter (C11): its shape, and -- on a host that can
// install a seccomp filter -- what it does to a process that carries it.


import std;
import xlings.platform;

import xlings.test.support.sys;
import mcpplibs.mwrap.libc;
import mcpplibs.os;
import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace px = xlings::test::sys::posix;
namespace lx = xlings::test::sys::linux;
namespace libc = mcpplibs::mwrap::libc::macros;
namespace cap = xlings::test::cap;

// Linux only: the filter is a Linux mechanism, and elsewhere there is none; it is written for
// x86_64 and aarch64.
constexpr bool kFiltered = os::is_linux && (os::ARCH == os::architecture::x86_64 || os::ARCH == os::architecture::aarch64);

UTest SubosSeccomp__TheProgramIsNonEmptyOnSupportedArchitectures{"SubosSeccomp.TheProgramIsNonEmptyOnSupportedArchitectures", [] {
    auto p = xlings::platform::seccomp::block_terminal_injection();
    if constexpr (kFiltered) {
        expect(fatal(!static_cast<bool>(p.empty())));
        expect(eq(p.size() % 8, 0u));
        expect(lt(xlings::platform::seccomp::instruction_count(p), 64u));
    } else {
        expect(static_cast<bool>(p.empty()));
    }
}};

UTest SubosSeccomp__AProcessCarryingTheFilterCannotInjectIntoATerminal{"SubosSeccomp.AProcessCarryingTheFilterCannotInjectIntoATerminal", only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!kFiltered) {
        skip("the filter is written for x86_64 and aarch64");
    } else {
        // In a child: install the filter, then try TIOCSTI (and the 64-bit
        // spelling with a high bit set) on stdin, and an unrelated ioctl.
        const auto program = xlings::platform::seccomp::block_terminal_injection();
        const int pid = px::fork();
        expect(fatal(ge(pid, 0)));
        if (pid == 0) {
            if (const int installed = lx::install_seccomp_filter(program); installed != 0) px::exit_now(installed);
            libc::errno() = 0;
            const int r1 = lx::inject_into_terminal(0, 'x');
            const int e1 = libc::errno();
            libc::errno() = 0;
            const int r2 = lx::inject_into_terminal_wide(0, 'x');
            const int e2 = libc::errno();
            libc::errno() = 0;
            lx::ask_window_size(0);   // allowed (may fail with ENOTTY, never EPERM)
            const int e3 = libc::errno();
            if (r1 != -1 || e1 != px::eperm) px::exit_now(20);
            if (r2 != -1 || e2 != px::eperm) px::exit_now(21);
            if (e3 == px::eperm) px::exit_now(22);
            px::exit_now(0);
        }
        int status = 0;
        px::waitpid(pid, &status, 0);
        expect(fatal(static_cast<bool>(px::exited(status))));
        expect(eq(px::exit_status(status), 0)) << "10/11: could not install; 20: TIOCSTI allowed; "
                                             "21: high-bit spelling allowed; 22: other ioctl blocked";
    }
}};

UTest SubosSeccomp__ExecRemainsBlockedUntilTheSupervisorAllowsOrDeniesIt{"SubosSeccomp.ExecRemainsBlockedUntilTheSupervisorAllowsOrDeniesIt", only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!kFiltered) {
        skip("the filter is written for x86_64 and aarch64");
    } else {
        for (bool allow : {false, true}) {
            auto ctl = xlings::platform::unix_pair();
            expect(fatal(static_cast<bool>(ctl)));
            const int pid = px::fork();
            expect(fatal(ge(pid, 0)));
            if (pid == 0) {
                px::close((*ctl)[0]);
                const int listener = xlings::platform::seccomp::exec_listener();
                const int fds[] = {listener};
                (void)xlings::platform::send_message((*ctl)[1], "listener",
                    listener >= 0 ? std::span<const int>(fds) : std::span<const int>{});
                if (listener < 0) px::exit_now(77);
                px::close(listener);
                px::close((*ctl)[1]);
                px::exec("/bin/true", {"true"});
                px::exit_now(!allow && libc::errno() == px::eacces ? 0 : 91);
            }
            struct Cleanup {
                int pid;
                int socket;
                int listener = -1;
                ~Cleanup() {
                    if (pid > 0) {
                        px::kill(pid, px::sigkill);
                        (void)px::waitpid(pid, nullptr, 0);
                    }
                    px::close(socket);
                    if (listener >= 0) px::close(listener);
                }
            } cleanup{pid, (*ctl)[0]};
            px::close((*ctl)[1]);
            xlings::platform::PollFd ready{cleanup.socket};
            expect(fatal(gt(xlings::platform::poll_fds(std::span(&ready, 1), 2000), 0)));
            auto msg = xlings::platform::receive_message(cleanup.socket);
            expect(fatal(static_cast<bool>(msg)));
            if (msg->fds.empty()) skip((std::ostringstream{} << "kernel cannot install an exec notification filter").str());
            cleanup.listener = msg->fds.front();
            xlings::platform::PollFd notification{cleanup.listener};
            expect(fatal(gt(xlings::platform::poll_fds(std::span(&notification, 1), 2000), 0)));
            auto ex = xlings::platform::seccomp::next_exec(cleanup.listener);
            expect(fatal(static_cast<bool>(ex)));
            expect(eq(ex->path, "/bin/true"));
            int status = 0;
            expect(fatal(eq(px::waitpid(pid, &status, px::wnohang), 0))) << "exec was released before its audit";
            expect(fatal(static_cast<bool>(xlings::platform::seccomp::complete_exec(cleanup.listener, ex->id, allow))));
            expect(fatal(eq(px::waitpid(pid, &status, 0), pid)));
            cleanup.pid = -1;
            expect(fatal(static_cast<bool>(px::exited(status))));
            expect(eq(px::exit_status(status), 0)) << "allow=" << allow;
        }
    }
}};
UTest SubosSeccomp__OneListenerBlocksBothExecAndDatagramsUntilTheirAuditCompletes{"SubosSeccomp.OneListenerBlocksBothExecAndDatagramsUntilTheirAuditCompletes", only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!kFiltered) {
        skip("the filter is written for x86_64 and aarch64");
    } else {
        for (bool allowExec : {false, true}) {
            auto control = xlings::platform::unix_pair();
            expect(fatal(static_cast<bool>(control)));
            const int pid = px::fork();
            expect(fatal(ge(pid, 0)));
            if (pid == 0) {
                px::close((*control)[0]);
                std::promise<int> prepared;
                auto ready = prepared.get_future();
                std::jthread helper([&] {
                    const int listener = ready.get();
                    const std::array descriptors{listener};
                    (void)xlings::platform::send_message((*control)[1], "listener",
                        listener >= 0 ? std::span<const int>(descriptors) : std::span<const int>{});
                    if (listener >= 0) px::close(listener);
                });
                const int listener = xlings::platform::net_notify::listener({.network = true, .exec = true});
                prepared.set_value(listener);
                helper.join();
                px::close((*control)[1]);
                if (listener < 0) px::exit_now(77);
                const int socket = px::socket(px::af_inet, px::sock_dgram, 0);
                const char payload = 'x';
                if (px::send_to_loopback(socket, &payload, 1, 9) != -1 || libc::errno() != px::eacces) px::exit_now(90);
                px::close(socket);
                px::exec("/bin/true", {"true"});
                px::exit_now(!allowExec && libc::errno() == px::eacces ? 0 : 91);
            }
            struct Cleanup {
                int pid, channel;
                int listener{-1};
                ~Cleanup() {
                    if (pid > 0) { px::kill(pid, px::sigkill); (void)px::waitpid(pid, nullptr, 0); }
                    px::close(channel);
                    if (listener >= 0) px::close(listener);
                }
            } cleanup{pid, (*control)[0]};
            px::close((*control)[1]);
            xlings::platform::PollFd ready{cleanup.channel};
            expect(fatal(gt(xlings::platform::poll_fds(std::span(&ready, 1), 2000), 0)));
            const auto handoff = xlings::platform::receive_message(cleanup.channel);
            expect(fatal(static_cast<bool>(handoff)));
            expect(fatal(eq(handoff->fds.size(), 1u))) << "one combined listener must be installed, with no EBUSY fallback";
            cleanup.listener = handoff->fds.front();
            for (const auto expected : {xlings::platform::net_notify::Kind::Network, xlings::platform::net_notify::Kind::Exec}) {
                xlings::platform::PollFd pending{cleanup.listener};
                expect(fatal(gt(xlings::platform::poll_fds(std::span(&pending, 1), 2000), 0)));
                const auto notification = xlings::platform::net_notify::next(cleanup.listener);
                expect(fatal(static_cast<bool>(notification)));
                expect(eq(notification->kind, expected));
                int status{};
                expect(fatal(eq(px::waitpid(pid, &status, px::wnohang), 0))) << "the call ran before its audit acknowledgement";
                if (expected == xlings::platform::net_notify::Kind::Network) {
                    expect(eq(notification->syscall, "sendto"));
                    expect(eq(notification->address, "127.0.0.1"));
                    expect(eq(notification->port, 9u));
                    expect(static_cast<bool>(notification->address_readable));
                } else expect(eq(notification->execPath, "/bin/true"));
                expect(fatal(static_cast<bool>(xlings::platform::net_notify::complete(cleanup.listener, notification->id,
                    expected == xlings::platform::net_notify::Kind::Exec && allowExec))));
            }
            int status{};
            expect(fatal(eq(px::waitpid(pid, &status, 0), pid)));
            cleanup.pid = -1;
            expect(fatal(static_cast<bool>(px::exited(status))));
            expect(eq(px::exit_status(status), 0));
        }
    }
}};
