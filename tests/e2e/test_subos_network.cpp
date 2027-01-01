import luban.testkit;
import std;
import nlohmann.json;
import luban.platform;
import luban.subos.confine;
import luban.subos.door;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

bool read_exact(luban::platform::TcpStream& connection, std::span<char> output) {
    while (!output.empty()) {
        const auto read = connection.receive(output, std::chrono::seconds(3));
        if (!read || *read == 0) return false;
        output = output.subspan(*read);
    }
    return true;
}

struct ProxyFixture {
    luban::platform::LoopbackListener listener;
    std::jthread worker;
    std::mutex mutex;
    std::vector<std::string> domains;
    std::atomic<unsigned> connections { 0 };
    std::string error;
    ProxyFixture() {
        auto opened = luban::platform::LoopbackListener::open();
        if (!opened) throw std::runtime_error(opened.error());
        listener = std::move(*opened);
        worker = std::jthread([this](std::stop_token stop) {
            while (!stop.stop_requested()) {
                auto accepted = listener.accept(std::chrono::milliseconds(50));
                if (!accepted) { error = accepted.error(); return; }
                if (!accepted->has_value()) continue;
                ++connections;
                auto& stream = **accepted;
                std::array<char, 3> greeting{};
                if (!read_exact(stream, greeting) || greeting != std::array<char, 3>{5, 1, 0}) {
                    error = "invalid SOCKS greeting"; return;
                }
                if (!stream.send_all(std::string{5, 0}, std::chrono::seconds(2))) { error = "send method"; return; }
                std::array<char, 5> header{};
                if (!read_exact(stream, header) || header[0] != 5 || header[1] != 1 || header[3] != 3) {
                    error = "target domain was not passed to SOCKS"; return;
                }
                std::string name(static_cast<unsigned char>(header[4]), '\0');
                std::array<char, 2> port{};
                if (!read_exact(stream, name) || !read_exact(stream, port)) { error = "incomplete target"; return; }
                {
                    std::lock_guard guard{mutex};
                    domains.push_back(name);
                }
                const std::string reply{5, 0, 0, 1, 0, 0, 0, 0, 0, 0};
                if (!stream.send_all(reply, std::chrono::seconds(2))) { error = "send SOCKS reply"; return; }
                std::string request;
                std::array<char, 1024> bytes{};
                while (request.find("\r\n\r\n") == std::string::npos && request.size() < 8192) {
                    const auto read = stream.receive(bytes, std::chrono::seconds(3));
                    if (!read || *read == 0) { error = "incomplete HTTP request"; return; }
                    request.append(bytes.data(), *read);
                }
                const std::string body { "through-declared-proxy" };
                if (!stream.send_all(std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",
                    body.size(), body), std::chrono::seconds(2))) { error = "send HTTP fixture"; return; }
            }
        });
    }
    ~ProxyFixture() { finish(); }
    std::string url() const { return "socks5h://127.0.0.1:" + std::to_string(listener.port()); }
    void finish() { worker.request_stop(); if (worker.joinable()) worker.join(); }
};

struct Box {
    tk::Home home = tk::Home::isolated("proxy-network");
    Box() {
        home.seed_sandbox_backend();
        const auto created = home.xlings({"subos", "new", "box"});
        if (created.exit_code != 0) expect(false) << created.transcript();
    }
    std::vector<nlohmann::json> events() const {
        return home.xlings({"subos", "log", "box", "--json", "-n", "1000"}).json_lines();
    }
};

}  // namespace

E2E SubosNetworkE2E__ProxyHasOneExitAndPassesTheUnresolvableDomainToThatExit{"SubosNetworkE2E.ProxyHasOneExitAndPassesTheUnresolvableDomainToThatExit", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-PROXY"}, clause{"OBS-NET"}, clause{"OBS-EXEC"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-PROXY"}, clause{"isolation:OBS-NET"}, clause{"isolation:OBS-EXEC"}, [] {
    if (!fs::is_regular_file("/usr/bin/curl")) skip((std::ostringstream{} << "curl HTTP probe unavailable").str());
    ProxyFixture proxy;
    Box box;
    const auto configured = box.home.xlings({"subos", "config", "box", "--sandbox", "dev", "--proxy", proxy.url(),
                                            "--observe", "full"});
    expect(fatal(eq(configured.exit_code, 0))) << configured.transcript();
    const auto proxied = box.home.xlings({"subos", "exec", "box", "--", "/usr/bin/curl", "--max-time", "10",
        "--silent", "--show-error", "http://must-not-resolve-on-host.invalid/payload"});
    expect(fatal(eq(proxied.exit_code, 0))) << proxied.transcript();
    expect(eq(proxied.out, "through-declared-proxy"));
    {
        std::lock_guard guard{proxy.mutex};
        expect(fatal(eq(proxy.domains.size(), 1)));
        expect(eq(proxy.domains.front(), "must-not-resolve-on-host.invalid"));
    }
    auto host = luban::platform::LoopbackListener::open();
    expect(fatal(static_cast<bool>(host))) << host.error();
    // Clearing ALL_PROXY/NO_PROXY changes client behavior, not the namespace.
    const auto refused = box.home.xlings({"subos", "exec", "box", "--", "/usr/bin/curl", "--noproxy", "*",
        "--connect-timeout", "1", "--max-time", "2", "--silent", "--show-error",
        "http://127.0.0.1:" + std::to_string(host->port()) + "/host-secret"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    const auto incoming = host->accept(std::chrono::milliseconds(20));
    expect(fatal(static_cast<bool>(incoming)));
    expect(!static_cast<bool>(incoming->has_value())) << "namespace must hide the host's loopback service";
    const auto bypass = box.home.xlings({"subos", "exec", "box", "--", "/bin/bash", "-c",
        "if echo leak >/dev/tcp/198.51.100.7/80; then exit 10; fi; "
        "if echo dns-leak >/dev/udp/198.51.100.7/53; then exit 11; fi; "
        "echo interfaces; tail -n +3 /proc/net/dev; echo routes; cat /proc/net/route"});
    expect(fatal(eq(bypass.exit_code, 0))) << bypass.transcript();
    expect(ne(bypass.out.find("lo:"), std::string::npos));
    expect(eq(bypass.out.find("eth"), std::string::npos));
    expect(eq(bypass.out.find("tap"), std::string::npos));
    bool attempted { false }, accepted { false }, executed { false }, notified { false };
    for (const auto& event : box.events()) {
        if (event.value("kind", "") == "exec" && event.value("path", "").find("curl") != std::string::npos)
            executed = true;
        if (event.value("kind", "") == "net" && event.value("event", "") == "net-attempt") {
            notified = true;
            expect(eq(event.value("mode", ""), "proxy"));
        }
        if (event.value("event", "") == "connect-attempt") {
            attempted = true;
            expect(eq(event["target"], "must-not-resolve-on-host.invalid"));
            expect(eq(event["remote_dns"], true));
        }
        if (event.value("event", "") == "proxy-result") accepted = event.value("reason", "") == "accepted";
    }
    expect(static_cast<bool>(attempted));
    expect(static_cast<bool>(accepted));
    expect(static_cast<bool>(executed)) << "full observation must acknowledge curl's exec syscall";
    expect(static_cast<bool>(notified)) << "the same listener must report proxy namespace network syscalls";
    proxy.finish();
    expect(static_cast<bool>(proxy.error.empty())) << proxy.error;
    expect(eq(proxy.connections.load(), 1)) << "direct probes cannot reach the proxy by bypassing the gate";
}};

// A hook's worker under net=proxy (session family design C1, S2b): started through luban.subos.confine,
// it runs the loopback gateway in the namespace bwrap made and hands each client over the bridge it
// was given as a handle; the one exit is still the declared proxy.
E2E SubosNetworkE2E__AHooksWorkerReachesTheNetworkOnlyThroughTheDeclaredProxy{"SubosNetworkE2E.AHooksWorkerReachesTheNetworkOnlyThroughTheDeclaredProxy", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-PROXY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-PROXY"}, [] {
    if (!fs::is_regular_file("/usr/bin/curl")) skip((std::ostringstream{} << "curl HTTP probe unavailable").str());
    ProxyFixture proxy;
    Box box;
    const auto configured = box.home.xlings({"subos", "config", "box", "--sandbox", "dev", "--proxy", proxy.url()});
    expect(fatal(eq(configured.exit_code, 0))) << configured.transcript();
    const auto script = box.home.root() / "fetch.lua";
    tk::write_file(script,
        "function xpkg_main()\n"
        " local p = assert(io.popen([[/usr/bin/curl --max-time 10 --silent --show-error "
        "http://must-not-resolve-on-host.invalid/payload]]))\n"
        " local body = p:read('*a'); p:close()\n"
        " assert(body == 'through-declared-proxy', 'the hook did not reach the declared proxy: ' .. body)\n"
        "end\n");
    const auto run = box.home.xlings({"script", script.string()}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(eq(run.exit_code, 0)) << run.transcript();
    proxy.finish();
    expect(static_cast<bool>(proxy.error.empty())) << proxy.error;
    std::lock_guard guard{proxy.mutex};
    expect(fatal(eq(proxy.domains.size(), 1)));
    expect(eq(proxy.domains.front(), "must-not-resolve-on-host.invalid"));
}};

E2E SubosNetworkE2E__NatAuditsConnectAndDnsPortRequestsBeforeContinuing{"SubosNetworkE2E.NatAuditsConnectAndDnsPortRequestsBeforeContinuing", tag{"area:subos"}, tag{"medium"}, clause{"OBS-NET"}, clause{"ISO-NET-NAT"}, clause{"OBS-EXEC"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pasta, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:OBS-NET"}, clause{"isolation:ISO-NET-NAT"}, clause{"isolation:OBS-EXEC"}, [] {
    Box box;
    const auto run = box.home.xlings({"subos", "exec", "box", "--sandbox=private", "--observe", "full",
        "--", "/bin/bash", "-c", "echo dns >/dev/udp/127.0.0.1/53 || true"});
    expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    bool request { false }, executed { false };
    for (const auto& event : box.events()) {
        if (event.value("kind", "") == "exec" && event.value("path", "").find("bash") != std::string::npos)
            executed = true;
        if (event.value("kind", "") != "net" || event.value("event", "") != "net-attempt" ||
            event.value("address", "") != "127.0.0.1") continue;
        request = true;
        expect(eq(event["mode"], "nat"));
        expect(eq(event["port"], 53));
        expect(eq(event["result"], "unknown")) << "notification CONTINUE proves only a request";
    }
    expect(static_cast<bool>(request));
    expect(static_cast<bool>(executed)) << "full observation must acknowledge bash's exec syscall";
}};

// xlings#732: started as root in the initial user namespace, passt drops to
// nobody before it joins a namespace, and nobody cannot open the user
// namespace root made -- `net=nat` exited 125 for every root supervisor (a
// WSL 2 carrier runs everything as root). pasta now runs as the namespace's
// owner. Run here as root through sudo when the lane is not root already, on a
// home and a binary root owns, as a carrier's are: root inside the sandbox's
// user namespace has no capability over the runner's own files -- which is
// also why it needs the release client (static-xlings): a development build's
// runtime is in the runner's home.
E2E SubosNetworkE2E__NatAsRootJoinsTheNamespaceAsItsOwner{"SubosNetworkE2E.NatAsRootJoinsTheNamespaceAsItsOwner", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-NAT-ROOT"}, clause{"ISO-NET-NAT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::static_xlings, cap::sandbox, cap::pasta, cap::sudo, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-NAT-ROOT"}, clause{"isolation:ISO-NET-NAT"}, [] {
    Box box;
    const auto args = std::vector<std::string>{"subos", "exec", "box", "--sandbox=private", "--",
                                               "/bin/sh", "-c", "tail -n +3 /proc/net/dev"};
    tk::RunResult run;
    if (luban::subos::door::is_admin()) {
        run = box.home.xlings(args);
    } else {
        // Named `xlings`: a binary of another name runs as the shim of that
        // name. Outside the home's bin, which is the home's own entry.
        const auto bin = box.home.root() / "under-test" / "xlings";
        fs::create_directories(bin.parent_path());
        tk::place_entry(bin);
        const auto sudo = [&](std::vector<std::string> argv) {
            tk::RunOptions o;
            o.argv = {"sudo", "-n"};
            o.argv.insert(o.argv.end(), argv.begin(), argv.end());
            o.env = box.home.env();
            o.cwd = "/";
            return tk::run(o);
        };
        const auto owner = std::format("{}:{}", luban::subos::door::user_ids().uid, luban::subos::door::user_ids().gid);
        expect(fatal(eq(sudo({"chown", "-R", "0:0", box.home.root().string()}).exit_code, 0)));
        std::vector<std::string> argv{"env"};
        for (const auto& [key, value] : box.home.env()) argv.push_back(key + "=" + value);
        argv.push_back(bin.string());
        argv.insert(argv.end(), args.begin(), args.end());
        run = sudo(argv);
        // Back to the test's user, so the home is removed like any other.
        (void)sudo({"chown", "-R", owner, box.home.root().string()});
    }
    expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    expect(eq(run.transcript().find("pasta could not set up the network"), std::string::npos))
        << run.transcript();
    // pasta's interface is in the namespace beside the loopback: the network
    // is there, not only `lo`.
    expect(ge(std::ranges::count(run.out, '\n'), 2)) << run.transcript();
}};

// openkal gives a start a network of its own (its clause 7.28), and pasta joins that one: an environment
// that asks for no more than openkal holds is entered without bwrap, and reaches the network.
E2E SubosNetworkE2E__NatIsHeldByOpenkalWhereItHoldsTheRest{"SubosNetworkE2E.NatIsHeldByOpenkalWhereItHoldsTheRest", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-NAT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::pasta, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-NAT"}, [] {
    if (const auto missing = luban::subos::confine::cannot_hold(); !missing.empty()) skip("openkal holds no program here: " + missing);
    Box box;
    const auto run = box.home.xlings({"subos", "exec", "box", "--sandbox=dev", "--net", "nat", "--", "/bin/sh", "-c", "tail -n +3 /proc/net/dev"});
    expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    expect(ge(std::ranges::count(run.out, '\n'), 2)) << run.transcript();
    const auto events = box.events();
    const auto start = std::ranges::find(events, "session-start", [](const auto& e) { return e.value("event", ""); });
    expect(fatal(start != events.end()));
    expect(eq(start->value("backend", ""), "openkal"));
}};

// The host's resolver is often on its loopback (systemd-resolved's 127.0.0.53), which a network of its
// own does not reach: names are asked of pasta there, which asks it.
E2E SubosNetworkE2E__NamesAreResolvedInAPrivateNetwork{"SubosNetworkE2E.NamesAreResolvedInAPrivateNetwork", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-NAT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pasta, cap::network, resource{"serial:sandbox"}, [] {
    Box box;
    for (const auto* preset : {"--sandbox=private", "--sandbox=dev"}) {
        const auto run = box.home.xlings({"subos", "exec", "box", preset, "--net", "nat", "--", "getent", "hosts", "github.com"});
        expect(eq(run.exit_code, 0)) << preset << "\n" << run.transcript();
        expect(ne(run.out.find("github.com"), std::string::npos)) << preset << "\n" << run.transcript();
    }
}};

// Where the system lets only programs with a rule make a user namespace (Ubuntu's AppArmor), the
// one-time setup gives the rule to bwrap. The network of net=nat is therefore bwrap's to make: one a
// program of xlings made was refused there, and every private environment ended with 125.
E2E SubosNetworkE2E__NatNeedsNoOtherProgramThanTheOneTheSystemLetsMakeNamespaces{"SubosNetworkE2E.NatNeedsNoOtherProgramThanTheOneTheSystemLetsMakeNamespaces", tag{"area:subos"}, tag{"medium"}, clause{"ISO-NET-NAT-RESTRICTED"}, clause{"ISO-NET-NAT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pasta, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ISO-NET-NAT-RESTRICTED"}, clause{"isolation:ISO-NET-NAT"}, [] {
    if (!tk::read_file("/proc/sys/kernel/apparmor_restrict_unprivileged_userns").starts_with("1"))
        skip("this system lets every program make a user namespace");
    Box box;
    const auto run = box.home.xlings({"subos", "exec", "box", "--sandbox=private", "--", "/bin/sh", "-c", "tail -n +3 /proc/net/dev"});
    expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    expect(ge(std::ranges::count(run.out, '\n'), 2)) << run.transcript();
}};

// A session at a terminal is started in the background and then joined. What stopped it is said at
// that terminal: the words of the supervisor, which has none of its own, and of the program that
// could not set the network up.
E2E SubosNetworkE2E__ASessionThatDoesNotStartSaysWhyAtTheTerminal{"SubosNetworkE2E.ASessionThatDoesNotStartSaysWhyAtTheTerminal", tag{"area:subos"}, tag{"medium"}, clause{"SES-START-REASON"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pasta, cap::pty, resource{"serial:sandbox"}, [] {
    Box box;
    const auto pasta = box.home.dir() / "data" / "xpkgs" / "xim-x-passt" / "0.0.0-refuses" / "bin" / "pasta";
    tk::write_file(pasta, "#!/bin/sh\necho 'a word before' >&2\necho 'no address to give' >&2\nexit 7\n");
    fs::permissions(pasta, fs::perms::owner_all);
    const auto refused = [&](std::vector<std::string> argv, bool terminal) {
        tk::RunOptions o;
        o.argv = std::move(argv);
        o.pty = terminal;
        o.timeout = std::chrono::seconds(60);
        const auto run = box.home.xlings(o);
        expect(eq(run.exit_code, 125)) << run.transcript();
        expect(ne(run.transcript().find("pasta could not set up the network"), std::string::npos)) << run.transcript();
        expect(ne(run.transcript().find("no address to give"), std::string::npos)) << run.transcript();
    };
    refused({"subos", "use", "box", "--sandbox=private"}, true);
    refused({"subos", "start", "box", "--sandbox=private"}, false);
    refused({"subos", "exec", "box", "--sandbox=private", "--", "/bin/true"}, false);
}};
