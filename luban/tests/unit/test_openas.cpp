// luban's verbs in openas (openlifa.openas, whose own suite tests the specification): they pass
// its conformance check, and their JSON arguments become the command line they stand for.
import xlings.test.support;
import std;
import nlohmann.json;
import openas;
import openas.conformance;
import luban.cli;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using Json = nlohmann::json;

UTest OpenAs__LubansVerbsConformAndTheirArgumentsBecomeItsCommandLine{"OpenAs.LubansVerbsConformAndTheirArgumentsBecomeItsCommandLine", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-DESCRIBE"}, [] {
    const auto verbs = luban::cli::verbs();
    const auto report = openas::conformance::check(verbs);
    for (const auto& f : report.failed) expect(false) << f;
    expect(gt(verbs.size(), 10u));
    // Every command of the tree is a verb or says why it is not.
    const auto has = [&](std::string_view n) { return std::ranges::any_of(verbs, [&](const auto& v) { return v.name == n; }); };
    for (const auto* n : {"new", "enter", "run", "status", "config", "rm", "export", "import", "write", "setup"}) expect(static_cast<bool>(has(n))) << n;
    expect(!static_cast<bool>(has("interface")));
    const auto d = luban::cli::describe_json();
    expect(eq(d["openas"], std::string(openas::version)));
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
