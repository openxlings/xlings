module libxlings.environment;

import std;
import nlohmann.json;
import libxlings.events;
import libxlings.home;
import xlings.libapi;
import xlings.runtime;
import xlings.core.environment_ops;
import xlings.core.standing;

namespace libxlings::environment {

namespace {
nlohmann::json record_(const xlings::libapi::Outcome& out, std::string_view kind) {
    auto j = nlohmann::json::parse(out.first(kind), nullptr, false);
    return j.is_object() ? j : nlohmann::json::object();
}
}  // namespace

Result<Info> info(const Scope& scope, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::environment_ops::cmd_info(scope.environment, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "describing the environment"));
    const auto r = record_(out, "environment_info");
    Info info{.environment = r.value("environment", std::string{}), .dir = r.value("dir", std::string{}),
              .bin = r.value("bin", std::string{}), .runtime = r.value("runtime", std::string{}),
              .note = r.value("note", std::string{})};
    if (const auto order = r.find("platforms"); order != r.end() && order->is_array())
        for (const auto& one : *order)
            if (one.is_string()) info.platforms.push_back(one.get<std::string>());
    if (r.contains("description")) info.description = r["description"].dump();
    if (r.contains("variables") && r["variables"].is_array())
        for (const auto& row : r["variables"]) {
            if (!row.is_object()) continue;
            Declarer d{.binding = row.value("binding", std::string{})};
            if (row.contains("declarations") && row["declarations"].is_array())
                for (const auto& decl : row["declarations"])
                    if (decl.is_object())
                        d.declarations.push_back({decl.value("var", std::string{}), decl.value("op", std::string{}),
                                                  decl.value("value", std::string{})});
            info.variables.push_back(std::move(d));
        }
    return info;
}

std::vector<std::string> declared_platforms(const Standing& at) {
    return xlings::standing::declared_platforms({.home = at.home, .active = at.active, .project = at.project});
}

Result<std::vector<Runtime>> pin_runtime(const Scope& scope, std::string_view runtime, const Call& call) {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    const std::string value(runtime);
    auto out = xlings::libapi::run(scope, call, [&](xlings::EventStream& s) {
        return xlings::environment_ops::cmd_pin_runtime(value, s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "pinning the runtime"));
    std::vector<Runtime> rows;
    const auto r = record_(out, "runtime_pinned");
    if (r.contains("runtimes") && r["runtimes"].is_array())
        for (const auto& row : r["runtimes"])
            if (row.is_object())
                rows.push_back({row.value("tag", std::string{}), row.value("package", std::string{}),
                                row.value("version", std::string{})});
    return rows;
}

}  // namespace libxlings::environment
