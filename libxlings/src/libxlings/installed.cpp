module libxlings.installed;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;

namespace libxlings::installed {

Result<Listing> list(const Scope& scope, std::string_view filter, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string word(filter);
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_list(word, s, /*all=*/false);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "listing the packages"));
    return xlings::libapi::records::installed_listing(out.first("installed_packages"));
}

}  // namespace libxlings::installed
