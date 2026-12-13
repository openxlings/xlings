import xlings.test.support;
import std;
import luban.platform;
import luban.subos.session;
import luban.subos.session.wire;
import luban.subos.policy;
import nlohmann.json;
import luban.subos.confine;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace session = luban::subos::session;
using Json = nlohmann::json;

namespace {

namespace ch = mcpplibs::os::channel;
namespace wire = luban::subos::session::wire;

// session-init itself: a copy of this program, started as the supervisor starts it.
child session_init_child{"session-init", [](std::vector<std::string> args) {
    return luban::subos::session::session_init(args);
}};

// A session-init started as the supervisor starts it (luban.subos.confine: a channel at its input, its
// unit), handed the null device as the caller's input; what it says is read by a thread of its
// own, so a reply is waited for with a bound.
struct Init {
    std::shared_ptr<luban::subos::confine::Started> started;
    std::uint64_t pid{0};
    std::shared_ptr<wire::Queue<std::optional<Json>>> said = std::make_shared<wire::Queue<std::optional<Json>>>();

    explicit Init(std::vector<std::string> args = {}) {
        luban::subos::confine::Start s;
        s.argv = child_command("session-init", args);
        for (const auto& [k, v] : tk::inherited_env())
            if (!k.starts_with("XLINGS_SESSION_")) s.env.emplace_back(k, v);
        s.env.emplace_back(std::string(luban::subos::session::kTtlEnv), "0");
        s.carry_streams.push_back(luban::platform::stream_of_descriptor(luban::platform::open_null()));
        auto launched = luban::subos::confine::start(std::move(s));
        if (!launched) throw std::runtime_error("cannot start session-init: " + launched.error());
        started = std::make_shared<luban::subos::confine::Started>(std::move(*launched));
        pid = started->backend().id();
        std::thread([said = said, started = started] {
            while (auto m = wire::receive(started->channel())) said->push(m->json);
            said->push(std::nullopt);   // its end
        }).detach();
    }

    // The next thing it says within the bound; nullopt when it said nothing (or ended: `ended`).
    std::optional<Json> reply(int timeoutMs) const {
        auto m = said->pop(std::chrono::milliseconds(timeoutMs));
        return m ? *m : std::nullopt;
    }
    // Whether its channel closed (it ended) within the bound.
    bool ended(int timeoutMs) const {
        auto m = said->pop(std::chrono::milliseconds(timeoutMs));
        return m && !*m;
    }

    bool exec(int id, std::vector<std::string> argv) const {
        const auto a = luban::platform::stream_of_descriptor(luban::platform::open_null());
        const auto b = luban::platform::stream_of_descriptor(luban::platform::open_null());
        const auto c = luban::platform::stream_of_descriptor(luban::platform::open_null());
        const ch::stream* stdio[] = {&a, &b, &c};
        return wire::send(started->channel(), Json{{"op", "exec"}, {"id", id}, {"argv", argv}, {"cwd", "/"}}, stdio);
    }
};

}  // namespace

UTest SessionMessages__PacketSizingPreservesBoundariesAndDescriptorsAndRejectsTruncation{"SessionMessages.PacketSizingPreservesBoundariesAndDescriptorsAndRejectsTruncation", tag{"area:subos"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Linux sequenced packet sockets").str());
    const auto sockets = luban::platform::unix_pair();
    const auto pipe = luban::platform::make_pipe();
    expect(fatal(static_cast<bool>(sockets)));
    expect(fatal(static_cast<bool>(pipe)));
    struct Close {
        std::vector<int> fds;
        ~Close() { luban::platform::close_fds(fds); }
    } channels{{(*sockets)[0], (*sockets)[1], (*pipe)[0], (*pipe)[1]}};
    expect(fatal(static_cast<bool>(luban::platform::write_fd((*pipe)[1], "marker"))));
    const int descriptor[]{(*pipe)[0]};
    expect(fatal(static_cast<bool>(luban::platform::send_message((*sockets)[0], "small", descriptor))));
    const std::string large(64 * 1024, 'x');
    expect(fatal(static_cast<bool>(luban::platform::send_message((*sockets)[0], large))));
    auto first = luban::platform::receive_message((*sockets)[1]);
    expect(fatal(static_cast<bool>(first)));
    expect(eq(first->data, "small"));
    expect(fatal(eq(first->fds.size(), 1)));
    Close received{first->fds};
    char marker[6];
    expect(fatal(static_cast<bool>(luban::platform::read_exact(first->fds[0], marker, sizeof(marker)))));
    expect(eq(std::string(marker, sizeof(marker)), "marker"));
    const auto second = luban::platform::receive_message((*sockets)[1]);
    expect(fatal(static_cast<bool>(second)));
    expect(eq(second->data, large));
    const auto fdCount = [] {
        std::size_t count{};
        for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) ++count;
        return count;
    };
    const auto before = fdCount();
    for (int i = 0; i != 16; ++i) {
        expect(fatal(static_cast<bool>(luban::platform::send_message((*sockets)[0], "too large", descriptor))));
        expect(!static_cast<bool>(luban::platform::receive_message((*sockets)[1], 4)));
    }
    const std::vector<int> tooMany(9, (*pipe)[0]);
    expect(fatal(static_cast<bool>(luban::platform::send_message((*sockets)[0], "fds", tooMany))));
    expect(!static_cast<bool>(luban::platform::receive_message((*sockets)[1])));
    expect(eq(fdCount(), before));
    expect(fatal(static_cast<bool>(luban::platform::send_message((*sockets)[0], "last"))));
    const auto last = luban::platform::receive_message((*sockets)[1]);
    expect(fatal(static_cast<bool>(last)));
    expect(eq(last->data, "last"));
}};

// Timed from the child's exit (its zombie), not from the start: woken well
// before init's 200 ms tick however slowly init and the shell started (ASan,
// a loaded runner). Run alone, on a machine not busy with other tests (`cpu`).
UTest SessionWakeup__AColdChildExitsWithoutWaitingForTheControlPollTick{"SessionWakeup.AColdChildExitsWithoutWaitingForTheControlPollTick", tag{"area:subos"}, clause{"SES-SUPERVISOR"}, only{mcpplibs::mtest::platform::linux}, resource{"serial:cpu"}, [] {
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
    // Keep the control peer open without sending traffic. The child's exit must wake init instead
    // of waiting its 200 ms tick: it says the main command ended, then ends.
    const auto main_ended = init.reply(100);
    expect(fatal(static_cast<bool>(main_ended)));
    expect(eq((*main_ended)["op"], "main-ended"));
    // Then it ends: a process's own teardown, not a tick -- bounded loosely, since an instrumented
    // build (asan) checks for leaks on its way out.
    expect(static_cast<bool>(init.ended(2000)));
    const auto status = init.started->backend().wait();
    expect(fatal(static_cast<bool>(status)));
    expect(eq(status->shell_code(), 7));
}};

UTest SessionWakeup__JoinedChildrenReportCompletionSignalsAndExecFailureImmediately{"SessionWakeup.JoinedChildrenReportCompletionSignalsAndExecFailureImmediately", tag{"area:subos"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, [] {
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
    expect(eq((*signaled)["signal"], luban::platform::sig::terminate));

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
UTest SessionJoin__AJoinedCommandsShellIsTheOneNamedNow{"SessionJoin.AJoinedCommandsShellIsTheOneNamedNow", tag{"area:subos"}, clause{"SES-JOIN"}, clause{"LUBAN-SHELL"}, [] {
    const std::map<std::string, std::string> session_env{{"SHELL", "/bin/sh"}, {"HOME", "/root"}};
    const std::vector<std::string> pass{"SHELL", "TERM", "LC_*"};
    const Json request{{"env", {{"SHELL", "/usr/bin/zsh"}, {"TERM", "xterm"}, {"LC_ALL", "C"}, {"SECRET", "x"}}},
                       {"shell", "/usr/bin/fish"}};
    const auto env = luban::subos::session::joined_env(session_env, request, pass);
    expect(eq(env.at("SHELL"), "/usr/bin/fish"));
    expect(eq(env.at("TERM"), "xterm"));
    expect(eq(env.at("LC_ALL"), "C"));
    expect(!static_cast<bool>(env.contains("SECRET"))) << "what the policy does not let in";
    expect(eq(env.at("HOME"), "/root"));
    // A request that names none (an older client): the policy's answer.
    expect(eq(luban::subos::session::joined_env(session_env, Json{{"env", {{"SHELL", "/usr/bin/zsh"}}}}, pass).at("SHELL"), "/usr/bin/zsh"));
    expect(eq(luban::subos::session::joined_env(session_env, Json::object(), pass).at("SHELL"), "/bin/sh"));
}};

UTest SessionDetached__TheLaunchCrossesToTheSupervisorAsItIs{"SessionDetached.TheLaunchCrossesToTheSupervisorAsItIs", tag{"area:subos"}, clause{"SES-DETACHED-PROGRAM"}, [] {
    namespace pol = luban::subos::policy;
    // An instance nobody declared a policy for: legacy, which no policy file may say.
    auto legacy = pol::preset(pol::Preset::Legacy);
    legacy.grants_allowed.insert("display");
    legacy.fetch_rules.push_back({.match = "xim:*", .index = "xim", .size_gt = 7, .action = pol::Fetch::Deny});
    legacy.mounts.push_back({.src = "/srv", .dst = "/data", .rw = false, .mode_given = true});
    luban::subos::session::Launch l;
    l.instance = "box";
    l.argv = {"/usr/bin/bwrap", "--", "/run/xlings/xlings", "__session-init"};
    l.env = {{"A", "1"}};
    l.backend = "bwrap";
    l.digest = "d";
    l.spec = Json{{"k", 1}};
    l.ttl = 60;
    l.detached = true;
    l.persist = "home";
    l.pasta = {"pasta", "--config-net"};
    l.broker_policy = legacy;
    l.broker_exe = {"/bin/xlings"};
    l.root_view = Json{{"stage", "/run/x"}};
    l.refresh_root = [](std::span<const int, 3>) -> std::expected<void, std::string> { return {}; };
    const auto back = luban::subos::session::launch_from_json(Json::parse(luban::subos::session::to_json(l).dump()));
    expect(fatal(static_cast<bool>(back))) << [&] { return back.error(); };
    expect(eq(back->argv, l.argv));
    expect(eq(back->env.at("A"), "1"));
    expect(eq(back->ttl, 60));
    expect(eq(back->persist, "home"));
    expect(eq(back->pasta, l.pasta));
    expect(eq(back->root_view.dump(), l.root_view.dump()));
    expect(!static_cast<bool>(back->refresh_root)) << "a function is made where it runs, never handed";
    expect(fatal(static_cast<bool>(back->broker_policy)));
    const auto& p = *back->broker_policy;
    expect(p.preset == pol::Preset::Legacy) << "legacy crosses as it is";
    expect(eq(p.env_inherit, legacy.env_inherit));
    expect(eq(p.env_explicit_any, legacy.env_explicit_any));
    expect(eq(p.grants_allowed.size(), legacy.grants_allowed.size()));
    expect(fatal(eq(p.fetch_rules.size(), std::size_t{1})));
    expect(eq(p.fetch_rules[0].size_gt, std::uint64_t{7}));
    expect(p.fetch_rules[0].action == pol::Fetch::Deny);
    expect(fatal(eq(p.mounts.size(), legacy.mounts.size())));
    expect(eq(p.mounts.back().dst, "/data"));
    expect(eq(pol::to_handed(p).dump(), pol::to_handed(legacy).dump())) << "nothing lost or added";
}};

UTest SessionDetached__ADocumentLargerThanAMessageCrossesWhole{"SessionDetached.ADocumentLargerThanAMessageCrossesWhole", tag{"area:subos"}, clause{"SES-DETACHED-PROGRAM"}, [] {
    namespace ch = mcpplibs::os::channel;
    if (!ch::available()) skip("no channels here");
    auto ends = ch::endpoint::pair();
    expect(fatal(static_cast<bool>(ends)));
    auto& [a, b] = *ends;
    // A root's view with many bindings: more than one message carries.
    Json doc{{"launch", {{"root_view", {{"bindings", Json::array()}}}}}};
    for (int i = 0; i < 20000; ++i)
        doc["launch"]["root_view"]["bindings"].push_back({{"source", std::format("/h/data/xpkgs/p{}/1.0", i)}});
    const auto text = doc.dump();
    expect(fatal(gt(text.size(), std::size_t{512 * 1024})));
    std::jthread sender([&] { expect(luban::subos::session::wire::send_whole(a, doc)); });
    const auto back = luban::subos::session::wire::receive_whole(b);
    sender.join();
    expect(fatal(static_cast<bool>(back)));
    expect(eq(back->dump(), text));
}};

