module libxlings.index;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;

namespace libxlings::index {

bool SyncReport::ok() const {
    return std::ranges::none_of(indexes, [](const Synced& s) { return s.state == "failed"; });
}

Result<std::vector<Package>> find(const Scope& scope, std::string_view keyword, std::string_view category, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string word(keyword), cat(category);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_search(word, s, cat);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the search"));
    return xlings::libapi::records::packages(out.first("packages"));
}

Result<Package> describe(const Scope& scope, const PackageRef& package, std::string_view platform, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const auto target = package.text();
    const std::string plat(platform);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_info(target, s, /*allVersions=*/false, plat);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "describing the package"));
    if (auto found = xlings::libapi::records::package(out.first("package_info"))) return *found;
    return std::unexpected(xlings::libapi::make_problem("libxlings.not_found", "the index does not have that package", {},
                                                       {{"package", target}}));
}

Result<SyncReport> sync(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_update("", /*yes=*/true, s);
    });
    const auto record = out.first("index_synced");
    if (out.exit != 0 && record.empty()) return std::unexpected(xlings::libapi::problem_of(out, "the index sync"));
    return xlings::libapi::records::sync_report(record);
}

Result<std::filesystem::path> stage(const Scope& scope, std::string_view name, const std::filesystem::path& dest, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string index_name(name);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_sync_index(index_name, dest, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "staging the index"));
    return xlings::libapi::records::staged_dir(out.first("index_synced"));
}

}  // namespace libxlings::index
