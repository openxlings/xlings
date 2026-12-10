// openas: actors and their delegation, effect classes, and the conformance
// of a description of verbs -- with a description that breaks each clause,
// so a check that holds nothing cannot pass. luban's own verbs conform, and
// their JSON arguments become the command line they stand for.
import xlings.test.support;
import std;
import xlings.libs.json;
import openas;
import openas.conformance;
import luban.cli;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using Json = nlohmann::json;

Suite OpenAs__AnActorTravelsAsTextAndDelegationOnlyAddsToItsChain{"OpenAs.AnActorTravelsAsTextAndDelegationOnlyAddsToItsChain", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-PRINCIPAL"}, [] {
    const auto alice = openas::parse("person:alice");
    expect(fatal(static_cast<bool>(alice)));
    expect(eq(alice->kind, openas::Kind::Person));
    const auto planner = openas::delegate(*alice, openas::Kind::Agent, "planner");
    expect(eq(openas::format(planner), "agent:planner;via=person:alice"));
    const auto reader = openas::delegate(planner, openas::Kind::Agent, "reader");
    expect(eq(openas::format(reader), "agent:reader;via=person:alice,agent:planner"));
    expect(eq(openas::parse(openas::format(reader)), reader));
    expect(static_cast<bool>(openas::acts_for(reader, *alice)));
    expect(static_cast<bool>(openas::acts_for(reader, planner)));
    expect(!static_cast<bool>(openas::acts_for(planner, reader)));
    expect(!static_cast<bool>(openas::acts_for(*alice, planner)));
    const auto bob = *openas::parse("person:bob");
    expect(!static_cast<bool>(openas::acts_for(reader, bob)));
    // A kind alone; and what is not an actor.
    expect(eq(openas::format(*openas::parse("agent")), "agent"));
    for (const auto* bad : {"", "robot:x", "agent:", "agent:a b", "agent:x;via=", "agent:x;via=person:a,", "agent:x;who=person:y", "agent:x;via=bogus"})
        expect(!static_cast<bool>(openas::parse(bad))) << bad;
}};

Suite OpenAs__EffectsNameThemselvesAndTheUndoableOnesAskFirst{"OpenAs.EffectsNameThemselvesAndTheUndoableOnesAskFirst", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-DESCRIBE"}, [] {
    for (auto e : {openas::Effect::Read, openas::Effect::Reversible, openas::Effect::Irreversible, openas::Effect::External})
        expect(eq(openas::effect_from(openas::name_of(e)), e));
    expect(!static_cast<bool>(openas::effect_from("dangerous")));
    expect(!static_cast<bool>(openas::asks_first(openas::Effect::Read)));
    expect(!static_cast<bool>(openas::asks_first(openas::Effect::Reversible)));
    expect(static_cast<bool>(openas::asks_first(openas::Effect::Irreversible)));
    expect(static_cast<bool>(openas::asks_first(openas::Effect::External)));
}};

Suite OpenAs__TheCheckRefusesEachBrokenClause{"OpenAs.TheCheckRefusesEachBrokenClause", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-DESCRIBE"}, [] {
    using V = openas::Verb;
    const auto yes = openas::Param{.name = "yes", .flag = true};
    const auto failed = [](const std::vector<V>& vs, std::string_view clause) {
        const auto r = openas::conformance::check(vs);
        return std::ranges::any_of(r.failed, [&](const std::string& f) { return f.starts_with(clause); });
    };
    const V good{.name = "rm", .summary = "Remove", .effect = openas::Effect::Irreversible, .options = {yes}, .answers = {"yes"}};
    expect(static_cast<bool>(openas::conformance::check(std::vector<V>{good}).ok()));
    expect(static_cast<bool>(failed({V{.name = "Remove", .summary = "x"}}, "6.1")));
    expect(static_cast<bool>(failed({good, good}, "6.2")));
    expect(static_cast<bool>(failed({V{.name = "ls"}}, "6.3")));
    expect(static_cast<bool>(failed({V{.name = "ls", .summary = "x", .options = {yes, yes}}}, "6.4")));
    expect(static_cast<bool>(failed({V{.name = "ls", .summary = "x", .answers = {"yes"}}}, "6.5")));
    expect(static_cast<bool>(failed({V{.name = "rm", .summary = "x", .effect = openas::Effect::Irreversible, .options = {yes}}}, "6.6")));
}};

Suite OpenAs__LubansVerbsConformAndTheirArgumentsBecomeItsCommandLine{"OpenAs.LubansVerbsConformAndTheirArgumentsBecomeItsCommandLine", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-DESCRIBE"}, [] {
    const auto verbs = luban::cli::verbs();
    const auto report = openas::conformance::check(verbs);
    for (const auto& f : report.failed) expect(false) << f;
    expect(gt(verbs.size(), 10u));
    // Every command of the tree is a verb or says why it is not.
    const auto has = [&](std::string_view n) { return std::ranges::any_of(verbs, [&](const auto& v) { return v.name == n; }); };
    for (const auto* n : {"new", "enter", "run", "status", "config", "rm", "export", "import", "write", "setup"}) expect(static_cast<bool>(has(n))) << n;
    expect(!static_cast<bool>(has("interface")));
    const auto d = luban::cli::describe_json();
    expect(eq(d["openas"], std::string(openas::kVersion)));
    expect(eq(d["client"], "luban"));
    const auto verb = [&](std::string_view n) { return *std::ranges::find_if(verbs, [&](const auto& v) { return v.name == n; }); };
    auto argv = luban::cli::argv_of(verb("new"), Json{{"name", "box"}, {"edition", "tiny"}, {"yes", true}, {"json", false}});
    expect(fatal(static_cast<bool>(argv))) << argv.error();
    expect(eq(*argv, (std::vector<std::string>{"new", "box", "--edition", "tiny", "--yes"})));
    argv = luban::cli::argv_of(verb("run"), Json{{"name", "box"}, {"command", {"uname", "-a"}}});
    expect(fatal(static_cast<bool>(argv))) << argv.error();
    expect(eq(*argv, (std::vector<std::string>{"run", "box", "--", "uname", "-a"})));
    argv = luban::cli::argv_of(verb("config"), Json{{"name", "box"}, {"allow", {"clipboard", "gpu"}}});
    expect(fatal(static_cast<bool>(argv))) << argv.error();
    expect(eq(*argv, (std::vector<std::string>{"config", "box", "--allow", "clipboard", "--allow", "gpu"})));
    expect(!static_cast<bool>(luban::cli::argv_of(verb("new"), Json{{"edition", "tiny"}})));          // name is required
    expect(!static_cast<bool>(luban::cli::argv_of(verb("ls"), Json{{"bogus", 1}})));                  // no such option
    expect(!static_cast<bool>(luban::cli::argv_of(verb("rm"), Json{{"name", "box"}, {"yes", "y"}}))); // a flag is true or false
    expect(!static_cast<bool>(luban::cli::argv_of(verb("ls"), Json::array())));
}};
