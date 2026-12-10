// A machine's broker on the host (design 2026-10-21 §3.3): what the guest
// agent relays from root inside is judged by the one verdict every
// supervisor gives (broker::judge, the instance's policy), recorded with who
// asked and how it came, then run for the instance -- its own flags kept.
import xlings.test.support;
import std;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::vector<Json> events(const tk::Home& home, std::string_view instance) {
    std::vector<Json> out;
    std::istringstream in(tk::read_file(home.dir() / "logs" / "subos" / std::string(instance) / "events.ndjson"));
    for (std::string l; std::getline(in, l);)
        if (auto j = Json::parse(l, nullptr, false); j.is_object()) out.push_back(j);
    return out;
}

}  // namespace

Suite BrokerServe__TheHostJudgesRecordsAndRunsWhatRootInsideAsked{"BrokerServe.TheHostJudgesRecordsAndRunsWhatRootInsideAsked", tag{"area:subos"}, clause{"SUBOS-MACHINE-BROKER"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban machine's host is Linux here").str());
    auto home = tk::Home::isolated("broker-serve");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto serve = [&](std::vector<std::string> request) {
        std::vector<std::string> args{"subos", "__broker-serve", "box", "--actor", "alice", "--"};
        args.insert(args.end(), request.begin(), request.end());
        return home.xlings(args);
    };

    // The store's owner's: refused, with the command that does it on the host.
    auto owner = serve({"config", "--mirror", "CN"});
    expect(eq(owner.exit_code, 13)) << owner.transcript();
    expect(ne(owner.transcript().find("on the host"), std::string::npos)) << owner.transcript();
    // What runs inside is never the broker's.
    auto read = serve({"search", "x"});
    expect(eq(read.exit_code, 13)) << read.transcript();
    expect(ne(read.transcript().find("not something the broker runs"), std::string::npos)) << read.transcript();
    // This system's own state: run, its flags after `--` its own.
    auto removed = serve({"remove", "nothing-installed", "-y"});
    expect(eq(removed.transcript().find("not something the broker runs"), std::string::npos)) << removed.transcript();

    const auto all = events(home, "box");
    std::vector<Json> decisions;
    for (const auto& e : all) if (e.value("event", "") == "decision") decisions.push_back(e);
    expect(fatal(eq(decisions.size(), 3u))) << tk::read_file(home.dir() / "logs/subos/box/events.ndjson");
    for (const auto& d : decisions) {
        expect(eq(d.value("actor", ""), "alice"));
        expect(eq(d.value("via", ""), "machine"));
    }
    expect(eq(decisions[0].value("action", ""), "deny"));
    expect(eq(decisions[2].value("action", ""), "allow"));
    expect(eq(decisions[2].value("argc", 0), 3)) << "the request's -y reached the broker";
    const auto done = std::ranges::find_if(all, [](const Json& e) { return e.value("event", "") == "broker-done"; });
    expect(fatal(ne(done, all.end())));
    expect(eq(done->value("program", ""), "remove"));
    expect(eq(done->value("exit", -1), removed.exit_code));
}};
