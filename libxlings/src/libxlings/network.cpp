module libxlings.network;

import std;
import nlohmann.json;
import libxlings.events;
import libxlings.home;
import xlings.libapi;
import xlings.runtime;
import xlings.core.xim.trust;
import xlings.core.xim.network;

namespace libxlings::network {

void set_trust_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt) {
    xlings::xim::trust::set_adopter(std::move(adopt));
}

void set_trust_roots(TrustRoots roots) { xlings::xim::trust::set_own({.pem = roots.pem, .date = roots.date}); }

Result<std::vector<Endpoint>> endpoints(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [](xlings::EventStream& s) {
        return xlings::xim::network::cmd_endpoints(s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "listing the network endpoints"));
    std::vector<Endpoint> rows;
    const auto record = nlohmann::json::parse(out.first("network_endpoints"), nullptr, false);
    if (record.is_object() && record.contains("endpoints") && record["endpoints"].is_array())
        for (const auto& row : record["endpoints"])
            if (row.is_object())
                rows.push_back({row.value("resource", std::string{}), row.value("region", std::string{}),
                                row.value("url", std::string{})});
    return rows;
}

Result<Probe> probe(const Scope& scope, std::string_view url, std::chrono::milliseconds socket_timeout,
                    const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string target(url);
    const auto timeout = static_cast<int>(socket_timeout.count());
    // A probe reads nothing of the home: probes run together, as a check of several endpoints asks.
    auto out = xlings::libapi::run_apart(call, [&](xlings::EventStream& s) {
        return xlings::xim::network::cmd_probe(target, timeout, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "the probe"));
    const auto r = nlohmann::json::parse(out.first("network_probe"), nullptr, false);
    if (!r.is_object()) return Probe{};
    return Probe{.host = r.value("host", std::string{}), .status = r.value("status", std::string{}),
                 .http_status = r.value("http_status", 0), .elapsed_seconds = r.value("elapsed_seconds", 0.0),
                 .proxy = r.value("proxy", false), .reachable = r.value("reachable", false)};
}

}  // namespace libxlings::network
