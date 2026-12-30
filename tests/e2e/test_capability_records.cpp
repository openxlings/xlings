// A capability's answer is its records (interface-ndjson-v1 §7; design 2026-12-11 §6.3, D10): every
// read capability declares the record kinds it emits and emits each of them; `list` emits
// `installed_packages` and `list --json` prints it. The handshake is opencaps' (registry: openlifa
// opencaps SPEC.md §5): what xlings provides, compared with what its driver needs.
import luban.testkit;
import std;
import nlohmann.json;
import opencaps;
import opencaps.conformance;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

// The data events of one capability run, by kind, in order.
std::vector<std::string> data_kinds(const tk::RunResult& r) {
    std::vector<std::string> kinds;
    for (const auto& line : r.json_lines())
        if (line.value("kind", "") == "data") kinds.push_back(line.value("dataKind", ""));
    return kinds;
}

// What each read capability is run with on the home below. A read capability that is not here is
// a failure: a new one comes with its case.
const std::map<std::string, std::string>& read_arguments() {
    static const std::map<std::string, std::string> value{
        {"search_packages", R"({"keyword":"fixture"})"},
        {"plan_install", R"({"targets":["xim:fixture-data@1.0.0"]})"},
        {"list_packages", R"({})"},
        {"package_info", R"({"target":"xim:fixture-tool"})"},
        {"payload_status", R"({"targets":["xim:fixture-tool@1.0.0"]})"},
        {"network_endpoints", R"({})"},
        {"probe_url", R"({"url":"http://127.0.0.1:9/","socket_timeout_ms":500})"},
        {"index_mirror", R"({})"},
        {"index_status", R"({"ttl_seconds":3600})"},
        {"store_upstreams", R"({})"},
        {"store_duplicates", R"({})"},
        {"environment_info", R"({})"},
        {"list_installed_versions", R"({"target":"fixture-tool"})"},
        {"system_status", R"({})"},
        {"list_index_versions", R"({})"},
        {"list_subos", R"({})"},
        {"list_subos_shims", R"({})"},
        {"list_repos", R"({})"},
        {"env", R"({})"},
        {"subos_env", R"({})"},
        {"subos_events", R"({"name":"default"})"},
    };
    return value;
}

}  // namespace

E2E CapabilityRecords__ListEmitsInstalledPackagesAndPrintsItWithJson{"CapabilityRecords.ListEmitsInstalledPackagesAndPrintsItWithJson", tag{"area:interface"}, tag{"medium"}, clause{"LIST-RECORDS"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("list-records");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();

    // Through the interface: the record, before the rendering made from it.
    auto listed = home.xlings({"interface", "list_packages", "--args", "{}"});
    const auto kinds = data_kinds(listed);
    const auto record = std::ranges::find(kinds, "installed_packages");
    expect(fatal(ne(record, kinds.end()))) << listed.transcript();
    const auto rendering = std::ranges::find(kinds, "styled_list");
    expect(rendering == kinds.end() || record < rendering) << listed.transcript();

    // On the command line: stdout is the record, one JSON document.
    auto json = home.xlings({"list", "--json"});
    expect(fatal(eq(json.exit_code, 0))) << json.transcript();
    const auto doc = nlohmann::json::parse(json.out, nullptr, false);
    expect(fatal(static_cast<bool>(doc.is_object()))) << json.out;
    expect(eq(doc["scope"].value("kind", ""), "subos")) << doc.dump();
    expect(eq(doc["scope"].value("name", ""), "default")) << doc.dump();
    const auto& packages = doc["packages"];
    const auto row = std::ranges::find_if(packages, [](const nlohmann::json& p) { return p.value("name", "") == "fixture-tool"; });
    expect(fatal(ne(row, packages.end()))) << doc.dump();
    expect(eq(row->value("package", ""), "xim:fixture-tool"));
    expect(eq(row->value("version", ""), "1.0.0"));
    // Its recipe declares no `programs`; the program it registers is its own, and says it is active (#766).
    expect(static_cast<bool>(std::ranges::contains((*row)["programs"], nlohmann::json("fixture-tool")))) << row->dump();
    expect(eq(row->value("active", false), true)) << row->dump();
    expect(static_cast<bool>(std::ranges::contains((*row)["subos"], nlohmann::json("default")))) << row->dump();
}};

// A listing is one scope's (#819): what another SubOS alone uses is in the store both share, and not here.
E2E ListScope__APackageOfAnotherSubosIsNotListed{"ListScope.APackageOfAnotherSubosIsNotListed", tag{"area:interface"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("list-scope");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "dev"}).exit_code, 0)));
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "dev", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto names = [&](std::vector<std::string> args) {
        std::set<std::string> out;
        const auto ran = home.xlings(args);
        const auto doc = nlohmann::json::parse(ran.out, nullptr, false);
        expect(fatal(static_cast<bool>(doc.is_object()))) << ran.transcript();
        for (const auto& p : doc["packages"]) out.insert(p.value("name", ""));
        return out;
    };
    expect(!names({"list", "--json"}).contains("fixture-tool")) << "a package of `dev` alone is listed in `default`";
    expect(names({"list", "--all", "--json"}).contains("fixture-tool"));
    expect(names({"list", "--subos", "dev", "--json"}).contains("fixture-tool"));
    expect(eq(home.xlings({"list", "--subos", "none"}).exit_code, 1));
    expect(eq(home.xlings({"list", "--subos", "dev", "--all"}).exit_code, 2));
    const auto said = home.xlings({"list"});
    expect(static_cast<bool>(said.transcript().contains("1 more in other SubOSes"))) << said.transcript();
    // Used here as well, it is listed here.
    installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(names({"list", "--json"}).contains("fixture-tool"));
    expect(!static_cast<bool>(home.xlings({"list"}).transcript().contains("more in other")));
}};

// So is what a project alone uses: the shell's list has it when the shell uses it.
E2E ListScope__APackageOfAProjectIsNotListedInTheShell{"ListScope.APackageOfAProjectIsNotListedInTheShell", tag{"area:interface"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("list-project");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\nfixture-tool = \"1.0.0\"\n");
    const auto in_project = [&](std::vector<std::string> args) { return home.xlings(tk::RunOptions{.argv = std::move(args), .cwd = project}); };
    const auto installed = in_project({"install", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto listed = [&](const auto& ran) { return static_cast<bool>(ran.out.contains("fixture-tool")); };
    const auto said = home.xlings({"list"});
    expect(!listed(said) && static_cast<bool>(said.transcript().contains("1 more in other SubOSes and projects"))) << said.transcript();
    expect(listed(home.xlings({"list", "--all"})));
    expect(listed(in_project({"list"})));
    const auto too = home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"});
    expect(fatal(eq(too.exit_code, 0))) << too.transcript();
    expect(listed(home.xlings({"list"})));
    expect(listed(in_project({"list"})));
}};

// A call that a refusal ends says why in its `error` too, for a client that reads errors alone (#820).
E2E CapabilityRecords__ARefusalIsTheErrorOfItsCall{"CapabilityRecords.ARefusalIsTheErrorOfItsCall", tag{"area:interface"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("refusal-error");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto ran = home.xlings({"interface", "subos_command", "--args", R"({"argv":["new","sbox","--from","luban:tiny","--rootfs"]})"});
    expect(eq(ran.exit_code, 1)) << ran.transcript();
    std::vector<nlohmann::json> errors;
    for (const auto line : std::views::split(ran.out, '\n')) {
        const auto j = nlohmann::json::parse(std::string_view(line), nullptr, false);
        if (j.is_object() && j.value("kind", "") == "error") errors.push_back(j);
    }
    expect(fatal(eq(errors.size(), 1u))) << ran.transcript();
    expect(static_cast<bool>(errors[0].value("message", "").contains("subos.luban_tier"))) << errors[0].dump();
    expect(eq(errors[0].value("hint", ""), "luban new sbox --xpkg luban:tiny")) << errors[0].dump();
}};

// A version that no entry has is not there: a client asks its index again for that, and mcpp takes any other code of a
// refused install for the end (2026.12.29.1 said E_UNSUPPORTED).
E2E CapabilityRecords__AVersionNoEntryHasIsNotFound{"CapabilityRecords.AVersionNoEntryHasIsNotFound", tag{"area:interface"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("refusal-version");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto ran = home.xlings({"interface", "install_packages", "--args", R"({"targets":["xim:fixture-tool@9.9.9"],"yes":true})"});
    expect(eq(ran.exit_code, 1)) << ran.transcript();
    std::vector<nlohmann::json> errors;
    for (const auto line : std::views::split(ran.out, '\n')) {
        const auto j = nlohmann::json::parse(std::string_view(line), nullptr, false);
        if (j.is_object() && j.value("kind", "") == "error") errors.push_back(j);
    }
    expect(fatal(eq(errors.size(), 1u))) << ran.transcript();
    expect(eq(errors[0].value("code", ""), "E_NOT_FOUND")) << errors[0].dump();
    expect(static_cast<bool>(errors[0].value("message", "").contains("9.9.9"))) << errors[0].dump();
}};

// A client tells a verb this xlings does not have from one that refused by these words (luban, of `domain_prepare`).
E2E CapabilityRecords__AVerbThatIsNotThereIsSaidByFixedWords{"CapabilityRecords.AVerbThatIsNotThereIsSaidByFixedWords", tag{"area:interface"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("missing-verb");
    const auto ran = home.xlings({"interface", "no_such_verb", "--args", "{}"});
    expect(eq(ran.exit_code, 1)) << ran.transcript();
    std::vector<nlohmann::json> errors;
    for (const auto line : std::views::split(ran.out, '\n')) {
        const auto j = nlohmann::json::parse(std::string_view(line), nullptr, false);
        if (j.is_object() && j.value("kind", "") == "error") errors.push_back(j);
    }
    expect(fatal(eq(errors.size(), 1u))) << ran.transcript();
    expect(eq(errors[0].value("code", ""), "E_NOT_FOUND")) << errors[0].dump();
    expect(eq(errors[0].value("message", ""), "unknown capability: no_such_verb")) << errors[0].dump();
}};

E2E CapabilityRecords__EveryReadEmitsTheRecordsItDeclares{"CapabilityRecords.EveryReadEmitsTheRecordsItDeclares", tag{"area:interface"}, tag{"medium"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("capability-records");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    // An audit with one event, as a session leaves it.
    tk::write_file(home.dir() / "logs/subos/default/events.ndjson",
                   R"({"ts":"2026-12-13T00:00:00Z","kind":"lifecycle","event":"session-start"})" "\n");

    auto listing = home.xlings({"interface", "--list"});
    const auto doc = nlohmann::json::parse(listing.out, nullptr, false);
    expect(fatal(static_cast<bool>(doc.is_object()))) << listing.transcript();
    int reads = 0;
    for (const auto& c : doc["capabilities"]) {
        if (!c.value("reads", false)) continue;
        ++reads;
        const auto name = c.value("name", "");
        const auto records = c["outputSchema"].value("x-records", nlohmann::json::array());
        // A read whose only output is rendering fails.
        expect(gt(records.size(), 0u)) << name << " declares no records";
        const auto args = read_arguments().find(name);
        expect(ne(args, read_arguments().end())) << name << " has no case here";
        if (args == read_arguments().end()) continue;
        auto ran = home.xlings({"interface", name, "--args", args->second});
        const auto kinds = data_kinds(ran);
        for (const auto& kind : records)
            expect(static_cast<bool>(std::ranges::contains(kinds, kind.get<std::string>())))
                << name << " did not emit " << kind.dump() << ": " << ran.transcript();
    }
    expect(ge(reads, static_cast<int>(read_arguments().size()))) << listing.out;
}};

E2E CapabilityRecords__TheHandshakeIsOpencapsProvidesAndNeeds{"CapabilityRecords.TheHandshakeIsOpencapsProvidesAndNeeds", tag{"area:interface"}, tag{"fast"}, clause{"CAPS-HANDSHAKE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("caps-handshake");
    auto version = home.xlings({"interface", "--version"});
    expect(fatal(eq(version.exit_code, 0))) << version.transcript();
    const auto doc = nlohmann::json::parse(version.out, nullptr, false);
    expect(fatal(static_cast<bool>(doc.is_object()))) << version.out;

    // What it provides is opencaps' text, registered names at registered levels.
    opencaps::Provides provides;
    for (const auto& p : doc.value("provides", nlohmann::json::array()))
        expect(static_cast<bool>(opencaps::parse_provision(p.get<std::string>(), provides))) << p.dump();
    expect(static_cast<bool>(opencaps::conformance::check(provides).ok())) << doc["provides"].dump();
    expect(ge(provides["xlings-interface"], 2)) << doc["provides"].dump();
    expect(static_cast<bool>(doc.contains("needs") && doc["needs"].is_array())) << version.out;

    // A driver's needs against it: met, or unmet with what is provided -- the side that is behind.
    const std::vector<opencaps::Need> driver{{"xlings-interface", 1}, {"presenter", 1}};
    expect(eq(opencaps::unmet(driver, provides).size(), 0u));
    const std::vector<opencaps::Need> newer{{"xlings-interface", opencaps::known_level("xlings-interface") + 1}};
    const auto behind = opencaps::unmet(newer, provides);
    expect(fatal(eq(behind.size(), 1u)));
    expect(ne(behind[0].why().find("xlings-interface 2 is provided"), std::string::npos)) << behind[0].why();
}};

E2E CapabilityRecords__AReadCommandsJsonIsItsRecordOnStdout{"CapabilityRecords.AReadCommandsJsonIsItsRecordOnStdout", tag{"area:cli"}, tag{"medium"}, clause{"CAPABILITY-RECORD-CONTRACT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("json-rule");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"}).exit_code, 0)));
    // Each read command that declares records: stdout is one JSON document, and nothing else.
    const std::vector<std::pair<std::vector<std::string>, std::string>> reads{
        {{"list", "--json"}, "packages"},
        {{"search", "fixture", "--json"}, ""},
        {{"info", "xim:fixture-tool", "--json"}, "package"},
        {{"subos", "list", "--json"}, "entries"},
        {{"self", "config", "--json"}, "home"},
        {{"profile", "list", "--json"}, "generations"},
    };
    for (const auto& [argv, key] : reads) {
        auto r = home.xlings(argv);
        expect(eq(r.exit_code, 0)) << r.transcript();
        const auto doc = nlohmann::json::parse(r.out, nullptr, false);
        expect(!static_cast<bool>(doc.is_discarded())) << argv.front() << ": " << r.out;
        if (!key.empty()) expect(static_cast<bool>(doc.is_object() && doc.contains(key))) << argv.front() << ": " << r.out;
    }
    // An error is said on stderr, and stdout stays empty.
    auto refused = home.xlings({"why", "nothing-installed", "--json"});
    expect(ne(refused.exit_code, 0));
    expect(eq(refused.out, std::string())) << refused.out;
    expect(ne(refused.err.find("no resolution record"), std::string::npos)) << refused.transcript();
}};
