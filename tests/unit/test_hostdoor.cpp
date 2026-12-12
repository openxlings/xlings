// The host door's protocol and client (design 2026-12-12-host-door-design.md, D1): every verb is
// available or unavailable with its reason, and a client reaches a provider the same way in this
// process and over a channel.
import std;
import luban.hostdoor;
import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace hostdoor = luban::hostdoor;
namespace os = mcpplibs::os;

namespace {

hostdoor::Provider sample() {
    hostdoor::Provider p;
    // A verb whose answer carries a channel: its other end echoes one message, then goes.
    p.offer("pair", [](hostdoor::Request&) {
        auto ends = os::channel::endpoint::pair();
        if (!ends) return hostdoor::Answer::failed(ends.error().message());
        std::thread([end = std::move(ends->second)]() mutable {
            if (auto m = end.receive()) (void)end.send("echo: " + m->bytes);
        }).detach();
        auto a = hostdoor::Answer::ok();
        a.channels.push_back(std::move(ends->first));
        return a;
    });
    p.offer("echo", [](hostdoor::Request& r) { return hostdoor::Answer::ok(r.args); });
    p.offer("fails", [](hostdoor::Request&) { return hostdoor::Answer::failed("it could not"); });
    p.decline("elevate", "nobody here can answer a question of rights");
    return p;
}

// The same expectations of a client, whatever reaches the provider.
void the_verbs_hold(hostdoor::Client& c) {
    if (os::channel::available()) {
        auto p = c.call("pair");
        expect(fatal(static_cast<bool>(p))) << p.reason;
        expect(fatal(eq(p.channels.size(), 1u)));
        expect(fatal(static_cast<bool>(p.channels[0].send("hello"))));
        auto back = p.channels[0].receive();
        expect(fatal(back.has_value()));
        expect(eq(back->bytes, std::string("echo: hello")));
    }
    auto e = c.call("echo", hostdoor::json{{"path", "/tmp/x"}});
    expect(fatal(static_cast<bool>(e))) << e.reason;
    expect(eq(e.value.value("path", std::string()), std::string("/tmp/x")));
    auto f = c.call("fails");
    expect(e.kind == hostdoor::Answer::Kind::Ok && f.kind == hostdoor::Answer::Kind::Failed);
    expect(eq(f.reason, std::string("it could not")));
    auto d = c.call("elevate");
    expect(d.kind == hostdoor::Answer::Kind::Unavailable);
    expect(eq(d.reason, std::string("nobody here can answer a question of rights")));
    auto u = c.call("mount");
    expect(u.kind == hostdoor::Answer::Kind::Unavailable);
    expect(ne(u.reason.find("mount"), std::string::npos)) << u.reason;
    expect(!c.unavailable("echo").has_value());
    expect(eq(c.unavailable("elevate").value_or(""), std::string("nobody here can answer a question of rights")));
    expect(c.unavailable("mount").has_value());
}

}  // namespace

UTest HostDoor__MessagesRoundTrip{"HostDoor.MessagesRoundTrip", tag{"area:hostdoor"}, clause{"HOSTDOOR-PROTOCOL"}, [] {
    hostdoor::Request r{"owner", hostdoor::json{{"path", "/srv"}}, {}};
    auto back = hostdoor::decode_request(hostdoor::encode(r));
    expect(fatal(back.has_value()));
    expect(eq(back->verb, std::string("owner")));
    expect(eq(back->args.value("path", std::string()), std::string("/srv")));
    expect(!hostdoor::decode_request("not json").has_value());
    expect(!hostdoor::decode_request(R"({"args":{}})").has_value());
    for (auto const& a : {hostdoor::Answer::ok(hostdoor::json{{"uid", 0}}), hostdoor::Answer::unavailable("no users"),
                          hostdoor::Answer::failed("denied")}) {
        auto b = hostdoor::decode_answer(hostdoor::encode(a));
        expect(b.kind == a.kind);
        expect(eq(b.reason, a.reason));
        expect(b.value == a.value);
    }
    auto junk = hostdoor::decode_answer("{}");
    expect(junk.kind == hostdoor::Answer::Kind::Failed);
    expect(ne(junk.reason.find("not an answer"), std::string::npos)) << junk.reason;
}};

UTest HostDoor__HelloSaysEveryVerb{"HostDoor.HelloSaysEveryVerb", tag{"area:hostdoor"}, clause{"HOSTDOOR-UNAVAILABLE-SAYS-WHY"}, [] {
    auto p = sample();
    auto h = p.hello();
    expect(eq(h.value("door", 0), hostdoor::kProtocol));
    expect(h["verbs"]["echo"].value("available", false));
    expect(!h["verbs"]["elevate"].value("available", true));
    expect(eq(h["verbs"]["elevate"].value("reason", std::string()), std::string("nobody here can answer a question of rights")));
}};

UTest HostDoor__InProcess{"HostDoor.InProcess", tag{"area:hostdoor"}, clause{"HOSTDOOR-TRANSPORTS-AGREE"}, [] {
    auto p = sample();
    hostdoor::Client c{hostdoor::in_process(p)};
    the_verbs_hold(c);
}};

UTest HostDoor__OverAChannel{"HostDoor.OverAChannel", tag{"area:hostdoor"}, clause{"HOSTDOOR-TRANSPORTS-AGREE"}, [] {
    if (!os::channel::available()) {
        skip("no channels on this system");
        return;
    }
    auto ends = os::channel::endpoint::pair();
    expect(fatal(ends.has_value()));
    auto p = sample();
    std::jthread door([&p, end = std::move(ends->second)]() mutable { p.serve(end); });
    {
        hostdoor::Client c{hostdoor::over(std::move(ends->first))};
        the_verbs_hold(c);
    }   // the client goes, its end closes, and the door's loop ends
}};

UTest HostDoor__NoProviderSaysWhy{"HostDoor.NoProviderSaysWhy", tag{"area:hostdoor"}, clause{"HOSTDOOR-UNAVAILABLE-SAYS-WHY"}, [] {
    hostdoor::Client c{hostdoor::unreachable("no host door program (XLINGS_DOOR is not set)")};
    auto a = c.call("identity");
    expect(a.kind == hostdoor::Answer::Kind::Unavailable);
    expect(ne(a.reason.find("XLINGS_DOOR"), std::string::npos)) << a.reason;
    expect(ne(c.unavailable("identity").value_or("").find("XLINGS_DOOR"), std::string::npos));
    auto s = hostdoor::start("/nonexistent/door-program", {});
    hostdoor::Client d{std::move(s)};
    auto b = d.call("identity");
    expect(b.kind == hostdoor::Answer::Kind::Unavailable);
    expect(ne(b.reason.find("door-program"), std::string::npos)) << b.reason;
}};
