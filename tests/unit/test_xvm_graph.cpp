// The version graph (design 2026-12-14, E1, E5): the edges installs recorded, and what moving a
// package does to the versions that depend on it.
import std;
import nlohmann.json;
import xlings.core.xvm.graph;
import xlings.core.xvm.runner;
import xlings.core.xvm.types;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace g = xlings::xvm::graph;
using nlohmann::json;

namespace {

json record(std::string package, std::vector<json> deps) {
    return {{"package", package}, {"deps", deps}};
}
json dep(std::string spec, std::string version, std::string bind = "bound") {
    return {{"spec", spec}, {"name", spec.substr(0, spec.find_first_of("@<>=^~"))}, {"version", version}, {"bind", bind}};
}

g::Graph graph_of(std::vector<json> records) {
    g::Graph graph;
    for (const auto& r : records) g::add_record(graph, r);
    return graph;
}

}  // namespace

UTest XvmGraph__ARecordsDepsAreEdgesToPackagesWithTheirRange{"XvmGraph.ARecordsDepsAreEdgesToPackagesWithTheirRange", tag{"area:xvm"}, clause{"XVGRAPH-EDGES"}, [] {
    const auto graph = graph_of({record("xim:app@1.0.0", {
        dep("xim:zlib@>=1 <4", "3.1.0", "follow"), dep("glibc>=2.38", "2.39"), dep("plain", "9.9.9")})});
    expect(fatal(eq(graph.edges.size(), 3u)));
    expect(eq(graph.edges[0].from, "app@1.0.0"));
    expect(eq(graph.edges[0].to, "zlib"));
    expect(eq(graph.edges[0].range, ">=1 <4"));
    expect(eq(graph.edges[0].resolved, "3.1.0"));
    expect(static_cast<bool>(graph.edges[0].kind == g::Kind::follow));
    expect(eq(graph.edges[1].to, "glibc"));
    expect(eq(graph.edges[1].range, ">=2.38")) << "a constraint written without the '@' is read as it was";
    expect(static_cast<bool>(graph.edges[1].kind == g::Kind::bound));
    expect(eq(graph.edges[2].range, ""));
    expect(eq(graph.into("zlib").size(), 1u));
    // Not a record: no edge, and no failure.
    expect(eq(graph_of({json::object(), json::array(), record("noversion", {})}).edges.size(), 0u));
}};

UTest XvmGraph__AFollowEdgeRefusesAMoveOutsideItsRangeAndOffersWhatFits{"XvmGraph.AFollowEdgeRefusesAMoveOutsideItsRangeAndOffersWhatFits", tag{"area:xvm"}, clause{"XVGRAPH-USE-FOLLOW"}, [] {
    const auto graph = graph_of({
        record("app@1.0.0", {dep("zlib@>=1 <4", "3.1.0", "follow")}),
        record("tool@2.0.0", {dep("zlib@^3", "3.1.0", "follow")})});
    const std::vector<g::Node> active{{"app", "1.0.0"}, {"tool", "2.0.0"}, {"zlib", "3.1.0"}};
    const std::vector<std::string> installed{"2.9.0", "3.1.0", "3.5.0", "4.0.0"};

    auto verdict = g::check_use(graph, active, std::vector<g::Move>{{"zlib", "4.0.0", installed}});
    expect(fatal(eq(verdict.refusals.size(), 2u)));
    expect(eq(verdict.refusals[0].dependent.package, "app"));
    expect(eq(verdict.refusals[0].range, ">=1 <4"));
    // What every follow range allows at once, highest first.
    expect(eq(verdict.refusals[0].allowed, (std::vector<std::string>{"3.5.0", "3.1.0"})));
    expect(eq(verdict.refusals[1].dependent.package, "tool"));
    // Inside both ranges: nothing is said.
    verdict = g::check_use(graph, active, std::vector<g::Move>{{"zlib", "3.5.0", installed}});
    expect(static_cast<bool>(verdict.refusals.empty() && verdict.notices.empty()));
    // Outside only one: only that dependent is named.
    verdict = g::check_use(graph, active, std::vector<g::Move>{{"zlib", "2.9.0", installed}});
    expect(fatal(eq(verdict.refusals.size(), 1u)));
    expect(eq(verdict.refusals[0].dependent.package, "tool"));
}};

UTest XvmGraph__ABoundEdgeIsToldOnceAndNeverRefused{"XvmGraph.ABoundEdgeIsToldOnceAndNeverRefused", tag{"area:xvm"}, clause{"XVGRAPH-USE-BOUND"}, [] {
    const auto graph = graph_of({record("app@2.0.0", {dep("x@>=1 <4", "2.1.0")})});
    const std::vector<g::Node> active{{"app", "2.0.0"}, {"x", "2.1.0"}};
    auto verdict = g::check_use(graph, active, std::vector<g::Move>{{"x", "4.0.0", {"2.1.0", "4.0.0"}}});
    expect(static_cast<bool>(verdict.refusals.empty()));
    expect(fatal(eq(verdict.notices.size(), 1u)));
    expect(eq(verdict.notices[0].dependent.package, "app"));
    expect(eq(verdict.notices[0].boundTo, "2.1.0"));
    expect(eq(verdict.notices[0].now, "4.0.0"));
    expect(eq(verdict.notices[0].range, ">=1 <4"));
    // The version it is bound to is the version moved to: nothing changed for it.
    verdict = g::check_use(graph, active, std::vector<g::Move>{{"x", "2.1.0", {"2.1.0"}}});
    expect(static_cast<bool>(verdict.notices.empty()));
}};

// Reachable: the active versions and what their bound edges resolved to. One step out only.
UTest XvmGraph__TheReachableSetIsActiveAndBoundAndTheCheckIsOneStep{"XvmGraph.TheReachableSetIsActiveAndBoundAndTheCheckIsOneStep", tag{"area:xvm"}, clause{"XVGRAPH-REACHABLE"}, [] {
    const auto graph = graph_of({
        record("app@1.0.0", {dep("lib@2.1.0", "2.1.0")}),                      // active, bound to lib 2.1.0
        record("lib@2.1.0", {dep("x@>=1 <4", "3.0.0", "follow")}),             // reachable, not active
        record("idle@1.0.0", {dep("x@<2", "1.0.0", "follow")}),                // neither
        record("other@1.0.0", {dep("app@1.0.0", "1.0.0", "follow")})});         // depends on a dependent
    const std::vector<g::Node> active{{"app", "1.0.0"}, {"x", "3.0.0"}};
    const auto verdict = g::check_use(graph, active, std::vector<g::Move>{{"x", "4.0.0", {"3.0.0", "4.0.0"}}});
    expect(fatal(eq(verdict.refusals.size(), 1u)));
    expect(eq(verdict.refusals[0].dependent.package, "lib")) << "reached through app's bound edge";
    // Moving x does not move app, so what depends on app is not asked.
    expect(static_cast<bool>(std::ranges::none_of(verdict.refusals, [](const auto& b) { return b.dependent.package == "other" || b.dependent.package == "idle"; })));
}};

UTest XvmGraph__TheStoreIsReadFromItsResolutionRecords{"XvmGraph.TheStoreIsReadFromItsResolutionRecords", tag{"area:xvm"}, clause{"XVGRAPH-EDGES"}, [] {
    auto home = tk::Home::isolated("xvgraph-store");
    const auto store = home.root() / "xpkgs";
    tk::write_file(store / "xim-x-app" / "1.0.0" / ".xlings-resolution.json",
                   record("xim:app@1.0.0", {dep("zlib@^3", "3.1.0", "follow")}).dump());
    tk::write_file(store / "xim-x-app" / "2.0.0" / ".xlings-resolution.json", "{ not json");
    tk::write_file(store / "xim-x-zlib" / "3.1.0" / "README", "a payload with no record");
    const auto graph = g::read(store);
    expect(fatal(eq(graph.edges.size(), 1u))) << "a record that cannot be read is no edge";
    expect(eq(graph.edges[0].to, "zlib"));
    expect(eq(g::read(store / "nothing").edges.size(), 0u));
}};

UTest XvmGraph__ThePlaneIsThePackagesOfTheActiveRegistrations{"XvmGraph.ThePlaneIsThePackagesOfTheActiveRegistrations", tag{"area:xvm"}, clause{"XVGRAPH-REACHABLE"}, [] {
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"].path = "/h/data/xpkgs/xim-x-gcc/15.1.0/bin/gcc";
    db["cc"].versions["15.1.0"].path = "/h/data/xpkgs/xim-x-gcc/15.1.0/bin/cc";
    db["zlib"].versions["local:3.1.0"].path = "/h/data/xpkgs/xim-x-zlib/3.1.0/lib";
    db["lone"].versions["1"].path = "/not/a/store/path";
    const xlings::xvm::Workspace workspace{{"gcc", "15.1.0"}, {"cc", "15.1.0"}, {"zlib", "local:3.1.0"}, {"lone", "1"}, {"ghost", "9"}};
    const auto plane = g::plane_of(db, workspace);
    expect(eq(plane.size(), 2u)) << "one node a package, none for what names no package";
    expect(static_cast<bool>(std::ranges::find(plane, g::Node{"gcc", "15.1.0"}) != plane.end()));
    expect(static_cast<bool>(std::ranges::find(plane, g::Node{"zlib", "3.1.0"}) != plane.end()));
}};

// One grammar for a package and its constraint, the runner's and a dependency's (spec §4.8).
UTest XvmGraph__TheRunnersConditionReadsTheGrammarOfDeps{"XvmGraph.TheRunnersConditionReadsTheGrammarOfDeps", tag{"area:xvm"}, clause{"XVM-CONSTRAINT-GRAMMAR"}, [] {
    namespace r = xlings::xvm::runner;
    const auto exact = r::parse_condition("xim:okrun@0.7.3");
    expect(fatal(static_cast<bool>(exact)));
    expect(eq(exact->exact, "0.7.3"));
    const auto range = r::parse_condition("xim:okrun@>=0.7.1 <1");
    expect(fatal(static_cast<bool>(range)));
    expect(eq(range->package, "xim:okrun"));
    expect(eq(range->range, ">=0.7.1 <1"));
    expect(eq(r::parse_condition("okrun@0.7")->range, "0.7")) << "a prefix is a range";
    expect(eq(r::parse_condition("okrun@^0.7")->range, "^0.7"));
    expect(eq(r::parse_condition("xim:okrun>=0.7.1")->range, ">=0.7.1")) << "without the '@', as before";
    expect(!static_cast<bool>(r::parse_condition("okrun@")));
    expect(!static_cast<bool>(r::parse_condition("@1.0.0")));
    expect(!static_cast<bool>(r::parse_condition("okrun@>=x.y")));
}};

// What a forced switch left: a follower reachable and its program active outside the range.
UTest XvmGraph__WhatIsLeftOutsideItsRangeIsFoundWithTheVersionsThatFit{"XvmGraph.WhatIsLeftOutsideItsRangeIsFoundWithTheVersionsThatFit", tag{"area:xvm"}, clause{"XVGRAPH-DOCTOR"}, [] {
    const auto graph = graph_of({
        record("app@1.0.0", {dep("zlib@>=1 <4", "3.1.0", "follow")}),
        record("bound@1.0.0", {dep("zlib@>=1 <4", "3.1.0")}),                // bound: never outside
        record("idle@1.0.0", {dep("zlib@<2", "1.0.0", "follow")})});          // not reachable
    const std::map<std::string, std::vector<std::string>> installed{{"zlib", {"2.9.0", "3.1.0", "4.0.0"}}};
    const std::vector<g::Node> forced{{"app", "1.0.0"}, {"bound", "1.0.0"}, {"zlib", "4.0.0"}};
    const auto left = g::outside(graph, forced, installed);
    expect(fatal(eq(left.size(), 1u)));
    expect(eq(left[0].dependent.package, "app"));
    expect(eq(left[0].allowed, (std::vector<std::string>{"3.1.0", "2.9.0"})));
    const std::vector<g::Node> fine{{"app", "1.0.0"}, {"zlib", "3.1.0"}};
    expect(static_cast<bool>(g::outside(graph, fine, installed).empty()));
    // A program not active here is not outside anything.
    expect(static_cast<bool>(g::outside(graph, std::vector<g::Node>{{"app", "1.0.0"}}, installed).empty()));
}};

UTest XvmGraph__AScopesBindingsFlipTheKindOfTheEdgesTheyName{"XvmGraph.AScopesBindingsFlipTheKindOfTheEdgesTheyName", tag{"area:xvm"}, clause{"XVGRAPH-BINDINGS"}, [] {
    auto graph = graph_of({record("xim:app@1.0.0", {dep("xim:zlib@>=1 <4", "3.1.0", "follow"), dep("xim:tool@>=2", "2.1.0")}),
                           record("xim:other@2.0.0", {dep("xim:tool@>=2", "2.1.0")})});
    g::apply_bindings(graph, {{"app.zlib", "bound"}, {"app.tool", "follow"}, {"nobody.tool", "follow"}});
    expect(fatal(eq(graph.edges.size(), 3u)));
    expect(eq(graph.edges[0].kind, g::Kind::bound));    // app.zlib written follow, flipped to bound
    expect(eq(graph.edges[1].kind, g::Kind::follow));   // app.tool written bound, flipped to follow
    expect(eq(graph.edges[2].kind, g::Kind::bound));    // other.tool: no key names it
    // The moves then judge as the kinds say.
    const std::vector<g::Node> active{{"app", "1.0.0"}, {"zlib", "3.1.0"}, {"tool", "2.1.0"}};
    const std::vector<g::Move> moves{{"tool", "1.0.0", {"1.0.0", "2.1.0"}}};
    const auto verdict = g::check_use(graph, active, moves);
    expect(eq(verdict.refusals.size(), 1u));
}};

// The entry runs an ok program itself when the scope's configured runner and the program's
// condition both admit its libokrun; its okrun role is the okrun command line.
UTest XvmGraph__TheEntryRunsAnOkProgramItsConditionsAdmit{"XvmGraph.TheEntryRunsAnOkProgramItsConditionsAdmit", tag{"area:xvm"}, clause{"ENTRY-OK-PROGRAM"}, [] {
    namespace r = xlings::xvm::runner;
    const std::map<std::string, std::string> none;
    expect(r::entry_runs_ok(none, "", "0.8.0"));
    expect(r::entry_runs_ok(none, "xim:okrun>=0.7.1", "0.8.0"));
    expect(!r::entry_runs_ok(none, "xim:okrun>=0.8.2", "0.8.0"));
    expect(!r::entry_runs_ok(none, "xim:other", "0.8.0"));
    expect(!r::entry_runs_ok({{"ok", "xim:okrun@0.7.3"}}, "", "0.8.0"));
    expect(r::entry_runs_ok({{"ok", "xim:okrun>=0.8.0"}}, "", "0.8.0"));
    const auto line = r::command_line(r::entry_okrun_command(), "/h/bin/xlings", "/h/data/xpkgs/m/1/m.okb", "mcpp");
    expect(eq(line, std::vector<std::string>{"/h/bin/xlings", "--argv0=mcpp", "--", "/h/data/xpkgs/m/1/m.okb"}));
}};
