// A system's generations over the interface (design 2026-12-31 §3): a change is prepared whole and changes nothing that
// is in effect, is taken where nothing changed meanwhile, and is gone back from the same way.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.rootfs;
import luban.subos.service.generation;
import xlings.test.support.presenter;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace rf = luban::subos::rootfs;
namespace sv = luban::subos::service;
using Json = nlohmann::json;

namespace {

struct Said {
    int exit_code { 0 };
    std::string transcript;
    std::map<std::string, Json> records;   // the last of each kind
};

struct System {
    tk::Home home;
    fs::path dir;
    explicit System(std::string_view name) : home(tk::Home::isolated(name)), dir(home.dir() / "subos/box") {
        tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
        expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
        const auto made = xlings::test::new_root(home, "box", {}, {});
        expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    }
    int now() const { return rf::current(dir).value_or(0); }
    Said ask(std::string capability, Json call) const {
        call["subos"] = "box";
        const auto run = home.xlings({"interface", std::move(capability), "--args", call.dump()});
        Said out{.exit_code = run.exit_code, .transcript = run.transcript(), .records = {}};
        std::istringstream lines(run.out);
        for (std::string text; std::getline(lines, text);) {
            const auto line = Json::parse(text, nullptr, false);
            if (!line.is_object() || line.value("kind", "") != "data") continue;
            auto payload = line.value("payload", Json());
            if (payload.is_string()) payload = Json::parse(payload.get<std::string>(), nullptr, false);
            out.records.insert_or_assign(line.value("dataKind", std::string{}), std::move(payload));
        }
        return out;
    }
    Json prepare(Json change) const {
        const auto said = ask("prepare_generation", {{"change", std::move(change)}, {"asked_by", "edition"}, {"reason", "a trial"}});
        expect(fatal(eq(said.exit_code, 0))) << said.transcript;
        expect(fatal(said.records.contains("generation"))) << said.transcript;
        return said.records.at("generation");
    }
    void install(std::string package) const {
        const auto run = home.xlings({"install", std::move(package), "--subos", "box", "-y"});
        expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    }
    bool shows(const fs::path& usr, std::string_view program) const {
        std::error_code none;
        return fs::exists(fs::symlink_status(usr / "bin" / program, none));
    }
    // What `list` says is there; what is declared alone is not.
    std::string listed() const {
        std::istringstream lines(home.xlings({"list", "--subos", "box"}).out);
        std::string out;
        for (std::string line; std::getline(lines, line);)
            if (!line.contains("not installed")) out += line + "\n";
        return out;
    }
};

// Every file of the SubOS that says what is in effect, and its settings: their bytes, and where each link leads.
std::map<std::string, std::string> state_of(const System& system) {
    std::map<std::string, std::string> out;
    const auto take = [&](const fs::path& at) {
        std::error_code ec;
        const auto name = at.lexically_relative(system.home.dir()).generic_string();
        if (fs::is_symlink(fs::symlink_status(at, ec))) out[name] = "-> " + fs::read_symlink(at, ec).generic_string();
        else if (fs::is_regular_file(at, ec)) out[name] = tk::read_file(at);
    };
    for (const char* file : {"xlings.toml", "xlings.lock", "packages.json", ".xlings.json", "root", "content/current"}) take(system.dir / file);
    for (const char* tree : {"usr", "lib", "share", "etc"}) {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(system.dir / tree, ec), end; !ec && it != end; it.increment(ec)) take(it->path());
    }
    std::error_code ec;
    for (fs::directory_iterator it(system.home.dir() / "config/subos/box", ec), end; !ec && it != end; it.increment(ec)) take(it->path());
    // The notes for earlier clients say when a file was written, not what is in effect.
    for (auto& [name, text] : out)
        if (name.ends_with("packages.json")) { auto doc = Json::parse(text); doc.erase("exported"); doc.erase("since"); text = doc.dump(); }
    return out;
}

// Whether `list' has the package as one that is declared and not in effect, and says what brings the two together.
bool idle(const std::string& listed, const std::string& package) {
    const auto at = listed.find(package);
    return at != std::string::npos && listed.substr(at, listed.find('\n', at) - at).contains("not in effect")
        && listed.contains("xlings install xim:" + package) && listed.contains("xlings remove xim:" + package);
}

void same(const std::map<std::string, std::string>& was, const std::map<std::string, std::string>& is) {
    for (const auto& [name, text] : was) expect(is.contains(name) && is.at(name) == text) << name << ": " << text.substr(0, 300) << "\n is: " << (is.contains(name) ? is.at(name).substr(0, 300) : "gone");
    for (const auto& [name, text] : is) expect(was.contains(name)) << name << " is new";
}

}  // namespace

E2E Generations__AChangeIsPreparedWholeAndNothingInEffectChanges{"Generations.AChangeIsPreparedWholeAndNothingInEffectChanges", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-GEN-PREPARED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    System box("generations-prepared");
    box.install("xim:fixture-data@1.0.0");
    const int base = box.now();
    const auto before = state_of(box);

    const auto made = box.prepare({{"install", {"xim:fixture-tool@1.0.0"}}, {"remove", {"xim:fixture-data"}}});
    const int number = made.value("number", 0);
    expect(eq(made.value("state", ""), "prepared"));
    expect(eq(made.value("base", 0), base));
    expect(gt(number, base));
    expect(eq(made["packages"].size(), 2u)) << made.dump();
    expect(box.shows(made.value("usr", std::string{}), "fixture-tool")) << "it is there to be tried";
    expect(eq(box.now(), base));
    expect(!box.shows(box.dir / "root/usr", "fixture-tool"));
    same(before, state_of(box));
    expect(!box.listed().contains("fixture-tool")) << box.listed();

    // Listed for whoever asks, and no generation of a program that knows numbers alone.
    const auto info = box.home.xlings({"interface", "environment_info", "--args", R"({"name":"box"})"});
    expect(info.out.contains(R"(\"state\":\"prepared\")") || info.out.contains(R"("state":"prepared")")) << info.transcript();
    expect(!std::ranges::contains(rf::generations(box.dir), number));

    const auto taken = box.ask("take_generation", {{"number", number}, {"expected", base}});
    expect(fatal(eq(taken.exit_code, 0))) << taken.transcript;
    expect(eq(box.now(), number));
    expect(box.shows(box.dir / "root/usr", "fixture-tool"));
    const auto listed = box.listed();
    expect(listed.contains("fixture-tool")) << listed;
    expect(idle(listed, "fixture-data@1.0.0")) << "declared, and the generation is without it: " << listed;
    // Who prepares a change of a system says what is in it, not what the person declares.
    expect(eq(tk::read_file(box.dir / "xlings.toml"), before.at("subos/box/xlings.toml")));

    // Back: one act, and what it had is what it has -- the package that was removed since, its record included.
    const auto back = box.ask("take_generation", {{"number", base}, {"expected", number}});
    expect(fatal(eq(back.exit_code, 0))) << back.transcript;
    expect(eq(box.now(), base));
    expect(!box.shows(box.dir / "root/usr", "fixture-tool"));
    same(before, state_of(box));
    expect(box.listed().contains("fixture-data"));
    expect(fs::exists(box.home.dir() / "data/xpkgs/xim-x-fixture-data/1.0.0"));
}};

E2E Generations__OneMadeFromAnotherIsRefusedAndACommandMakesOne{"Generations.OneMadeFromAnotherIsRefusedAndACommandMakesOne", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-GEN-PREPARED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    System box("generations-moved");
    const int base = box.now();
    const auto made = box.prepare({{"install", {"xim:fixture-tool@1.0.0"}}});
    const int number = made.value("number", 0);

    // Someone else changes it: one command, one generation, and one table of contents.
    const auto tables = [&] { return std::ranges::count_if(fs::directory_iterator(box.dir / "content"), [](const auto& e) { return e.path().extension() == ".json"; }); };
    const auto had = tables();
    box.install("xim:fixture-data@1.0.0");
    const int now = box.now();
    expect(eq(now, number + 1));
    expect(eq(tables(), had + 1));
    const auto unchanged = box.home.xlings({"install", "xim:fixture-data@1.0.0", "--subos", "box", "-y"});
    expect(eq(unchanged.exit_code, 0));
    expect(eq(box.now(), now)) << "nothing changed, and a generation was made";

    const auto late = box.ask("take_generation", {{"number", number}, {"expected", base}});
    expect(eq(late.exit_code, 1));
    expect(fatal(late.records.contains("generation_refused"))) << late.transcript;
    const auto& why = late.records.at("generation_refused");
    expect(eq(why.value("why", ""), "moved"));
    expect(eq(why.value("expected", 0), base));
    expect(eq(why.value("current", 0), now));
    expect(eq(box.now(), now));
    expect(ne(box.ask("take_generation", {{"number", number}}).exit_code, 0)) << "`expected` is not left out";

    expect(eq(box.ask("keep_generation", {{"number", number}, {"keep", true}}).exit_code, 0));
    expect(eq(box.ask("drop_generation", {{"number", number}}).records.at("generation_refused").value("why", ""), "kept"));
    expect(eq(box.ask("keep_generation", {{"number", number}, {"keep", false}}).exit_code, 0));
    expect(eq(box.ask("drop_generation", {{"number", number}}).exit_code, 0));
    expect(rf::prepared(box.dir).empty());
    expect(eq(box.ask("drop_generation", {{"number", now}}).records.at("generation_refused").value("why", ""), "in_effect"));
}};

// The generation asked for is the one in effect afterwards, whatever became of the home around the system meanwhile; and
// one command is one generation where another system was made beside it.
E2E Generations__GoingBackEndsAtTheGenerationAskedFor{"Generations.GoingBackEndsAtTheGenerationAskedFor", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-GEN-PREPARED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    System box("generations-back");
    box.install("xim:fixture-tool@1.0.0");
    const int first = box.now();
    const auto beside = xlings::test::new_root(box.home, "beside", {}, {});
    expect(fatal(eq(beside.exit_code, 0))) << beside.transcript();
    box.install("xim:fixture-data@1.0.0");
    const int second = box.now();
    expect(eq(second, first + 1));
    expect(fatal(eq(box.home.xlings({"config", "--mirror", "CN"}).exit_code, 0)));

    const auto numbers = rf::generations(box.dir);
    for (const auto& [to, from] : {std::pair{first, second}, {second, first}, {first, second}}) {
        const auto taken = box.ask("take_generation", {{"number", to}, {"expected", from}});
        expect(eq(taken.exit_code, 0)) << taken.transcript;
        expect(eq(box.now(), to));
        expect(eq(rf::generations(box.dir), numbers)) << "one was made on the way";
    }
}};

E2E Generations__AFailedChangeLeavesWhatWasInEffect{"Generations.AFailedChangeLeavesWhatWasInEffect", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-GEN-PREPARED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    System box("generations-failed");
    box.install("xim:fixture-tool@1.0.0");
    const auto before = state_of(box);
    const int now = box.now();
    const auto said = box.ask("prepare_generation", {{"change", {{"remove", {"xim:fixture-tool"}}, {"install", {"xim:no-such-package"}}}}});
    expect(ne(said.exit_code, 0));
    expect(eq(box.now(), now));
    expect(rf::prepared(box.dir).empty());
    same(before, state_of(box));
    expect(eq(box.ask("prepare_generation", {{"change", Json::object()}}).exit_code, 2));
}};

E2E Generations__APointerMovedByAnEarlierProgramIsFollowed{"Generations.APointerMovedByAnEarlierProgramIsFollowed", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-GEN-ATOMIC"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    System box("generations-earlier");
    box.install("xim:fixture-tool@1.0.0");
    const int tool = box.now();
    box.install("xim:fixture-data@1.0.0");
    // A luban from before `take_generation`: it moves the pointer, then asks for the packages.
    fs::remove(box.dir / "root");
    fs::create_directory_symlink(std::format("root.gen/{}", tool), box.dir / "root");
    expect(idle(box.listed(), "fixture-data@1.0.0")) << "the pointer alone says it: " << box.listed();
    const auto said = box.home.xlings({"interface", "scope_restore", "--args", Json{{"name", "box"}, {"source", "content"}, {"generation", tool}}.dump()});
    expect(eq(said.exit_code, 0)) << said.transcript();
    expect(!tk::read_file(box.dir / "packages.json").contains("fixture-data"));
    expect(eq(box.now(), tool));
    box.install("xim:fixture-data@1.0.0");
    expect(box.shows(box.dir / "root/usr", "fixture-tool"));
    expect(box.listed().contains("fixture-data"));
}};
