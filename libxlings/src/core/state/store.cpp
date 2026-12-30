module xlings.core.state.store;

import std;
import nlohmann.json;
import luban.platform;
import mcpplibs.os;
import xlings.core.state.release;

namespace xlings::state {

namespace {

using json = nlohmann::json;

constexpr int kFormat = 1;

std::string time_of(const fs::path& directory) {
    const auto stamp = mcpplibs::os::fs::stamp_of(directory);
    return stamp ? std::to_string(stamp->modified_ns) : std::string{};
}

std::optional<json> document(const fs::path& file) {
    const auto text = luban::platform::read_file(file);
    if (!text) return std::nullopt;
    auto doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    return doc;
}

bool says(const json& doc, std::string_view key, const json& value) {
    const auto it = doc.find(key);
    return it != doc.end() && *it == value;
}

// The copy, where it is one of what the directory holds now and every record in it is of the format read here.
std::optional<std::map<std::string, json>> indexed(const Place& place) {
    auto doc = document(place.index);
    if (!doc || !says(*doc, "format", kFormat)) return std::nullopt;
    const auto time = time_of(place.records);
    if (time.empty() || !says(*doc, "records_time", time)) return std::nullopt;
    const auto records = doc->find("records");
    if (records == doc->end() || !records->is_object()) return std::nullopt;
    if (!std::ranges::all_of(*records, [](const json& record) { return says(record, "format", kFormat); })) return std::nullopt;
    std::map<std::string, json> files;
    for (auto it = records->begin(); it != records->end(); ++it) files.emplace(it.key(), std::move(*it));
    return files;
}

Records listed(const Place& place) {
    Records out;
    std::error_code ec;
    for (fs::directory_iterator it(place.records, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!name.ends_with(".json") || name.starts_with('.')) continue;
        auto doc = document(it->path());
        if (const auto release = doc ? decode(*doc, place.home) : std::unexpected("it is not a JSON object"); release)
            out.files.emplace(name, std::move(*doc));
        else
            out.unreadable.emplace(name, release.error());
    }
    if (ec) out.unreadable.emplace(place.records.string(), ec.message());
    return out;
}

// What an earlier client did to the configuration since `base` was written, in `ours`.
void adopt(Records& ours, const std::map<std::string, std::string>& base, const std::map<std::string, json>& theirs) {
    const auto base_of = [&](const std::string& file) {
        const auto it = base.find(file);
        return it == base.end() ? std::string{} : it->second;
    };
    for (const auto& [file, record] : theirs) {
        if (digest(record) == base_of(file)) continue;
        const auto own = ours.files.find(file);
        if (own != ours.files.end() && own->second == record) continue;
        ours.files.insert_or_assign(file, record);
        ours.adopted.insert(file);
    }
    for (const auto& [file, mark] : base) {
        const auto own = ours.files.find(file);
        // One that was registered again after the export is not the one it removed.
        if (theirs.contains(file) || own == ours.files.end() || digest(own->second) != mark) continue;
        ours.files.erase(own);
        ours.adopted.insert(file);
    }
}

}  // namespace

std::string stat_of(const fs::path& file) {
    // The kernel's own time: std::filesystem counts from another moment in each C++ library, and a home is used by
    // xlings and by programs that carry its library.
    const auto stamp = mcpplibs::os::fs::stamp_of(file);
    return stamp ? std::format("{}:{}", stamp->size, stamp->modified_ns) : std::string{};
}

// FNV-1a.
std::string digest(const json& record) {
    std::uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : record.dump()) hash = (hash ^ c) * 1099511628211ull;
    return std::format("{:016x}", hash);
}

Place place_of_home(const fs::path& home) {
    const auto data = home / "data";
    return {.records = data / "releases", .index = data / "releases.index", .configuration = home / ".xlings.json",
            .exported = home / "state" / "releases-exported.json", .home = home.string()};
}

Place place_of_project(const fs::path& stateFile, const fs::path& home) {
    const auto dir = stateFile.parent_path();
    return {.records = dir / "releases", .index = dir / "releases.index", .configuration = stateFile,
            .exported = dir / "releases-exported.json", .home = home.string()};
}

std::map<std::string, json> records_of(const json& versions, std::string_view home) {
    std::map<std::string, json> records;
    for (const auto& [id, release] : split(versions)) records.emplace(file_name(id), encode(release, home));
    return records;
}

json versions_of(const Records& records, std::string_view home) {
    std::vector<Release> releases;
    releases.reserve(records.files.size());
    for (const auto& [file, record] : records.files)
        if (auto release = decode(record, home)) releases.push_back(std::move(*release));
    std::vector<const Release*> each;
    each.reserve(releases.size());
    for (const auto& release : releases) each.push_back(&release);
    return join(each);
}

std::optional<Records> read(const Place& place, const Configured& configured) {
    std::error_code ec;
    if (!fs::is_directory(place.records, ec)) return std::nullopt;
    Records out;
    if (auto files = indexed(place)) out.files = std::move(*files);
    else out = listed(place);
    const auto said = document(place.exported);
    if (said && says(*said, "configuration", stat_of(place.configuration))) return out;
    out.restated = true;
    // Without what was written, which of the two is newer cannot be told, and the records are the authority.
    if (!said || !said->contains("releases") || !(*said)["releases"].is_object()) return out;
    std::map<std::string, std::string> marks;
    const auto& written = (*said)["releases"];
    for (auto it = written.begin(); it != written.end(); ++it)
        if (it->is_string()) marks.emplace(it.key(), it->get<std::string>());
    if (const auto versions = configured()) adopt(out, marks, records_of(*versions, place.home));
    return out;
}

void put(const Place& place, const std::string& file, const json& record) {
    std::error_code ec;
    fs::remove(place.index, ec);
    fs::create_directories(place.records, ec);
    luban::platform::write_file_atomic((place.records / file).string(), record.dump(1) + "\n");
}

void drop(const Place& place, const std::string& file) {
    std::error_code ec;
    fs::remove(place.index, ec);
    fs::remove(place.records / file, ec);
    if (ec) throw std::runtime_error(std::format("cannot remove {}: {}", (place.records / file).string(), ec.message()));
}

std::optional<json> record(const Place& place, const std::string& file) { return document(place.records / file); }

std::map<std::string, json> records(const Place& place) {
    if (auto files = indexed(place)) return std::move(*files);
    return listed(place).files;
}

std::set<std::string> edited(const Place& place) {
    const auto copy = indexed(place);
    if (!copy) return {};
    const auto kept = listed(place);
    std::set<std::string> found;
    for (const auto& [file, why] : kept.unreadable) found.insert(file);
    for (const auto& [file, record] : kept.files)
        if (const auto it = copy->find(file); it == copy->end() || it->second != record) found.insert(file);
    return found;
}

void index(const Place& place, const Records& records) {
    if (!records.unreadable.empty()) return;   // a copy would hide them
    json doc = {{"format", kFormat}, {"records_time", time_of(place.records)}, {"records", records.files}};
    try {
        luban::platform::write_file_atomic(place.index.string(), doc.dump());
    } catch (const std::exception&) {
        std::error_code ec;
        fs::remove(place.index, ec);
    }
}

void exported(const Place& place, const json& versions, By by) {
    std::error_code ec;
    fs::create_directories(place.exported.parent_path(), ec);
    std::map<std::string, std::string> marks;
    for (const auto& [file, record] : records_of(versions, place.home)) marks.emplace(file, digest(record));
    luban::platform::write_file_atomic(place.exported.string(),
        json{{"as_written", by == By::This}, {"format", kFormat}, {"configuration", stat_of(place.configuration)},
             {"releases", marks}, {"versions", digest(versions)}}.dump() + "\n");
}

void restated(const Place& place, const json& versions) {
    auto said = document(place.exported);
    if (!said || !says(*said, "versions", digest(versions))) return;
    (*said)["configuration"] = stat_of(place.configuration);
    (*said)["as_written"] = true;
    luban::platform::write_file_atomic(place.exported.string(), said->dump() + "\n");
}

std::optional<std::string> exported_stat(const Place& place) {
    const auto head = luban::platform::read_file(place.exported, 160);
    constexpr std::string_view kStart = "{\"as_written\":true,\"configuration\":\"";
    if (!head || !head->starts_with(kStart)) return std::nullopt;
    const auto end = head->find('"', kStart.size());
    if (end == std::string::npos) return std::nullopt;
    return head->substr(kStart.size(), end - kStart.size());
}

}  // namespace xlings::state
