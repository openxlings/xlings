// Sessions (C9): a supervisor outside the sandbox hosts it, records it, and
// lets later commands join it.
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

struct Box {
    tk::Home home = tk::Home::isolated("session");
    std::string name = "box";
    Box() {
        home.seed_sandbox_backend();
        auto r = home.xlings({"subos", "new", name});
        if (r.exit_code != 0) expect(false) << r.transcript();
    }
    tk::RunResult cmd(const std::string& c) const {
        return home.xlings({"subos", "use", name, "--sandbox", "--cmd", c});
    }
    std::vector<nlohmann::json> events() const {
        std::vector<nlohmann::json> out;
        std::istringstream in(tk::read_file(home.dir() / "logs" / "subos" / name / "events.ndjson"));
        std::string line;
        while (std::getline(in, line)) {
            auto j = nlohmann::json::parse(line, nullptr, false);
            if (!j.is_discarded()) out.push_back(std::move(j));
        }
        return out;
    }
    bool running() const {
        return fs::exists(home.dir() / "run" / "subos" / name / "session.json");
    }
};

bool wait_for(const std::function<bool()>& pred, std::chrono::seconds limit = std::chrono::seconds(20)) {
    auto until = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < until) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

}  // namespace

E2E SubosSession__TheSupervisorRecordsTheSessionOutsideTheInstance{"SubosSession.TheSupervisorRecordsTheSessionOutsideTheInstance", tag{"area:subos"}, tag{"medium"}, clause{"SES-SUPERVISOR"}, clause{"OBS-LIFECYCLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.cmd("exit 9");
    expect(eq(r.exit_code, 9)) << r.transcript();
    auto ev = box.events();
    expect(fatal(ge(ev.size(), 2u)));
    expect(eq(ev.front()["event"], "session-start"));
    expect(eq(ev.front()["kind"], "lifecycle"));
    expect(static_cast<bool>(ev.front()["spec"].contains("mounts"))) << "the isolation snapshot";
    expect(eq(ev.back()["event"], "session-end"));
    expect(eq(ev.back()["exit"], 9));
    expect(!static_cast<bool>(box.running())) << "an ended session leaves nothing behind";
}};

E2E SubosSession__ASecondCommandJoinsTheRunningSession{"SubosSession.ASecondCommandJoinsTheRunningSession", tag{"area:subos"}, tag{"medium"}, clause{"SES-JOIN"}, clause{"OBS-OPS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    tk::RunResult first;
    std::thread t([&] { first = box.cmd("echo shared > /tmp/marker; sleep 2; echo first-done"); });
    expect(fatal(static_cast<bool>(wait_for([&] { return box.running(); })))) << "the first session never started";
    // Same /tmp, same processes: the marker the first wrote is here.
    auto second = box.cmd("cat /tmp/marker; exit 4");
    t.join();
    expect(eq(second.exit_code, 4)) << second.transcript();
    expect(ne(second.out.find("shared"), std::string::npos)) << second.transcript();
    expect(eq(first.exit_code, 0)) << first.transcript();
    expect(ne(first.out.find("first-done"), std::string::npos));

    auto ev = box.events();
    auto exec = std::ranges::find_if(ev, [](auto& e) { return e.value("event", "") == "exec"; });
    expect(fatal(ne(exec, ev.end())));
    expect(eq((*exec)["kind"], "ops"));
    expect(static_cast<bool>((*exec)["env"].is_array())) << "names, not values";
    auto end = std::ranges::find_if(ev, [](auto& e) { return e.value("event", "") == "exec-end"; });
    expect(fatal(ne(end, ev.end())));
    expect(eq((*end)["exit"], 4));
}};

// An interactive command that joins a running session gets a terminal of its
// own, made inside the session, as its controlling terminal: a shell there has
// job control. Before, it was handed the caller's terminal, which already
// belongs to the caller's session; it ran without job control, and fish
// refused to run at all ("tcgetpgrp failed").
E2E SubosSession__AnInteractiveJoinHasATerminalOfItsOwn{"SubosSession.AnInteractiveJoinHasATerminalOfItsOwn", tag{"area:subos"}, tag{"medium"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pty, resource{"serial:sandbox"}, [] {
    Box box;
    // Both on a terminal: a session is joined only by a request of the same
    // isolation, and an interactive one is not the same as a script's.
    auto on_terminal = [&](std::string cmd) {
        tk::RunOptions o;
        o.argv = {"subos", "use", box.name, "--sandbox", "--cmd", std::move(cmd)};
        o.pty = true;
        o.timeout = std::chrono::seconds(60);
        return box.home.xlings(o);
    };
    tk::RunResult first;
    std::thread t([&] { first = on_terminal("sleep 4"); });
    expect(fatal(static_cast<bool>(wait_for([&] { return box.running(); })))) << "the first session never started";
    // Fields of /proc/<pid>/stat: 5 the process group, 7 the controlling
    // terminal (0 = none), 8 the terminal's foreground process group.
    auto joined = on_terminal(
        R"(set -- $(cat /proc/$$/stat); if [ "$7" != 0 ] && [ "$8" = "$5" ]; )"
        R"(then echo JOB-CONTROL; else echo "NO-JOB-CONTROL tty=$7 pgrp=$5 fg=$8"; fi)");
    t.join();
    expect(eq(joined.exit_code, 0)) << joined.transcript();
    expect(ne(joined.out.find("JOB-CONTROL"), std::string::npos)) << joined.transcript();
    expect(eq(joined.out.find("NO-JOB-CONTROL"), std::string::npos)) << joined.transcript();
    expect(eq(first.exit_code, 0)) << first.transcript();
}};

// What a joined command's terminal produces reaches the caller's as written (session family design
// S5): a program that draws the whole screen sets its terminal raw and moves the cursor down with a
// lone line feed, which the caller's terminal, made raw by the relay, must not turn into a carriage
// return and a line feed.
E2E SubosSession__AJoinedCommandsLineFeedReachesTheCallerAsWritten{"SubosSession.AJoinedCommandsLineFeedReachesTheCallerAsWritten", tag{"area:subos"}, tag{"medium"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pty, resource{"serial:sandbox"}, [] {
    Box box;
    auto on_terminal = [&](std::string cmd) {
        tk::RunOptions o;
        o.argv = {"subos", "use", box.name, "--sandbox", "--cmd", std::move(cmd)};
        o.pty = true;
        o.timeout = std::chrono::seconds(60);
        return box.home.xlings(o);
    };
    tk::RunResult first;
    std::thread t([&] { first = on_terminal("sleep 4"); });
    expect(fatal(static_cast<bool>(wait_for([&] { return box.running(); })))) << "the first session never started";
    auto joined = on_terminal("stty raw -echo; printf 'TOP\\nDOWN'; stty sane");
    t.join();
    expect(eq(joined.exit_code, 0)) << joined.transcript();
    expect(ne(joined.out.find("TOP\nDOWN"), std::string::npos)) << joined.transcript();
    expect(eq(joined.out.find("TOP\r\nDOWN"), std::string::npos)) << "the relay rewrote a lone line feed";
}};

E2E SubosSession__PsListsAndStopEndsASession{"SubosSession.PsListsAndStopEndsASession", tag{"area:subos"}, tag{"medium"}, clause{"SES-START-STOP"}, clause{"OBS-LOG"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    tk::RunResult first;
    std::thread t([&] { first = box.cmd("sleep 60"); });
    expect(fatal(static_cast<bool>(wait_for([&] { return box.running(); }))));

    auto ps = box.home.xlings({"subos", "ps", "--json"});
    expect(eq(ps.exit_code, 0)) << ps.transcript();
    auto lines = ps.json_lines();
    expect(fatal(eq(lines.size(), 1u))) << ps.transcript();
    expect(eq(lines[0]["instance"], "box"));

    // What a stop ends is not to be had back: it is asked, and with nobody to ask it is refused, saying what it
    // ends and how it is said without the question.
    auto unasked = box.home.xlings({"subos", "stop", "box"});
    expect(eq(unasked.exit_code, 2)) << unasked.transcript();
    expect(ne(unasked.transcript().find("ends 1 program; nothing was stopped"), std::string::npos)) << unasked.transcript();
    // The program is told without what may hold a secret: the words from the first option on.
    expect(ne(unasked.transcript().find("sh ..."), std::string::npos)) << unasked.transcript();
    expect(eq(unasked.transcript().find("sleep 60"), std::string::npos)) << unasked.transcript();
    expect(ne(unasked.transcript().find("xlings subos stop box -y"), std::string::npos)) << unasked.transcript();
    expect(static_cast<bool>(box.running())) << "a refused stop ended the session";

    auto stop = box.home.xlings({"subos", "stop", "box", "-y"});
    expect(eq(stop.exit_code, 0)) << stop.transcript();
    t.join();
    expect(ne(first.exit_code, 0)) << "the command was ended, not completed";
    expect(!static_cast<bool>(box.running()));

    auto log = box.home.xlings({"subos", "log", "box", "--json", "--kind", "lifecycle"});
    expect(eq(log.exit_code, 0));
    auto ev = log.json_lines();
    expect(fatal(!static_cast<bool>(ev.empty())));
    for (auto& e : ev) expect(eq(e["kind"], "lifecycle"));
    expect(static_cast<bool>(std::ranges::any_of(ev, [](auto& e) {
        return e.value("event", "") == "session-stop-requested"; })));
}};

E2E SubosSession__WhereNothingRunsAStopAsksNothing{"SubosSession.WhereNothingRunsAStopAsksNothing", tag{"area:subos"}, tag{"medium"}, clause{"SES-START-STOP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    expect(fatal(eq(box.home.xlings({"subos", "start", "box", "--ttl", "60"}).exit_code, 0)));
    expect(fatal(static_cast<bool>(box.running())));
    auto stop = box.home.xlings({"subos", "stop", "box"});
    expect(eq(stop.exit_code, 0)) << stop.transcript();
    expect(!static_cast<bool>(box.running()));
}};

// A session outlives the xlings that started it: one held otherwise than is asked for now is joined where it is no
// weaker, and otherwise refused with what differs and what a new start ends. The record stands for an earlier start.
E2E SubosSession__OneHeldOtherwiseIsJoinedWhereItIsNoWeaker{"SubosSession.OneHeldOtherwiseIsJoinedWhereItIsNoWeaker", tag{"area:subos"}, tag{"medium"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    expect(fatal(eq(box.home.xlings({"subos", "start", "box", "--ttl", "120"}).exit_code, 0)));
    const auto record = box.home.dir() / "run" / "subos" / "box" / "session.json";
    const auto started = nlohmann::json::parse(tk::read_file(record));
    expect(fatal(started.value("isolation", nlohmann::json()).is_object())) << started.dump();
    const auto now_as = [&](const std::function<void(nlohmann::json&)>& change) {
        auto j = started;
        j["digest"] = "sha256:another";
        change(j);
        std::ofstream(record) << j.dump();
    };
    const auto payloads = (box.home.dir() / "data" / "xpkgs").generic_string();
    // Another version of a tool, to be read: joined.
    now_as([&](nlohmann::json& j) {
        j["isolation"]["mounts"].push_back({{"op", "ro-bind"}, {"src", payloads + "/xim-x-tool/1"}, {"dst", "/opt/tool"}, {"optional", true}});
    });
    auto joined = box.cmd("echo in-$((40+2))");
    // A policy field an earlier release did not write is no difference either way; a weaker network is one.
    now_as([](nlohmann::json& j) { j["isolation"]["unshare"]["pid"] = false; });
    auto weaker = box.cmd("echo in");
    expect(ne(weaker.exit_code, 0)) << weaker.transcript();
    expect(ne(weaker.transcript().find("unshare.pid: false, asked for true"), std::string::npos)) << weaker.transcript();
    expect(ne(weaker.transcript().find("to start it anew: xlings subos stop box"), std::string::npos)) << weaker.transcript();
    // A call that states its isolation is refused and told how to join without it.
    auto stated = box.home.xlings({"subos", "exec", "box", "--net", "none", "--", "true"});
    expect(ne(stated.exit_code, 0)) << stated.transcript();
    expect(ne(stated.transcript().find("to join it as it runs: xlings subos use box"), std::string::npos)) << stated.transcript();
    // Started by an xlings that kept no record of it: not known.
    now_as([](nlohmann::json& j) { j.erase("isolation"); });
    auto unknown = box.cmd("echo in");
    expect(ne(unknown.exit_code, 0)) << unknown.transcript();
    expect(ne(unknown.transcript().find("an earlier xlings started it"), std::string::npos)) << unknown.transcript();
    std::ofstream(record) << started.dump();
    (void)box.home.xlings({"subos", "stop", "box", "-y"});
    expect(eq(joined.exit_code, 0)) << joined.transcript();
    expect(eq(joined.out, "in-42\n")) << joined.transcript();
}};

E2E SubosSession__KeepAndTtlAreTheSessionsIdleTime{"SubosSession.KeepAndTtlAreTheSessionsIdleTime", tag{"area:subos"}, tag{"medium"}, clause{"F11"}, clause{"COMPAT-ALIASES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    // --ttl: the session outlives the command, then ends once idle that long.
    auto ttl = box.home.xlings({"subos", "use", "box", "--sandbox", "--ttl", "2", "--cmd", "echo hi"});
    expect(eq(ttl.exit_code, 0)) << ttl.transcript();
    // A --cmd run is a script: its output is the command's, no announcement.
    expect(eq(ttl.out, "hi\n")) << ttl.transcript();
    expect(static_cast<bool>(box.running())) << "the session ended with the command";
    expect(static_cast<bool>(wait_for([&] { return !box.running(); }))) << "the session outlived --ttl";

    // --keep: until `subos stop`.
    auto keep = box.home.xlings({"subos", "use", "box", "--sandbox", "--keep", "--cmd", "echo kept"});
    expect(eq(keep.exit_code, 0)) << keep.transcript();
    std::this_thread::sleep_for(std::chrono::seconds(3));
    expect(static_cast<bool>(box.running())) << "--keep ended on its own";
    expect(eq(box.home.xlings({"subos", "stop", "box", "-y"}).exit_code, 0));
    expect(!static_cast<bool>(box.running()));

    // --gpu still parses and enters (it binds /sys, which a host has).
    if (fs::exists("/sys")) {
        auto gpu = box.home.xlings({"subos", "use", "box", "--sandbox", "--gpu", "--cmd", "echo gpu"});
        expect(eq(gpu.exit_code, 0)) << gpu.transcript();
    }
}};

E2E SubosSession__TermAndHupEndTheSessionAndCtrlCIsTheCommands{"SubosSession.TermAndHupEndTheSessionAndCtrlCIsTheCommands", tag{"area:subos"}, tag{"medium"}, clause{"SES-SIGNALS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    // SIGINT to xlings alone (not the group, so not the command): it waits
    // on, like system(). Then SIGTERM, or SIGHUP, ends the session.
    for (const char* sig : {"TERM", "HUP"}) {
        tk::RunOptions o;
        o.argv = {"/bin/sh", "-c",
                  "\"$0\" subos use box --sandbox --cmd 'sleep 30; echo NOT-ENDED' & p=$!; "
                  "i=0; while [ ! -e \"$XLINGS_HOME/run/subos/box/session.json\" ] && [ $i -lt 200 ]; "
                  "do sleep 0.1; i=$((i+1)); done; "
                  "kill -INT $p; sleep 1; kill -0 $p 2>/dev/null && echo ALIVE-AFTER-INT; "
                  "kill -" + std::string(sig) + " $p; wait $p; echo rc=$?",
                  tk::xlings_binary().string()};
        o.env = box.home.env();
        o.timeout = std::chrono::seconds(60);
        auto r = tk::run(o);
        expect(ne(r.out.find("ALIVE-AFTER-INT"), std::string::npos)) << sig << "\n" << r.transcript();
        expect(eq(r.out.find("NOT-ENDED"), std::string::npos)) << sig << "\n" << r.transcript();
        expect(eq(r.out.find("rc=0"), std::string::npos)) << sig << "\n" << r.transcript();
        expect(static_cast<bool>(wait_for([&] { return !box.running(); }))) << sig << ": the session survived";
    }
}};

// What openkal is given for a session is made in the instance's run directory: nothing of it is left by a session
// that ended, by one that could not start, or, once another is started, by one whose supervisor was killed.
E2E SubosSession__WhatWasMadeForASessionGoesWithIt{"SubosSession.WhatWasMadeForASessionGoesWithIt", tag{"area:subos"}, tag{"medium"}, clause{"SES-LEAVES-NOTHING"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    const auto run = box.home.dir() / "run/subos/box";
    const auto views = [&] {
        int count = 0;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(run, ec)) count += entry.path().filename().string().starts_with("view-");
        return count;
    };
    tk::write_file(run / "view-killed/root/etc/passwd", "left");
    fs::last_write_time(run / "view-killed", fs::file_time_type::clock::now() - std::chrono::minutes(5));
    tk::write_file(run / "view-other/root/etc/passwd", "another start's");
    auto ended = box.home.xlings({"subos", "exec", "box", "--sandbox", "--", "/bin/sh", "-c", "exit 7"});
    expect(eq(ended.exit_code, 7)) << ended.transcript();
    expect(static_cast<bool>(wait_for([&] { return views() == 1; }))) << views() << " are left";
    expect(!fs::exists(run / "view-killed") && fs::exists(run / "view-other"));
    fs::remove_all(run / "view-other");
    auto missing = box.home.xlings({"subos", "exec", "box", "--sandbox", "--", "/no/such/program"});
    expect(ne(missing.exit_code, 0)) << missing.transcript();
    expect(static_cast<bool>(wait_for([&] { return views() == 0; }))) << views() << " are left";
}};

// Terminals entering one environment are peers (Luban 2026-10-18 design §12,
// E4): the one that came first leaves at once while another is in, and
// Ctrl-C on one reaches only its own program.
E2E SubosSession__TerminalsInOneEnvironmentArePeers{"SubosSession.TerminalsInOneEnvironmentArePeers", tag{"area:subos"}, tag{"medium"}, clause{"LUBAN-SESSION-PEERS"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pty, resource{"serial:sandbox"}, [] {
    Box box;
    // Two terminals, typed into as a person would (python's pty: a real
    // controlling terminal for each).
    const std::string driver = R"PY(
import os, pty, sys, time, select
xlings = sys.argv[1]
def start():
    pid, fd = pty.fork()
    if pid == 0:
        os.execv(xlings, [xlings, "subos", "use", "box", "--sandbox"])
    return pid, fd
def read_until(fd, marker, limit=30):
    seen, end = b"", time.time() + limit
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try: chunk = os.read(fd, 4096)
            except OSError: break
            if not chunk: break
            seen += chunk
            if marker.encode() in seen: return True
    return False
def say(fd, text): os.write(fd, text.encode())
# In, once its shell answers (what is typed while the client asks the
# terminal its colours is the client's to read): asked again until then.
def enter_and_say(fd, line, marker):
    for _ in range(10):
        say(fd, line)
        if read_until(fd, marker, 3): return True
    return False
a, fa = start()
print("a-in", enter_and_say(fa, "echo A-$((40+2))\n", "A-42"))
say(fa, "sleep 300\n")
b, fb = start()
print("b-in", enter_and_say(fb, "echo B-$((40+2))\n", "B-42"))
say(fa, "\x03")                      # Ctrl-C on A: its sleep, nothing of B's
time.sleep(1)
say(fb, "echo B-$((50+5))\n")
print("b-alive", read_until(fb, "B-55"))
say(fa, "echo A-$((50+5))\n")
print("a-alive", read_until(fa, "A-55"))
t = time.time()
say(fa, "exit\n")                    # A leaves while B is in
_, status = os.waitpid(a, 0)
print("a-left", round(time.time() - t, 1), os.waitstatus_to_exitcode(status))
say(fb, "echo B-$((60+6))\n")
print("b-still", read_until(fb, "B-66"))
say(fb, "exit\n")
_, status = os.waitpid(b, 0)
print("b-left", os.waitstatus_to_exitcode(status))
)PY";
    tk::RunOptions o;
    o.argv = {"python3", "-c", driver, tk::xlings_binary().string()};
    o.env = box.home.env();
    o.env["SHELL"] = "/bin/sh";
    o.timeout = std::chrono::seconds(150);
    auto r = tk::run(o);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    for (const auto* line : {"a-in True", "b-in True", "b-alive True", "a-alive True", "b-still True", "b-left 0"})
        expect(ne(r.out.find(line), std::string::npos)) << line << "\n" << r.transcript();
    // A left at once (not when B did).
    const auto at = r.out.find("a-left ");
    expect(fatal(ne(at, std::string::npos))) << r.transcript();
    expect(lt(std::stod(r.out.substr(at + 7)), 5.0)) << r.transcript();
    // The session ends a moment after its last terminal.
    expect(static_cast<bool>(wait_for([&] { return !box.running(); }))) << "the session outlived its terminals";
}};

// COMPAT: 2027.4 -- a session whose supervisor an xlings before 2026.12 started listens on exec.sock
// and speaks one JSON object a datagram. A client that finds nobody at the new name lists that
// session and asks it to end the way it speaks (session family design §2a); an image client asks
// its native door (design 2026-12-17 D148). It is never joined or started over.
E2E SubosSession__AnOlderSupervisorIsListedAndStoppedAsItSpeaks{"SubosSession.AnOlderSupervisorIsListedAndStoppedAsItSpeaks", tag{"area:subos"}, clause{"SES-COMPAT"}, clause{"SESSION-LEGACY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    namespace p = luban::platform;
    auto home = tk::Home::isolated("session-compat");
    auto created = home.xlings({"subos", "new", "box"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto run = home.dir() / "run" / "subos" / "box";
    fs::create_directories(run);
    const int listener = p::unix_listen(run / "exec.sock");
    expect(fatal(ge(listener, 0)));
    tk::write_file(run / "session.json", nlohmann::json{{"instance", "box"}, {"id", "older"},
        {"supervisor_pid", p::get_pid()}, {"sandbox_pid", 0}, {"backend", "bwrap"}, {"digest", "older"},
        {"ttl", 0}, {"detached", true}}.dump());
    // The older supervisor: answers whoever connects, and ends the session when asked to stop.
    std::atomic<bool> asked{false};
    std::jthread older([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            p::PollFd waiting{listener};
            if (p::poll_fds(std::span(&waiting, 1), 100) <= 0) continue;
            const int c = p::unix_accept(listener);
            if (c < 0) continue;
            p::PollFd said{c};
            if (p::poll_fds(std::span(&said, 1), 2000) > 0) {
                if (auto m = p::receive_message(c)) {
                    p::close_fds(m->fds);
                    const auto j = nlohmann::json::parse(m->data, nullptr, false);
                    if (j.is_object() && j.value("op", "") == "stop") {
                        asked = true;
                        std::error_code ec;
                        fs::remove(run / "session.json", ec);
                        (void)p::send_message(c, nlohmann::json{{"ok", true}}.dump(), {});
                    }
                }
            }
            p::close_fd(c);
        }
    });
    auto ps = home.xlings({"subos", "ps", "--json"});
    expect(eq(ps.exit_code, 0)) << ps.transcript();
    const auto lines = ps.json_lines();
    expect(eq(lines.size(), 1u)) << "the older session is listed: " << ps.transcript();
    auto table = home.xlings({"subos", "ps"});
    expect(table.transcript().find("older xlings") != std::string::npos) << table.transcript();
    auto start = home.xlings({"subos", "start", "box"});
    expect(ne(start.exit_code, 0)) << "a second session beside the older one: " << start.transcript();
    expect(start.transcript().find("xlings subos stop box") != std::string::npos) << start.transcript();
    auto stop = home.xlings({"subos", "stop", "box", "-y"});
    expect(eq(stop.exit_code, 0)) << stop.transcript();
    expect(static_cast<bool>(asked.load())) << "asked as the older supervisor speaks";
    older.request_stop();
    older.join();
    p::close_fd(listener);
}};


// A command that does not start is said to be so where a session already runs, as where it starts one:
// its name and the reason, beside the status a shell gives (127, 126).
E2E SubosSession__ACommandThatCannotStartInARunningSessionIsSaid{"SubosSession.ACommandThatCannotStartInARunningSessionIsSaid", tag{"area:subos"}, tag{"medium"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    const auto started = box.home.xlings({"subos", "start", box.name, "--sandbox"});
    expect(fatal(eq(started.exit_code, 0))) << started.transcript();
    const auto joined = [&](std::string program) {
        return box.home.xlings({"subos", "exec", box.name, "--sandbox", "--", std::move(program)});
    };
    const auto missing = joined("no-such-program");
    expect(eq(missing.exit_code, 127)) << missing.transcript();
    expect(ne(missing.transcript().find("no-such-program"), std::string::npos)) << missing.transcript();
    const auto refused = joined("/etc/passwd");
    expect(eq(refused.exit_code, 126)) << refused.transcript();
    expect(ne(refused.transcript().find("/etc/passwd"), std::string::npos)) << refused.transcript();
    (void)box.home.xlings({"subos", "stop", box.name, "-y"});
}};
