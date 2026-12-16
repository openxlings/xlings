// One decision inside an environment and outside it: the xlings inside classifies a command and
// decides with the policy it reads; the side that runs it (the supervisor, the host) judges the same
// command with the same decide() and the policy as it reads it, and its verdict is the one that counts.
import luban.testkit;
import std;
import luban.subos.broker;
import luban.subos.policy;
import luban.subos.home_view;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace b = luban::subos::broker;
namespace pol = luban::subos::policy;
using T = luban::subos::situation::Touch;
using V = std::vector<std::string>;

UTest BrokerDecide__TheOutsideJudgesWithTheSameDecideAndItsVerdictCounts{"BrokerDecide.TheOutsideJudgesWithTheSameDecideAndItsVerdictCounts", tag{"area:subos"}, clause{"BROKER-SAME-DECIDE"}, [] {
    auto home = tk::Home::isolated("broker-same-decide");
    const luban::subos::HomeView view{home.dir()};
    const std::vector<V> commands{
        V{"install", "gcc"}, V{"install", "gcc", "evil-tool"}, V{"update"}, V{"update", "gcc"},
        V{"remove", "gcc"}, V{"use", "gcc", "15.1.0"}, V{"__clipboard", "copy"}, V{"__clipboard", "paste"},
        V{"subos", "config", "box", "--net", "host"}, V{"self", "update"}, V{"install", "x", "--subos", "other"},
        V{"list"}, V{"info", "gcc"}};
    for (const auto preset : {pol::Preset::Legacy, pol::Preset::Dev, pol::Preset::Private, pol::Preset::Locked}) {
        auto p = pol::preset(preset);
        p.fetch_rules.push_back({.match = "evil*", .action = pol::Fetch::Deny});
        for (const auto& argv : commands) {
            const auto cls = b::classify(argv, "box");
            const auto inside = b::decide(p, cls);
            const auto verdict = b::judge(view, p, "box", argv, "outside the sandbox");
            const auto said = std::format("{} under preset {}", argv.front(), static_cast<int>(preset));
            if (cls.touch == T::Read) {
                // Run inside, by the xlings there: the outside runs none of it.
                expect(eq(inside.action, pol::Action::Allow)) << said;
                expect(!static_cast<bool>(verdict.run)) << said;
                continue;
            }
            // The decision the outside recorded is the one the inside made.
            expect(eq(verdict.event.value("action", std::string()), std::string(pol::to_string(inside.action)))) << said;
            if (cls.touch == T::Home) {
                // The owner's things: refused outside whatever the policy says.
                expect(!static_cast<bool>(verdict.run)) << said;
                continue;
            }
            expect(eq(verdict.run, inside.action == pol::Action::Allow)) << said << ": " << verdict.error;
            if (inside.action == pol::Action::Deny)
                expect(ne(verdict.error.find("E_PERMISSION"), std::string::npos)) << said << ": " << verdict.error;
        }
    }

    // The policy the inside read allows a fetch; the one the outside reads denies it: the outside's
    // verdict counts, as a process inside can talk to the outside without the client.
    const auto lenient = pol::preset(pol::Preset::Dev);
    auto strict = pol::preset(pol::Preset::Dev);
    strict.fetch_rules.push_back({.match = "*", .action = pol::Fetch::Deny});
    const V install{"install", "gcc"};
    expect(fatal(eq(b::decide(lenient, b::classify(install, "box")).action, pol::Action::Allow)));
    const auto verdict = b::judge(view, strict, "box", install, "outside the sandbox");
    expect(!static_cast<bool>(verdict.run));
    expect(ne(verdict.error.find("E_PERMISSION"), std::string::npos)) << verdict.error;
}};
