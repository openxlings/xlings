module libxlings.resolve;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;
import xlings.libapi;
import xlings.libapi.records;
import xlings.runtime;
import xlings.core.xim.commands;

namespace libxlings::resolve {

Result<std::vector<Payload>> payloads(const Scope& scope, std::span<const PackageRef> packages, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    std::vector<std::string> targets;
    for (const auto& p : packages) targets.push_back(p.text());
    auto out = xlings::libapi::run(scope.environment, call.observer, [&](xlings::EventStream& s) {
        return xlings::xim::cmd_payload_status(targets, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "resolving the packages"));
    return xlings::libapi::records::payloads(out.first("payload_status"), packages);
}

}  // namespace libxlings::resolve
