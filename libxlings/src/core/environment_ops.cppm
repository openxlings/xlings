// The environment group (design 2026-12-18 §5.1): what one environment of the home is for the
// programs run in it -- its directories, the runtime it is bound to, the variables its packages
// declare -- and the runtime the home pins. The machine interface's `environment_info` and
// `pin_runtime` and libxlings::environment are these functions, so the records are one.
export module xlings.core.environment_ops;

import std;
import xlings.runtime;
import xlings.core.abi;

export namespace xlings::environment_ops {

// Record `environment_info` of the environment `name` (empty: the one in force): `environment`,
// `dir` (its root, which a build targets as its sysroot), `bin`, `runtime` ("glibc@2.44.3"),
// `variables` (each `binding`, and its `set` / `prepend` declarations), and `description`, the
// environment's whole `subos_info` block; `note` says why an environment does not describe itself. A system's
// `generations`: `current`, `previous` (what it was made from) and `all`, each with its `number`, `base`, `state`
// (prepared, current, earlier), `created`, `reason`, `kept` and `asked_by`.
// An environment the home does not have is not found.
int cmd_info(std::string_view name, EventStream& stream);

// What `runtime` names, checked: a libc family and a version installed in the home ("latest": the
// newest installed). The error says which and how to install it.
struct RuntimePin {
    std::string package;
    std::string version;
};
std::expected<RuntimePin, std::string> check_runtime(std::string_view runtime);

// Pins the home's runtime of a family: `glibc@2.44.3`, or `glibc@latest` for the newest installed.
// The version must be installed; the home's `abi` links follow. The families in force after it.
std::expected<std::vector<abi::Family>, std::string> pin_runtime(std::string_view runtime, std::string_view reason);

// pin_runtime as a capability: record `runtime_pinned`, `runtimes` (each `tag`, `package`,
// `version`).
int cmd_pin_runtime(std::string_view runtime, EventStream& stream);

}  // namespace xlings::environment_ops

module :private;

import nlohmann.json;
import luban.platform;
import luban.subos.home_view;
import luban.subos.service.generation;
import xlings.core.config;
import xlings.core.home_config;

namespace xlings::environment_ops {

int cmd_info(std::string_view name, EventStream& stream) {
    namespace fs = std::filesystem;
    const std::string environment = name.empty() ? Config::paths().activeSubos : std::string(name);
    const auto dir = luban::subos::HomeView{Config::paths().homeDir}.instance(environment);
    std::error_code ec;
    if (environment.empty() || !fs::is_directory(dir, ec)) {
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound,
                               .message = std::format("the home has no environment '{}'", environment),
                               .recoverable = false, .hint = "xlings subos list"});
        return 1;
    }
    nlohmann::json record{{"environment", environment}, {"dir", dir.string()}, {"bin", (dir / "bin").string()},
                          {"platforms", Config::platforms_of(dir)}};
    const auto manifest = dir / ".xlings.json";
    const auto text = luban::platform::read_file(manifest);
    const auto doc = text ? nlohmann::json::parse(*text, nullptr, false) : nlohmann::json();
    const auto block = doc.is_object() && doc.contains("subos_info") && doc["subos_info"].is_object()
                     ? doc["subos_info"] : nlohmann::json();
    if (block.is_object()) {
        record["description"] = block;
        record["runtime"] = block.value("runtime", std::string{});
        auto variables = nlohmann::json::array();
        if (block.contains("envs") && block["envs"].is_object())
            for (const auto& entry : block["envs"].items())
                variables.push_back(nlohmann::json{{"binding", entry.key()}, {"declarations", entry.value()}});
        record["variables"] = std::move(variables);
    } else {
        record["note"] = !text ? std::format("{} cannot be read, so the environment cannot say what it runs", manifest.string())
                               : std::format("{} has no subos_info block; `xlings self doctor --fix` run in this "
                                             "environment describes it", manifest.string());
    }
    // A system's: which is in effect, what it was made from, and every other that is there.
    if (const auto all = luban::subos::service::generations_of(dir); !all.all.empty()) {
        record["generations"] = {{"current", all.current}, {"previous", all.previous}, {"all", nlohmann::json::array()}};
        for (const auto& one : all.all) {
            nlohmann::json row{{"number", one.number}, {"base", one.base}, {"state", luban::subos::service::word(one.state)},
                               {"created", one.created}, {"reason", one.reason}, {"kept", one.kept}};
            if (!one.asked_by.empty()) row["asked_by"] = one.asked_by;
            record["generations"]["all"].push_back(std::move(row));
        }
    }
    stream.emit(DataEvent{"environment_info", record.dump()});
    return 0;
}

std::expected<RuntimePin, std::string> check_runtime(std::string_view runtime) {
    const std::string value(runtime);
    const auto at = value.find('@');
    RuntimePin pin{.package = value.substr(0, at),
                   .version = at == std::string::npos ? std::string("latest") : value.substr(at + 1)};
    // A libc by its name, or a package that provides a family it states.
    const bool libc = abi::is_runtime(pin.package) && !abi::is_cxx_runtime(pin.package);
    const auto chosen = abi::select(Config::paths().homeDir,
                                    pin.version == "latest" ? std::map<std::string, std::string>{}
                                                            : std::map<std::string, std::string>{{pin.package, pin.version}});
    const auto provides = [&](const abi::Family& f) { return f.stated && f.libc.package == pin.package; };
    if (pin.version.empty() || (!libc && std::ranges::none_of(chosen, provides)))
        return std::unexpected(std::format("'{}' is not a runtime: give glibc@VERSION or glibc@latest (musl, and an "
                                           "installed package that states a run-time family, likewise)", value));
    if (pin.version != "latest"
        && std::ranges::none_of(chosen, [&](const abi::Family& f) {
               return f.libc.package == pin.package && f.libc.version == pin.version;
           }))
        return std::unexpected(std::format("{}@{} is not installed in this home; install it first: "
                                           "xlings install xim:{}@{} -y", pin.package, pin.version, pin.package, pin.version));
    return pin;
}

std::expected<std::vector<abi::Family>, std::string> pin_runtime(std::string_view runtime, std::string_view reason) {
    auto pin = check_runtime(runtime);
    if (!pin) return std::unexpected(pin.error());
    const auto& home = Config::paths().homeDir;
    // A build tool states the runtime before each build: one in force is not written again.
    auto committed = update_home_config(home, [&](nlohmann::json& j) {
        auto pins = j.contains("runtime") && j["runtime"].is_object() ? j["runtime"] : nlohmann::json::object();
        if (pin->version == "latest") pins.erase(pin->package);
        else pins[pin->package] = pin->version;
        if (pins == j.value("runtime", nlohmann::json::object())) return false;
        if (pins.empty()) j.erase("runtime");
        else j["runtime"] = std::move(pins);
        return true;
    });
    if (!committed) return std::unexpected(committed.error());
    if (auto switched = abi::refresh(home, reason); !switched) return std::unexpected(switched.error());
    return abi::select(home, abi::pins(home));
}

int cmd_pin_runtime(std::string_view runtime, EventStream& stream) {
    auto families = pin_runtime(runtime, "pin_runtime");
    if (!families) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = families.error(), .recoverable = false});
        return 1;
    }
    auto rows = nlohmann::json::array();
    for (const auto& f : *families)
        rows.push_back({{"tag", f.tag}, {"package", f.libc.package}, {"version", f.libc.version}});
    stream.emit(DataEvent{"runtime_pinned", nlohmann::json{{"runtimes", std::move(rows)}}.dump()});
    return 0;
}

}  // namespace xlings::environment_ops
