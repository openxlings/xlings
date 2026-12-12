// XBus, openbus's implementation (base/services/xbus; design 2026-10-22):
// its router passes openbus's conformance; its nodes offer, call,
// subscribe, publish and get answers through the public interface only;
// two routers linked over a pipe see each other's endpoints; a node finds
// its router again after a restart; the router says what it carries;
// every node and the router answer their process's telemetry.
import xlings.test.support;
import std;
import nlohmann.json;
import openbus;
import openbus.conformance;
import luban.xbus.router;
import luban.xbus.node;
import luban.xbus.raw;
import luban.xbus.detail.backend;
import luban.xbus.detail.conn;
import luban.telemetry;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

// A router on a thread of its own, at a local address in the test's home.
struct Running {
    std::unique_ptr<luban::xbus::Router> router;
    std::atomic<bool> stop { false };
    std::jthread thread;
    luban::xbus::Address at;
    explicit Running(const fs::path& dir, std::string root = "host/test") {
        at = luban::xbus::Address{"local", (dir / "router.sock").string()};
        router = std::make_unique<luban::xbus::Router>(luban::xbus::RouterOptions{.root = std::move(root), .listen = {at}, .log = dir / "router.ndjson"});
        if (auto l = router->listen(); !l) throw std::runtime_error(l.error());
        thread = std::jthread([this] { router->run(stop); });
    }
    ~Running() {
        stop = true;
        if (thread.joinable()) thread.join();
    }
};

struct Raw final : openbus::conformance::Connection {
    std::unique_ptr<luban::xbus::RawConnection> c;
    bool send(std::string_view b) override { return c->send(b); }
    std::optional<std::string> receive(std::chrono::milliseconds w) override { return c->receive(w); }
};

std::shared_ptr<luban::xbus::Node> node(const luban::xbus::Address& at, std::string name) {
    auto n = luban::xbus::Node::connect({.name = std::move(name), .router = at});
    if (!n) throw std::runtime_error(n.error());
    return *n;
}

}  // namespace

UTest Xbus__TheRouterPassesOpenbusConformance{"Xbus.TheRouterPassesOpenbusConformance", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-CONFORMANCE"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "the Windows backend's local sockets are checked on Windows runners").str());
    auto home = tk::Home::isolated("xbus-conformance");
    Running r(home.root());
    const auto report = openbus::conformance::check([&]() -> std::unique_ptr<openbus::conformance::Connection> {
        auto c = luban::xbus::RawConnection::connect(r.at);
        if (!c) return nullptr;
        auto raw = std::make_unique<Raw>();
        raw->c = std::move(*c);
        return raw;
    });
    for (const auto& f : report.failed) expect(false) << f;
    expect(gt(report.held, 25));
}};

UTest Xbus__NodesOfferCallSubscribeAndPublish{"Xbus.NodesOfferCallSubscribeAndPublish", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-node");
    Running r(home.root());
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    expect(eq(client->root(), "host/test"));

    // A service: three replies, streamed; who called, said.
    std::string caller_actor;
    expect(fatal(static_cast<bool>(server->offer("service/demo/count", {.verb = "count", .effect = "read"}, [&](luban::xbus::Call c) {
        caller_actor = c.actor();
        for (int k = 1; k <= 3; ++k) c.reply(std::to_string(k));
        c.end();
    }))));
    const auto parts = client->call("service/demo/count");
    expect(fatal(static_cast<bool>(parts.has_value()))) << parts.error().message;
    expect(eq(*parts, (std::vector<std::string>{"1", "2", "3"})));
    expect(eq(caller_actor, "program:client"));
    std::vector<std::string> each;
    expect(fatal(static_cast<bool>(client->call_each("service/demo/count", {}, [&](std::string_view p) { each.emplace_back(p); }))));
    expect(eq(each.size(), 3u));
    const auto missing = client->call("service/demo/nothing", {}, 2s);
    expect(fatal(!static_cast<bool>(missing.has_value())));
    expect(eq(missing.error().code, openbus::ErrorCode::not_found));
    // One node per path.
    const auto twice = client->offer("service/demo/count");
    expect(fatal(!static_cast<bool>(twice.has_value())));
    expect(eq(twice.error().code, openbus::ErrorCode::taken));

    // Resolve: this one, absolute.
    const auto found = client->resolve("**/demo/*");
    expect(fatal(static_cast<bool>(found.has_value())));
    expect(fatal(eq(found->size(), 1u)));
    expect(eq(found->front().path, "host/test/service/demo/count"));
    expect(eq(found->front().name, "server"));

    // Publish/subscribe; a retained topic's last word to a late subscriber; events.
    expect(fatal(static_cast<bool>(server->offer("topic/demo/news", {.kind = openbus::EndpointKind::topic, .retained = true}))));
    std::mutex m;
    std::condition_variable cv;
    std::vector<luban::xbus::Message> got;
    const auto sub = client->subscribe("topic/demo/*", [&](const luban::xbus::Message& msg) {
        std::lock_guard l(m);
        got.push_back(msg);
        cv.notify_all();
    });
    std::this_thread::sleep_for(100ms);
    expect(fatal(static_cast<bool>(server->publish("topic/demo/news", "first"))));
    expect(fatal(static_cast<bool>(server->event("topic/demo/tick", 42))));
    {
        std::unique_lock l(m);
        expect(fatal(static_cast<bool>(cv.wait_for(l, 3s, [&] { return got.size() >= 2; })))) << got.size();
    }
    expect(eq(got[0].body, "first"));
    expect(eq(got[0].path, "host/test/topic/demo/news"));
    expect(static_cast<bool>(got[1].event));
    expect(eq(got[1].value, 42u));
    client->unsubscribe(sub);
    std::promise<std::string> late;
    auto later = node(r.at, "late");
    later->subscribe("topic/demo/news", [&](const luban::xbus::Message& msg) { late.set_value(msg.body); });
    auto f = late.get_future();
    expect(fatal(eq(f.wait_for(3s), std::future_status::ready)));
    expect(eq(f.get(), "first"));

    // A broadcast; a ping's round trip.
    std::promise<std::string> heard;
    server->on_broadcast([&](const luban::xbus::Message& msg) { heard.set_value(msg.body); });
    expect(fatal(static_cast<bool>(client->broadcast("hello all"))));
    auto h = heard.get_future();
    expect(fatal(eq(h.wait_for(3s), std::future_status::ready)));
    expect(eq(h.get(), "hello all"));
    const auto rtt = client->ping();
    expect(fatal(static_cast<bool>(rtt.has_value())));
    expect(lt(*rtt, 50ms));

    // A node that leaves: its endpoints with it.
    server->close();
    std::this_thread::sleep_for(200ms);
    const auto after = client->call("service/demo/count", {}, 2s);
    expect(fatal(!static_cast<bool>(after.has_value())));
    expect(eq(after.error().code, openbus::ErrorCode::not_found));
}};

UTest Xbus__ANodeFindsItsRouterAgainAndSaysEverythingAgain{"Xbus.ANodeFindsItsRouterAgainAndSaysEverythingAgain", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-reconnect");
    auto r = std::make_unique<Running>(home.root());
    auto server = node(r->at, "server");
    expect(fatal(static_cast<bool>(server->offer("service/demo/up", {}, [](luban::xbus::Call c) { c.reply("yes"); c.end(); }))));
    r.reset();                                   // the router goes away
    std::this_thread::sleep_for(300ms);
    r = std::make_unique<Running>(home.root());  // and comes back at the same address
    auto client = node(r->at, "client");
    std::expected<std::vector<std::string>, luban::xbus::CallError> answer = std::unexpected(luban::xbus::CallError{});
    for (int k = 0; k < 50 && !answer; ++k) {
        answer = client->call("service/demo/up", {}, 1s);
        if (!answer) std::this_thread::sleep_for(100ms);
    }
    expect(fatal(static_cast<bool>(answer.has_value()))) << "the server offered again by itself";
    expect(eq(answer->front(), "yes"));
}};

UTest Xbus__APatientNodeWaitsForItsRouter{"Xbus.APatientNodeWaitsForItsRouter", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-patient");
    const luban::xbus::Address at{"local", (home.root() / "router.sock").string()};
    // A program that starts before the bus: no router answers yet.
    expect(!static_cast<bool>(luban::xbus::Node::connect({.name = "eager", .router = at, .connect_wait = 200ms}).has_value()));
    auto waiting = luban::xbus::Node::connect({.name = "desk", .router = at, .connect_wait = 200ms, .patient = true});
    expect(fatal(static_cast<bool>(waiting.has_value()))) << waiting.error();
    auto desk = *waiting;
    expect(!static_cast<bool>(desk->connected()));
    expect(fatal(static_cast<bool>(desk->offer("service/xdesk/state", {}, [](luban::xbus::Call c) { c.reply("{}"); c.end(); }))));
    std::atomic<int> heard{0};
    desk->subscribe("topic/luban/systems", [&](const luban::xbus::Message&) { ++heard; });
    Running r(home.root());   // the bus comes
    auto client = node(r.at, "client");
    std::expected<std::vector<std::string>, luban::xbus::CallError> answer = std::unexpected(luban::xbus::CallError{});
    for (int k = 0; k < 60 && !answer; ++k) {
        answer = client->call("service/xdesk/state", {}, 1s);
        if (!answer) std::this_thread::sleep_for(100ms);
    }
    expect(fatal(static_cast<bool>(answer.has_value()))) << "what it offered while waiting, offered when the router came";
    expect(eq(answer->front(), "{}"));
    expect(static_cast<bool>(desk->connected()));
    for (int k = 0; k < 30 && heard == 0; ++k) {
        client->publish("topic/luban/systems", "up");
        std::this_thread::sleep_for(100ms);
    }
    expect(gt(heard.load(), 0)) << "and its subscription made then";
}};

UTest Xbus__TwoRoutersLinkedOverAPipeSeeEachOther{"Xbus.TwoRoutersLinkedOverAPipeSeeEachOther", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-LINK"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-link");
    fs::create_directories(home.root() / "host");
    fs::create_directories(home.root() / "guest");
    // The pipe: what one router sends, the other is fed -- as a carrier's
    // channel would. It outlives the routers (their threads send to it until
    // they stop).
    std::shared_ptr<luban::xbus::PipeEnd> to_host, to_guest;
    std::mutex wire;
    Running host(home.root() / "host", "host/test");
    Running guest(home.root() / "guest", "host/test/system/m");
    to_guest = guest.router->adopt({.send = [&](std::string_view b) {
        std::lock_guard l(wire);
        if (to_host) to_host->feed(b);
        return true;
    }});
    {
        std::lock_guard l(wire);
        to_host = host.router->link({.send = [&](std::string_view b) { to_guest->feed(b); return true; }});
    }
    auto inside = node(guest.at, "inside");
    expect(fatal(static_cast<bool>(inside->offer("service/xdesk/state", {.verb = "state", .effect = "read"}, [](luban::xbus::Call c) { c.reply("{\"windows\":3}"); c.end(); }))));
    expect(fatal(static_cast<bool>(inside->offer("topic/xdesk/events", {.kind = openbus::EndpointKind::topic}))));
    auto outside = node(host.at, "outside");
    std::vector<luban::xbus::Resolved> seen;
    for (int k = 0; k < 50 && seen.size() < 2; ++k) {
        seen = outside->resolve("host/test/system/m/**").value_or(std::vector<luban::xbus::Resolved>{});
        // Apart from what every router and node offers of itself (bus/, node/<id>/telemetry).
        std::erase_if(seen, [](const luban::xbus::Resolved& e) {
            return e.path.find("/bus/") != std::string::npos || e.path.find("/node/") != std::string::npos;
        });
        if (seen.size() < 2) std::this_thread::sleep_for(50ms);
    }
    expect(fatal(eq(seen.size(), 2u))) << "the guest's endpoints, offered over the link";
    expect(!static_cast<bool>(seen.front().via.empty())) << "and said where they came through";
    const auto state = outside->call("host/test/system/m/service/xdesk/state");
    expect(fatal(static_cast<bool>(state.has_value()))) << state.error().message;
    expect(eq(state->front(), "{\"windows\":3}"));
    // A subscription on the host, a publication in the system.
    std::promise<std::string> event;
    std::once_flag once;
    outside->subscribe("host/test/system/*/topic/xdesk/events", [&](const luban::xbus::Message& msg) {
        std::call_once(once, [&] { event.set_value(msg.body); });
    });
    std::this_thread::sleep_for(200ms);
    expect(fatal(static_cast<bool>(inside->publish("topic/xdesk/events", "focus"))));
    auto e = event.get_future();
    expect(fatal(eq(e.wait_for(3s), std::future_status::ready))) << "a publication crossed the link";
    expect(eq(e.get(), "focus"));
    expect(eq(host.router->links(), 1u));
    // The link goes: what came through it is withdrawn.
    to_host->closed();
    std::this_thread::sleep_for(300ms);
    const auto gone = outside->call("host/test/system/m/service/xdesk/state", {}, 2s);
    expect(!static_cast<bool>(gone.has_value()));
}};

UTest Xbus__TheRouterSaysWhatItCarries{"Xbus.TheRouterSaysWhatItCarries", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-OBSERVE"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-observe");
    Running r(home.root());
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    expect(fatal(static_cast<bool>(server->offer("service/demo/echo", {.verb = "echo", .effect = "read"}, [](luban::xbus::Call c) { c.reply(c.body()); c.end(); }))));
    // The trace: every frame routed, while somebody listens.
    std::atomic<int> traced{0};
    auto monitor = node(r.at, "monitor");
    monitor->subscribe("bus/trace", [&](const luban::xbus::Message&) { ++traced; });
    std::this_thread::sleep_for(100ms);
    for (int k = 0; k < 20; ++k) expect(fatal(static_cast<bool>(client->call("service/demo/echo", "x"))));
    std::this_thread::sleep_for(200ms);
    expect(ge(traced.load(), 40)) << "a call and its reply-end each traced";

    const auto stats = client->call("bus/stats");
    expect(fatal(static_cast<bool>(stats.has_value())));
    const auto s = Json::parse(stats->front());
    bool counted = false;
    for (const auto& e : s["endpoints"])
        if (e["path"] == "host/test/service/demo/echo") {
            counted = true;
            expect(eq(e["calls"], 20));
            expect(eq(e["latency_ns"]["count"], 20));
            expect(gt(e["latency_ns"]["p50"].get<std::uint64_t>(), 0u));
        }
    expect(static_cast<bool>(counted)) << s.dump(1);
    const auto topo = Json::parse(client->call("bus/topology")->front());
    expect(eq(topo["root"], "host/test"));
    expect(ge(topo["nodes"].size(), 3u));
    expect(eq(topo["nodes"][0]["transport"], "local"));
    const auto verbs = Json::parse(client->call("bus/verbs")->front());
    expect(static_cast<bool>(std::ranges::any_of(verbs, [](const Json& v) { return v["verb"] == "echo" && v["effect"] == "read"; }))) << verbs.dump();
    // Its log: who came and went.
    const auto log = tk::read_file(home.root() / "router.ndjson");
    expect(ne(log.find("\"event\":\"connect\""), std::string::npos)) << log;
    expect(ne(log.find("\"event\":\"offer\""), std::string::npos)) << log;
}};

UTest Xbus__ObjectsAreFoundByWhatTheyDoAndACompositeIsOneOfThem{"Xbus.ObjectsAreFoundByWhatTheyDoAndACompositeIsOneOfThem", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-OBJECTS"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-objects");
    Running r(home.root());
    // Two memory devices on two nodes, and a node that makes one of them.
    auto a = node(r.at, "device-a");
    auto b = node(r.at, "device-b");
    auto fuser = node(r.at, "fuser");
    const luban::xbus::OfferOptions memory{.kind = openbus::EndpointKind::device, .interfaces = {"openhal.memory@0.3"}};
    auto with = [](luban::xbus::OfferOptions o, std::string size) { o.properties = {{"capacity", std::move(size)}}; return o; };
    expect(fatal(static_cast<bool>(a->offer("device/memory/0", with(memory, "16g")))));
    expect(fatal(static_cast<bool>(b->offer("device/memory/1", with(memory, "32g")))));
    auto fused = with(memory, "48g");
    fused.members = {"host/test/device/memory/0", "host/test/device/memory/1"};
    fused.policy = "tiered";
    expect(fatal(static_cast<bool>(fuser->offer("device/memory/fused0", fused, [](luban::xbus::Call c) { c.reply("48g"); c.end(); }))));
    expect(fatal(static_cast<bool>(a->offer("service/other", {}))));
    // Whoever needs memory asks for the interface, not for a node.
    auto user = node(r.at, "user");
    const auto found = user->resolve("**", "openhal.memory@0.3");
    expect(fatal(static_cast<bool>(found.has_value())));
    expect(fatal(eq(found->size(), 3u))) << "every memory device, the composite one too";
    expect(static_cast<bool>(std::ranges::all_of(*found, [](const luban::xbus::Resolved& e) {
        return std::ranges::contains(e.interfaces, std::string("openhal.memory@0.3"));
    })));
    expect(eq(user->call("device/memory/fused0")->front(), "48g"));
    // Every node both offers and uses: the one that made the composite uses its members.
    const auto members = fuser->resolve("device/memory/*", "openhal.memory@0.3");
    expect(fatal(static_cast<bool>(members.has_value())));
    expect(eq(members->size(), 3u));
}};

// openbus is an object of its own bus (SPEC.md §8.2): two machines' buses
// are joined by a call, and then what one machine has the other uses -- an
// application on A finds a compute device on B by its interface, gives it
// work and gets the result back (design 2026-10-22 §14a).
UTest Xbus__TwoBusesAreJoinedByACallAndAComputeDeviceIsUsedAcrossThem{"Xbus.TwoBusesAreJoinedByACallAndAComputeDeviceIsUsedAcrossThem", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-BUS-OBJECT"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-join");
    fs::create_directories(home.root() / "a");
    fs::create_directories(home.root() / "b");
    Running a(home.root() / "a", "host/a");
    Running b(home.root() / "b", "host/b");
    // On B: a GPU's driver offers what it computes (here: the sum of the numbers it is given).
    auto gpu = node(b.at, "gpu-driver");
    expect(fatal(static_cast<bool>(gpu->offer("device/gpu/0",
                           {.kind = openbus::EndpointKind::device, .verb = "launch", .effect = "external",
                            .interfaces = {"openhal.compute@0.3"}, .properties = {{"memory", "24g"}}},
                           [](luban::xbus::Call c) {
                               long sum = 0;
                               std::istringstream in(c.body());
                               for (long x; in >> x;) sum += x;
                               c.state(openbus::TaskState::working);
                               c.reply(std::to_string(sum));
                               c.end();
                           }))));
    // On A: the router is an object; joining B's bus is a call to it.
    auto admin = node(a.at, "admin");
    const auto router = admin->resolve("bus/*", "openbus.router@0.2");
    expect(fatal(static_cast<bool>(router.has_value())));
    expect(ge(router->size(), 6u)) << "stats, topology, verbs, links, link, unlink, trace";
    const auto joined = admin->call("bus/link", b.at.text());
    expect(fatal(static_cast<bool>(joined.has_value()))) << joined.error().message;
    // An application on A: a compute device, whatever machine has it.
    auto app = node(a.at, "app");
    std::vector<luban::xbus::Resolved> devices;
    for (int k = 0; k < 50 && devices.empty(); ++k) {
        devices = app->resolve("**", "openhal.compute@0.3").value_or(std::vector<luban::xbus::Resolved>{});
        if (devices.empty()) std::this_thread::sleep_for(50ms);
    }
    expect(fatal(eq(devices.size(), 1u)));
    expect(eq(devices.front().path, "host/b/device/gpu/0"));
    const auto result = app->call(devices.front().path, "1 2 3 4 5");
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->size(), 2u))) << "its task state, then its result";
    expect(eq(result->back(), "15"));
    const auto links = Json::parse(admin->call("bus/links")->front());
    expect(fatal(eq(links.size(), 1u)));
    expect(eq(links[0]["root"], "host/b"));
    // And apart again, by a call.
    expect(fatal(static_cast<bool>(admin->call("bus/unlink", "host/b").has_value())));
    std::this_thread::sleep_for(300ms);
    expect(!static_cast<bool>(app->call("host/b/device/gpu/0", "1", 1s).has_value()));
}};

UTest Xbus__EveryNodeAndTheRouterTellTheirTelemetry{"Xbus.EveryNodeAndTheRouterTellTheirTelemetry", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-TELEMETRY"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-telemetry");
    Running r(home.root());
    auto server = node(r.at, "server");
    auto quiet = luban::xbus::Node::connect({.name = "quiet", .router = r.at, .telemetry = false});
    expect(fatal(static_cast<bool>(quiet.has_value()))) << quiet.error();
    auto client = *quiet;
    expect(fatal(static_cast<bool>(server->offer("service/demo/echo", {}, [](luban::xbus::Call c) { c.reply(c.body()); c.end(); }))));

    // Who can be asked: the router and every node that did not say otherwise.
    const auto told = client->resolve("**", "openbus.telemetry@0.1");
    expect(fatal(static_cast<bool>(told.has_value())));
    std::string server_path;
    bool router = false;
    for (const auto& e : *told) {
        if (e.name == "server") server_path = e.path;
        router = router || e.path == "host/test/bus/telemetry";
        expect(ne(e.name, "quiet"));
    }
    expect(fatal(!static_cast<bool>(server_path.empty())));
    expect(static_cast<bool>(router));
    expect(eq(server_path, "host/test/node/" + server->id() + "/telemetry"));

    const auto ask = [&](const std::string& path, std::string_view request) {
        const auto replies = client->call(path, request);
        if (!replies) throw std::runtime_error(replies.error().message);
        std::string text;
        for (const auto& p : *replies) text += p;
        return Json::parse(text);
    };
    // A node's metrics, profile and trace.
    expect(eq(ask(server_path, "profile on")["profiling"], true));
    for (int k = 0; k < 20; ++k) expect(fatal(static_cast<bool>(client->call("service/demo/echo", "x"))));
    const auto metrics = ask(server_path, "metrics")["metrics"];
    expect(ge(metrics["counters"]["xbus.node.answered"].get<std::uint64_t>(), 20u)) << metrics.dump(1);
    expect(ge(metrics["histograms"]["xbus.node.call_ns"]["count"].get<std::uint64_t>(), 20u));
    expect(gt(metrics["histograms"]["xbus.router.frame_ns"]["count"].get<std::uint64_t>(), 40u));
    const auto trace = ask(server_path, "trace");
    const auto answers = std::ranges::count_if(trace["traceEvents"], [](const Json& e) {
        return e["ph"] == "X" && e["name"] == "answer" && e["cat"] == "xbus.node";
    });
    const auto routed = std::ranges::count_if(trace["traceEvents"], [](const Json& e) {
        return e["ph"] == "X" && e["name"] == "call" && e["cat"] == "xbus.router";
    });
    expect(ge(answers, 20));
    expect(ge(routed, 20));
    expect(eq(ask(server_path, "profile off")["profiling"], false));

    // The router's dump carries what it is; its log is telemetry's, one object a line.
    const auto dump = ask("bus/telemetry", "dump");
    expect(eq(dump["telemetry"], "0.1"));
    const auto self = dump["state"]["xbus.router." + r.router->id()];
    expect(eq(self["topology"]["root"], "host/test")) << dump["state"].dump(1);
    expect(!static_cast<bool>(self["stats"]["endpoints"].empty()));
    bool connect_logged = false;
    for (const auto& line : std::views::split(tk::read_file(home.root() / "router.ndjson"), '\n')) {
        const std::string text(line.begin(), line.end());
        if (text.empty()) continue;
        const auto j = Json::parse(text);
        expect(eq(j["component"], "xbus-router"));
        connect_logged = connect_logged || (j["event"] == "connect" && j["level"] == "info");
    }
    expect(static_cast<bool>(connect_logged));

    // An answer larger than a frame (1 MiB) comes in pieces and is whole when joined.
    const std::string pad(300, 'p');
    for (int k = 0; k < 4096; ++k) luban::telemetry::mark("filler", "test", {{"k", k}, {"pad", pad}});
    const auto pieces = client->call(server_path, "recent 4096");
    expect(fatal(static_cast<bool>(pieces.has_value())));
    expect(ge(pieces->size(), 3u));
    std::string whole;
    for (const auto& p : *pieces) whole += p;
    expect(eq(Json::parse(whole)["recent"].size(), 4096u));
    // A request it does not know is answered with the ones it does.
    expect(static_cast<bool>(ask(server_path, "make coffee")["requests"].is_array()));
}};

namespace {

// A stream's other side: each opening echoed on a thread of its own -- bytes
// back upper-cased, a region's reference answered with the sum of its bytes.
struct Echo {
    std::mutex m;
    std::vector<std::jthread> threads;
    std::atomic<bool> read_nothing { false };
    void operator()(luban::xbus::Stream s) {
        std::lock_guard l(m);
        threads.emplace_back([this, s]() mutable {
            if (read_nothing) { while (!s.ended()) std::this_thread::sleep_for(20ms); return; }
            for (;;) {
                auto c = s.read(5s);
                if (!c) return;
                if (c->ref) {
                    auto r = s.region(c->ref->id);
                    std::uint64_t sum = 0;
                    if (r) for (std::uint64_t k = 0; k < c->ref->length; ++k) sum += static_cast<std::uint8_t>(r->bytes()[c->ref->offset + k]);
                    (void)s.write(std::format("sum:{}:{}", c->ref->version, sum));
                    continue;
                }
                std::ranges::transform(c->bytes, c->bytes.begin(), [](char ch) { return static_cast<char>(std::toupper(static_cast<unsigned char>(ch))); });
                if (!s.write(c->bytes)) return;
            }
        });
    }
};

// What the nodes and the router said last (the flight recorder): why a stream ended.
std::string recent() {
    std::string out;
    for (const auto& r : luban::telemetry::recorder().last(40)) out += std::format("  {} {} {}\n", r.category, r.name, r.fields);
    return out;
}

std::string read_exactly(luban::xbus::Stream& s, std::size_t n) {
    std::string got;
    while (got.size() < n) {
        auto c = s.read(5s);
        if (!c) break;
        got += c->bytes;
    }
    return got;
}

}  // namespace

UTest Xbus__AStreamCarriesBytesWithCreditAndARegionInPlace{"Xbus.AStreamCarriesBytesWithCreditAndARegionInPlace", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-STREAM"}, clause{"XBUS-REGION"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-stream");
    Running r(home.root());
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    Echo echo;
    expect(fatal(static_cast<bool>(server->offer_stream("service/demo/pipe", {}, std::ref(echo), {.window = 64u << 10}))));
    // A megabyte through a 64 KiB window: credit, granted as it is read.
    auto st = client->open("service/demo/pipe", "hello", {.window = 64u << 10});
    expect(fatal(static_cast<bool>(st.has_value()))) << st.error().message;
    std::string sent(1u << 20, 'a');
    for (std::size_t k = 0; k < sent.size(); k += 97) sent[k] = 'b';
    std::jthread writer([&] { expect(static_cast<bool>(st->write(sent, 10s))); });
    const auto back = read_exactly(*st, sent.size());
    writer.join();
    std::string upper = sent;
    std::ranges::transform(upper, upper.begin(), [](char c) { return static_cast<char>(std::toupper(c)); });
    expect(eq(back.size(), sent.size()));
    expect(static_cast<bool>(back == upper)) << "every byte, in order";
    // A region: 8 MiB both map; a reference is 24 bytes, the bytes read in place.
    auto region = st->create_region(8u << 20);
    expect(fatal(static_cast<bool>(region.has_value()))) << region.error() << "\n" << recent();
    // Shared over a local socket (memfd); a Mac whose socket refuses the
    // handle goes inline by itself -- the reference reads the same either way.
    if constexpr (!tk::is_macos) expect(static_cast<bool>(region->shared())) << "memfd over a local socket";
    std::uint64_t sum = 0;
    for (std::size_t k = 0; k < region->size(); ++k) {
        region->bytes()[k] = static_cast<std::byte>(k % 251);
        sum += k % 251;
    }
    expect(fatal(static_cast<bool>(st->send_ref(*region, 0, region->size(), 7))));
    expect(eq(read_exactly(*st, std::format("sum:7:{}", sum).size()), std::format("sum:7:{}", sum)));
    st->close();
    // Credit is kept: a side that reads nothing stops a writer at its window.
    echo.read_nothing = true;
    auto stuck = client->open("service/demo/pipe", {}, {});
    expect(fatal(static_cast<bool>(stuck.has_value())));
    expect(!static_cast<bool>(stuck->write(std::string(256u << 10, 'x'), 300ms))) << "past the 64 KiB granted";
    stuck->close();
    // Nothing offered there: the opening fails, said.
    const auto none = client->open("service/demo/nothing", {}, {}, 2s);
    expect(fatal(!static_cast<bool>(none.has_value())));
    std::lock_guard l(echo.m);
    for (auto& t : echo.threads) t.join();
}};

UTest Xbus__ARegionAcrossALinkIsCopiedInline{"Xbus.ARegionAcrossALinkIsCopiedInline", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-REGION"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "see above").str());
    auto home = tk::Home::isolated("xbus-region-link");
    fs::create_directories(home.root() / "host");
    fs::create_directories(home.root() / "guest");
    std::shared_ptr<luban::xbus::PipeEnd> to_host, to_guest;   // outliving the routers, as above
    std::mutex wire;
    Running host(home.root() / "host", "host/test");
    Running guest(home.root() / "guest", "host/test/system/m");
    to_guest = guest.router->adopt({.send = [&](std::string_view b) {
        std::lock_guard l(wire);
        if (to_host) to_host->feed(b);
        return true;
    }});
    {
        std::lock_guard l(wire);
        to_host = host.router->link({.send = [&](std::string_view b) { to_guest->feed(b); return true; }});
    }
    auto inside = node(guest.at, "inside");
    Echo echo;
    expect(fatal(static_cast<bool>(inside->offer_stream("service/demo/pipe", {}, std::ref(echo)))));
    auto outside = node(host.at, "outside");
    std::expected<luban::xbus::Stream, luban::xbus::CallError> st = std::unexpected(luban::xbus::CallError{});
    for (int k = 0; k < 50 && !st; ++k) {
        st = outside->open("host/test/system/m/service/demo/pipe", {}, {}, 1s);
        if (!st) std::this_thread::sleep_for(50ms);
    }
    expect(fatal(static_cast<bool>(st.has_value()))) << st.error().message;
    const auto before = luban::telemetry::metrics().counter("xbus.node.region_fallbacks").value();
    // A pipe carries no memory: the region is inline, each reference its bytes.
    auto region = st->create_region(3u << 20);
    expect(fatal(static_cast<bool>(region.has_value()))) << region.error();
    expect(!static_cast<bool>(region->shared()));
    expect(gt(luban::telemetry::metrics().counter("xbus.node.region_fallbacks").value(), before)) << "the fallback counted";
    std::uint64_t sum = 0;
    for (std::size_t k = 0; k < region->size(); ++k) {
        region->bytes()[k] = static_cast<std::byte>((k * 7) % 256);
        sum += (k * 7) % 256;
    }
    expect(fatal(static_cast<bool>(st->send_ref(*region, 0, region->size(), 1))));
    // In pieces: one answer a piece; their sums add up to the whole.
    std::uint64_t got = 0;
    for (int k = 0; k < 6 && got < sum; ++k) {
        auto c = st->read(5s);
        expect(fatal(static_cast<bool>(c.has_value())));
        const auto colon = c->bytes.rfind(':');
        got += std::stoull(c->bytes.substr(colon + 1));
    }
    expect(eq(got, sum));
    st->close();
    {
        std::lock_guard l(echo.m);
        for (auto& t : echo.threads) t.join();
    }
    // The routers stop before the pipe they move bytes through goes.
    for (auto* r : {&host, &guest}) {
        r->stop = true;
        r->thread.join();
    }
}};

// A frame begun is finished before any other (design 2026-10-22 §6.2): over
// a socket that takes a few KiB a write (macOS's 8 KiB buffer), a control
// frame queued while a bulk one is half written waits for it -- between its
// pieces it would put the reader out of frame ("bad magic", a lost router).
UTest Xbus__AFrameBegunIsFinishedBeforeAnyOther{"Xbus.AFrameBegunIsFinishedBeforeAnyOther", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-STREAM"}, [] {
    struct Trickle final : luban::xbus::detail::Channel {
        std::string* sink;
        explicit Trickle(std::string* s) : sink(s) {}
        const luban::xbus::detail::backend::Handle* waitable() const override { return nullptr; }
        std::optional<luban::xbus::detail::backend::Received> read(std::span<char>) override { return std::nullopt; }
        long write(std::string_view b, std::span<const luban::xbus::detail::backend::Handle* const>) override {
            const auto n = std::min<std::size_t>(b.size(), 3000);
            sink->append(b.substr(0, n));
            return static_cast<long>(n);
        }
        bool carries_handles() const override { return false; }
        std::string identity() const override { return {}; }
        std::string transport() const override { return "trickle"; }
    };
    std::string wire;
    luban::xbus::detail::Conn c(std::make_unique<Trickle>(&wire));
    const auto frame = [](std::uint32_t ch, openbus::Priority p, std::size_t size) {
        return openbus::Frame{.kind = static_cast<std::uint8_t>(openbus::Kind::stream_data), .flags = openbus::with_priority(0, p),
                              .channel = ch, .payload = std::string(size, static_cast<char>('a' + ch))};
    };
    c.push(frame(1, openbus::Priority::bulk, 20000));
    c.push(frame(2, openbus::Priority::bulk, 5000));
    for (int k = 0; k < 2; ++k) expect(fatal(static_cast<bool>(c.flush())));   // the first bulk frame half written (the socket "full")
    c.push(frame(3, openbus::Priority::control, 10));
    for (int k = 0; k < 40 && c.pending(); ++k) expect(fatal(static_cast<bool>(c.flush())));
    expect(fatal(!static_cast<bool>(c.pending())));
    openbus::Decoder d;
    d.feed(wire);
    std::vector<std::uint32_t> order;
    for (;;) {
        auto f = d.next();
        expect(fatal(static_cast<bool>(f.has_value()))) << openbus::name_of(f.error());
        if (!*f) break;
        const char mine = static_cast<char>('a' + (*f)->channel);
        expect(static_cast<bool>(std::ranges::all_of((*f)->payload, [&](char ch) { return ch == mine; }))) << "frame " << (*f)->channel << " holds another's bytes";
        order.push_back((*f)->channel);
    }
    // The begun one whole, then control before the remaining bulk.
    expect(eq(order, (std::vector<std::uint32_t>{1, 3, 2})));
}};

// A system's socket (design 2026-10-24 §3.3): asked for by the owner's side
// (bus/system), it places whoever connects through it under the system's
// path -- what it says of itself does not count: it cannot offer or publish
// as the host or another system, nor be a link; it may still use the host's.
UTest Xbus__ASystemsSocketPlacesItsNodesUnderTheSystem{"Xbus.ASystemsSocketPlacesItsNodesUnderTheSystem", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-BUS-DESKTOP"}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "unix sockets for systems").str());
    auto home = tk::Home::isolated("xbus-system-socket");
    const auto at = luban::xbus::Address{"local", (home.root() / "router.sock").string()};
    auto router = std::make_unique<luban::xbus::Router>(luban::xbus::RouterOptions{.root = "host/test", .listen = {at}, .log = home.root() / "router.ndjson",
                                                                     .systems_dir = home.root() / "systems"});
    expect(fatal(static_cast<bool>(router->listen())));
    std::atomic<bool> stop{false};
    std::jthread running([&] { router->run(stop); });
    struct Stop { std::atomic<bool>& s; ~Stop() { s = true; } } stop_at_end{stop};
    auto host = node(at, "luban");
    expect(fatal(static_cast<bool>(host->offer("device/display/0", {.verb = "describe", .effect = "read"}, [](luban::xbus::Call c) { c.reply("a display"); c.end(); }))));
    const auto opened = host->call("bus/system", "box");
    expect(fatal(static_cast<bool>(opened))) << opened.error().message;
    const auto answer = Json::parse(opened->front());
    expect(eq(answer["root"], "host/test/system/box"));
    expect(fatal(static_cast<bool>(fs::exists(answer["socket"].get<std::string>()))));
    // Again: the same socket.
    expect(eq(Json::parse(host->call("bus/system", "box")->front())["socket"], answer["socket"]));
    expect(!static_cast<bool>(host->call("bus/system", "../x"))) << "a name that is not a path segment";

    auto inside = node(luban::xbus::Address{"unix", answer["socket"].get<std::string>()}, "xdesk");
    expect(eq(inside->root(), "host/test/system/box"));
    expect(fatal(static_cast<bool>(inside->offer("service/xdesk/state", {}, [](luban::xbus::Call c) { c.reply("{}"); c.end(); }))));
    // Its own endpoints, its telemetry included, are under the system.
    const auto found = host->resolve("host/test/system/box/**");
    expect(fatal(static_cast<bool>(found)));
    expect(eq(found->size(), 2u));
    expect(static_cast<bool>(std::ranges::any_of(*found, [](const luban::xbus::Resolved& r) { return r.path == "host/test/system/box/service/xdesk/state"; })));
    expect(static_cast<bool>(std::ranges::all_of(*found, [](const luban::xbus::Resolved& r) { return r.path.starts_with("host/test/system/box/"); })));
    // Not the host's to offer from inside, nor another system's.
    const auto evil = inside->offer("host/test/device/display/1");
    expect(fatal(!static_cast<bool>(evil)));
    expect(eq(evil.error().code, openbus::ErrorCode::denied));
    expect(!static_cast<bool>(inside->offer("host/test/system/other/service/x")));
    // But it uses what the host offers, and the host what it offers.
    const auto display = inside->call("host/test/device/display/0");
    expect(fatal(static_cast<bool>(display))) << display.error().message;
    expect(eq(display->front(), "a display"));
    expect(static_cast<bool>(host->call("host/test/system/box/service/xdesk/state")));
    // It cannot open sockets for others.
    expect(!static_cast<bool>(inside->call("host/test/bus/system", "other")));
    inside->close();
    host->close();
}};
