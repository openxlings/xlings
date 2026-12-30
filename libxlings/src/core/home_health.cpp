module xlings.core.home_health;

import std;
import mcpplibs.os;
import nlohmann.json;
import luban.journal;
import luban.platform;
import luban.subos.home_view;
import xlings.core.home_config;
import xlings.core.log;
import xlings.core.state.store;
import xlings.core.xvm.lock;
import xlings.entry.loose_json;

namespace xlings::home_health {

namespace fs = std::filesystem;

namespace {

using nlohmann::json;
using Type = json::value_t;

constexpr std::string_view kFix = "xlings self doctor --fix";

// The fields xlings reads from the home config, the shape each must have, and what stands in for one that cannot be
// read: a default, or what the home holds elsewhere too (`derived`).
struct Field {
    std::string_view name;
    Type type;
    std::string_view consequence;
    bool derived { false };
};

constexpr Field kFields[] = {
    {"versions", Type::object, "the version records are those of data/versions.json", true},
    {"subos", Type::object, "the SubOS registry is made from subos/", true},
    {"activeSubos", Type::string, "the default SubOS is used"},
    {"index_repos", Type::array, "only the default index is used"},
    {"mirror", Type::string, "the default mirror is used"},
    {"knownProjects", Type::object, "a project's commands are routed again from its next install"},
    {"hintsSeen", Type::array, "one-time notes are shown again"},
    {"lang", Type::string, "the default language is used"},
    {"theme", Type::string, "the default theme is used"},
    {"icons", Type::string, "the theme's icons are used"},
    {"hook_boundary", Type::string, "the hooks of packages are held"},
};

const Field* field_named(std::string_view name) {
    const auto at = std::ranges::find(kFields, name, &Field::name);
    return at == std::end(kFields) ? nullptr : &*at;
}

// `null` is a setting left unset; of the version records and the registry it is no value.
bool unset(const Field& field, const json& value) { return value.is_null() && !field.derived; }

std::string a_or_an(std::string_view word) {
    return std::format("{} {}", std::string_view("aeiou").contains(word.front()) ? "an" : "a", word);
}

std::string_view word_of(Type type) {
    return type == Type::object ? "object" : type == Type::array ? "array" : "string";
}

// The version records the home keeps outside its configuration: release by release, or in the copy an earlier client wrote.
std::optional<json> versions_from_db(const fs::path& home) {
    const auto place = state::place_of_home(home);
    if (const auto records = state::read(place, [] { return std::optional<json>{}; }))
        return state::versions_of(*records, place.home);
    auto db = json::parse(luban::platform::read_file(versions_db_path(home)).value_or(""), nullptr, false);
    if (!db.is_object() || !db.contains("versions") || !db["versions"].is_object()) return std::nullopt;
    return std::move(db["versions"]);
}

// Every SubOS directory with a state file, registered as `subos new` does.
json subos_registry(const fs::path& home) {
    json out = json::object();
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(luban::subos::HomeView{home}.subos_root(), ec)) {
        std::error_code fec;
        const auto name = entry.path().filename().string();
        if (name == "current" || entry.is_symlink(fec) || !entry.is_directory(fec)) continue;
        if (fs::is_regular_file(entry.path() / ".xlings.json", fec)) out[name] = {{"dir", ""}};
    }
    return out;
}

// What the home holds elsewhere too, in place of what the file does not give for certain. A slip can end a member
// early, so the fuller copy of the version records is taken, and a SubOS that is there is registered.
void stand_in(const fs::path& home, Reading& reading) {
    auto& doc = reading.doc;
    const auto of = [&](std::string_view name) { return std::ranges::find(reading.found, name, &Problem::field); };
    const auto doubtful = [&](std::string_view name) { return of("") != reading.found.end() || of(name) != reading.found.end(); };
    const auto put = [&](const char* name, json value) {
        doc[name] = std::move(value);
        if (of(name) == reading.found.end())
            reading.found.push_back({name, std::format("does not give all of `{}`", name), std::string(field_named(name)->consequence)});
    };
    const auto size_of = [&](const char* name) { return doc.contains(name) ? doc[name].size() : 0; };
    if (doubtful("versions")) {
        auto kept = versions_from_db(home);
        reading.records = kept || doc.contains("versions");
        if (kept && kept->size() > size_of("versions")) put("versions", std::move(*kept));
        // Nothing is lost by beginning them anew where nothing is installed.
        std::error_code ec;
        if (!reading.records && fs::directory_iterator(home / "data" / "xpkgs", ec) != fs::directory_iterator())
            reading.unknown = reading.found.front().what + ", and data/versions.json has no version records";
    }
    if (doubtful("subos")) {
        auto registry = subos_registry(home);
        if (doc.contains("subos")) registry.update(doc["subos"]);
        if (registry.size() > size_of("subos")) put("subos", std::move(registry));
    }
}

void note_in_journal(std::string_view event, const fs::path& home, const Reading& reading, json more) {
    more["file"] = home_config_path(home).string();
    for (const auto& p : reading.found) more["found"].push_back({{"field", p.field}, {"what", p.what}, {"consequence", p.consequence}});
    luban::journal::ops::event(event, std::move(more));
}

// The change that does not begin, in one line; the log has the rest.
std::string refusal(const fs::path& home, const Reading& reading, std::string_view why, std::string_view fix = {}) {
    note_in_journal("home.config.unrepaired", home, reading, {{"why", why}});
    auto line = std::format("{} {}; nothing was changed", home_config_path(home).string(), why);
    if (!fix.empty()) line += std::format("; fix: {}", fix);
    std::error_code ec;
    if (const auto log = luban::journal::ops::file(); fs::is_regular_file(log, ec)) line += std::format("; log: {}", log.string());
    return line;
}

// The file as it was, kept beside it, and what was read of it in its place.
std::expected<fs::path, std::string> replace(const fs::path& home, const Reading& reading) {
    const auto path = home_config_path(home);
    const auto name = std::format(".xlings.json.corrupt-{:%Y%m%d-%H%M%S}",
                                  std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    auto kept = home / name;
    std::error_code ec;
    for (int n = 2; fs::exists(kept, ec); ++n) kept = home / std::format("{}-{}", name, n);
    if (auto copied = mcpplibs::os::fs::copy_file(path, kept); !copied)
        return std::unexpected(refusal(home, reading, std::format("cannot be kept as {}: {}", kept.filename().string(), copied.error().message())));
    try {
        write_home_config(home, reading.doc);
    } catch (const std::exception& e) {
        return std::unexpected(refusal(home, reading, std::format("cannot be written: {}", e.what())));
    }
    restamp_versions_db_if_equal(home, reading.doc);
    note_in_journal("home.config.repaired", home, reading, {{"kept", kept.string()}});
    return kept;
}

}  // namespace

Reading read(const fs::path& home) {
    Reading out;
    const auto path = home_config_path(home);
    std::error_code ec;
    if (fs::symlink_status(path, ec).type() == fs::file_type::not_found) return out;
    const auto text = luban::platform::read_file(path);
    if (!text) {
        out.unknown = "cannot be read: " + text.error().message();
        out.found.push_back({"", out.unknown, "the defaults are used"});
        out.without = "with the defaults";
        out.given = out.records = false;
        return out;
    }
    auto seen = entry::loose_json::read(*text);
    out.doc = std::move(seen.doc);
    if (!seen.object) {
        out.found.push_back({"", text->find_first_not_of(" \t\r\n") == std::string::npos ? "is empty" : "is not readable JSON",
                             "the defaults are used; packages and SubOS on disk are untouched"});
        out.without = "with the defaults";
    } else if (!seen.slip.empty()) {
        out.found.push_back({"", std::format("is not readable JSON ({})", seen.slip), "the rest of it is in force"});
    }
    const auto cannot = [&](const std::string& name, std::string what) {
        const auto* field = field_named(name);
        out.found.push_back({name, std::move(what), std::string(field ? field->consequence : "its default is used")});
        if (!field || !field->derived) out.without += std::format("{}`{}`", out.without.empty() ? "without " : ", ", name);
    };
    for (const auto& name : seen.lost) cannot(name, std::format("has a `{}` that cannot be read", name));
    for (const auto& field : kFields) {
        const auto it = out.doc.find(std::string(field.name));
        if (it == out.doc.end() || it->type() == field.type) continue;
        if (!unset(field, *it))
            cannot(std::string(field.name), std::format("has {} for `{}`, not {}", a_or_an(it->type_name()), field.name, a_or_an(word_of(field.type))));
        out.doc.erase(it);
    }
    if (!out.found.empty()) stand_in(home, out);
    return out;
}

bool healthy(const fs::path& home) {
    // Every field but `versions` comes before it, and a file read no further than that is one xlings dumped.
    const auto cap = home_config_capture(home_config_path(home), HomeCaptureMode::AbortAtVersions);
    return !cap || (cap->ok && !cap->mended && std::ranges::all_of(kFields, [&](const Field& f) {
        const auto it = cap->json.find(std::string(f.name));
        return it == cap->json.end() || it->type() == f.type || unset(f, *it);
    }));
}

std::expected<json, std::string> known(const fs::path& home) {
    auto reading = read(home);
    if (!reading.unknown.empty()) return std::unexpected(std::format("{} {}", home_config_path(home).string(), reading.unknown));
    return std::move(reading.doc);
}

std::optional<std::string> notice(const fs::path& home) {
    if (healthy(home)) return std::nullopt;
    const auto reading = read(home);
    if (reading.found.empty()) return std::nullopt;
    return std::format("{} {}; read {}{}", home_config_path(home).string(), reading.found.front().what,
                       reading.without.empty() ? "past it" : reading.without,
                       reading.given ? std::format("; fix: {}", kFix) : std::string{});
}

std::expected<json, std::string> for_change(const fs::path& home) {
    auto reading = read(home);
    if (reading.found.empty()) return std::move(reading.doc);
    auto lock = xvm::acquire_state_lock(home);
    if (!lock) return std::unexpected(lock.error());
    reading = read(home);   // another xlings may have mended it meanwhile
    if (reading.found.empty()) return std::move(reading.doc);
    if (!reading.unknown.empty()) return std::unexpected(refusal(home, reading, reading.unknown, reading.given ? kFix : ""));
    const auto kept = replace(home, reading);
    if (!kept) return std::unexpected(kept.error());
    log::warn("{} {}; repaired{}{}; the old file is {}", home_config_path(home).string(), reading.found.front().what,
              reading.without.empty() ? "" : " ", reading.without, kept->filename().string());
    return std::move(reading.doc);
}

std::expected<void, std::string> make_whole(const fs::path& home) {
    if (healthy(home)) return {};
    if (auto doc = for_change(home); !doc) return std::unexpected(doc.error());
    return {};
}

std::expected<Repaired, std::string> repair(const fs::path& home) {
    auto reading = read(home);
    if (reading.found.empty()) return Repaired{};
    if (!reading.given) return std::unexpected(refusal(home, reading, reading.unknown));
    Repaired out;
    for (const auto& p : reading.found) out.notes.push_back(std::format("it {}: {}", p.what, p.consequence));
    if (!reading.unknown.empty()) {
        reading.doc["versions"] = json::object();
        out.notes.push_back("version records: none could be recovered; `xlings install` of a package registers it again (its payload is reused)");
    }
    auto kept = replace(home, reading);
    if (!kept) return std::unexpected(kept.error());
    out.kept = std::move(*kept);
    return out;
}

}  // namespace xlings::home_health
