// The home config with a slip in it: read past, mended before a change, never guessed (upgrade-and-compatibility §1).
import std;
import mcpplibs.mtest;
import luban.testkit;
import nlohmann.json;
import xlings.core.home_config;
import xlings.core.home_health;
import xlings.core.log;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace health = xlings::home_health;
using nlohmann::json;

namespace {

// A home with two SubOS and one program registered, written as xlings writes it: the version records in both places.
json lay_out(const fs::path& home) {
    const json versions = {{"node", {{"versions", {{"22.0.0", {{"path", "/p"}}}}}}}, {"npm", {{"versions", {{"10.0.0", {{"path", "/p"}}}}}}}};
    const json config = {{"activeSubos", "work"}, {"index_repos", json::array({{{"name", "own"}, {"url", "file:///srv/own"}}})},
                         {"lang", "zh"}, {"mirror", "CN"}, {"subos", {{"default", {{"dir", ""}}}, {"work", {{"dir", ""}}}}},
                         {"versions", versions}};
    for (const auto* name : {"default", "work"}) tk::write_file(home / "subos" / name / ".xlings.json", "{}");
    fs::create_directories(home / "data" / "xpkgs" / "xim-x-node" / "22.0.0");
    tk::write_file(home / ".xlings.json", config.dump(2));
    tk::write_file(home / "data" / "versions.json", json{{"format", 1}, {"stamp", ""}, {"versions", versions}}.dump(2));
    return config;
}

void replace_in(const fs::path& file, std::string_view from, std::string_view to) {
    auto text = tk::read_file(file);
    const auto at = text.find(from);
    expect(fatal(ne(at, std::string::npos))) << from;
    tk::write_file(file, text.replace(at, from.size(), to));
}

std::vector<fs::path> kept_in(const fs::path& home) {
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(home))
        if (e.path().filename().string().starts_with(".xlings.json.corrupt-")) out.push_back(e.path());
    return out;
}

// What a change of the home says while it begins.
struct Began {
    std::expected<json, std::string> doc;
    std::string said;
};
Began begin_change(const fs::path& home) {
    const auto level = xlings::log::get_level();
    xlings::log::set_level(xlings::log::Level::Info);
    tk::capture_stderr();
    auto doc = health::for_change(home);
    auto said = tk::captured_stderr();
    xlings::log::set_level(level);
    return {std::move(doc), std::move(said)};
}

}  // namespace

UTest HomeHealth__AWholeConfigIsReadAsItIs{"HomeHealth.AWholeConfigIsReadAsItIs", clause{"FAULT-HOME-CONFIG"}, [] {
    auto h = tk::Home::isolated("health-whole");
    expect(health::healthy(h.dir()) && health::read(h.dir()).found.empty()) << "a home without a config is a new one";
    const auto config = lay_out(h.dir());
    expect(health::healthy(h.dir()));
    expect(!health::notice(h.dir()));
    const auto [doc, said] = begin_change(h.dir());
    expect(fatal(doc.has_value()));
    expect(*doc == config && said.empty() && kept_in(h.dir()).empty());
    // `null` is a setting left unset.
    replace_in(h.dir() / ".xlings.json", "\"CN\"", "null");
    expect(health::healthy(h.dir()) && health::read(h.dir()).found.empty());
    expect(!health::read(h.dir()).doc.contains("mirror"));
}};

// A slip costs the member it is in. What is written is what was read; the file as it was is kept, and one line says so.
UTest HomeHealth__AChangeMendsWhatReadingGave{"HomeHealth.AChangeMendsWhatReadingGave", clause{"FAULT-HOME-CONFIG"}, [] {
    struct Slip { std::string_view from, to, what, without; };
    for (const auto& [from, to, what, without] : {Slip{"\"zh\",", "\"zh\",  // mine", "is not readable JSON (line 9, column 18)", ""},
                                                  Slip{"\"CN\"", "CN", "is not readable JSON (line 10, column 13)", "mirror"},
                                                  Slip{"\"CN\"", "[\"CN\"]", "has an array for `mirror`, not a string", "mirror"}}) {
        auto h = tk::Home::isolated("health-mend");
        auto config = lay_out(h.dir());
        const auto file = h.dir() / ".xlings.json";
        replace_in(file, from, to);
        const auto broken = tk::read_file(file);
        if (!without.empty()) config.erase(std::string(without));

        const auto reading = health::read(h.dir());
        expect(reading.doc == config) << json::diff(config, reading.doc).dump();
        expect(!health::healthy(h.dir()));
        const auto notice = health::notice(h.dir()).value_or("");
        expect(eq(notice, std::format("{} {}; read {}; fix: xlings self doctor --fix", file.string(), what,
                                      without.empty() ? std::string("past it") : std::format("without `{}`", without))));
        expect(eq(tk::read_file(file), broken)) << "reading wrote the file";

        const auto [doc, said] = begin_change(h.dir());
        expect(fatal(doc.has_value())) << doc.error();
        expect(*doc == config);
        const auto kept = kept_in(h.dir());
        expect(fatal(eq(kept.size(), 1u)));
        expect(eq(tk::read_file(kept.front()), broken));
        expect(eq(json::parse(tk::read_file(file)).dump(), config.dump()));
        expect(eq(said, std::format("[warn] {} {}; repaired{}; the old file is {}\n", file.string(), what,
                                    without.empty() ? std::string() : std::format(" without `{}`", without), kept.front().filename().string())));
        expect(health::healthy(h.dir()));
        expect(begin_change(h.dir()).said.empty()) << "said once";
    }
}};

// What the home holds elsewhere too stands in: for a file left empty, one that ends early, a registry of another shape.
UTest HomeHealth__RecordsAndRegistryComeFromWhereTheyAreToo{"HomeHealth.RecordsAndRegistryComeFromWhereTheyAreToo", clause{"FAULT-HOME-CONFIG"}, [] {
    for (const std::string_view damage : {"empty", "cut", "registry", "records"}) {
        auto h = tk::Home::isolated("health-derived");
        const auto config = lay_out(h.dir());
        const auto file = h.dir() / ".xlings.json";
        const auto text = tk::read_file(file);
        if (damage == "empty") tk::write_file(file, "");
        else if (damage == "cut") tk::write_file(file, text.substr(0, text.find("\"subos\"")));
        else if (damage == "registry") tk::write_file(file, [&] { auto j = config; j["subos"] = json::array({"default"}); return j.dump(2); }());
        else replace_in(file, "\"npm\": {", "\"npm\": ");
        const auto [doc, said] = begin_change(h.dir());
        expect(fatal(doc.has_value())) << damage << ": " << doc.error();
        expect((*doc)["versions"] == config["versions"]) << damage << ": " << (*doc)["versions"].dump();
        expect((*doc)["subos"] == config["subos"]) << damage << ": " << (*doc)["subos"].dump();
        expect(eq(doc->value("mirror", "none"), std::string(damage == "empty" ? "none" : "CN"))) << damage;
        expect(eq(said.contains("repaired with the defaults;"), damage == "empty")) << said;
        expect(eq(kept_in(h.dir()).size(), 1u)) << damage;
    }
}};

// Records that nothing else holds are unknown, not empty: a change stops before it begins, and the person decides.
UTest HomeHealth__UnknownRecordsStopTheChange{"HomeHealth.UnknownRecordsStopTheChange", clause{"FAULT-HOME-CONFIG"}, [] {
    auto h = tk::Home::isolated("health-unknown");
    (void)lay_out(h.dir());
    const auto file = h.dir() / ".xlings.json";
    fs::remove(h.dir() / "data" / "versions.json");
    replace_in(file, "\"npm\": {", "\"npm\": ");
    const auto broken = tk::read_file(file);
    expect(!xlings::load_versions_json(h.dir())) << "a collection of the store must not take this for an empty home";
    const auto [doc, said] = begin_change(h.dir());
    expect(fatal(!doc.has_value()));
    expect(doc.error().contains("and data/versions.json has no version records; nothing was changed; fix: xlings self doctor --fix")) << doc.error();
    expect(said.empty()) << said;
    expect(eq(tk::read_file(file), broken));
    expect(kept_in(h.dir()).empty());

    const auto repaired = health::repair(h.dir());
    expect(fatal(repaired.has_value())) << repaired.error();
    expect(eq(tk::read_file(repaired->kept), broken));
    expect(health::healthy(h.dir()));
    const auto written = json::parse(tk::read_file(file));
    expect(written["versions"].empty() && eq(written.value("mirror", ""), std::string("CN"))) << written.dump();

    // A home that never installed anything has none to lose.
    auto fresh = tk::Home::isolated("health-fresh");
    tk::write_file(fresh.dir() / ".xlings.json", "{\"mirror\": \"CN\", oops");
    expect(begin_change(fresh.dir()).doc.has_value());
}};
