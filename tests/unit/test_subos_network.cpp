import luban.testkit;
import std;
import luban.platform;
import luban.subos.network;
import luban.subos.policy;
import luban.subos.spec;
import luban.subos.caps;
import luban.subos.backend.provider;
import luban.subos.backend;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace network = luban::subos::network;
namespace tk = luban::testkit;
namespace policy = luban::subos::policy;
namespace spec = luban::subos::spec;

UTest SubosNetwork__ProxyUrlsRejectCredentialsAndNonRemoteDnsSchemes{"SubosNetwork.ProxyUrlsRejectCredentialsAndNonRemoteDnsSchemes", tag{"area:subos"}, [] {
    for (const auto* url : {"http://proxy:80", "socks5://proxy:1080", "socks5h://user:secret@proxy:1080",
                            "socks5h://proxy:0", "socks5h://proxy:65536", "socks5h://proxy:80/path"})
        expect(!static_cast<bool>(luban::subos::network::parse_proxy(url))) << url;
    const auto ipv6 = luban::subos::network::parse_proxy("socks5h://[::1]:1080");
    expect(fatal(static_cast<bool>(ipv6)));
    expect(eq(ipv6->host, "::1"));
    expect(eq(ipv6->port, 1080));
    auto pinned = luban::subos::policy::preset(luban::subos::policy::Preset::Dev);
    pinned.net = luban::subos::policy::Net::Proxy;
    pinned.proxy = "socks5h://declared:1080";
    expect(!static_cast<bool>(luban::subos::policy::apply(pinned, {.proxy = "socks5h://other:1080"})));
    expect(static_cast<bool>(luban::subos::policy::apply(pinned, {.proxy = pinned.proxy})));
}};

// bwrap makes the proxy's network namespace (only lo): on a host restricting
// unprivileged user namespaces only the bwrap its setup exempts may.
UTest SubosNetwork__BwrapMakesTheProxyNamespaceAndTheCompilerRoutesThroughTheGateway{"SubosNetwork.BwrapMakesTheProxyNamespaceAndTheCompilerRoutesThroughTheGateway", tag{"area:subos"}, [] {
    auto requested = luban::subos::policy::preset(luban::subos::policy::Preset::Dev);
    requested.net = luban::subos::policy::Net::Proxy;
    requested.proxy = "socks5h://proxy.example:1080";
    luban::subos::caps::Caps caps;
    caps.platform = "linux";
    caps.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/bwrap", .usable = true};
    caps.userns = true;
    const auto compiled = luban::subos::backend::compile(requested, {.home = "/h"}, caps,
        {.instance = "box", .instance_dir = "/h/subos/box", .argv = {"true"},
         .host_exists = [](std::string_view) { return true; }});
    expect(fatal(static_cast<bool>(compiled)));
    expect(static_cast<bool>(compiled->unshare_net));
    expect(static_cast<bool>(compiled->net_proxy));
    expect(!static_cast<bool>(compiled->net_nat));
    expect(eq(compiled->env.at("ALL_PROXY"), "socks5h://127.0.0.1:1080"));
    const auto argv = luban::subos::backend::provider::bwrap_argv(*compiled);
    expect(ne(std::ranges::find(argv, "--unshare-net"), argv.end()));
    expect(eq(compiled->describe()["net"]["dns"], "remote"));
    for (const auto* other : {"macos", "windows"}) {
        caps.platform = other;
        requested.needs["net"] = luban::subos::policy::Need::Must;
        expect(!static_cast<bool>(luban::subos::backend::compile(requested, {.home = "/h"}, caps,
            {.instance = "box", .instance_dir = "/h/subos/box", .host_exists = [](std::string_view) { return true; }})));
    }
}};

UTest SubosNetwork__AuditRefusalPrecedesAnyDialOfTheDeclaredProxy{"SubosNetwork.AuditRefusalPrecedesAnyDialOfTheDeclaredProxy", tag{"area:subos"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto upstream = luban::platform::LoopbackListener::open();
    expect(fatal(static_cast<bool>(upstream))) << upstream.error();
    auto resolved = luban::subos::network::resolve_proxy("socks5h://127.0.0.1:" + std::to_string(upstream->port()));
    expect(fatal(static_cast<bool>(resolved))) << resolved.error();
    luban::subos::network::Relay relay{std::move(*resolved)};
    const auto listening = luban::platform::network::listen_loopback(0);
    expect(fatal(static_cast<bool>(listening))) << listening.error();
    struct Owned { int fd; ~Owned() { luban::platform::close_fd(fd); } } listener{*listening};
    const auto port = luban::platform::network::bound_port(listener.fd);
    expect(fatal(static_cast<bool>(port)));
    std::atomic<bool> done { false };
    std::string clientError;
    std::jthread client([&] {
        auto socket = luban::platform::TcpStream::connect_loopback(*port);
        if (!socket) { clientError = socket.error(); done = true; return; }
        const std::string greeting{'\5', '\1', '\0'};
        if (!socket->send_all(greeting, std::chrono::seconds(2))) { clientError = "send greeting"; done = true; return; }
        std::array<char, 2> method{};
        auto reply = socket->receive(method, std::chrono::seconds(2));
        if (!reply || *reply != 2 || method[1] != 0) { clientError = "invalid method reply"; done = true; return; }
        const std::string domain { "must-never-resolve.invalid" };
        std::string request{'\5', '\1', '\0', '\3', static_cast<char>(domain.size())};
        request += domain;
        request += std::string{'\0', static_cast<char>(80)};
        if (!socket->send_all(request, std::chrono::seconds(2))) clientError = "send request";
        std::array<char, 16> result{};
        const auto response = socket->receive(result, std::chrono::seconds(2));
        if (!response || *response != 0) clientError = "audit refusal must close without CONNECT acknowledgement";
        done = true;
    });
    std::vector<luban::subos::network::Event> events;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done && std::chrono::steady_clock::now() < deadline) {
        auto accepted = luban::platform::network::accept(listener.fd);
        expect(fatal(static_cast<bool>(accepted)));
        if (accepted->has_value()) expect(fatal(static_cast<bool>(relay.add(**accepted))));
        relay.tick([&](const auto& event) { events.push_back(event); return false; });
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    client.join();
    expect(static_cast<bool>(clientError.empty())) << clientError;
    expect(fatal(eq(events.size(), 1)));
    expect(eq(events[0].event, "connect-attempt"));
    expect(eq(events[0].target, "must-never-resolve.invalid"));
    expect(static_cast<bool>(events[0].remote_dns));
    const auto outbound = upstream->accept(std::chrono::milliseconds(20));
    expect(fatal(static_cast<bool>(outbound)));
    expect(!static_cast<bool>(outbound->has_value())) << "audit failure must precede the host proxy connect";
}};
