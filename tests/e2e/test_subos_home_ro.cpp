// The xlings home as a sandbox sees it (C10) and the broker that changes it
// on the sandbox's behalf (C15).
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

struct Box {
    tk::Home home;
    // `network`: the home reads the published index (a case that installs a real package), not
    // the HTTP fixture's.
    explicit Box(bool network = false) : home(tk::Home::isolated("home-ro", network)) {
        home.seed_sandbox_backend();
        for (auto n : {"box", "other"}) {
            auto r = home.xlings({"subos", "new", n});
            if (r.exit_code != 0) expect(false) << r.transcript();
        }
    }
    tk::RunResult in(const std::string& script) const {
        return home.xlings({"subos", "exec", "box", "--sandbox", "--", "/bin/sh", "-c", script});
    }
};

}  // namespace

E2E SubosHomeReadOnly__TheHomeIsReadOnlyExceptTheInstancesOwnTree{"SubosHomeReadOnly.TheHomeIsReadOnlyExceptTheInstancesOwnTree", tag{"area:subos"}, tag{"medium"}, clause{"F1"}, clause{"POL-OUTSIDE-INSTANCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F1"}, clause{"isolation:POL-OUTSIDE-INSTANCE"}, [] {
    Box box;
    expect(fatal(eq(box.home.xlings({"subos", "config", "box", "--sandbox=dev"}).exit_code, 0)));
    const auto h = box.home.dir().string();
    auto r = box.in(
        "for f in bin/evil .xlings.json data/evil config/subos/box/policy.json; do "
        "  if touch \"$XLINGS_HOME/$f\" 2>/dev/null; then echo \"WROTE $f\"; else echo \"RO $f\"; fi; "
        "done; "
        "cat $XLINGS_HOME/config/subos/box/policy.json >/dev/null && echo POLICY-READABLE; "
        "touch $XLINGS_HOME/subos/box/mine && echo OWN-WRITABLE");
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(r.out.find("WROTE"), std::string::npos)) << r.out;
    expect(ne(r.out.find("RO bin/evil"), std::string::npos)) << r.out;
    expect(ne(r.out.find("RO config/subos/box/policy.json"), std::string::npos)) << r.out;
    expect(ne(r.out.find("POLICY-READABLE"), std::string::npos)) << r.out;
    expect(ne(r.out.find("OWN-WRITABLE"), std::string::npos)) << r.out;
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "bin" / "evil")));
}};

E2E SubosHomeReadOnly__OtherInstancesAndTheAuditAreOutOfSight{"SubosHomeReadOnly.OtherInstancesAndTheAuditAreOutOfSight", tag{"area:subos"}, tag{"medium"}, clause{"F6"}, clause{"F15"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F6"}, clause{"isolation:F15"}, [] {
    Box box;
    tk::write_file(box.home.dir() / "subos" / "other" / "home" / "secret", "x");
    // Some audit exists before this session starts.
    expect(fatal(eq(box.in("true").exit_code, 0)));
    auto r = box.in("echo subos=$(ls $XLINGS_HOME/subos | tr '\\n' ,); "
                    "echo logs=$(ls -A $XLINGS_HOME/logs | wc -l); "
                    "echo run=$(ls -A $XLINGS_HOME/run | wc -l)");
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(ne(r.out.find("subos=box,"), std::string::npos)) << r.out;     // not `other`
    expect(ne(r.out.find("logs=0"), std::string::npos)) << r.out;         // the audit is not there
    expect(ne(r.out.find("run=0"), std::string::npos)) << r.out;          // nor the sockets
    // ...and outside, it is.
    expect(static_cast<bool>(fs::exists(box.home.dir() / "logs" / "subos" / "box" / "events.ndjson")));
}};

E2E SubosHomeReadOnly__ReadingWorksInsideAndWritesGoThroughTheBroker{"SubosHomeReadOnly.ReadingWorksInsideAndWritesGoThroughTheBroker", tag{"area:subos"}, tag{"medium"}, clause{"OBS-PERM"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.in("xlings --version && xlings subos list >/dev/null && echo READS-OK; "
                    "xlings remove not-installed-anywhere -y; echo remove=$?");
    expect(ne(r.out.find("READS-OK"), std::string::npos)) << r.transcript();
    // The broker ran it outside and brought back its exit code -- not a hang
    // on a lock file it could not write, not a refusal.
    expect(eq(r.out.find("remove=13"), std::string::npos)) << r.transcript();
    expect(eq(r.out.find("remove=0"), std::string::npos)) << r.transcript();
    auto log = box.home.xlings({"subos", "log", "box", "--json", "--kind", "perm"});
    auto ev = log.json_lines();
    expect(static_cast<bool>(std::ranges::any_of(ev, [](auto& e) {
        return e.value("event", "") == "decision" && e.value("program", "") == "remove"; })))
        << log.transcript();
}};

E2E SubosHomeReadOnly__WhatOnlyTheOwnerDoesIsRefusedInside{"SubosHomeReadOnly.WhatOnlyTheOwnerDoesIsRefusedInside", tag{"area:subos"}, tag{"medium"}, clause{"EXIT-13"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.in("xlings self update; echo self=$?; "
                    "xlings subos remove other -y; echo subos=$?; "
                    "xlings install x --subos other; echo other=$?");
    expect(ne(r.out.find("self=13"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("subos=13"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("other=13"), std::string::npos)) << r.transcript();
    expect(static_cast<bool>(fs::exists(box.home.dir() / "subos" / "other")));
}};

// A home of the sandbox's own -- what mcpp makes under /root/.mcpp for its
// toolchains -- is the user's to write in there: its commands run there, not
// at the broker, which only ever acts on the session's home. Before, its
// `self init` was refused as owner-only and mcpp stopped with "sandbox not
// initialized". The session's home is still the broker's.
E2E SubosHomeReadOnly__AHomeOfTheSandboxsOwnIsWrittenInside{"SubosHomeReadOnly.AHomeOfTheSandboxsOwnIsWrittenInside", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-OWN-HOME-INSIDE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.in("mkdir -p $HOME/own/index/pkgs && echo 'xim_indexrepos = {}' > $HOME/own/index/xim-indexrepos.lua; "
                    "printf '{\"index_repos\":[{\"name\":\"xim\",\"url\":\"%s\"}]}' \"$HOME/own/index\" > $HOME/own/.xlings.json; "
                    "XLINGS_HOME=$HOME/own xlings self init >/dev/null 2>&1; echo own=$?; "
                    "test -f $HOME/own/subos/default/.xlings.json && echo OWN-INIT; "
                    "xlings self update; echo self=$?");
    // Not refused (13). Its index is a directory: what the network answers is not this test's business.
    expect(ne(r.out.find("own="), std::string::npos)) << r.transcript();
    expect(eq(r.out.find("own=13"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("OWN-INIT"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("self=13"), std::string::npos)) << r.transcript();
}};

E2E SubosHomeReadOnly__FetchDenyAndAskAreDecidedOutside{"SubosHomeReadOnly.FetchDenyAndAskAreDecidedOutside", tag{"area:subos"}, tag{"medium"}, clause{"PERM-FETCH-DENY"}, clause{"PERM-FETCH-ASK"}, clause{"EXIT-75"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    expect(fatal(eq(box.home.xlings({"subos", "config", "box", "--fetch", "deny"}).exit_code, 0)));
    auto denied = box.in("xlings install -y anything; echo rc=$?");
    expect(ne(denied.out.find("rc=13"), std::string::npos)) << denied.transcript();
    expect(ne(denied.transcript().find("xlings install anything --subos box"), std::string::npos))
        << denied.transcript();

    expect(fatal(eq(box.home.xlings({"subos", "config", "box", "--fetch", "ask"}).exit_code, 0)));
    auto asked = box.in("xlings install -y anything; echo rc=$?");
    expect(ne(asked.out.find("rc=75"), std::string::npos)) << asked.transcript();
    auto reqs = box.home.xlings({"subos", "requests", "box", "--json"});
    auto lines = reqs.json_lines();
    expect(fatal(eq(lines.size(), 1u))) << reqs.transcript();
    const auto id = lines[0].value("id", "");
    expect(eq(box.home.xlings({"subos", "deny", "box", id}).exit_code, 0));
    expect(static_cast<bool>(box.home.xlings({"subos", "requests", "box", "--json"}).json_lines().empty()));
    auto log = tk::read_file(box.home.dir() / "logs" / "subos" / "box" / "events.ndjson");
    expect(ne(log.find("request-denied"), std::string::npos));
}};

E2E SubosHomeReadOnly__AutoFetchInstallsFromInsideAndInstallSubosFromOutside{"SubosHomeReadOnly.AutoFetchInstallsFromInsideAndInstallSubosFromOutside", tag{"area:subos"}, tag{"slow"}, clause{"PERM-FETCH-AUTO"}, clause{"PERM-INSTALL-SUBOS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::network, resource{"serial:sandbox"}, [] {
    Box box{true};
    expect(fatal(eq(box.home.xlings({"self", "init"}, {}, std::chrono::minutes(5)).exit_code, 0)));
    auto outside = box.home.xlings({"install", "-y", "ninja", "--subos", "other"}, {},
                                   std::chrono::minutes(5));
    expect(eq(outside.exit_code, 0)) << outside.transcript();
    auto listed = box.home.xlings({"list"}, {{"XLINGS_ACTIVE_SUBOS", "other"}});
    expect(ne(listed.out.find("ninja"), std::string::npos)) << listed.transcript();

    auto inside = box.home.xlings({"subos", "exec", "box", "--sandbox", "--", "xlings", "install",
                                   "-y", "ninja"}, {}, std::chrono::minutes(5));
    expect(eq(inside.exit_code, 0)) << inside.transcript();
    auto box_list = box.home.xlings({"list"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(box_list.out.find("ninja"), std::string::npos)) << box_list.transcript();
}};

namespace {
// Talk to the broker the way a hostile process inside would: directly, with
// any argv, skipping the client's own classification. The channel's message
// as openkal-linux frames it: the number of handles, each one's kind (1, a
// stream), then the bytes; the descriptors beside it.
const char* kRawBrokerRequest =
    "import socket,json,array,sys,os,struct\n"
    "s=socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)\n"
    "s.connect(os.environ.get('XLINGS_BROKER_SOCKET') or '/run/xlings/broker')\n"
    "head=struct.pack('<4I',3,1,1,1)\n"
    "s.sendmsg([head+json.dumps({'op':'run','argv':sys.argv[1:]}).encode()],\n"
    "          [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i',[0,1,2]))])\n"
    "r=s.recv(65536); n=struct.unpack('<I',r[:4])[0]\n"
    "print('REPLY', r[4+4*n:].decode())\n";
}

E2E SubosHomeReadOnly__TheBrokerRunsOnlyWhatChangesThisInstance{"SubosHomeReadOnly.TheBrokerRunsOnlyWhatChangesThisInstance", tag{"area:subos"}, tag{"medium"}, clause{"OBS-PERM"}, clause{"EXIT-13"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:OBS-PERM"}, clause{"isolation:EXIT-13"}, [] {
    Box box;
    // `interface` is what the client runs locally; run OUTSIDE, as the
    // owner, it would create an instance. The broker must refuse it.
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox", "--", "python3", "-c", kRawBrokerRequest,
                              "interface", "create_subos", "--args", R"({"name":"pwned"})"});
    if (r.transcript().find("No such file") != std::string::npos) skip((std::ostringstream{} << "no python3").str());
    expect(ne(r.out.find("REPLY"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("\"exit\":13"), std::string::npos)) << r.transcript();
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "subos" / "pwned"))) << "the broker ran a command it must not";
}};
