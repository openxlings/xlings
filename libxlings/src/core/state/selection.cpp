module xlings.core.state.selection;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.rootfs;
import luban.subos.service.generation;
import xlings.core.state.release;
import xlings.core.state.store;
import xlings.core.xvm.db;
import xlings.core.xvm.slice;
import xlings.core.xvm.types;

namespace xlings::state {

namespace {

using json = nlohmann::json;

constexpr int kFormat = 1;

// A member that is an object, or an empty one.
json object_in(const json& doc, const char* key) {
    const auto it = doc.find(key);
    return it != doc.end() && it->is_object() ? *it : json::object();
}

// The names a member lists.
std::set<std::string> names_in(const json& doc, const char* key) {
    std::set<std::string> names;
    if (const auto it = doc.find(key); it != doc.end() && it->is_array())
        for (const auto& name : *it) if (name.is_string()) names.insert(name.get<std::string>());
    return names;
}

fs::path earlier_file(const fs::path& subos) { return subos / ".xlings.json"; }

std::expected<std::optional<json>, std::string> document(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        if (ec && ec != std::errc::no_such_file_or_directory) return std::unexpected(file.string() + ": " + ec.message());
        return std::nullopt;
    }
    const auto text = luban::platform::read_file(file);
    if (!text) return std::unexpected(file.string() + ": cannot be read");
    auto doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::unexpected(file.string() + ": is not a JSON object");
    return doc;
}

// The parts of the earlier file that are the selection.
json parts_of(const json& doc) {
    auto out = json::object();
    for (const char* key : { "workspace", "configured", "host_facts", "aliases" })
        if (const auto it = doc.find(key); it != doc.end()) out[key] = *it;
    return out;
}

void put_facts(json& doc, const xvm::SubosWorkspace& selection) {
    const auto put = [&](const char* key, const auto& map) {
        if (map.empty()) doc.erase(key);
        else doc[key] = map;
    };
    put("configured", selection.configured);
    put("host_facts", selection.hostFacts);
    put("aliases", selection.aliases);
}

void read_facts(const json& doc, xvm::SubosWorkspace& selection) {
    selection.configured = xvm::configured_from_json(doc);
    selection.hostFacts = xvm::subos_host_facts_from_json(doc);
    selection.aliases = xvm::subos_aliases_from_json(doc);
}

xvm::SubosWorkspace earlier_selection(const json& doc) {
    xvm::SubosWorkspace out;
    if (const auto it = doc.find("workspace"); it != doc.end()) out = xvm::subos_workspace_from_json(*it);
    read_facts(doc, out);
    return out;
}

std::string text_of(const json& entry, const char* key) {
    const auto it = entry.find(key);
    return it != entry.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

struct Used {
    const Members::Member* member;
    std::string package;
};
using Slots = std::map<std::string, std::vector<Used>>;

// What the packages give by themselves: every version of a release the SubOS has, and who could have each slot.
Slots expand(const json& packages, const Members& members, xvm::WorkspaceInstalled& installed) {
    Slots slots;
    for (auto it = packages.begin(); it != packages.end(); ++it) {
        if (!it->is_object()) continue;
        if (const auto versions = it->find("installed"); versions != it->end() && versions->is_array())
            for (const auto& version : *versions)
                if (const auto* has = version.is_string() ? members.of({ it.key(), version.get<std::string>() }) : nullptr)
                    for (const auto& member : *has) installed[member.target].push_back(member.key);
        if (const auto* uses = members.of({ it.key(), text_of(*it, "active") }))
            for (const auto& member : *uses) slots[member.slot].push_back({ &member, it.key() });
    }
    return slots;
}

std::string served_in(const json& doc, std::string_view slot) {
    const auto it = doc.find("served_by");
    if (it == doc.end() || !it->is_object()) return {};
    const auto kind = it->find(slot.starts_with("c:") ? "commands" : "places");
    return kind == it->end() || !kind->is_object() ? std::string{} : text_of(*kind, std::string(slot.substr(2)).c_str());
}

xvm::SubosWorkspace select(const json& doc, const Members& members) {
    xvm::SubosWorkspace out;
    const auto packages = doc.find("packages");
    if (packages == doc.end() || !packages->is_object()) return out;
    for (const auto& [slot, users] : expand(*packages, members, out.installed)) {
        const auto by = users.size() > 1 ? served_in(doc, slot) : std::string{};
        const auto winner = std::ranges::find(users, by, &Used::package);
        const auto& one = winner == users.end() ? users.front() : *winner;
        out.active[one.member->target] = one.member->key;
    }
    return out;
}

void normalize(std::vector<std::string>& keys) {
    std::ranges::sort(keys);
    keys.erase(std::ranges::unique(keys).begin(), keys.end());
}

// The two documents' packages, and the names outside them, that differ.
json changed_since(const json& before, const json& after) {
    auto out = json::object();
    for (const char* part : { "packages", "targets" }) {
        std::set<std::string> names;
        const auto was = object_in(before, part), now = object_in(after, part);
        for (auto it = now.begin(); it != now.end(); ++it)
            if (const auto old = was.find(it.key()); old == was.end() || *old != *it) names.insert(it.key());
        for (auto it = was.begin(); it != was.end(); ++it)
            if (!now.contains(it.key())) names.insert(it.key());
        if (!names.empty()) out[part] = names;
    }
    return out;
}

void unite(json& into, const json& from) {
    for (auto it = from.begin(); it != from.end(); ++it) {
        auto names = names_in(from, it.key().c_str());
        names.merge(names_in(into, it.key().c_str()));
        into[it.key()] = names;
    }
}

// An earlier client's selection, with what this one changed since the file was written for it.
xvm::SubosWorkspace merged(xvm::SubosWorkspace theirs, const xvm::SubosWorkspace& ours, const json& since, const Members& members) {
    auto targets = names_in(since, "targets");
    const auto packages = names_in(since, "packages");
    for (const auto* installed : { &ours.installed, &std::as_const(theirs).installed })
        for (const auto& [target, keys] : *installed)
            if (std::ranges::any_of(keys, [&](const std::string& key) {
                    const auto* of = members.release(target, key);
                    return of && packages.contains(of->package);
                }))
                targets.insert(target);
    for (const auto& target : targets) {
        const auto take = [&](auto& into, const auto& from) {
            if (const auto it = from.find(target); it != from.end()) into.insert_or_assign(target, it->second);
            else into.erase(target);
        };
        take(theirs.active, ours.active);
        take(theirs.installed, ours.installed);
    }
    const auto take_facts = [&](auto& into, const auto& from) {
        for (const auto& [name, value] : from)
            if (packages.contains(name.substr(0, name.rfind('@')))) into.insert_or_assign(name, value);
    };
    take_facts(theirs.configured, ours.configured);
    take_facts(theirs.hostFacts, ours.hostFacts);
    take_facts(theirs.aliases, ours.aliases);
    return theirs;
}

// A release whose record cannot be read is not in what xlings has read, and is still the SubOS's.
void keep_unreadable(json& doc, const json& before, const Members& members) {
    const auto packages = object_in(before, "packages");
    for (auto it = packages.begin(); it != packages.end(); ++it)
        for (const auto& version : names_in(*it, "installed")) {
            if (!members.unreadable({ it.key(), version })) continue;
            auto& package = doc["packages"][it.key()];
            package["installed"].push_back(version);
            if (!package.contains("active") && text_of(*it, "active") == version) package["active"] = version;
        }
}

std::set<fs::path>& written_() {
    static std::set<fs::path> subos;
    return subos;
}

}  // namespace

Members::Members(const xvm::VersionDB& versions) {
    for (const auto& [target, info] : versions) put(target, &info);
}

void Members::put(const std::string& target, const xvm::VInfo* info) {
    if (const auto known = targets_.find(target); known != targets_.end()) {
        for (const auto& [key, at] : known->second)
            if (const auto release = releases_.find(*at.first); release != releases_.end()) {
                release->second.erase({ target, key, at.second });
                if (release->second.empty()) releases_.erase(release);
            }
        targets_.erase(known);
    }
    if (!info) return;
    auto& keys = targets_[target];
    for (const auto& [key, data] : info->versions) {
        const auto place = xvm::place_of(target, *info, data);
        const auto slot = place.empty() ? "c:" + target : "p:" + place;
        const auto of = xvm::releases_of(data);
        // One no package made is its own.
        Release release = of.empty() ? Release{ "unowned:" + target, key } : Release{ of.front().package, of.front().version };
        const auto into = releases_.try_emplace(std::move(release)).first;
        into->second.insert({ target, key, slot });
        keys.emplace(key, std::pair{ &into->first, slot });
    }
}

const std::set<Members::Member>* Members::of(const Release& release) const {
    const auto it = releases_.find(release);
    return it == releases_.end() ? nullptr : &it->second;
}

const Members::Release* Members::release(const std::string& target, const std::string& key) const {
    const auto it = targets_.find(target);
    if (it == targets_.end()) return nullptr;
    const auto at = it->second.find(key);
    return at == it->second.end() ? nullptr : at->second.first;
}

bool Members::unreadable(const Release& release) const {
    return !unreadable_.empty() && unreadable_.contains(file_name({ release.package, release.version }));
}

fs::path selection_file(const fs::path& subos) { return subos / "packages.json"; }

namespace {
std::set<fs::path>& changing_() {
    static std::set<fs::path> scopes;
    return scopes;
}
}  // namespace

void changing(const fs::path& subos, bool on) {
    if (on) changing_().insert(subos);
    else changing_().erase(subos);
}

bool changing(const fs::path& subos) {
    const char* told = std::getenv(std::string(kWithinAnother).c_str());   // by the xlings that started this one
    return changing_().contains(subos) || (told && *told);
}

fs::path selection_in_effect(const fs::path& subos) {
    if (changing(subos)) return selection_file(subos);
    if (luban::subos::service::own_in_effect(subos)) return selection_file(subos);
    return luban::subos::service::selection_of(subos, luban::subos::rootfs::current(subos).value_or(0)).value_or(selection_file(subos));
}

json selection_document(const fs::path& subos) {
    auto doc = document(selection_file(subos));
    if (!doc || !*doc) return { {"format", kFormat}, {"packages", json::object()} };   // nothing is selected yet
    for (const char* noted : { "exported", "since" }) (**doc).erase(noted);
    return std::move(**doc);
}

std::set<ReleaseId> releases_in(const json& selection) {
    std::set<ReleaseId> out;
    const auto packages = object_in(selection, "packages"), configured = object_in(selection, "configured");
    for (auto it = packages.begin(); it != packages.end(); ++it) {
        for (const auto& version : names_in(it.value(), "installed")) out.insert({ it.key(), version });
        if (const auto used = text_of(it.value(), "active"); !used.empty()) out.insert({ it.key(), used });
    }
    for (auto it = configured.begin(); it != configured.end(); ++it)
        if (const auto at = it.key().rfind('@'); at != std::string::npos && at > 0) out.insert({ it.key().substr(0, at), it.key().substr(at + 1) });
    return out;
}

void put_selection_document(const fs::path& subos, const json& given) {
    auto doc = given;
    const auto held = document(selection_file(subos));
    const auto before = held && *held ? **held : json::object();
    // The earlier file is written anew of it (export_selections), and says nothing until then.
    if (const auto exported = object_in(before, "exported"); !exported.empty()) doc["exported"] = exported;
    luban::platform::write_file_atomic(selection_file(subos).string(), doc.dump(1) + "\n");
    written_().insert(subos);
}

json encode(const xvm::SubosWorkspace& selection, const Members& members) {
    json doc{ {"format", kFormat}, {"packages", json::object()} };
    auto installed = selection.installed;
    for (const auto& [target, key] : selection.active) installed[target].push_back(key);   // one in use is there
    std::unordered_map<const Members::Release*, std::size_t> has, uses;
    for (auto& [target, keys] : installed) {
        normalize(keys);
        for (const auto& key : keys)
            if (const auto* of = members.release(target, key)) ++has[of];
    }
    for (const auto& [target, key] : selection.active)
        if (const auto* of = members.release(target, key)) ++uses[of];

    // A package has a release when it has most of it, and uses the one most of its names go to; the rest is said below.
    std::map<std::string, std::size_t> most;
    std::vector<std::pair<const Members::Release*, std::size_t>> ordered(has.begin(), has.end());
    std::ranges::sort(ordered, {}, [](const auto& one) -> const Members::Release& { return *one.first; });
    for (const auto& [release, count] : ordered) {
        if (count * 2 < members.of(*release)->size()) continue;
        auto& package = doc["packages"][release->package];
        package["installed"].push_back(release->version);
        const auto used = uses.find(release);
        if (used == uses.end() || used->second <= most[release->package]) continue;
        most[release->package] = used->second;
        package["active"] = release->version;
    }
    xvm::WorkspaceInstalled given;
    for (const auto& [slot, users] : expand(doc["packages"], members, given)) {
        if (users.size() < 2) continue;
        const auto used = [&](const Used& one) {
            const auto it = selection.active.find(one.member->target);
            return it != selection.active.end() && it->second == one.member->key;
        };
        if (const auto winner = std::ranges::find_if(users, used); winner != users.end())
            doc["served_by"][slot.starts_with("c:") ? "commands" : "places"][slot.substr(2)] = winner->package;
    }

    auto said = select(doc, members);
    std::set<std::string> differing;
    const auto compare = [&](const auto& ours, const auto& theirs) {
        for (const auto& [target, value] : ours)
            if (const auto it = theirs.find(target); it == theirs.end() || it->second != value) differing.insert(target);
    };
    for (auto& [target, keys] : said.installed) normalize(keys);
    compare(selection.active, said.active);
    compare(said.active, selection.active);
    compare(installed, said.installed);
    compare(said.installed, installed);
    if (!differing.empty()) {
        const auto rest = xvm::subos_workspace_to_json({ .active = xvm::part_of(selection.active, differing),
                                                         .installed = xvm::part_of(installed, differing) });
        auto& targets = doc["targets"] = json::object();
        for (const auto& target : differing) targets[target] = rest.contains(target) ? rest[target] : json::object();
    }
    put_facts(doc, selection);
    return doc;
}

std::expected<xvm::SubosWorkspace, std::string> decode(const json& doc, const Members& members) {
    if (!doc.is_object()) return std::unexpected("not a selection");
    if (const auto format = format_of(doc); format != kFormat)
        return std::unexpected(std::format("of a format this xlings does not know ({})", format));
    for (const char* part : { "packages", "served_by", "targets", "configured", "host_facts", "aliases" })
        if (const auto it = doc.find(part); it != doc.end() && !it->is_object())
            return std::unexpected(std::format("its `{}` is not an object", part));
    if (!std::ranges::all_of(object_in(doc, "packages"), &json::is_object)) return std::unexpected("a package in it is not an object");
    auto out = select(doc, members);
    if (const auto targets = doc.find("targets"); targets != doc.end() && targets->is_object()) {
        auto stated = xvm::subos_workspace_from_json(*targets);
        for (auto it = targets->begin(); it != targets->end(); ++it) {
            out.active.erase(it.key());
            out.installed.erase(it.key());
        }
        out.active.merge(stated.active);
        out.installed.merge(stated.installed);
    }
    for (auto& [target, keys] : out.installed) normalize(keys);
    read_facts(doc, out);
    return out;
}

std::expected<std::optional<xvm::SubosWorkspace>, std::string> read_selection(const fs::path& subos, const AskMembers& members) {
    const auto file = selection_in_effect(subos);
    auto own = document(file);
    if (!own) return std::unexpected(own.error());
    if (file != selection_file(subos)) {
        if (!*own) return std::unexpected(file.string() + ": is gone");
        auto said = decode(**own, members());
        if (!said) return std::unexpected(file.string() + ": " + said.error());
        return std::move(*said);
    }
    if (!*own) {
        const auto earlier = document(earlier_file(subos));
        if (!earlier) return std::unexpected(earlier.error());
        if (!*earlier || !(**earlier).contains("workspace") || !(**earlier)["workspace"].is_object()) return std::nullopt;
        return earlier_selection(**earlier);
    }
    const auto& doc = **own;
    auto ours = decode(doc, members());
    if (!ours) return std::unexpected(selection_file(subos).string() + ": " + ours.error());
    const auto exported = object_in(doc, "exported");
    if (text_of(exported, "file") == stat_of(earlier_file(subos))) return std::move(*ours);
    const auto earlier = document(earlier_file(subos));
    if (!earlier || !*earlier || text_of(exported, "digest") == digest(parts_of(**earlier))) return std::move(*ours);
    return merged(earlier_selection(**earlier), *ours, object_in(doc, "since"), members());
}

std::optional<fs::path> unreadable_file(const fs::path& subos) {
    const auto own = document(selection_file(subos));
    if (!own || (*own && !decode(**own, Members{}))) return selection_file(subos);
    if (!document(earlier_file(subos))) return earlier_file(subos);
    return std::nullopt;
}

void write_selection(const fs::path& subos, const xvm::SubosWorkspace& selection, const Members& members) {
    auto doc = encode(selection, members);
    const auto held = document(selection_file(subos));
    // What cannot be read was not loaded either: writing would leave the SubOS with what this command added alone.
    const auto refuse = [](const std::string& why) { throw std::runtime_error(why + "; the SubOS's selection is left as it is"); };
    if (!held) refuse(held.error());
    if (*held) {
        if (const auto ours = decode(**held, members); !ours) refuse(selection_file(subos).string() + ": " + ours.error());
    } else if (const auto earlier = document(earlier_file(subos)); !earlier) {
        refuse(earlier.error());
    }
    const auto before = *held ? std::move(**held) : json::object();
    // What an earlier client changed was taken over when this was read: the earlier file says nothing this one does not.
    auto exported = object_in(before, "exported");
    if (const auto now = stat_of(earlier_file(subos)); text_of(exported, "file") != now) {
        const auto earlier = document(earlier_file(subos));
        exported = { {"file", now}, {"digest", earlier && *earlier ? digest(parts_of(**earlier)) : std::string{}} };
    }
    keep_unreadable(doc, before, members);
    auto since = object_in(before, "since");
    unite(since, changed_since(before, doc));
    doc["exported"] = std::move(exported);
    if (!since.empty()) doc["since"] = std::move(since);
    luban::platform::write_file_atomic(selection_file(subos).string(), doc.dump(1) + "\n");
    written_().insert(subos);
}

json facts_of(const xvm::SubosWorkspace& selection) {
    auto out = json::object();
    put_facts(out, selection);
    return out;
}

void give_facts(xvm::SubosWorkspace& selection, const json& facts) { read_facts(facts, selection); }

void write_facts(const fs::path& subos, const xvm::SubosWorkspace& selection, const std::string& package) {
    auto own = document(selection_file(subos));
    if (!own || !*own) return;
    auto& doc = **own;
    put_facts(doc, selection);
    auto since = object_in(doc, "since");
    unite(since, {{"packages", std::set<std::string>{package}}});
    doc["since"] = std::move(since);
    luban::platform::write_file_atomic(selection_file(subos).string(), doc.dump(1) + "\n");
    written_().insert(subos);
}

void export_later(const fs::path& subos) {
    std::error_code ec;
    if (fs::exists(selection_file(subos), ec)) written_().insert(subos);
}

void export_selections(const AskMembers& members) {
    for (const auto& subos : std::exchange(written_(), {})) {
        auto own = document(selection_file(subos));
        if (!own || !*own) continue;
        const auto selection = decode(**own, members());
        auto earlier = document(earlier_file(subos));
        if (!selection || !earlier) continue;
        auto doc = *earlier ? std::move(**earlier) : json::object();
        const auto before = parts_of(doc);
        doc["workspace"] = xvm::subos_workspace_to_json(*selection);
        put_facts(doc, *selection);
        const auto parts = parts_of(doc);
        if (parts != before) luban::platform::write_file_atomic(earlier_file(subos).string(), doc.dump(2));
        (**own)["exported"] = { {"file", stat_of(earlier_file(subos))}, {"digest", digest(parts)} };
        (**own).erase("since");
        luban::platform::write_file_atomic(selection_file(subos).string(), (**own).dump(1) + "\n");
    }
}

}  // namespace xlings::state
