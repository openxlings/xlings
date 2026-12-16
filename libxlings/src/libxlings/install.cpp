module libxlings.install;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;

namespace libxlings::install {

namespace {

std::vector<std::string> texts_(std::span<const PackageRef> packages) {
    std::vector<std::string> out;
    for (const auto& p : packages) out.push_back(p.text());
    return out;
}

}  // namespace

Result<Plan> plan(const Scope& scope, std::span<const PackageRef> packages, const Options& options, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (packages.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", "nothing was asked to install"));
    const auto targets = texts_(packages);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_install(targets, /*yes=*/true, /*noDeps=*/false, s, /*forceGlobal=*/false, call.cancel,
                                        /*dryRun=*/true, options.activate, nullptr, options.reconfigure);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "planning the install"));

    Plan result;
    result.requested.assign(packages.begin(), packages.end());
    result.options = options;
    result.steps = xlings::libapi::records::install_steps(out.first("install_plan"));
    return result;
}

Result<Change> apply(const Scope& scope, const Plan& plan, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (plan.requested.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", "the plan asks for nothing"));
    const auto targets = texts_(plan.requested);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_install(targets, /*yes=*/true, /*noDeps=*/false, s, /*forceGlobal=*/false, call.cancel,
                                        /*dryRun=*/false, plan.options.activate, nullptr, plan.options.reconfigure);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the install"));
    return xlings::libapi::records::change(out);
}

}  // namespace libxlings::install
