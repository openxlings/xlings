module libxlings.install;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;
import xlings.core.xim.bundle;
import xlings.core.xim.installer;

namespace libxlings::install {

namespace {

std::vector<std::string> texts_(std::span<const PackageRef> packages) {
    std::vector<std::string> out;
    for (const auto& p : packages) out.push_back(p.text());
    return out;
}

// `body` with the bundle the options give, if any; a bundle that cannot be used is the error.
int with_bundle_(xlings::EventStream& s, const std::filesystem::path& bundle, const std::function<int()>& body) {
    if (bundle.empty()) return body();
    auto rc = xlings::xim::with_bundle(bundle, body);
    if (rc) return *rc;
    s.emit(xlings::ErrorEvent{.code = xlings::ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false,
                              .hint = "a directory written by libxlings::store::download"});
    return 2;
}

}  // namespace

Result<Plan> plan(const Scope& scope, std::span<const PackageRef> packages, const Options& options, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (packages.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input", "nothing was asked to install"));
    const auto targets = texts_(packages);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return with_bundle_(s, options.bundle, [&] {
            return xlings::xim::cmd_install(targets, /*yes=*/true, /*noDeps=*/false, s, /*forceGlobal=*/false, call.cancel,
                                            /*dryRun=*/true, options.activate, nullptr, options.reconfigure);
        });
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
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return with_bundle_(s, plan.options.bundle, [&] {
            const auto run = [&] {
                return xlings::xim::cmd_install(targets, /*yes=*/true, /*noDeps=*/false, s, /*forceGlobal=*/false,
                                                call.cancel, /*dryRun=*/false, plan.options.activate, nullptr,
                                                plan.options.reconfigure);
            };
            return plan.options.keep_selection ? xlings::xim::keeping_selection(run) : run();
        });
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the install"));
    return xlings::libapi::records::change(out);
}

Result<Change> declared(const Scope& scope, const Options& options, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    if (scope.project.empty())
        return std::unexpected(xlings::libapi::make_problem("libxlings.invalid_input",
                                                            "the scope is no project's: Home::project gives one"));
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return with_bundle_(s, options.bundle, [&] {
            return xlings::xim::cmd_install_declared(s, call.cancel, options.reconfigure);
        });
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the install of the declaration"));
    return xlings::libapi::records::change(out);
}

}  // namespace libxlings::install
