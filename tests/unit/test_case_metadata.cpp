// A case's metadata -- its clauses, tags, capabilities and resources -- is stated by the program
// before any case runs: started in mtest's list mode, the program reports every case with its
// attributes and runs none (TK-META). The ledgers, the planner and the gate read it from there; no
// registry of xlings' own exists beside it.
import luban.testkit;
import luban.platform;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

UTest CaseMetadata__TheProgramStatesEveryCaseBeforeAnyRuns{"CaseMetadata.TheProgramStatesEveryCaseBeforeAnyRuns", tag{"area:testkit"}, clause{"TK-META"}, [] {
    const auto report = temp_dir() / "list.ndjson";
    auto environment = tk::inherited_env();
    environment["MTEST_PROTOCOL"] = "1";
    environment["MTEST_REPORT"] = report.string();
    environment["MTEST_MODE"] = "list";
    environment.erase("MTEST_SELECT");
    const auto listed = tk::run({.argv = {luban::platform::get_executable_path().string()},
                                 .env = std::move(environment),
                                 .cwd = temp_dir()});
    expect(fatal(eq(listed.exit_code, 0))) << listed.transcript();

    std::size_t cases = 0;
    bool self = false;
    std::vector<std::string> ran;
    std::istringstream lines(tk::read_file(report));
    for (std::string line; std::getline(lines, line);) {
        const auto event = nlohmann::json::parse(line, nullptr, false);
        if (!event.is_object()) continue;
        const auto kind = event.value("e", std::string());
        if (kind == "case") {
            ++cases;
            expect(static_cast<bool>(event.contains("clauses") && event["clauses"].is_array())) << line;
            expect(static_cast<bool>(event.contains("tags") && event["tags"].is_array())) << line;
            if (event.value("id", std::string()) == "CaseMetadata.TheProgramStatesEveryCaseBeforeAnyRuns") {
                self = true;
                expect(ne(std::ranges::find(event["clauses"], "TK-META"), event["clauses"].end())) << line;
                expect(ne(std::ranges::find(event["tags"], "area:testkit"), event["tags"].end())) << line;
            }
        } else if (kind == "begin" || kind == "end" || kind == "failure") {
            ran.push_back(line);
        }
    }
    expect(gt(cases, 1u)) << "the program lists its cases";
    expect(static_cast<bool>(self)) << "this case is among them, with its clause";
    expect(static_cast<bool>(ran.empty())) << "listing runs no case: " << (ran.empty() ? "" : ran.front());
}};
