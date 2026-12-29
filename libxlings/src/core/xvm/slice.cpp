module xlings.core.xvm.slice;

import std;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.materialize;

namespace xlings::xvm {

std::vector<Belongs> releases_of(const VData& data) {
    std::vector<Belongs> out;
    if (const auto at = coordinate_from_payload_path(data.path)) out.push_back({at->ns.empty() ? at->package : at->ns + ":" + at->package, at->version});
    if (data.bindingGroup && !data.bindingGroup->provider.empty()
        && (out.empty() || out.front().package != data.bindingGroup->provider
            || out.front().version != data.bindingGroup->providerVersion))
        out.push_back({data.bindingGroup->provider, data.bindingGroup->providerVersion});
    return out;
}

std::string place_of(const std::string& target, const VInfo& info, const VData& data) {
    const auto kind = effective_kind(info, data);
    if (kind == "files") return data.fileDst;
    if (kind != "lib") return {};
    return "lib/" + effective_destination_name(target, data, kind, effective_source_name(target, info, data, kind));
}

namespace {
std::string release_key(const Belongs& of) { return of.package + "@" + of.version; }
}  // namespace

Neighbours::Neighbours(const VersionDB& db) {
    for (const auto& [target, info] : db) add(target, info);
}

void Neighbours::add(const std::string& target, const VInfo& info) {
    for (const auto& [key, data] : info.versions) {
        for (const auto& of : releases_of(data)) {
            releases_[release_key(of)].insert(target);
            packages_[normalized_package(of.package)].insert(target);
        }
        if (const auto place = place_of(target, info, data); !place.empty()) places_[place].insert(target);
    }
}

std::set<std::string> Neighbours::around(const VersionDB& db, const Change& change) const {
    std::set<std::string> found = change.targets;
    const auto take = [&](const std::map<std::string, std::set<std::string>>& map, const std::string& key) {
        if (const auto it = map.find(key); it != map.end()) found.insert(it->second.begin(), it->second.end());
    };
    for (const auto& package : change.packages) take(packages_, normalized_package(package));
    for (const auto& place : change.places) {
        // Who places this, a directory above it, or something below it.
        for (auto at = std::string_view(place);;) {
            take(places_, std::string(at));
            const auto slash = at.rfind('/');
            if (slash == std::string_view::npos) break;
            at = at.substr(0, slash);
        }
        const auto below = place + "/";
        for (auto it = places_.lower_bound(below); it != places_.end() && it->first.starts_with(below); ++it)
            found.insert(it->second.begin(), it->second.end());
    }
    std::vector<std::string> next(found.begin(), found.end());
    const auto reach = [&](const std::string& target) {
        if (found.insert(target).second) next.push_back(target);
    };
    std::set<std::string> taken;   // releases: one of hundreds of targets is met by each of them
    while (!next.empty()) {
        const auto target = std::move(next.back());
        next.pop_back();
        const auto info = db.find(target);
        if (info == db.end()) continue;
        for (const auto& [peer, keys] : info->second.bindings) reach(peer);
        for (const auto& [key, data] : info->second.versions)
            for (const auto& of : releases_of(data))
                if (auto name = release_key(of); taken.insert(name).second)
                    if (const auto it = releases_.find(name); it != releases_.end()) std::ranges::for_each(it->second, reach);
    }
    return found;
}

VersionDB part_of(const VersionDB& db, const std::set<std::string>& targets) {
    return part_of<VersionDB>(db, targets);
}

}  // namespace xlings::xvm
