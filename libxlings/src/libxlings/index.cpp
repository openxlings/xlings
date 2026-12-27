module libxlings.index;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;
import xlings.core.xim.index_state;
import xlings.core.xim.repo_ops;
import nlohmann.json;

namespace libxlings::index {

bool SyncReport::ok() const {
    return std::ranges::none_of(indexes, [](const Synced& s) { return s.state == "failed"; });
}

Result<std::vector<Package>> find(const Scope& scope, std::string_view keyword, std::string_view category, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string word(keyword), cat(category);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_search(word, s, cat);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the search"));
    return xlings::libapi::records::packages(out.first("packages"));
}

Result<Package> describe(const Scope& scope, const PackageRef& package, std::string_view platform, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const auto target = package.text();
    const std::string plat(platform);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_info(target, s, /*allVersions=*/false, plat);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "describing the package"));
    if (auto found = xlings::libapi::records::package(out.first("package_info"))) return *found;
    return std::unexpected(xlings::libapi::make_problem("libxlings.not_found", "the index does not have that package", {},
                                                       {{"package", target}}));
}

Result<SyncReport> sync(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_update("", /*yes=*/true, s);
    });
    const auto record = out.first("index_synced");
    if (out.exit != 0 && record.empty()) return std::unexpected(xlings::libapi::problem_of(out, "the index sync"));
    auto report = xlings::libapi::records::sync_report(record);
    report.complete = out.exit == 0;
    return report;
}

Result<std::filesystem::path> stage(const Scope& scope, std::string_view name, const std::filesystem::path& dest, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string index_name(name);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_sync_index(index_name, dest, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "staging the index"));
    return xlings::libapi::records::staged_dir(out.first("index_synced"));
}

namespace {
nlohmann::json record_(const xlings::libapi::Outcome& out, std::string_view kind) {
    auto j = nlohmann::json::parse(out.first(kind), nullptr, false);
    return j.is_object() ? j : nlohmann::json::object();
}
}  // namespace

Result<Adopted> adopt(const Scope& scope, std::string_view name, const std::filesystem::path& snapshot, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string index_name(name);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::index_state::cmd_adopt(index_name, snapshot, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "taking the snapshot"));
    const auto r = record_(out, "index_adopted");
    const bool placed = r.value("state", std::string{}) == "placed";
    // The catalog lives as long as the process: a program that links the library reads the placed
    // copy in its next operation only once it is built again (a command of the binary starts with
    // none). Measured: an offline install after adopting into a fresh home found no index.
    if (placed)
        (void)xlings::libapi::run(scope, call, [](xlings::EventStream&) {
            return xlings::xim::get_catalog(xlings::xim::CatalogAccess::CallerBuilds).rebuild(/*forceRebuild=*/true) ? 0 : 1;
        });
    return Adopted{.name = r.value("name", std::string{}), .dir = r.value("dir", std::string{}),
                   .placed = placed, .reason = r.value("reason", std::string{})};
}

Result<std::string> mirror(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [](xlings::EventStream& s) {
        return xlings::xim::index_state::cmd_mirror(s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "reading the mirror"));
    return record_(out, "index_mirror").value("mirror", std::string{});
}

Result<bool> set_mirror(const Scope& scope, std::string_view mirror, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string value(mirror);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::index_state::cmd_set_mirror(value, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "setting the mirror"));
    return record_(out, "index_mirror").value("changed", false);
}

Result<Status> status(const Scope& scope, std::chrono::seconds ttl, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::index_state::cmd_status(ttl, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "reading the indexes"));
    const auto r = record_(out, "index_status");
    Status status;
    if (r.contains("indexes") && r["indexes"].is_array())
        for (const auto& row : r["indexes"])
            if (row.is_object())
                status.indexes.push_back({row.value("name", std::string{}), row.value("dir", std::string{}),
                                          row.value("present", false), row.value("revision", std::string{})});
    if (r.contains("checked_seconds_ago") && r["checked_seconds_ago"].is_number_integer())
        status.checked_seconds_ago = r["checked_seconds_ago"].get<std::int64_t>();
    status.fresh = r.value("fresh", false);
    return status;
}

Result<std::vector<Repo>> repos(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [](xlings::EventStream& s) {
        return xlings::xim::repo_ops::cmd_list(s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "listing the indexes"));
    std::vector<Repo> rows;
    const auto r = record_(out, "repo_list");
    if (r.contains("repos") && r["repos"].is_array())
        for (const auto& row : r["repos"]) {
            if (!row.is_object()) continue;
            Repo repo{.name = row.value("name", std::string{}), .url = row.value("url", std::string{}),
                      .scope = row.value("scope", std::string{})};
            if (row.contains("artifact_bases") && row["artifact_bases"].is_array())
                for (const auto& base : row["artifact_bases"])
                    if (base.is_object())
                        repo.artifact.emplace_back(base.value("region", std::string{}), base.value("url", std::string{}));
            rows.push_back(std::move(repo));
        }
    return rows;
}

Result<bool> add_repo(const Scope& scope, std::string_view name, std::string_view url, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string n(name), u(url);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::repo_ops::cmd_add(n, u, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "adding the index"));
    return record_(out, "repo_added").value("updated", false);
}

Result<void> remove_repo(const Scope& scope, std::string_view name, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string n(name);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::xim::repo_ops::cmd_remove(n, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "removing the index"));
    return {};
}

}  // namespace libxlings::index
