import xlings.test.support;
import std;
import xlings.platform;
import xlings.subos.session;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace session = xlings::subos::session;
using Json = nlohmann::json;

namespace {

struct Init {
    int fd { -1 };
    int pid { -1 };

    explicit Init(std::vector<std::string> args = {}) {
        const auto pair = xlings::platform::unix_pair();
        if (!pair) throw std::runtime_error("cannot create the session control socket");
        pid = xlings::platform::fork_process();
        if (pid == 0) {
            xlings::platform::close_fd((*pair)[0]);
            xlings::platform::reset_signals();
            for (const auto* name : {"XLINGS_SESSION_ROOT_VIEW", "XLINGS_SESSION_LANDLOCK_RW",
                                     "XLINGS_SESSION_NET_TRACE", "XLINGS_SESSION_TRACE"})
                xlings::platform::unset_env_variable(name);
            xlings::platform::set_env_variable(std::string(session::kControlFdEnv), std::to_string((*pair)[1]));
            xlings::platform::set_env_variable(std::string(session::kTtlEnv), "0");
            xlings::platform::exit_now(session::session_init(args));
        }
        xlings::platform::close_fd((*pair)[1]);
        if (pid < 0) {
            xlings::platform::close_fd((*pair)[0]);
            throw std::runtime_error("cannot start session-init");
        }
        fd = (*pair)[0];
    }

    ~Init() {
        xlings::platform::close_fd(fd);
        if (pid > 0) {
            xlings::platform::send_signal(pid, xlings::platform::sig::kill);
            (void)xlings::platform::wait_process(pid, true);
        }
    }

    std::optional<Json> reply(int timeoutMs) const {
        xlings::platform::PollFd watched{fd};
        if (xlings::platform::poll_fds(std::span(&watched, 1), timeoutMs) <= 0) return std::nullopt;
        auto message = xlings::platform::receive_message(fd);
        if (!message) return std::nullopt;
        xlings::platform::close_fds(message->fds);
        return Json::parse(message->data);
    }

    bool exec(int id, std::vector<std::string> argv) const {
        const int null = xlings::platform::open_null();
        const int stdio[]{null, null, null};
        const bool sent = xlings::platform::send_message(fd,
            Json{{"op", "exec"}, {"id", id}, {"argv", argv}, {"cwd", "/"}}.dump(), stdio);
        xlings::platform::close_fd(null);
        return sent;
    }
};

}  // namespace

Suite SessionMessages__PacketSizingPreservesBoundariesAndDescriptorsAndRejectsTruncation{"SessionMessages.PacketSizingPreservesBoundariesAndDescriptorsAndRejectsTruncation", tag{"area:subos"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Linux sequenced packet sockets").str());
    const auto sockets = xlings::platform::unix_pair();
    const auto pipe = xlings::platform::make_pipe();
    expect(fatal(static_cast<bool>(sockets)));
    expect(fatal(static_cast<bool>(pipe)));
    struct Close {
        std::vector<int> fds;
        ~Close() { xlings::platform::close_fds(fds); }
    } channels{{(*sockets)[0], (*sockets)[1], (*pipe)[0], (*pipe)[1]}};
    expect(fatal(static_cast<bool>(xlings::platform::write_fd((*pipe)[1], "marker"))));
    const int descriptor[]{(*pipe)[0]};
    expect(fatal(static_cast<bool>(xlings::platform::send_message((*sockets)[0], "small", descriptor))));
    const std::string large(64 * 1024, 'x');
    expect(fatal(static_cast<bool>(xlings::platform::send_message((*sockets)[0], large))));
    auto first = xlings::platform::receive_message((*sockets)[1]);
    expect(fatal(static_cast<bool>(first)));
    expect(eq(first->data, "small"));
    expect(fatal(eq(first->fds.size(), 1)));
    Close received{first->fds};
    char marker[6];
    expect(fatal(static_cast<bool>(xlings::platform::read_exact(first->fds[0], marker, sizeof(marker)))));
    expect(eq(std::string(marker, sizeof(marker)), "marker"));
    const auto second = xlings::platform::receive_message((*sockets)[1]);
    expect(fatal(static_cast<bool>(second)));
    expect(eq(second->data, large));
    const auto fdCount = [] {
        std::size_t count{};
        for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) ++count;
        return count;
    };
    const auto before = fdCount();
    for (int i = 0; i != 16; ++i) {
        expect(fatal(static_cast<bool>(xlings::platform::send_message((*sockets)[0], "too large", descriptor))));
        expect(!static_cast<bool>(xlings::platform::receive_message((*sockets)[1], 4)));
    }
    const std::vector<int> tooMany(9, (*pipe)[0]);
    expect(fatal(static_cast<bool>(xlings::platform::send_message((*sockets)[0], "fds", tooMany))));
    expect(!static_cast<bool>(xlings::platform::receive_message((*sockets)[1])));
    expect(eq(fdCount(), before));
    expect(fatal(static_cast<bool>(xlings::platform::send_message((*sockets)[0], "last"))));
    const auto last = xlings::platform::receive_message((*sockets)[1]);
    expect(fatal(static_cast<bool>(last)));
    expect(eq(last->data, "last"));
}};

// Timed from the child's exit (its zombie), not from the start: woken well
// before init's 200 ms tick however slowly init and the shell started (ASan,
// a loaded runner). Run alone, on a machine not busy with other tests (`cpu`).
Suite SessionWakeup__AColdChildExitsWithoutWaitingForTheControlPollTick{"SessionWakeup.AColdChildExitsWithoutWaitingForTheControlPollTick", tag{"area:subos"}, clause{"SES-SUPERVISOR"}, only{mcpplibs::mtest::platform::linux}, resource{"serial:cpu"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "session-init is implemented on Linux").str());
    Init init{{"--", "/bin/sh", "-c", "/bin/sleep 0.025; exit 7"}};
    // A /proc file of a process reaped between its open and its read is
    // gone, as one that no longer opens: libstdc++ throws on the read's ESRCH
    // ("basic_filebuf::underflow error reading the file: No such process").
    const auto read = [](const std::string& path) {
        try {
            std::ifstream in(path);
            return std::string(std::istreambuf_iterator<char>(in), {});
        } catch (const std::exception&) {
            return std::string{};
        }
    };
    const auto children = std::format("/proc/{0}/task/{0}/children", init.pid);
    int child = 0;
    for (int i = 0; i != 5000 && child == 0; ++i) {
        std::istringstream(read(children)) >> child;
        if (child == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(fatal(gt(child, 0))) << "session-init started no child";
    // Its exit: a zombie until init reaps it, or already gone.
    const auto stat = std::format("/proc/{}/stat", child);
    for (int i = 0; i != 5000; ++i) {
        const auto text = read(stat);
        const auto close = text.rfind(')');
        if (text.empty() || (close != std::string::npos && close + 2 < text.size() && text[close + 2] == 'Z')) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    xlings::platform::PollFd watched{init.fd};
    // Keep the control peer open without sending traffic. The child's exit
    // must wake init instead of waiting its 200 ms tick.
    expect(fatal(gt(xlings::platform::poll_fds(std::span(&watched, 1), 100), 0)));
    expect(static_cast<bool>(watched.closed));
    const auto status = xlings::platform::wait_process(init.pid, true);
    init.pid = -1;
    expect(fatal(static_cast<bool>(status)));
    expect(eq(xlings::platform::exit_code(*status), 7));
}};

Suite SessionWakeup__JoinedChildrenReportCompletionSignalsAndExecFailureImmediately{"SessionWakeup.JoinedChildrenReportCompletionSignalsAndExecFailureImmediately", tag{"area:subos"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "session-init is implemented on Linux").str());
    Init init;
    expect(fatal(static_cast<bool>(init.exec(1, {"/bin/sh", "-c", "/bin/sleep 0.025; exit 9"}))));
    const auto started = init.reply(2000);
    expect(fatal(static_cast<bool>(started)));
    expect(eq((*started)["id"], 1));
    expect(eq((*started)["started"], true));
    const auto done = init.reply(150);
    expect(fatal(static_cast<bool>(done))) << "the child finished without control traffic; SIGCHLD must wake init";
    expect(eq((*done)["id"], 1));
    expect(eq((*done)["exit"], 9));

    expect(fatal(static_cast<bool>(init.exec(2, {"/bin/sh", "-c", "kill -TERM $$"}))));
    expect(fatal(static_cast<bool>(init.reply(2000))));
    const auto signaled = init.reply(150);
    expect(fatal(static_cast<bool>(signaled)));
    expect(eq((*signaled)["id"], 2));
    expect(eq((*signaled)["signal"], xlings::platform::sig::terminate));

    expect(fatal(static_cast<bool>(init.exec(3, {"/xlings-wakeup-test/no-such-program"}))));
    const auto failure = init.reply(2000);
    expect(fatal(static_cast<bool>(failure)));
    expect(eq((*failure)["id"], 3));
    expect(static_cast<bool>(failure->contains("error")));
    expect(!static_cast<bool>(failure->contains("started")));
}};

// A joined command's SHELL is the one the joiner names now (design
// 2026-10-18 §11, E3): not the session's (the shell it started with), and
// not the host's, which the policy may let through but is not the root's.
Suite SessionJoin__AJoinedCommandsShellIsTheOneNamedNow{"SessionJoin.AJoinedCommandsShellIsTheOneNamedNow", tag{"area:subos"}, clause{"SES-JOIN"}, clause{"LUBAN-SHELL"}, [] {
    const std::map<std::string, std::string> session_env{{"SHELL", "/bin/sh"}, {"HOME", "/root"}};
    const std::vector<std::string> pass{"SHELL", "TERM", "LC_*"};
    const Json request{{"env", {{"SHELL", "/usr/bin/zsh"}, {"TERM", "xterm"}, {"LC_ALL", "C"}, {"SECRET", "x"}}},
                       {"shell", "/usr/bin/fish"}};
    const auto env = session::joined_env(session_env, request, pass);
    expect(eq(env.at("SHELL"), "/usr/bin/fish"));
    expect(eq(env.at("TERM"), "xterm"));
    expect(eq(env.at("LC_ALL"), "C"));
    expect(!static_cast<bool>(env.contains("SECRET"))) << "what the policy does not let in";
    expect(eq(env.at("HOME"), "/root"));
    // A request that names none (an older client): the policy's answer.
    expect(eq(session::joined_env(session_env, Json{{"env", {{"SHELL", "/usr/bin/zsh"}}}}, pass).at("SHELL"), "/usr/bin/zsh"));
    expect(eq(session::joined_env(session_env, Json::object(), pass).at("SHELL"), "/bin/sh"));
}};
