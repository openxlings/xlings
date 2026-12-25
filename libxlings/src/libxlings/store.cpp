module libxlings.store;

import std;
import nlohmann.json;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.runtime;
import xlings.core.config;
import xlings.core.xim.bundle;
import xlings.core.xim.store_ops;
import xlings.core.system;

namespace libxlings::store {

namespace {

nlohmann::json record_(const xlings::libapi::Outcome& out, std::string_view kind) {
    auto j = nlohmann::json::parse(out.first(kind), nullptr, false);
    return j.is_object() ? j : nlohmann::json::object();
}

std::vector<Upstream> upstreams_of_(const nlohmann::json& rows) {
    std::vector<Upstream> out;
    if (!rows.is_array()) return out;
    for (const auto& row : rows) {
        if (!row.is_object()) continue;
        Upstream u{.home = row.value("home", std::string{}), .store = row.value("store", std::string{})};
        if (row.contains("namespaces") && row["namespaces"].is_array())
            for (const auto& ns : row["namespaces"])
                if (ns.is_string()) u.namespaces.push_back(ns.get<std::string>());
        out.push_back(std::move(u));
    }
    return out;
}

}  // namespace

Result<Collection> collect(const Scope& scope, bool dry_run, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::store_ops::cmd_collect(dry_run, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the collection"));
    const auto r = record_(out, "store_collected");
    Collection c{.dry_run = r.value("dry_run", dry_run), .bytes = r.value("bytes", std::uintmax_t{0})};
    if (r.contains("removed") && r["removed"].is_array())
        for (const auto& row : r["removed"])
            if (row.is_object())
                c.removed.push_back({row.value("name", std::string{}), row.value("version", std::string{}),
                                     row.value("path", std::string{}), row.value("bytes", std::uintmax_t{0})});
    return c;
}

Result<std::vector<Upstream>> upstreams(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [](xlings::EventStream& s) {
        return xlings::xim::store_ops::cmd_upstreams(s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "reading the upstreams"));
    return upstreams_of_(record_(out, "store_upstreams").value("upstreams", nlohmann::json::array()));
}

Result<bool> set_upstreams(const Scope& scope, std::span<const Upstream> upstreams, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    std::vector<xlings::Upstream> list;
    for (const auto& u : upstreams) list.push_back({u.home, u.store, u.namespaces});
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::store_ops::cmd_set_upstreams(list, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "setting the upstreams"));
    return record_(out, "store_upstreams").value("changed", false);
}

Result<std::vector<Duplicate>> duplicates(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [](xlings::EventStream& s) {
        return xlings::xim::store_ops::cmd_duplicates(s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "finding the duplicates"));
    std::vector<Duplicate> rows;
    const auto r = record_(out, "store_duplicates");
    if (r.contains("duplicates") && r["duplicates"].is_array())
        for (const auto& row : r["duplicates"])
            if (row.is_object())
                rows.push_back({row.value("local", std::string{}), row.value("upstream", std::string{})});
    return rows;
}

Result<void> link_to_upstream(const Scope& scope, const Duplicate& duplicate, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::store_ops::cmd_link_to_upstream(duplicate.local, duplicate.upstream, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "linking the copy to its upstream"));
    return {};
}

Result<Bundle> download(const Scope& scope, std::span<const PackageRef> packages, const std::filesystem::path& dir,
                        const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (packages.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", "nothing was asked to download"));
    std::vector<std::string> targets;
    for (const auto& p : packages) targets.push_back(p.text());
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_download(targets, dir, /*withIndex=*/true, /*host=*/{}, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the download"));
    const auto r = record_(out, "bundle_written");
    return Bundle{.dir = r.value("dir", dir.string()), .archives = r.value("archives", std::size_t{0}),
                  .bytes = r.value("bytes", std::uintmax_t{0}), .index_snapshots = r.value("index_snapshots", std::size_t{0})};
}

Result<std::vector<Files>> fetch(const Scope& scope, const System& system, std::span<const PackageRef> packages,
                                 const std::filesystem::path& into, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const auto asked = xlings::parse_system(system.os + "-" + system.arch);
    if (!asked) return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", asked.error()));
    if (packages.empty() || into.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input",
                                                            "a fetch needs packages and a directory"));
    std::vector<std::string> targets;
    for (const auto& p : packages) targets.push_back(p.text());
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_fetch(targets, *asked, into, s, call.cancel);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the fetch"));
    std::vector<Files> files;
    const auto rows = nlohmann::json::parse(out.first("fetched"), nullptr, false);
    if (rows.is_array())
        for (const auto& row : rows)
            files.push_back({.package = {.ns = row.value("namespace", std::string{}),
                                         .name = row.value("name", std::string{}),
                                         .version = row.value("version", std::string{})},
                             .dir = row.value("dir", std::string{})});
    return files;
}

}  // namespace libxlings::store
