module libxlings.remove;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;

namespace libxlings::remove {

Result<Plan> plan(const Scope& scope, const Selection& selection, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (selection.package.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", "no package was named to remove"));
    std::optional<xlings::xim::RemovalPlan> planned;
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        auto p = xlings::xim::plan_removal(selection.package, selection.older_than, /*dryRun=*/true, s);
        if (!p) return p.error();
        planned = std::move(*p);
        return 0;
    });
    if (out.exit != 0 || !planned) return std::unexpected(xlings::libapi::problem_of(out, "planning the removal"));

    Plan result;
    result.selection = selection;
    result.package = planned->name;
    result.nothing_installed = planned->nothing_installed;
    result.bytes = planned->bytes;
    result.missing_projects = planned->forgotten;
    for (const auto& g : planned->remove) {
        Going going;
        if (auto ref = parse_package_ref(g.target)) going.package = *ref;
        going.package.version = g.version;
        going.dir = g.dir;
        going.bytes = g.bytes;
        going.files = g.files;
        going.environments = g.where;
        result.removing.push_back(std::move(going));
    }
    for (const auto& [version, why] : planned->keep) result.keeping.push_back({.version = version, .reason = why});
    return result;
}

Result<void> apply(const Scope& scope, const Plan& plan, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    xlings::xim::RemovalPlan internal;
    internal.name = plan.package;
    internal.threshold = plan.selection.older_than;
    internal.bytes = plan.bytes;
    internal.nothing_installed = plan.nothing_installed;
    for (const auto& g : plan.removing)
        internal.remove.push_back({.version = g.package.version, .dir = g.dir, .bytes = g.bytes, .files = g.files,
                                   .target = g.package.text(), .where = g.environments});
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::apply_removal(internal, /*yes=*/true, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the removal"));
    return {};
}

Result<Change> version(const Scope& scope, const PackageRef& package, const VersionOptions& options, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (package.name.empty() || package.version.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", "a removal of one version names the package and the version"));
    const auto target = package.text();
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_remove(target, /*yes=*/true, s, options.force, /*all=*/false, std::nullopt);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the removal"));
    return xlings::libapi::records::change(out);
}

}  // namespace libxlings::remove
