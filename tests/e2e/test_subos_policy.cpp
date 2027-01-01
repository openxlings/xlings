// Policy, end to end (C14 + C20): `subos config` declares, the declaration
// holds however the instance is entered, presets isolate what they say they
// isolate, and a policy this version cannot enforce is refused.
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
    tk::Home home = tk::Home::isolated("policy");
    Box() {
        home.seed_sandbox_backend();
        auto r = home.xlings({"subos", "new", "box"});
        if (r.exit_code != 0) expect(false) << r.transcript();
    }
    tk::RunResult run(std::vector<std::string> args) const { return home.xlings(std::move(args)); }
    fs::path policy_file() const { return home.dir() / "config" / "subos" / "box" / "policy.json"; }
};

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

}  // namespace

E2E SubosPolicyE2E__ConfigDeclaresOutsideTheInstanceAndStatusReportsIt{"SubosPolicyE2E.ConfigDeclaresOutsideTheInstanceAndStatusReportsIt", tag{"area:subos"}, tag{"medium"}, clause{"POL-CONFIG-STATUS"}, clause{"PLAT-STATUS-MATRIX"}, cap::xlings_bin, [] {
    Box box;
    auto c = box.run({"subos", "config", "box", "--sandbox=locked", "--json"});
    expect(fatal(eq(c.exit_code, 0))) << c.transcript();
    expect(fatal(static_cast<bool>(fs::exists(box.policy_file()))));
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "subos" / "box" / "policy.json")))
        << "the policy is not part of what it governs";
    auto ev = tk::read_file(box.home.dir() / "logs" / "subos" / "box" / "events.ndjson");
    expect(ne(ev.find("policy-change"), std::string::npos));

    auto s = box.run({"subos", "status", "box", "--json"});
    expect(fatal(eq(s.exit_code, 0))) << s.transcript();
    auto j = nlohmann::json::parse(s.out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << s.out;
    expect(eq(j["policy_source"], "file"));
    expect(eq(j["requested"]["isolation"]["net"], "none"));
    expect(eq(j["effective"]["gates"].size(), 8u));
}};

E2E SubosPolicyE2E__ADeclaredInstanceIsIsolatedHoweverItIsEntered{"SubosPolicyE2E.ADeclaredInstanceIsIsolatedHoweverItIsEntered", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-NONE"}, clause{"F5"}, clause{"F7"}, clause{"ISO-DISABLE-USERNS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-NONE"}, clause{"isolation:F5"}, clause{"isolation:F7"}, clause{"isolation:ISO-DISABLE-USERNS"}, [] {
    Box box;
    expect(fatal(eq(box.run({"subos", "config", "box", "--sandbox=locked"}).exit_code, 0)));
    // No --sandbox anywhere: the instance's declaration is what counts.
    auto r = box.run({"subos", "use", "box", "--cmd",
        "echo user=$(id -un) host=$(hostname) tz=$TZ; "
        "echo ifaces=$(tail -n +3 /proc/net/dev | cut -d: -f1 | tr -d ' ' | tr '\\n' ,); "
        "echo arp=$(tail -n +2 /proc/net/arp 2>/dev/null | wc -l); "
        "unshare -U true 2>/dev/null && echo nested=yes || echo nested=no"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    // F7: the neutral user, the persona's host name (never the instance's
    // name, which may be the user's own), UTC.
    const auto persona = nlohmann::json::parse(
        tk::read_file(box.home.dir() / "config" / "subos" / "box" / "persona.json"));
    expect(ne(r.out.find("user=user host=" + persona["hostname"].get<std::string>() + " tz=UTC"), std::string::npos)) << r.out;
    expect(ne(r.out.find("ifaces=lo,"), std::string::npos)) << r.out;                  // F5, net=none
    expect(ne(r.out.find("arp=0"), std::string::npos)) << r.out;                        // no neighbours
    expect(ne(r.out.find("nested=no"), std::string::npos)) << r.out;
}};

E2E SubosPolicyE2E__APresetIsPickedPerCallAndCanOnlyTighten{"SubosPolicyE2E.APresetIsPickedPerCallAndCanOnlyTighten", tag{"area:subos"}, tag{"medium"}, clause{"POL-SANDBOX-ALIAS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto host = box.run({"subos", "exec", "box", "--sandbox", "--", "/bin/sh", "-c",
                         "tail -n +3 /proc/net/dev | wc -l"});
    auto locked = box.run({"subos", "exec", "box", "--sandbox=locked", "--", "/bin/sh", "-c",
                           "tail -n +3 /proc/net/dev | wc -l"});
    expect(fatal(eq(locked.exit_code, 0))) << locked.transcript();
    expect(eq(trim(locked.out), "1"));
    expect(ne(trim(host.out), "")) << host.transcript();

    expect(fatal(eq(box.run({"subos", "config", "box", "--sandbox=locked"}).exit_code, 0)));
    auto looser = box.run({"subos", "exec", "box", "--net", "host", "--", "true"});
    expect(eq(looser.exit_code, 125)) << looser.transcript();
    expect(ne(looser.transcript().find("loosen"), std::string::npos));
    auto dev = box.run({"subos", "exec", "box", "--sandbox=dev", "--", "true"});
    expect(eq(dev.exit_code, 125)) << dev.transcript();
}};

E2E SubosPolicyE2E__APolicyThisVersionCannotEnforceIsRefused{"SubosPolicyE2E.APolicyThisVersionCannotEnforceIsRefused", tag{"area:subos"}, tag{"medium"}, clause{"POL-UNKNOWN-REFUSED"}, cap::xlings_bin, [] {
    Box box;
    tk::write_file(box.policy_file(), R"({"extends":"dev","isolation":{"net":"vpn"}})");
    auto r = box.run({"subos", "exec", "box", "--", "true"});
    expect(eq(r.exit_code, 125)) << r.transcript();
    expect(ne(r.transcript().find("vpn"), std::string::npos)) << r.transcript();
}};

// Where openkal alone holds a program (the home's own tools are looked for, and it has no bwrap), a program told of
// a proxy has its own loopback and never reaches the network past it, and what openkal does not give is refused before
// the program starts: what was to stay in memory is not put on a disk.
E2E SubosPolicyE2E__WhatOpenkalDoesNotGiveIsNeverLeftOut{"SubosPolicyE2E.WhatOpenkalDoesNotGiveIsNeverLeftOut", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-PROXY-CLOSED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("openkal-alone");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const std::map<std::string, std::string> home_only{{"XLINGS_TOOLS_SEARCH", "home"}};
    const auto host = nlohmann::json::parse(home.xlings({"self", "doctor", "--isolation", "--json"}, home_only).out, nullptr, false);
    if (!host.is_object() || !host["openkal"]["usable"].get<bool>()) skip("openkal holds no program here");
    if (!host["bwrap"].empty()) skip("this home has a bwrap");
    auto entered = home.xlings({"subos", "exec", "box", "--sandbox", "--", "/bin/echo", "ENTERED"}, home_only);
    expect(eq(entered.exit_code, 0)) << entered.transcript();
    auto proxied = home.xlings({"subos", "exec", "box", "--sandbox", "--net", "proxy", "--proxy", "socks5h://127.0.0.1:9", "--",
                                "/bin/sh", "-c", "tail -n +3 /proc/net/dev | wc -l"}, home_only);
    expect(eq(proxied.exit_code, 0)) << proxied.transcript();
    expect(eq(trim(proxied.out), "1")) << proxied.transcript();
    expect(fatal(eq(home.xlings({"subos", "new", "memory", "--storage", "tmpfs"}).exit_code, 0)));
    auto memory = home.xlings({"subos", "exec", "memory", "--sandbox", "--", "/bin/echo", "ENTERED"}, home_only);
    expect(ne(memory.exit_code, 0)) << memory.transcript();
    expect(!memory.out.contains("ENTERED")) << memory.transcript();
    expect(memory.transcript().contains("xlings install bwrap")) << memory.transcript();
}};

E2E SubosPolicyE2E__OnlyTheOwnerOutsideChangesThePolicy{"SubosPolicyE2E.OnlyTheOwnerOutsideChangesThePolicy", tag{"area:subos"}, tag{"medium"}, clause{"POL-DECIDE"}, clause{"EXIT-13"}, cap::xlings_bin, [] {
    Box box;
    auto r = box.home.xlings({"subos", "config", "box", "--net", "host"},
                             {{"XLINGS_SUBOS_MODE", "sandbox"}});
    expect(eq(r.exit_code, 13)) << r.transcript();
    expect(ne(r.transcript().find("E_PERMISSION"), std::string::npos));
    expect(!static_cast<bool>(fs::exists(box.policy_file())));
}};

namespace {
// A unix socket in the abstract namespace -- what an X server listens on
// (@/tmp/.X11-unix/X0) and what a mount namespace does not hide (#640 F2).
const char* kAbstractProbe =
    "import socket,sys\n"
    "s=socket.socket(socket.AF_UNIX)\n"
    "try:\n s.connect('\\0' + sys.argv[1]); print('REACHED')\n"
    "except OSError as e: print('BLOCKED', e.errno)\n";
}

E2E SubosPolicyE2E__TheHostsAbstractSocketsAreOutOfReachWithAPrivateNetwork{"SubosPolicyE2E.TheHostsAbstractSocketsAreOutOfReachWithAPrivateNetwork", tag{"area:subos"}, tag{"medium"}, clause{"F2"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F2"}, [] {
    Box box;
    // The host listens on an abstract socket, as an X server does.
    const auto name = std::format("xlings-f2-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    tk::RunOptions server;
    server.argv = {"/usr/bin/python3", "-c",
                   "import socket,sys,time\ns=socket.socket(socket.AF_UNIX)\n"
                   "s.bind('\\0'+sys.argv[1]); s.listen(); time.sleep(20)", name};
    server.env = {{"PATH", "/usr/bin:/bin"}};
    server.timeout = std::chrono::seconds(25);
    std::thread t([&] { (void)tk::run(server); });
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    auto dev = box.run({"subos", "exec", "box", "--sandbox", "--", "python3", "-c", kAbstractProbe, name});
    auto locked = box.run({"subos", "exec", "box", "--sandbox=locked", "--", "python3", "-c",
                           kAbstractProbe, name});
    t.detach();
    if (dev.out.find("No such file") != std::string::npos) skip((std::ostringstream{} << "no python3").str());
    // dev shares the host's network namespace and says so in the design: only
    // a private network hides the abstract namespace.
    expect(ne(dev.out.find("REACHED"), std::string::npos)) << dev.transcript();
    expect(ne(locked.out.find("BLOCKED"), std::string::npos)) << locked.transcript();
}};

E2E SubosPolicyE2E__NatGivesAPrivateNetworkThroughPasta{"SubosPolicyE2E.NatGivesAPrivateNetworkThroughPasta", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-NAT"}, clause{"F5"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pasta, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-NAT"}, clause{"isolation:F5"}, [] {
    Box box;
    auto r = box.run({"subos", "exec", "box", "--sandbox=private", "--", "/bin/sh", "-c",
        "echo ifaces=$(tail -n +3 /proc/net/dev | cut -d: -f1 | tr -d ' ' | sort | tr '\\n' ,); "
        "echo host=$(hostname)"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    // The persona's host name, never the instance's (Luban design §C4).
    const auto persona = nlohmann::json::parse(
        tk::read_file(box.home.dir() / "config" / "subos" / "box" / "persona.json"));
    expect(ne(r.out.find("host=" + persona["hostname"].get<std::string>()), std::string::npos)) << r.out;
    // lo and pasta's tap: a network of its own, not the host's interfaces.
    auto line = r.out.substr(r.out.find("ifaces="));
    expect(ne(line.find("lo,"), std::string::npos)) << r.out;
    expect(eq(std::ranges::count(line.substr(0, line.find('\n')), ','), 2)) << r.out;
}};

E2E SubosPolicyE2E__MountsMapHostPathsReadWriteOrReadOnly{"SubosPolicyE2E.MountsMapHostPathsReadWriteOrReadOnly", tag{"area:subos"}, tag{"medium"}, clause{"ISO-MOUNT"}, clause{"ISO-GRANTS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-MOUNT"}, clause{"isolation:ISO-GRANTS"}, [] {
    Box box;
    auto work = box.home.root() / "work";
    auto ref = box.home.root() / "ref";
    fs::create_directories(work);
    fs::create_directories(ref);
    tk::write_file(ref / "README", "read me");
    tk::write_file(box.home.root() / "agent.sock", "");
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox",
        "--mount", work.string() + ":/work",
        "--mount", ref.string() + ":/ref:ro",
        "--allow", "ssh-agent", "--",
        "/bin/sh", "-c",
        "echo made > /work/out && echo WROTE-WORK; "
        "cat /ref/README; echo; touch /ref/x 2>/dev/null && echo WROTE-REF || echo REF-RO; "
        "echo sock=$SSH_AUTH_SOCK; test -e $SSH_AUTH_SOCK && echo SOCK-THERE"},
        {{"SSH_AUTH_SOCK", (box.home.root() / "agent.sock").string()}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(ne(r.out.find("WROTE-WORK"), std::string::npos)) << r.out;
    expect(eq(tk::read_file(work / "out"), "made\n"));
    expect(ne(r.out.find("read me"), std::string::npos)) << r.out;
    expect(ne(r.out.find("REF-RO"), std::string::npos)) << r.out;
    expect(ne(r.out.find("sock=/tmp/.xlings-ssh-agent"), std::string::npos)) << r.out;
    expect(ne(r.out.find("SOCK-THERE"), std::string::npos)) << r.out;

    auto home = box.home.xlings({"subos", "exec", "box", "--sandbox", "--mount",
                                 box.home.dir().string() + ":/x", "--", "true"});
    expect(eq(home.exit_code, 125)) << home.transcript();
}};

namespace {
// A subos-policy package as a local recipe: no download, the install hook
// writes the payload's policy.json.
// `versions` is what the index offers, the last one newest.
std::string policy_recipe(std::vector<std::string> versions, std::string_view policy_json) {
    std::string offered = std::format(R"(["latest"] = {{ ref = "{}" }})", versions.back());
    for (auto& v : versions) offered += std::format(R"(, ["{}"] = {{}})", v);
    return std::format(R"LUA(package = {{
    spec = "1",
    name = "policy-ci",
    description = "a SubOS policy package (test fixture)",
    type = "subos-policy",
    archs = {{"x86_64", "aarch64"}},
    status = "dev",
    xpm = {{
        linux   = {{ {0} }},
        macosx  = {{ {0} }},
        windows = {{ {0} }},
    }},
}}
import("xim.libxpkg.pkginfo")
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(dir)
    local f = io.open(path.join(dir, "policy.json"), "w")
    if not f then return false end
    f:write('{1}')
    f:close()
    return true
end
)LUA", offered, policy_json);
}
}  // namespace

E2E SubosPolicyE2E__APolicyPackageIsSelectedLockedAndUpgradedByTheOwner{"SubosPolicyE2E.APolicyPackageIsSelectedLockedAndUpgradedByTheOwner", tag{"area:subos"}, tag{"slow"}, clause{"POL-PACK"}, cap::xlings_bin, cap::network, [] {   // install syncs the index first
    Box box;
    const auto recipe = box.home.root() / "policy-ci.lua";
    tk::write_file(recipe, policy_recipe({"1.0.0"},
        R"({"extends":"private","isolation":{"net":"none"},"permissions":{"fetch":{"default":"deny"}}})"));
    expect(fatal(eq(box.run({"config", "--add-xpkg", recipe.string()}).exit_code, 0)));

    auto select = box.run({"subos", "config", "box", "--sandbox", "local:policy-ci@1"});
    expect(fatal(eq(select.exit_code, 0))) << select.transcript();
    // The owner is shown what the package changes against the preset it builds on.
    expect(ne(select.transcript().find("compared with the built-in private"), std::string::npos))
        << select.transcript();
    auto doc = nlohmann::json::parse(tk::read_file(box.policy_file()));
    expect(eq(doc["extends"], "local:policy-ci@1"));
    expect(eq(doc["resolved"]["from"], "local:policy-ci@1.0.0"));
    expect(eq(doc["resolved"]["sha256"].get<std::string>().size(), 64u));
    expect(eq(doc["isolation"]["net"], "none"));
    expect(eq(doc["permissions"]["fetch"]["default"], "deny"));

    // A newer package changes nothing until the owner asks.
    tk::write_file(recipe, policy_recipe({"1.0.0", "1.1.0"},
        R"({"extends":"private","isolation":{"net":"none"},"observe":{"level":"full"}})"));
    expect(fatal(eq(box.run({"config", "--add-xpkg", recipe.string()}).exit_code, 0)));
    auto status = box.run({"subos", "status", "box", "--json"});
    auto s = nlohmann::json::parse(status.out, nullptr, false);
    expect(fatal(!static_cast<bool>(s.is_discarded()))) << status.transcript();
    expect(eq(s["requested"]["resolved"]["from"], "local:policy-ci@1.0.0"));

    auto upgrade = box.run({"subos", "config", "box", "--policy-upgrade"});
    expect(fatal(eq(upgrade.exit_code, 0))) << upgrade.transcript();
    expect(ne(upgrade.transcript().find("local:policy-ci@1.1.0"), std::string::npos)) << upgrade.transcript();
    doc = nlohmann::json::parse(tk::read_file(box.policy_file()));
    expect(eq(doc["resolved"]["from"], "local:policy-ci@1.1.0"));
    expect(eq(doc["observe"]["level"], "full"));

    // A system install may limit where packages come from.
    const auto sys = box.home.root() / "etc-xlings.json";
    tk::write_file(sys, R"({"subos_policy_sources":["xim:*"]})");
    auto refused = box.home.xlings({"subos", "config", "box", "--sandbox", "local:policy-ci"},
                                   {{"XLINGS_SYSTEM_CONFIG", sys.string()}});
    expect(eq(refused.exit_code, 13)) << refused.transcript();

    // A package extending another package is not a policy this version takes.
    tk::write_file(recipe, policy_recipe({"1.0.0", "1.1.0", "1.2.0"}, R"({"extends":"xim:other@1"})"));
    expect(fatal(eq(box.run({"config", "--add-xpkg", recipe.string()}).exit_code, 0)));
    auto chained = box.run({"subos", "config", "box", "--policy-upgrade"});
    expect(ne(chained.exit_code, 0)) << chained.transcript();
    expect(eq(nlohmann::json::parse(tk::read_file(box.policy_file()))["resolved"]["from"], "local:policy-ci@1.1.0")) << "a refused upgrade leaves the policy alone";

    // The parts of a reference are names, never paths.
    expect(eq(box.run({"subos", "config", "box", "--sandbox", "local:../../etc@1"}).exit_code, 2));
}};

E2E SubosPolicyE2E__DoctorSaysWhatEachInstanceCanDoHere{"SubosPolicyE2E.DoctorSaysWhatEachInstanceCanDoHere", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-DOCTOR"}, clause{"ISO-PROBE-SAME-SPEC"}, cap::xlings_bin, [] {
    Box box;
    expect(fatal(eq(box.run({"subos", "new", "broken"}).exit_code, 0)));
    tk::write_file(box.home.dir() / "config" / "subos" / "broken" / "policy.json",
                   R"({"isolation":{"net":"vpn"}})");
    auto r = box.run({"subos", "doctor", "--json"});
    expect(eq(r.exit_code, 1)) << "an unreadable policy is an error\n" << r.transcript();
    auto j = nlohmann::json::parse(r.out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << r.transcript();
    expect(eq(j["gates"].size(), 8u));
    std::map<std::string, std::map<std::string, std::string>> level;   // instance -> check -> level
    for (auto& inst : j["instances"])
        for (auto& f : inst["findings"])
            level[inst["instance"]][f["check"]] = f["level"];
    expect(eq(level["box"]["policy"], "ok"));
    expect(eq(level["broken"]["policy"], "error"));
    expect(eq(level["broken"]["enters"], "error")) << "entry refuses while the policy cannot be read";
    // The probe is the entry: the same spec, run with `true`.
    if (tk::probe("sandbox") == std::nullopt) {
        // ok, or warn where what the platform cannot give is listed (macOS,
        // Windows: home redirection only) -- entered either way.
        expect(ne(level["box"]["enters"], "error")) << r.out;
        expect(ne(r.out.find("entered"), std::string::npos)) << r.out;
    }

    // One instance, and a healthy one is exit 0.
    auto one = box.run({"subos", "doctor", "box"});
    expect(eq(one.exit_code, 0)) << one.transcript();
    expect(ne(one.out.find("subos box"), std::string::npos)) << one.out;
    expect(eq(one.out.find("subos broken"), std::string::npos)) << one.out;
}};

// How isolated an instance is, said once when it is made: every later entry
// is that, without being told; a copy is isolated as its source was.
E2E SubosPolicyE2E__IsolationIsDeclaredWhenTheInstanceIsMade{"SubosPolicyE2E.IsolationIsDeclaredWhenTheInstanceIsMade", tag{"area:subos"}, tag{"medium"}, clause{"POL-DECLARE-AT-NEW"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("declare-at-new");
    home.seed_sandbox_backend();
    auto made = home.xlings({"subos", "new", "agent", "--sandbox=locked"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    const auto file = home.dir() / "config" / "subos" / "agent" / "policy.json";
    expect(fatal(static_cast<bool>(fs::exists(file))));
    expect(eq(nlohmann::json::parse(tk::read_file(file))["extends"], "locked"));
    expect(ne(tk::read_file(home.dir() / "logs" / "subos" / "agent" / "events.ndjson").find("policy-change"), std::string::npos)) << "the declaration is audited";

    expect(fatal(eq(home.xlings({"subos", "new", "copy", "--from", "agent"}).exit_code, 0)));
    const auto copied = home.dir() / "config" / "subos" / "copy" / "policy.json";
    expect(fatal(static_cast<bool>(fs::exists(copied)))) << "a copy is isolated as its source was";
    expect(eq(nlohmann::json::parse(tk::read_file(copied))["extends"], "locked"));

    expect(eq(home.xlings({"subos", "new", "bad", "--sandbox=vpn"}).exit_code, 1));
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos" / "bad")));

    // No --sandbox on the entry: the declaration is what counts.
    if (tk::probe("sandbox") == std::nullopt && tk::probe("linux") == std::nullopt) {
        // Inside the declared sandbox the host's name is not the one seen.
        auto r = home.xlings({"subos", "use", "agent", "--cmd", "hostname"});
        expect(eq(r.exit_code, 0)) << r.transcript();
        std::string host;
        std::getline(std::ifstream("/proc/sys/kernel/hostname"), host);
        auto inside = r.out;
        while (!inside.empty() && (inside.back() == '\n' || inside.back() == '\r')) inside.pop_back();
        expect(!static_cast<bool>(inside.empty())) << r.transcript();
        expect(ne(inside, host)) << "entered without its sandbox\n" << r.transcript();
    }
}};
