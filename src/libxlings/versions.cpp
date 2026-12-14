module libxlings.versions;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xvm.commands;

namespace libxlings::versions {

Result<List> list(const Scope& scope, std::string_view program, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string target(program);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xvm::cmd_list_versions(target, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "listing the versions"));
    return xlings::libapi::records::version_list(out.first("installed_versions"), target);
}

Result<Change> activate(const Scope& scope, std::string_view program, std::string_view version,
                        const ActivateOptions& options, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string target(program), wanted(version);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xvm::cmd_use_in_scope(target, wanted, s, /*strict=*/false, options.force);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "activating the version"));
    return xlings::libapi::records::change(out);
}

}  // namespace libxlings::versions
