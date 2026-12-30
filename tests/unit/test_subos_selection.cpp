// tests/unit/test_subos_selection.cpp — what a SubOS has, kept by package (design 2026-12-29 D268, D269, D277): it reads
// back by target as it was written, and an earlier client that knows only `.xlings.json` can change it in between.

import std;
import nlohmann.json;
import xlings.core.state.selection;
import xlings.core.xvm.db;
import xlings.core.xvm.types;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace state = xlings::state;
namespace xvm = xlings::xvm;
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

xvm::VData of(std::string_view package, std::string_view version, std::string kind = "program") {
    xvm::VData data;
    data.path = std::format("/h/data/xpkgs/xim-x-{}/{}", package, version);
    data.kind = std::move(kind);
    return data;
}

void has(xvm::VersionDB& db, std::string_view package, std::string_view version, std::string target, std::string key,
         std::string place = {}) {
    auto data = of(package, version, place.empty() ? "program" : "files");
    data.fileDst = std::move(place);
    db[std::move(target)].versions[std::move(key)] = std::move(data);
}

// Two compilers with a command of one name, and two packages with a file at one place.
xvm::VersionDB records() {
    xvm::VersionDB db;
    for (const char* name : {"gcc", "g++", "cc", "gcov"}) has(db, "gcc", "16.1.0", name, "16.1.0");
    for (const char* name : {"gcc", "g++", "cc", "gcov"}) has(db, "gcc", "15.1.0", name, "15.1.0");
    for (const char* name : {"clang", "clang++", "cc", "lld"}) has(db, "llvm", "23.1.3", name, "23.1.3-llvm");
    has(db, "zlib", "1.3.2", "zlib.files.1", "1.3.2", "usr/include/zlib.h");
    has(db, "zlib-ng", "2.3.0", "zlib-ng.files.1", "2.3.0", "usr/include/zlib.h");
    has(db, "zlib-ng", "2.3.0", "zlib-ng.files.2", "2.3.0", "usr/include/zconf.h");
    return db;
}

void take(xvm::SubosWorkspace& into, const xvm::VersionDB& db, std::string_view package, std::string_view version, bool use = true) {
    const auto store = std::format("/xim-x-{}/{}", package, version);
    for (const auto& [target, info] : db)
        for (const auto& [key, data] : info.versions)
            if (data.path.ends_with(store)) {
                into.installed[target].push_back(key);
                std::ranges::sort(into.installed[target]);
                if (use) into.active[target] = key;
            }
}

json text(const xvm::SubosWorkspace& selection) {
    json out{{"workspace", xvm::subos_workspace_to_json(selection)}};
    if (!selection.configured.empty()) out["configured"] = selection.configured;
    if (!selection.aliases.empty()) out["aliases"] = selection.aliases;
    return out;
}

void put(const fs::path& file, const json& doc) {
    fs::create_directories(file.parent_path());
    std::ofstream(file) << doc.dump(2);
}
json get(const fs::path& file) { return json::parse(std::ifstream(file)); }

struct SubosSelection {
    fs::path room = fs::temp_directory_path() / ("xlings-selection-" + luban::testkit::case_slug());
    fs::path subos = room / "subos" / "default";
    xvm::VersionDB db = records();
    state::Members members{db};
    state::AskMembers ask = [this]() -> const state::Members& { return members; };

    SubosSelection() {
        fs::remove_all(room);
        fs::create_directories(subos);
    }
    ~SubosSelection() {
        std::error_code ec;
        fs::remove_all(room, ec);
    }

    json now() {
        const auto read = state::read_selection(subos, ask);
        return read && *read ? text(**read) : json(read ? "none" : read.error());
    }
};

}  // namespace

UTest ByPackage_case{"SubosSelection.ByPackage", [] {
    SubosSelection it;
    xvm::SubosWorkspace selection;
    take(selection, it.db, "gcc", "15.1.0", false);
    take(selection, it.db, "gcc", "16.1.0");
    take(selection, it.db, "llvm", "23.1.3");          // `cc` is the later one's
    take(selection, it.db, "zlib-ng", "2.3.0");
    take(selection, it.db, "zlib", "1.3.2");
    selection.active.erase("zlib-ng.files.1");          // the place is zlib's now
    selection.configured = {{"xim:gcc@16.1.0", 2}};
    auto doc = state::encode(selection, it.members);
    expect(doc["packages"]["xim:gcc"] == json{{"active", "16.1.0"}, {"installed", {"15.1.0", "16.1.0"}}}) << doc.dump(1);
    expect(doc["served_by"]["commands"] == json{{"cc", "xim:llvm"}}) << doc.dump(1);
    expect(doc["served_by"]["places"] == json{{"usr/include/zlib.h", "xim:zlib"}}) << doc.dump(1);
    expect(!doc.contains("targets")) << doc.dump(1);
    const auto back = state::decode(doc, it.members);
    expect(fatal(back.has_value()));
    expect(text(*back) == text(selection)) << text(*back).dump(1);
}};

UTest WhatIsNotOfAPackage_case{"SubosSelection.WhatIsNotOfAPackage", [] {
    SubosSelection it;
    xvm::SubosWorkspace selection;
    take(selection, it.db, "gcc", "16.1.0");
    selection.active.erase("gcov");                      // one command of the package switched off
    selection.installed.erase("g++");                    // and one the SubOS does not have
    selection.active.erase("g++");
    selection.active["mine"] = "1.0";                    // a name no record has
    selection.installed["mine"] = {"1.0"};
    auto doc = state::encode(selection, it.members);
    const auto back = state::decode(doc, it.members);
    expect(fatal(back.has_value()));
    expect(text(*back) == text(selection)) << doc.dump(1) << text(*back).dump(1);
}};

UTest EarlierClient_case{"SubosSelection.EarlierClient", [] {
    SubosSelection it;
    // What an earlier client wrote is read until this one writes.
    xvm::SubosWorkspace selection;
    take(selection, it.db, "gcc", "15.1.0");
    auto earlier = text(selection);
    earlier["policy"] = {{"net", false}};
    put(it.subos / ".xlings.json", earlier);
    expect(it.now() == text(selection));

    // This one's change reaches the earlier file when the command ends, and the settings in it stay.
    take(selection, it.db, "gcc", "16.1.0");
    state::write_selection(it.subos, selection, it.members);
    expect(get(it.subos / ".xlings.json") == earlier);
    expect(it.now() == text(selection));
    state::export_selections(it.ask);
    earlier["workspace"] = text(selection)["workspace"];
    expect(get(it.subos / ".xlings.json") == earlier) << get(it.subos / ".xlings.json").dump(1);

    // The earlier client switches back.
    take(selection, it.db, "gcc", "15.1.0");
    earlier["workspace"] = text(selection)["workspace"];
    for (auto& entry : earlier["workspace"]) entry["installed"] = {"15.1.0", "16.1.0"};
    put(it.subos / ".xlings.json", earlier);
    expect(it.now()["workspace"] == earlier["workspace"]) << it.now().dump(1);

    // A setting it changes says nothing of the packages.
    state::write_selection(it.subos, **state::read_selection(it.subos, it.ask), it.members);
    state::export_selections(it.ask);
    earlier = get(it.subos / ".xlings.json");
    earlier["policy"] = {{"net", true}};
    put(it.subos / ".xlings.json", earlier);
    expect(it.now()["workspace"] == earlier["workspace"]);
}};

UTest CommandEndedBefore_case{"SubosSelection.CommandEndedBefore", [] {
    SubosSelection it;
    // A command registered llvm and ended before the earlier file was written; an earlier client then installed zlib.
    xvm::SubosWorkspace selection;
    take(selection, it.db, "gcc", "16.1.0");
    state::write_selection(it.subos, selection, it.members);
    state::export_selections(it.ask);
    auto earlier = get(it.subos / ".xlings.json");
    take(selection, it.db, "llvm", "23.1.3");
    state::write_selection(it.subos, selection, it.members);
    earlier["workspace"]["zlib.files.1"] = {{"active", "1.3.2"}, {"installed", {"1.3.2"}}};
    earlier["workspace"].erase("gcov");
    put(it.subos / ".xlings.json", earlier);
    take(selection, it.db, "zlib", "1.3.2");
    selection.active.erase("gcov");
    selection.installed.erase("gcov");
    expect(it.now() == text(selection)) << it.now().dump(1);
}};

UTest RecordThatCannotBeRead_case{"SubosSelection.RecordThatCannotBeRead", [] {
    SubosSelection it;
    // What the SubOS has of a release stays while its record cannot be read, and is there again when it can.
    xvm::SubosWorkspace selection;
    take(selection, it.db, "gcc", "16.1.0");
    take(selection, it.db, "zlib", "1.3.2");
    state::write_selection(it.subos, selection, it.members);
    auto without = it.db;
    without.erase("zlib.files.1");
    state::Members fewer{without};
    fewer.unreadable({"xim-x-zlib@1.3.2.json"});
    const auto read = state::read_selection(it.subos, [&]() -> const state::Members& { return fewer; });
    expect(fatal(read && *read));
    expect(!(*read)->active.contains("zlib.files.1"));
    state::write_selection(it.subos, **read, fewer);
    expect(it.now() == text(selection)) << it.now().dump(1);
}};

// Whoever could not read it holds an empty one, and must not write that over it.
UTest ThatCannotBeRead_case{"SubosSelection.OneThatCannotBeReadIsNotWrittenOver", [] {
    xvm::SubosWorkspace added;
    for (const auto* name : {"packages.json", ".xlings.json"}) {
        SubosSelection it;
        take(added, it.db, "zlib", "1.3.2");
        std::ofstream(it.subos / name) << "{\"packages\": ";
        expect(!state::read_selection(it.subos, it.ask).has_value());
        std::string why;
        try {
            state::write_selection(it.subos, added, it.members);
        } catch (const std::exception& error) {
            why = error.what();
        }
        expect(why.contains(name)) << why;
        std::string text;
        std::getline(std::ifstream(it.subos / name), text);
        expect(eq(text, "{\"packages\": "));
        if (std::string_view(name) != "packages.json") expect(!fs::exists(it.subos / "packages.json"));
    }
}};

// The same of one that is JSON and says something else, or is of a later xlings.
UTest OfAnotherShape_case{"SubosSelection.OneOfAnotherShapeIsNotWrittenOver", [] {
    for (const std::string_view text : {R"({"format": 2, "packages": {}})", R"({"format": "one", "packages": {}})", R"({"format": 1, "packages": [1]})",
                                        R"({"format": 1, "packages": {"xim:zlib": 3}})", R"({"format": 1, "packages": {}, "targets": 3})"}) {
        SubosSelection it;
        xvm::SubosWorkspace added;
        take(added, it.db, "zlib", "1.3.2");
        std::ofstream(it.subos / "packages.json") << text;
        const auto read = state::read_selection(it.subos, it.ask);
        expect(!read.has_value() && read.error().contains("packages.json")) << text;
        bool refused = false;
        try {
            state::write_selection(it.subos, added, it.members);
        } catch (const std::exception&) {
            refused = true;
        }
        expect(refused) << text;
        std::string held;
        std::getline(std::ifstream(it.subos / "packages.json"), held);
        expect(eq(held, std::string(text)));
    }
}};

// What only an exported file needs is not worth a refusal: of another shape, it is as if it said nothing.
UTest NotesOfAnotherShape_case{"SubosSelection.NotesOfAnotherShapeSayNothing", [] {
    SubosSelection it;
    xvm::SubosWorkspace selection;
    take(selection, it.db, "zlib", "1.3.2");
    state::write_selection(it.subos, selection, it.members);
    auto doc = json::parse(std::ifstream(it.subos / "packages.json"));
    doc["since"] = {{"packages", 3}, {"targets", "x"}};
    doc["exported"] = "x";
    std::ofstream(it.subos / "packages.json") << doc.dump();
    const auto read = state::read_selection(it.subos, it.ask);
    expect(fatal(read.has_value() && read->has_value()));
    expect((*read)->active == selection.active);
    state::write_selection(it.subos, selection, it.members);
    state::export_selections(it.ask);
}};
