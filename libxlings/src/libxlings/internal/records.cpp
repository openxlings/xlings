module xlings.libapi.records;

import std;
import nlohmann.json;
import libxlings.home;
import libxlings.package;
import libxlings.index;
import libxlings.resolve;
import libxlings.install;
import libxlings.versions;
import libxlings.installed;
import xlings.libapi;

namespace xlings::libapi::records {

namespace {

using nlohmann::json;
using namespace libxlings;

json parse_(std::string_view text) {
    auto j = json::parse(text, nullptr, false);
    return j.is_discarded() ? json() : j;
}

std::string str_(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

// A number or a flag that is absent or null reads as `fallback`: a record from an older or newer
// xlings is read for what it has, never thrown at.
std::int64_t int_(const json& j, const char* key, std::int64_t fallback = 0) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number_integer() ? it->get<std::int64_t>() : fallback;
}

bool bool_(const json& j, const char* key, bool fallback = false) {
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

std::vector<std::string> strings_(const json& j, const char* key) {
    std::vector<std::string> out;
    if (const auto it = j.find(key); it != j.end() && it->is_array())
        for (const auto& v : *it)
            if (v.is_string()) out.push_back(v.get<std::string>());
    return out;
}

index::Package package_(const json& j) {
    index::Package p;
    p.ref = {.ns = str_(j, "namespace"), .name = str_(j, "name"), .version = str_(j, "version"), .platform = str_(j, "platform")};
    p.index = str_(j, "index");
    p.description = str_(j, "description");
    p.status = str_(j, "status");
    p.categories = strings_(j, "categories");
    p.keywords = strings_(j, "keywords");
    p.archs = strings_(j, "archs");
    p.versions = strings_(j, "versions");
    return p;
}

}  // namespace

Change change(const Outcome& outcome) {
    Change result;
    const auto data = parse_(outcome.first("scope_change"));
    if (!data.is_object()) {
        result.satisfied = outcome.exit == 0;
        return result;
    }
    result.satisfied = bool_(data, "satisfied", outcome.exit == 0);
    if (const auto it = data.find("targets"); it != data.end() && it->is_array())
        for (const auto& t : *it) {
            Change::Target target;
            const auto text = str_(t, "package");
            if (auto ref = parse_package_ref(text)) target.package = *ref;
            else target.package.name = text;
            target.package.version = str_(t, "version");
            if (const auto s = str_(t, "store"); !s.empty()) target.in_store = s == "present";
            if (const auto r = str_(t, "registered"); !r.empty()) target.registered = r == "yes";
            result.targets.push_back(std::move(target));
        }
    return result;
}

std::vector<index::Package> packages(std::string_view text) {
    std::vector<index::Package> out;
    if (const auto data = parse_(text); data.is_array())
        for (const auto& row : data) out.push_back(package_(row));
    return out;
}

std::optional<index::Package> package(std::string_view text) {
    const auto data = parse_(text);
    if (!data.is_object() || data.empty()) return std::nullopt;
    return package_(data);
}

index::SyncReport sync_report(std::string_view text) {
    index::SyncReport report;
    const auto data = parse_(text);
    if (!data.is_object()) return report;
    report.fresh = bool_(data, "fresh");
    report.checked_seconds_ago = int_(data, "checked_seconds_ago");
    if (const auto it = data.find("repos"); it != data.end() && it->is_array())
        for (const auto& r : *it)
            report.indexes.push_back({.name = str_(r, "name"), .state = str_(r, "state"), .from = str_(r, "from"),
                                      .to = str_(r, "to"), .bytes = static_cast<std::uint64_t>(int_(r, "bytes")),
                                      .reason = str_(r, "reason")});
    return report;
}

std::filesystem::path staged_dir(std::string_view text) { return str_(parse_(text), "dir"); }

std::vector<resolve::Payload> payloads(std::string_view text, std::span<const PackageRef> asked) {
    std::vector<resolve::Payload> out;
    const auto data = parse_(text);
    if (!data.is_object()) return out;
    const auto targets = data.find("targets");
    if (targets == data.end() || !targets->is_array()) return out;
    for (std::size_t i = 0; i < targets->size(); ++i) {
        const auto& t = (*targets)[i];
        resolve::Payload p;
        if (i < asked.size()) p.request = asked[i];
        if (const auto err = str_(t, "error"); !err.empty()) {
            p.unresolved = err;
            out.push_back(std::move(p));
            continue;
        }
        p.package = PackageRef{.ns = str_(t, "namespace"), .name = str_(t, "name"), .version = str_(t, "version"), .platform = str_(t, "platform")};
        p.dir = str_(t, "payload_dir");
        const auto origin = str_(t, "origin");
        p.origin = origin == "local" ? resolve::Origin::local : origin == "upstream" ? resolve::Origin::upstream : resolve::Origin::absent;
        p.revision = static_cast<int>(int_(t, "revision"));
        p.installed_revision = static_cast<int>(int_(t, "installed_revision"));
        p.complete = bool_(t, "complete");
        p.usable = bool_(t, "usable", p.complete);
        p.current = bool_(t, "current", p.complete);
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<install::Step> install_steps(std::string_view text) {
    std::vector<install::Step> out;
    const auto data = parse_(text);
    if (!data.is_object()) return out;
    const auto rows = data.find("packages");
    if (rows == data.end() || !rows->is_array()) return out;
    for (const auto& row : *rows) {
        if (!row.is_array() || row.empty() || !row[0].is_string()) continue;
        install::Step step;
        const auto text = row[0].get<std::string>();
        if (auto ref = parse_package_ref(text)) step.package = *ref;
        else step.package.name = text;
        if (row.size() > 1 && row[1].is_string()) step.note = row[1].get<std::string>();
        if (row.size() > 2 && row[2].is_number_integer()) step.revision = row[2].get<int>();
        out.push_back(std::move(step));
    }
    return out;
}

versions::List version_list(std::string_view text, std::string_view program) {
    versions::List list;
    list.program = std::string(program);
    const auto data = parse_(text);
    if (!data.is_object()) return list;
    list.environment = str_(data, "subos");
    if (const auto it = data.find("versions"); it != data.end() && it->is_array())
        for (const auto& v : *it) {
            // The version database keys a version of a namespaced package as `ns:version`.
            auto version = str_(v, "version");
            std::string ns;
            if (const auto colon = version.find(':'); colon != std::string::npos) {
                ns = version.substr(0, colon);
                version.erase(0, colon + 1);
            }
            list.versions.push_back({.ns = std::move(ns), .version = std::move(version), .active = bool_(v, "active"),
                                     .path = str_(v, "path"), .from_system = bool_(v, "system"), .platform = str_(v, "platform")});
        }
    return list;
}

installed::Listing installed_listing(std::string_view text) {
    installed::Listing listing;
    const auto data = parse_(text);
    if (!data.is_object()) return listing;
    if (const auto it = data.find("scope"); it != data.end() && it->is_object()) listing.environment = str_(*it, "name");
    if (const auto it = data.find("packages"); it != data.end() && it->is_array())
        for (const auto& row : *it) {
            installed::Package p;
            p.ref = {.ns = str_(row, "namespace"), .name = str_(row, "name"), .version = str_(row, "version"), .platform = str_(row, "platform")};
            p.programs = strings_(row, "programs");
            const auto held = strings_(row, "subos");
            p.environment = held.empty() || std::ranges::contains(held, listing.environment) ? listing.environment : held.front();
            p.active = bool_(row, "active");
            p.degraded = !str_(row, "degraded").empty();   // the record says why
            p.dir = str_(row, "payload_dir");
            if (const auto start = row.find("start"); start != row.end() && start->is_object())
                for (auto it = start->begin(); it != start->end(); ++it) p.start.emplace(it.key(), strings_(*start, it.key().c_str()));
            p.from_system = bool_(row, "system");
            listing.packages.push_back(std::move(p));
        }
    return listing;
}

}  // namespace xlings::libapi::records
