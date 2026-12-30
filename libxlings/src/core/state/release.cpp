module xlings.core.state.release;

import std;
import nlohmann.json;

namespace xlings::state {

namespace {

using json = nlohmann::json;

constexpr std::string_view kUnowned = "unowned:";

std::string text_of(const json& object, std::string_view key) {
    if (!object.is_object()) return {};
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::string store_name(std::string_view package) {
    const auto colon = package.find(':');
    if (colon == std::string_view::npos) return std::string(package);
    return std::string(package.substr(0, colon)) + "-x-" + std::string(package.substr(colon + 1));
}

// Where a release's payload lies in the store of `home`.
std::string payload_root(const ReleaseId& id, std::string_view home) {
    return std::filesystem::path(std::string(home)).lexically_normal().generic_string() + "/data/xpkgs/"
        + store_name(id.package) + "/" + id.version;
}

json payload_of(const ReleaseId& id) {
    return {{"package", id.package}, {"store", "home"}, {"version", id.version}};
}

struct Group {
    std::string root;
    std::string key;
    std::vector<const Entry*> members;
};

std::string group_of(const Entry& entry) {
    const auto it = entry.data.find("bindingGroup");
    return it == entry.data.end() ? std::string{} : text_of(*it, "group");
}

// The groups the entries name, each with the root and the members they agree on.
std::map<std::string, Group> groups_of(const std::vector<Entry>& entries) {
    std::map<std::string, Group> groups;
    for (const auto& entry : entries) {
        if (!entry.data.contains("bindingGroup")) continue;
        const auto& stated = entry.data["bindingGroup"];
        auto& group = groups[group_of(entry)];
        if (group.members.empty()) {
            group.root = text_of(stated, "rootTarget");
            group.key = text_of(stated, "rootVersion");
        }
        group.members.push_back(&entry);
    }
    return groups;
}

std::map<std::string, std::string> members_of(const Group& group) {
    std::map<std::string, std::string> members;
    for (const auto* member : group.members) members[member->target] = member->key;
    return members;
}

bool is_root(const Group& group, std::string_view target, std::string_view key) {
    return group.root == target && group.key == key;
}

// The bindings a member of a group has when nothing else is said: the root has every other member, another has the root.
std::map<std::string, std::string> edges_of(const Group& group, const std::map<std::string, std::string>& members,
                                            const std::string& target, const std::string& key) {
    if (!is_root(group, target, key)) return {{group.root, group.key}};
    auto edges = members;
    edges.erase(target);
    return edges;
}

json group_json(const ReleaseId& id, const std::string& name, const Group& group) {
    return {{"group", name}, {"provider", id.package}, {"rootTarget", group.root},
            {"rootVersion", group.key}, {"version", id.version}};
}

struct Section { std::string_view name, kind; };
constexpr std::array kSections{Section{"commands", "program"}, Section{"libraries", "lib"}};
constexpr std::string_view kOther = "other";
constexpr std::string_view kFiles = "files";

void drop_if(json& object, std::string_view key, const json& implied) {
    if (const auto it = object.find(key); it != object.end() && *it == implied) object.erase(it);
}

// `dir` and `sourceName` as the one path below the payload they name.
void fold_path(json& entry) {
    const auto name = text_of(entry, "sourceName");
    if (name.empty() || name.contains('/')) return;
    const auto dir = text_of(entry, "dir");
    entry["at"] = dir.empty() ? name : dir + "/" + name;
    entry.erase("sourceName");
    entry.erase("dir");
}

void unfold_path(json& entry) {
    const auto at = text_of(entry, "at");
    if (at.empty()) return;
    entry.erase("at");
    const auto slash = at.rfind('/');
    if (slash != std::string::npos) entry["dir"] = at.substr(0, slash);
    entry["sourceName"] = slash == std::string::npos ? at : at.substr(slash + 1);
}

struct Shared {
    const ReleaseId& id;
    std::string root;                                               // the payload's directory
    std::string key;                                                // the version key most entries have
    std::map<std::string, Group> groups;
    std::map<std::string, std::map<std::string, std::string>> members;
};

json compact(const Entry& entry, const Shared& shared, std::string_view kind) {
    json out = entry.data;
    const auto dir = text_of(out, "dir");
    drop_if(out, "path", dir.empty() ? shared.root : shared.root + "/" + dir);
    if (!out.contains("path")) drop_if(out, "payload", payload_of(shared.id));
    if (out.contains("bindingGroup")) {
        const auto name = group_of(entry);
        const auto& group = shared.groups.at(name);
        const auto& members = shared.members.at(name);
        if (out["bindingGroup"] == group_json(shared.id, name, group)) {
            out.erase("bindingGroup");
            if (shared.groups.size() > 1) out["group"] = name;
        }
        if (entry.edges != edges_of(group, members, entry.target, entry.key)) out["edges"] = entry.edges;
        if (is_root(group, entry.target, entry.key)) {
            if (!out.contains("bindingMembers")) out["bindingMembers"] = nullptr;
            else drop_if(out, "bindingMembers", members);
        }
    } else {
        out["group"] = nullptr;
        if (!entry.edges.empty()) out["edges"] = entry.edges;
    }
    if (entry.key != shared.key) out["key"] = entry.key;
    if (!kind.empty()) out.erase("kind");
    if (entry.type != (kind.empty() ? text_of(entry.data, "kind") : std::string(kind))) out["type"] = entry.type;
    if (entry.filename != text_of(entry.data, "sourceName")) out["filename"] = entry.filename;
    drop_if(out, "destinationName", entry.target);
    if (!out.contains("destinationName") && !entry.data.contains("destinationName") && entry.data.contains("sourceName"))
        out["destinationName"] = nullptr;
    fold_path(out);
    return out;
}

Entry expanded(json in, std::string target, const Shared& shared, std::string_view kind) {
    Entry entry;
    entry.target = std::move(target);
    const auto take = [&](std::string_view key) {
        json value;
        if (const auto it = in.find(key); it != in.end()) {
            value = std::move(*it);
            in.erase(it);
        }
        return value;
    };
    const auto stated = [&](std::string_view key, std::string otherwise) {
        const auto value = take(key);
        return value.is_string() ? value.get<std::string>() : std::move(otherwise);
    };
    entry.key = stated("key", shared.key);
    unfold_path(in);
    if (!kind.empty()) in["kind"] = kind;
    entry.type = stated("type", text_of(in, "kind"));
    entry.filename = stated("filename", text_of(in, "sourceName"));
    if (const auto it = in.find("destinationName"); it != in.end() && it->is_null()) in.erase(it);
    else if (it == in.end() && in.contains("sourceName")) in["destinationName"] = entry.target;
    if (!in.contains("path")) {
        const auto dir = text_of(in, "dir");
        in["path"] = dir.empty() ? shared.root : shared.root + "/" + dir;
        if (!in.contains("payload")) in["payload"] = payload_of(shared.id);
    }
    const bool alone = in.contains("group") && in["group"].is_null();
    auto name = stated("group", shared.groups.size() == 1 ? shared.groups.begin()->first : std::string{});
    if (in.contains("bindingGroup")) name = text_of(in["bindingGroup"], "group");
    if (!alone && shared.groups.contains(name)) {
        const auto& group = shared.groups.at(name);
        const auto& members = shared.members.at(name);
        if (!in.contains("bindingGroup")) in["bindingGroup"] = group_json(shared.id, name, group);
        entry.edges = edges_of(group, members, entry.target, entry.key);
        if (is_root(group, entry.target, entry.key)) {
            if (const auto it = in.find("bindingMembers"); it == in.end()) in["bindingMembers"] = members;
            else if (it->is_null()) in.erase(it);
        }
    }
    if (const auto edges = take("edges"); edges.is_object())
        entry.edges = edges.get<std::map<std::string, std::string>>();
    entry.data = std::move(in);
    return entry;
}

// `glib.files.12` of the package `glib`: 12; nothing for a name of another shape.
std::optional<int> file_number(std::string_view target, std::string_view package) {
    const auto colon = package.find(':');
    const auto name = colon == std::string_view::npos ? package : package.substr(colon + 1);
    if (!target.starts_with(name) || !target.substr(name.size()).starts_with(".files.")) return std::nullopt;
    const auto digits = target.substr(name.size() + std::string_view(".files.").size());
    int number = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (error != std::errc{} || end != digits.data() + digits.size() || number < 1) return std::nullopt;
    if (std::to_string(number) != digits) return std::nullopt;
    return number;
}

std::string file_target(std::string_view package, int number) {
    const auto colon = package.find(':');
    return std::format("{}.files.{}", colon == std::string_view::npos ? package : package.substr(colon + 1), number);
}

// The files of a release: `[from, to]` in the order they were declared. One that says more is an object, and one whose
// name does not follow from its place in the list states it.
json files_json(const std::vector<std::pair<int, json>>& files) {
    auto list = json::array();
    for (const auto& [number, entry] : files) {
        json one = entry;
        const auto from = text_of(one, "fileSrc"), to = text_of(one, "fileDst");
        one.erase("fileSrc");
        one.erase("fileDst");
        if (one.empty() && number == static_cast<int>(list.size()) + 1) {
            list.push_back(json::array({from, to}));
            continue;
        }
        one["from"] = from;
        one["to"] = to;
        if (number != static_cast<int>(list.size()) + 1) one["number"] = number;
        list.push_back(std::move(one));
    }
    return list;
}

Shared shared_of(const ReleaseId& id, const std::vector<Entry>& entries, std::string_view home) {
    Shared shared{.id = id, .root = payload_root(id, home)};
    shared.groups = groups_of(entries);
    for (const auto& [name, group] : shared.groups) shared.members[name] = members_of(group);
    std::map<std::string, int> uses;
    for (const auto& entry : entries) ++uses[entry.key];
    if (!uses.empty()) shared.key = std::ranges::max_element(uses, {}, [](const auto& one) { return one.second; })->first;
    return shared;
}

json compact_form(const Release& release, std::string_view home) {
    const auto shared = shared_of(release.id, release.entries, home);
    json out = {{"format", 1}, {"package", release.id.package}, {"version", release.id.version}};
    if (shared.key != release.id.version) out["key"] = shared.key;
    for (const auto& [name, group] : shared.groups)
        out["groups"][name] = {{"root", group.root}, {"key", group.key}};
    std::vector<std::pair<int, json>> files;
    for (const auto& entry : release.entries) {
        const auto kind = text_of(entry.data, "kind");
        if (const auto number = file_number(entry.target, release.id.package);
            kind == "files" && number && entry.type == "files") {
            files.emplace_back(*number, compact(entry, shared, "files"));
            continue;
        }
        const auto section = std::ranges::find(kSections, kind, &Section::kind);
        if (section == kSections.end()) out[kOther][entry.target] = compact(entry, shared, {});
        else out[section->name][entry.target] = compact(entry, shared, section->kind);
    }
    std::ranges::sort(files, {}, [](const auto& one) { return one.first; });
    if (!files.empty()) out[kFiles] = files_json(files);
    return out;
}

json whole_form(const Release& release) {
    json out = {{"format", 1}, {"package", release.id.package}, {"version", release.id.version}};
    auto entries = json::array();
    for (const auto& entry : release.entries)
        entries.push_back({{"target", entry.target}, {"key", entry.key}, {"type", entry.type},
                           {"filename", entry.filename}, {"edges", entry.edges}, {"data", entry.data}});
    out["entries"] = std::move(entries);
    return out;
}

std::expected<Release, std::string> read_whole(Release release, const json& entries) {
    for (const auto& one : entries) {
        if (!one.is_object() || !one.contains("data") || !one["data"].is_object())
            return std::unexpected("an entry is not a record");
        release.entries.push_back({.target = text_of(one, "target"), .key = text_of(one, "key"),
                                   .type = text_of(one, "type"), .filename = text_of(one, "filename"),
                                   .data = one["data"],
                                   .edges = one.value("edges", std::map<std::string, std::string>{})});
    }
    return release;
}

// What stands in the record for each entry, before the group's members are known.
struct Written {
    std::string target;
    std::string_view kind;
    json entry;
};

std::expected<std::vector<Written>, std::string> written_entries(const ReleaseId& id, const json& record) {
    std::vector<Written> written;
    std::string wrong;
    const auto section = [&](std::string_view name, std::string_view kind) {
        const auto it = record.find(name);
        if (it == record.end()) return;
        if (!it->is_object() || !std::ranges::all_of(*it, &json::is_object)) wrong = name;
        else for (auto one = it->begin(); one != it->end(); ++one) written.push_back({one.key(), kind, *one});
    };
    for (const auto& [name, kind] : kSections) section(name, kind);
    section(kOther, {});
    if (!wrong.empty()) return std::unexpected(std::format("`{}` does not hold an object for each name", wrong));
    const auto files = record.find(kFiles);
    if (files == record.end()) return written;
    if (!files->is_array()) return std::unexpected("`files` is not a list");
    int place = 0;
    for (const auto& one : *files) {
        ++place;
        if (one.is_array() && one.size() == 2 && one[0].is_string() && one[1].is_string()) {
            written.push_back({file_target(id.package, place), "files", {{"fileSrc", one[0]}, {"fileDst", one[1]}}});
            continue;
        }
        if (!one.is_object()) return std::unexpected("a file is not `[from, to]`");
        json entry = one;
        const auto number = entry.value("number", place);
        entry["fileSrc"] = text_of(entry, "from");
        entry["fileDst"] = text_of(entry, "to");
        for (const auto* key : {"from", "to", "number"}) entry.erase(key);
        written.push_back({file_target(id.package, number), "files", std::move(entry)});
    }
    return written;
}

// The record as it says; throws where a value is of another type than a record has.
std::expected<Release, std::string> decoded(const json& record, std::string_view home) {
    if (const auto format = format_of(record); format != 1)
        return std::unexpected(std::format("of a format this xlings does not know ({})", format));
    Release release{.id = {text_of(record, "package"), text_of(record, "version")}};
    if (release.id.package.empty() || release.id.version.empty()) return std::unexpected("it names no release");
    if (const auto entries = record.find("entries"); entries != record.end()) return read_whole(std::move(release), *entries);

    auto written = written_entries(release.id, record);
    if (!written) return std::unexpected(written.error());
    Shared shared{.id = release.id, .root = payload_root(release.id, home)};
    shared.key = record.contains("key") ? text_of(record, "key") : release.id.version;
    if (const auto groups = record.find("groups"); groups != record.end() && groups->is_object())
        for (auto one = groups->begin(); one != groups->end(); ++one)
            shared.groups[one.key()] = {.root = text_of(*one, "root"), .key = text_of(*one, "key")};
    // A group's members are the entries that name it, which is each one where there is one group.
    for (const auto& one : *written) {
        const auto group = one.entry.find("group");
        if (group != one.entry.end() && group->is_null()) continue;
        auto name = group != one.entry.end() ? group->get<std::string>()
                  : one.entry.contains("bindingGroup") ? text_of(one.entry["bindingGroup"], "group")
                  : shared.groups.size() == 1 ? shared.groups.begin()->first : std::string{};
        const auto key = text_of(one.entry, "key");
        if (shared.groups.contains(name)) shared.members[name][one.target] = key.empty() ? shared.key : key;
    }
    for (const auto& [name, group] : shared.groups) shared.members.try_emplace(name);
    for (auto& one : *written)
        release.entries.push_back(expanded(std::move(one.entry), std::move(one.target), shared, one.kind));
    std::ranges::sort(release.entries, {}, [](const Entry& entry) { return std::tie(entry.target, entry.key); });
    return release;
}

}  // namespace

int format_of(const json& document) {
    const auto it = document.find("format");
    return it != document.end() && it->is_number_integer() ? it->get<int>() : 0;
}

std::string file_name(const ReleaseId& id) {
    constexpr std::string_view kPlain = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-~=";
    std::string name;
    const auto add = [&](std::string_view text) {
        for (const char c : text)
            if (kPlain.contains(c)) name += c;
            else name += std::format("%{:02X}", static_cast<unsigned char>(c));
    };
    add(store_name(id.package));
    name += '@';
    add(id.version);
    return name + ".json";
}

ReleaseId release_named(std::string_view file) {
    if (file.ends_with(".json")) file.remove_suffix(5);
    std::string text;
    for (std::size_t i = 0; i < file.size(); ++i) {
        unsigned code = 0;
        if (file[i] == '%' && i + 2 < file.size()
            && std::from_chars(file.data() + i + 1, file.data() + i + 3, code, 16).ptr == file.data() + i + 3) {
            text += static_cast<char>(code);
            i += 2;
        } else {
            // The one that stands for itself parts the package and the version.
            text += file[i] == '@' ? '\0' : file[i];
        }
    }
    const auto at = text.find('\0');
    ReleaseId id{text.substr(0, at), at == std::string::npos ? std::string{} : text.substr(at + 1)};
    if (const auto x = id.package.find("-x-"); x != std::string::npos) id.package.replace(x, 3, ":");
    return id;
}

ReleaseId release_of(std::string_view target, std::string_view key, const json& data) {
    if (const auto payload = data.is_object() ? data.find("payload") : data.end(); payload != data.end())
        if (auto package = text_of(*payload, "package"), version = text_of(*payload, "version");
            !package.empty() && !version.empty())
            return {std::move(package), std::move(version)};
    if (const auto group = data.is_object() ? data.find("bindingGroup") : data.end(); group != data.end())
        if (auto package = text_of(*group, "provider"), version = text_of(*group, "version");
            !package.empty() && !version.empty())
            return {std::move(package), std::move(version)};
    return {std::string(kUnowned) + std::string(target), std::string(key)};
}

json encode(const Release& release, std::string_view home) {
    auto record = compact_form(release, home);
    if (const auto read = decode(record, home); read && *read == release) return record;
    return whole_form(release);
}

std::expected<Release, std::string> decode(const json& record, std::string_view home) {
    if (!record.is_object()) return std::unexpected("not a record");
    try {
        return decoded(record, home);
    } catch (const json::exception& error) {
        const std::string_view said = error.what();   // `[json.exception.<kind>.<number>] <why>`
        const auto why = said.find("] ");
        return std::unexpected(std::string(why == std::string_view::npos ? said : said.substr(why + 2)));
    }
}

std::map<ReleaseId, Release> split(const json& versions) {
    std::map<ReleaseId, Release> releases;
    if (!versions.is_object()) return releases;
    const auto edges_at = [](const json& info, const std::string& key) {
        std::map<std::string, std::string> edges;
        const auto bindings = info.find("bindings");
        if (bindings == info.end() || !bindings->is_object()) return edges;
        for (auto peer = bindings->begin(); peer != bindings->end(); ++peer)
            if (auto to = text_of(*peer, key); !to.empty()) edges[peer.key()] = std::move(to);
        return edges;
    };
    for (auto info = versions.begin(); info != versions.end(); ++info) {
        const auto entries = info->is_object() ? info->find("versions") : info->end();
        if (!info->is_object() || entries == info->end() || !entries->is_object()) continue;
        for (auto one = entries->begin(); one != entries->end(); ++one) {
            auto id = release_of(info.key(), one.key(), *one);
            auto& release = releases[id];
            release.id = std::move(id);
            release.entries.push_back({.target = info.key(), .key = one.key(), .type = text_of(*info, "type"),
                                       .filename = text_of(*info, "filename"), .data = *one,
                                       .edges = edges_at(*info, one.key())});
        }
    }
    for (auto& [id, release] : releases)
        std::ranges::sort(release.entries, {}, [](const Entry& entry) { return std::tie(entry.target, entry.key); });
    return releases;
}

json join(std::span<const Release* const> releases) {
    auto versions = json::object();
    for (const auto* release : releases)
        for (const auto& entry : release->entries) {
            auto& info = versions[entry.target];
            // A target's type is what an entry without a kind of its own goes by, so such an entry decides it.
            const bool decides = !entry.data.contains("kind");
            if (!entry.type.empty() && (decides || !info.contains("type"))) info["type"] = entry.type;
            if (!entry.filename.empty() && (decides || !info.contains("filename"))) info["filename"] = entry.filename;
            info["versions"][entry.key] = entry.data;
            for (const auto& [peer, key] : entry.edges) info["bindings"][peer][entry.key] = key;
        }
    return versions;
}

}  // namespace xlings::state
