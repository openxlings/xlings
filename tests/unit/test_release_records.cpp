// tests/unit/test_release_records.cpp — the record of one release (design 2026-12-29 D266): what a map of version
// records holds comes back from the records as it was, whichever client wrote it.

import std;
import nlohmann.json;
import xlings.core.state.release;
import xlings.core.xvm.db;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace state = xlings::state;
using json = nlohmann::json;

namespace {

constexpr std::string_view kHome = "/h/.xlings";
constexpr std::string_view kStore = "/h/.xlings/data/xpkgs/";

json group(std::string_view package, std::string_view version, std::string_view name, std::string_view key) {
    return {{"group", name}, {"provider", package}, {"rootTarget", name}, {"rootVersion", key}, {"version", version}};
}

json entry(std::string_view kind, std::string_view package, std::string_view version, std::string_view dir,
           std::string_view source, std::string_view as) {
    const auto colon = package.find(':');
    auto root = std::format("{}{}-x-{}/{}", kStore, package.substr(0, colon), package.substr(colon + 1), version);
    json out = {{"kind", kind}, {"payload", {{"package", package}, {"store", "home"}, {"version", version}}},
                {"path", dir.empty() ? root : root + "/" + std::string(dir)}};
    if (!dir.empty()) out["dir"] = dir;
    if (!source.empty()) out["sourceName"] = source;
    if (!as.empty()) out["destinationName"] = as;
    return out;
}

// A library package as a registration writes it: the root, a command, a library and two files, bound to the root.
json glib() {
    json versions;
    auto root = entry("group", "xim:glib", "2.88.3", "", "", "");
    root["bindingGroup"] = group("xim:glib", "2.88.3", "glib", "2.88.3");
    root["bindingMembers"] = {{"glib", "2.88.3"}, {"glib-compile-schemas", "2.88.3"}, {"libglib-2.0.so", "2.88.3"},
                              {"glib.files.1", "2.88.3"}, {"glib.files.2", "2.88.3"}};
    versions["glib"] = {{"type", "program"}, {"versions", {{"2.88.3", root}}}};
    const auto member = [&](std::string target, std::string_view type, json one) {
        one["bindingGroup"] = group("xim:glib", "2.88.3", "glib", "2.88.3");
        json info = {{"type", type}, {"versions", {{"2.88.3", one}}}, {"bindings", {{"glib", {{"2.88.3", "2.88.3"}}}}}};
        if (one.contains("sourceName")) info["filename"] = one["sourceName"];
        versions[target] = std::move(info);
        versions["glib"]["bindings"][target]["2.88.3"] = "2.88.3";
    };
    member("glib-compile-schemas", "program",
           entry("program", "xim:glib", "2.88.3", "bin", "glib-compile-schemas", "glib-compile-schemas"));
    member("libglib-2.0.so", "lib", entry("lib", "xim:glib", "2.88.3", "lib", "libglib-2.0.so", "libglib-2.0.so"));
    for (const auto& [name, from, to] : {std::tuple{"glib.files.1", "include/glib-2.0", "usr/include/glib-2.0"},
                                         std::tuple{"glib.files.2", "lib/pkgconfig/glib-2.0.pc", "usr/lib/pkgconfig/glib-2.0.pc"}}) {
        auto file = entry("files", "xim:glib", "2.88.3", "", "", "");
        file["fileSrc"] = from;
        file["fileDst"] = to;
        member(name, "files", std::move(file));
    }
    return versions;
}

// The map after a round through the text of its records.
json through_records(const json& versions, std::size_t* whole = nullptr) {
    const auto before = state::split(versions);
    std::map<state::ReleaseId, state::Release> after;
    for (const auto& [id, release] : before) {
        const auto text = state::encode(release, kHome).dump();
        const auto record = json::parse(text);
        if (whole && record.contains("entries")) ++*whole;
        auto read = state::decode(record, kHome);
        expect(fatal(read.has_value())) << read.error() << "\n" << text;
        expect(fatal(*read == release)) << text;
        after.emplace(id, std::move(*read));
    }
    std::vector<const state::Release*> releases;
    for (const auto& [id, release] : after) releases.push_back(&release);
    return state::join(releases);
}

UTest release_records_hold_what_a_registration_wrote{"ReleaseRecords.HoldWhatARegistrationWrote", tag{"area:xvm"}, [] {
    const auto versions = glib();
    std::size_t whole = 0;
    expect(eq(through_records(versions, &whole), versions));
    expect(eq(whole, 0u));

    const auto releases = state::split(versions);
    expect(fatal(eq(releases.size(), 1u)));
    const auto record = state::encode(releases.begin()->second, kHome);
    expect(eq(state::file_name(releases.begin()->first), std::string("xim-x-glib@2.88.3.json")));
    expect(eq(record["commands"], json{{"glib-compile-schemas", {{"at", "bin/glib-compile-schemas"}}}}));
    expect(eq(record["libraries"], json{{"libglib-2.0.so", {{"at", "lib/libglib-2.0.so"}}}}));
    expect(eq(record["files"], json::array({json::array({"include/glib-2.0", "usr/include/glib-2.0"}),
                                            json::array({"lib/pkgconfig/glib-2.0.pc", "usr/lib/pkgconfig/glib-2.0.pc"})})));
    // The home it lies in is nobody's business in the record: it is read in another place as it is.
    expect(!record.dump().contains(kHome)) << record.dump(2);
    const auto moved = state::decode(record, "/elsewhere");
    expect(fatal(moved.has_value()));
    expect(eq(moved->entries.back().data["path"], json("/elsewhere/data/xpkgs/xim-x-glib/2.88.3/lib")));
}};

UTest release_records_keep_what_earlier_clients_wrote{"ReleaseRecords.KeepWhatEarlierClientsWrote", tag{"area:xvm"}, [] {
    json versions = glib();
    // No kind, no group and no payload: a registration of 0.4.
    versions["old"] = {{"type", "program"}, {"filename", "old"}, {"versions", {{"1.0", {{"path", "/opt/old/bin"}}}}}};
    // Two groups in one release, one of them with a version of its own.
    for (const auto& [name, key] : {std::pair{"adb", "37.0.1-2"}, std::pair{"fastboot", "37.0.1"}}) {
        auto one = entry("program", "xim:tools", "37.0.1", "bin", name, name);
        one["bindingGroup"] = group("xim:tools", "37.0.1", name, key);
        one["bindingMembers"] = {{name, key}};
        versions[name] = {{"type", "program"}, {"filename", name}, {"versions", {{key, one}}}};
    }
    // A field of a later client, a member whose edges are another shape, a root that states no members, and a file whose
    // number leaves a hole.
    versions["glib-compile-schemas"]["versions"]["2.88.3"]["tomorrow"] = {{"a", 1}};
    versions["libglib-2.0.so"].erase("bindings");
    versions["glib"]["versions"]["2.88.3"].erase("bindingMembers");
    auto file = entry("files", "xim:glib", "2.88.3", "", "", "");
    file["fileSrc"] = "share/x";
    file["fileDst"] = "share/x";
    file["bindingGroup"] = group("xim:glib", "2.88.3", "glib", "2.88.3");
    versions["glib.files.7"] = {{"type", "files"}, {"versions", {{"2.88.3", file}}}, {"bindings", {{"glib", {{"2.88.3", "2.88.3"}}}}}};
    versions["glib"]["bindings"]["glib.files.7"]["2.88.3"] = "2.88.3";
    // A package of another index under the same names, its key with the index's name.
    auto local = entry("program", "local:glib", "2.88.3", "bin", "glib-compile-schemas", "glib-compile-schemas");
    local["bindingGroup"] = {{"group", "glib"}, {"provider", "local:glib"}, {"rootTarget", "glib-compile-schemas"},
                             {"rootVersion", "local:2.88.3"}, {"version", "2.88.3"}};
    versions["glib-compile-schemas"]["versions"]["local:2.88.3"] = local;
    // Borrowed from a system's layer.
    versions["ls"] = {{"type", "program"}, {"filename", "ls"}, {"versions", {{"9.5", {{"kind", "program"},
        {"path", "/xlings/data/xpkgs/xim-x-coreutils/9.5/bin"}, {"layer", {{"home", "/xlings"}, {"scope", "main"}}},
        {"bindingGroup", group("xim:coreutils", "9.5", "coreutils", "9.5")}}}}}};
    std::size_t whole = 0;
    expect(eq(through_records(versions, &whole), versions));
}};

UTest release_records_names_are_file_names{"ReleaseRecords.NamesAreFileNames", tag{"area:xvm"}, [] {
    expect(eq(state::file_name({"xim:gcc", "16.1.0"}), std::string("xim-x-gcc@16.1.0.json")));
    expect(eq(state::file_name({"unowned:[", "local:1.0"}), std::string("unowned-x-%5B@local%3A1.0.json")));
    for (const state::ReleaseId id : {state::ReleaseId{"xim:gcc", "16.1.0"}, {"unowned:[", "local:1.0"}, {"a:b@c", "1%2@3"}, {"plain", "1"}})
        expect(state::release_named(state::file_name(id)) == id) << state::file_name(id);
    expect(!state::decode(json{{"format", 2}, {"package", "xim:x"}, {"version", "1"}}, kHome).has_value());
}};

// A record a hand has changed says why it is none; it stopped every command, the one that repairs it too.
UTest release_records_say_why_they_are_none{"ReleaseRecords.SayWhyTheyAreNone", tag{"area:xvm"}, [] {
    const auto versions = glib();
    const auto sound = state::encode(state::split(versions).begin()->second, kHome);
    expect(fatal(state::decode(sound, kHome).has_value()));
    const std::vector<std::pair<std::string, json>> changes{
        {"/format", "one"}, {"/version", 1}, {"/commands", json::array({1})}, {"/commands/glib-compile-schemas", "bin"},
        {"/commands/glib-compile-schemas/group", 5}, {"/files", 1}, {"/files/0", "include"},
        {"/files/0", {{"from", "a"}, {"to", "b"}, {"number", "x"}}}, {"/entries", json::array({1})}};
    for (const auto& [place, value] : changes) {
        auto record = sound;
        record[json::json_pointer(place)] = value;
        const auto read = state::decode(record, kHome);
        expect(!read.has_value() && !read.error().empty()) << place << " = " << value.dump();
    }
}};

// Every place of a document, as a pointer to it.
std::vector<json::json_pointer> places(const json& document) {
    std::vector<json::json_pointer> out;
    const auto flat = document.flatten();
    for (auto it = flat.begin(); it != flat.end(); ++it)
        for (json::json_pointer at(it.key()); !at.empty(); at = at.parent_pointer())
            if (!std::ranges::contains(out, at)) out.push_back(at);
    return out;
}

// Whatever stands at a place of a record, it is read or refused, and no command ends by it.
UTest release_records_of_any_text_are_read_or_refused{"ReleaseRecords.OfAnyTextAreReadOrRefused", tag{"area:xvm"}, [] {
    const auto release = state::split(glib()).begin()->second;
    auto whole = json{{"format", 1}, {"package", "xim:glib"}, {"version", "2.88.3"}, {"entries", json::array()}};
    for (const auto& one : release.entries)
        whole["entries"].push_back({{"target", one.target}, {"key", one.key}, {"type", one.type}, {"filename", one.filename},
                                    {"edges", one.edges}, {"data", one.data}});
    int read = 0, refused = 0;
    for (const auto& sound : {state::encode(release, kHome), whole})
        for (const auto& at : places(sound))
            for (const json& value : {json(5), json("x"), json(nullptr), json::array({5}), json{{"x", 5}}}) {
                auto record = sound;
                record[at] = value;
                try {
                    const auto got = state::decode(record, kHome);
                    ++(got ? read : refused);
                    if (!got) continue;
                    const state::Release* const all[]{&*got};
                    (void)xlings::xvm::versions_from_record(state::join(all), std::string(kHome));
                } catch (const std::exception& error) {
                    expect(false) << at.to_string() << " = " << value.dump() << ": " << error.what();
                }
            }
    expect(read > 0 && refused > 0) << read << " read, " << refused << " refused";
}};

}  // namespace
