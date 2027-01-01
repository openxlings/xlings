module xlings.capabilities;

import std;
import xlings.core.view.envs;
import xlings.core.view.transaction;
import luban.platform;
import luban.platform.stream;
import xlings.runtime.event;
import xlings.runtime.event_stream;
import xlings.runtime.capability;
import nlohmann.json;
import xlings.core.xim.commands;
import xlings.core.xim.index_cmd;
import xlings.core.xim.network;
import xlings.core.xim.index_state;
import xlings.core.xim.store_ops;
import xlings.core.xim.bundle;
import xlings.core.environment_ops;
import xlings.core.xself.home_create;
import xlings.core.xim.repo_ops;
import xlings.core.status_ops;
import xlings.core.xvm.commands;
import xlings.core.config;
import xlings.core.home.domain_producer;
import xlings.core.subos;
import xlings.core.subos.sandbox;
import xlings.core.xself;
import luban.platform;
import luban.runtime.cancellation;
import xlings.core.utf8;
import luban.journal;
import luban.subos.home_view;
import xlings.core.subos.ports;

namespace xlings::capabilities {

Result exit_result(int code) {
    return nlohmann::json({{"exitCode", code}}).dump();
}

capability::Registry build_registry() {
    capability::Registry reg;
    // xlings core capabilities
    reg.register_capability(std::make_unique<SearchPackages>());
    reg.register_capability(std::make_unique<InstallPackages>());
    reg.register_capability(std::make_unique<InstallDeclared>());
    reg.register_capability(std::make_unique<PlanInstall>());
    reg.register_capability(std::make_unique<RemovePackage>());
    reg.register_capability(std::make_unique<UpdatePackages>());
    reg.register_capability(std::make_unique<ListPackages>());
    reg.register_capability(std::make_unique<PackageInfo>());
    reg.register_capability(std::make_unique<ListVersions>());
    reg.register_capability(std::make_unique<PayloadStatus>());
    reg.register_capability(std::make_unique<SyncIndex>());
    reg.register_capability(std::make_unique<NetworkEndpoints>());
    reg.register_capability(std::make_unique<ProbeUrl>());
    reg.register_capability(std::make_unique<AdoptIndex>());
    reg.register_capability(std::make_unique<IndexMirror>());
    reg.register_capability(std::make_unique<SetIndexMirror>());
    reg.register_capability(std::make_unique<IndexStatus>());
    reg.register_capability(std::make_unique<InitHome>());
    reg.register_capability(std::make_unique<EnvironmentInfo>());
    reg.register_capability(std::make_unique<PinRuntime>());
    reg.register_capability(std::make_unique<DownloadPackages>());
    reg.register_capability(std::make_unique<CollectStore>());
    reg.register_capability(std::make_unique<StoreUpstreams>());
    reg.register_capability(std::make_unique<SetStoreUpstreams>());
    reg.register_capability(std::make_unique<StoreDuplicates>());
    reg.register_capability(std::make_unique<LinkToUpstream>());
    reg.register_capability(std::make_unique<UseVersion>());
    reg.register_capability(std::make_unique<ScopeRestore>());
    reg.register_capability(std::make_unique<DomainPrepare>());
    reg.register_capability(std::make_unique<PrepareGeneration>());
    reg.register_capability(std::make_unique<TakeGeneration>());
    reg.register_capability(std::make_unique<DropGeneration>());
    reg.register_capability(std::make_unique<KeepGeneration>());
    reg.register_capability(std::make_unique<SystemStatus>());
    reg.register_capability(std::make_unique<ListIndexVersions>());
    // sub-OS + env (added 2026-04-26 per interface-api-v1-eval)
    reg.register_capability(std::make_unique<ListSubos>());
    reg.register_capability(std::make_unique<ListSubosShims>());
    reg.register_capability(std::make_unique<CreateSubos>());
    reg.register_capability(std::make_unique<SubosCommand>());
    reg.register_capability(std::make_unique<SwitchSubos>());
    reg.register_capability(std::make_unique<RemoveSubos>());
    reg.register_capability(std::make_unique<SubosExec>());
    reg.register_capability(std::make_unique<SubosStart>());
    reg.register_capability(std::make_unique<SubosStop>());
    reg.register_capability(std::make_unique<SubosEvents>());
    reg.register_capability(std::make_unique<SubosEnv>());
    reg.register_capability(std::make_unique<ScopeEnvs>());
    reg.register_capability(std::make_unique<Env>());
    // Index repo management (added 2026-04-26 per interface-api-v1-eval P1)
    reg.register_capability(std::make_unique<ListRepos>());
    reg.register_capability(std::make_unique<AddRepo>());
    reg.register_capability(std::make_unique<RemoveRepo>());
    // The CLI-only verbs of 2026.9.12.1 (#593, design 2026-11-27 X10)
    reg.register_capability(std::make_unique<LocalRecipes>());
    reg.register_capability(std::make_unique<SelfDoctor>());
    return reg;
}

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::capabilities {

auto SearchPackages::spec() const -> CapabilitySpec {
    return {
        .name = "search_packages",
        .description = "Search available packages by keyword (fuzzy match). Use plain name without version or namespace (e.g. gc matches gcc, musl-gcc)",
        .inputSchema = R"JSON({"type":"object","properties":{"keyword":{"type":"string","description":"Keyword for fuzzy matching package names, e.g. gc, nod, rust"},"category":{"type":"string","description":"Only packages whose recipe lists this category, e.g. luban-desktop (the keyword may then be empty)"}}})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"packages"},
    };
}

auto SearchPackages::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    auto keyword = json.value("keyword", "");
    return exit_result(xim::cmd_search(keyword, stream, json.value("category", "")));
}

namespace {

// `noDeps` was published in the install_packages / plan_install schemas as
// "Skip dependency installation" and was never read by anything: a caller that
// set it got every dependency installed while believing it had skipped them.
// It is not implemented now either -- a package whose declared dependencies
// are missing is one that does not run -- so asking for it is refused out
// loud, and the field is gone from the schemas. `false` is what always
// happened, so it stays accepted.
bool refuse_no_deps_(const nlohmann::json& json, EventStream& stream) {
    if (!json.is_object() || !json.contains("noDeps")) return false;
    const auto& v = json["noDeps"];
    if (v.is_boolean() && !v.get<bool>()) return false;
    stream.emit(ErrorEvent{
        .code = ErrorCode::InvalidInput,
        .message = "noDeps is not supported: a package's declared dependencies "
                   "are always installed with it, because it does not work "
                   "without them. Nothing was installed.",
        .recoverable = true,
        .hint = "drop \"noDeps\" from the request",
    });
    return true;
}

// `"yes": true` and nothing else. A string "true" or a 1 is not the user
// saying yes to deleting their data; it is a malformed request, read as no.
bool explicit_yes_(const nlohmann::json& json) {
    return json.is_object() && json.contains("yes") && json["yes"].is_boolean()
        && json["yes"].get<bool>();
}

}  // namespace

namespace {
// `platform` of a request, put to its targets as `--platform` is.
bool of_platform_(const nlohmann::json& json, std::span<std::string> targets, bool starts, EventStream& stream) {
    const auto taken = xim::take_platform(targets, json.value("platform", std::string{}), starts);
    if (!taken) stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = taken.error(), .recoverable = false});
    return taken.has_value();
}
}  // namespace

auto InstallPackages::spec() const -> CapabilitySpec {
    return {
        .name = "install_packages",
        .description = "Install one or more packages",
        .inputSchema = R"({"type":"object","properties":{"platform":{"type":"string","description":"The platform the packages are taken from: host, openkal, linux, macosx or windows"},"targets":{"type":"array","items":{"type":"string"},"description":"Format: name, name@version, or namespace:name@version"},"yes":{"type":"boolean","description":"Auto-confirm without prompting"},"global":{"type":"boolean","description":"Install to global scope"},"useAfterInstall":{"type":"boolean","description":"Activate the installed version even if another version is currently active"},"keepSelection":{"type":"boolean","description":"Select no version in the scope, not even the first of a program: the payload is used by its path"},"reconfig":{"type":"boolean","description":"Run the configuration step again, even for packages already configured in this scope"},"subos":{"type":"string","description":"Install into this subos; a Luban system installs where it lives"}},"required":["targets"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto InstallPackages::execute(Params params, EventStream& stream) -> Result {
    return execute(std::move(params), stream, nullptr);
}

auto InstallPackages::execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    std::vector<std::string> targets;
    if (json.contains("targets") && json["targets"].is_array()) {
        for (auto& t : json["targets"]) targets.push_back(t.get<std::string>());
    }
    if (!of_platform_(json, targets, true, stream)) return exit_result(2);
    if (refuse_no_deps_(json, stream)) return exit_result(2);
    bool yes = json.value("yes", false);
    bool global = json.value("global", false);
    bool useAfter = json.value("useAfterInstall", false);
    bool reconfig = json.value("reconfig", false);
    // `"subos"` (1.17, design 2026-10-21 §7.2): into that subos -- a Luban
    // system in a prefix domain installs where it lives, its events relayed
    // as they come, cancelled with this call.
    if (const auto name = json.value("subos", std::string{}); !name.empty()) {
        if (!std::filesystem::is_directory(Config::subos_dir(name))) {
            subos::say_absent(name, stream);
            return exit_result(1);
        }
        auto scope = home::domain_producer::read_scope(Config::paths().homeDir, name);
        if (!scope) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = scope.error(), .recoverable = false});
            return exit_result(1);
        }
        if (*scope) {
            auto rc = subos::relay_capability_((**scope).domain, "install_packages", json, std::nullopt, stream);
            if (!rc) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false});
                return exit_result(1);
            }
            return exit_result(*rc);
        }
        luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", name);
        (void)Config::set_active_subos_override(name);
    }
    // `"keepSelection"` (1.23): the payload and its record, no version selected (a consumer that uses
    // payloads by path, libxlings::install::Options::keep_selection).
    const bool keepSelection = json.value("keepSelection", false);
    const auto install = [&] {
        const auto run = [&] {
            return xim::cmd_install(targets, yes, /*noDeps=*/false, stream, global, cancel, /*dryRun=*/false, useAfter,
                                    /*allInStore=*/nullptr, reconfig);
        };
        return keepSelection ? xim::keeping_selection(run) : run();
    };
    // `"bundle"` (1.22): a directory `download_packages` wrote, for this call only
    // (libxlings::install::Options::bundle).
    if (const auto bundle = json.value("bundle", std::string{}); !bundle.empty()) {
        auto rc = xim::with_bundle(bundle, install);
        if (!rc) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false,
                                   .hint = "a directory written by download_packages"});
            return exit_result(2);
        }
        return exit_result(*rc);
    }
    return exit_result(install());
}

auto InstallDeclared::spec() const -> CapabilitySpec {
    return {
        .name = "install_declared",
        .description = "Make the project's SubOS what its xlings.toml (and what it is built on) declares, with the versions their locks keep; writes neither the declaration nor the lock",
        .inputSchema = R"({"type":"object","properties":{"reconfig":{"type":"boolean","description":"Run the configuration step again"},"bundle":{"type":"string","description":"A directory download_packages wrote, taken first for this call"}}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto InstallDeclared::execute(Params params, EventStream& stream) -> Result {
    return execute(std::move(params), stream, nullptr);
}

auto InstallDeclared::execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result {
    const auto json = nlohmann::json::parse(params, nullptr, false);
    const bool reconfig = json.is_object() && json.value("reconfig", false);
    const auto install = [&] { return xim::cmd_install_declared(stream, cancel, reconfig); };
    if (const auto bundle = json.is_object() ? json.value("bundle", std::string{}) : std::string{}; !bundle.empty()) {
        auto rc = xim::with_bundle(bundle, install);
        if (!rc) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false,
                                   .hint = "a directory written by download_packages"});
            return exit_result(2);
        }
        return exit_result(*rc);
    }
    return exit_result(install());
}

auto DownloadPackages::spec() const -> CapabilitySpec {
    return {.name = "download_packages",
            .description = "Write every archive the packages' closures download on this machine, the index snapshots that resolved them and the manifest into a directory, for an install where there is no network",
            .inputSchema = R"JSON({"type":"object","properties":{"platform":{"type":"string","description":"The platform the packages are taken from: host, openkal, linux, macosx or windows"},"targets":{"type":"array","items":{"type":"string"}},"to":{"type":"string"}},"required":["targets","to"]})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"bundle_written"}};
}

auto DownloadPackages::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("targets") || !args["targets"].is_array() || !args.contains("to")
        || !args["to"].is_string())
        return exit_result(2);
    std::vector<std::string> targets;
    for (const auto& target : args["targets"])
        if (target.is_string()) targets.push_back(target.get<std::string>());
    if (!of_platform_(args, targets, false, stream)) return exit_result(2);
    return exit_result(xim::cmd_download(targets, args["to"].get<std::string>(), /*withIndex=*/true, {}, stream));
}

auto PlanInstall::spec() const -> CapabilitySpec {
    return {
        .name = "plan_install",
        .description = "Resolve targets and report what install_packages WOULD do (no download, no install)",
        .inputSchema = R"({"type":"object","properties":{"platform":{"type":"string","description":"The platform the packages are taken from: host, openkal, linux, macosx or windows"},"targets":{"type":"array","items":{"type":"string"}},"global":{"type":"boolean"}},"required":["targets"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"install_plan"},
    };
}

auto PlanInstall::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    std::vector<std::string> targets;
    if (json.contains("targets") && json["targets"].is_array()) {
        for (auto& t : json["targets"]) targets.push_back(t.get<std::string>());
    }
    if (refuse_no_deps_(json, stream) || !of_platform_(json, targets, true, stream)) return exit_result(2);
    bool global = json.value("global", false);
    return exit_result(xim::cmd_install(targets, /*yes=*/true, /*noDeps=*/false, stream,
                                         global, /*cancel=*/nullptr, /*dryRun=*/true));
}

auto RemovePackage::spec() const -> CapabilitySpec {
    return {
        .name = "remove_package",
        .description = "Remove one package or one specific version; with unused, every version nothing uses; with older_than, those older than it",
        .inputSchema = R"JSON({"type":"object","properties":{"platform":{"type":"string","description":"The platform whose release is removed: host, openkal, linux, macosx or windows"},"target":{"type":"string","description":"Format: name, name@version, or namespace:name@version"},"yes":{"type":"boolean","description":"Auto-confirm without prompting"},"force":{"type":"boolean","description":"Remove even if packages depend on it, the recipe is gone, or its uninstall hook fails"},"all":{"type":"boolean","description":"Every installed version, not just the active one"},"subos":{"type":"string","description":"This subos only, instead of the current one; \"*\": every subos that has it"},"older_than":{"type":"string","description":"Remove every installed version of target older than this one that nothing uses (target is a name)"},"unused":{"type":"boolean","description":"Remove every installed version of target that nothing uses: not active in any subos or project, not linked by a dependent (target is a name)"},"dry_run":{"type":"boolean","description":"With older_than or unused: report the remove_plan only"}},"required":["target"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto RemovePackage::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    bool yes = json.value("yes", false);
    bool force = json.value("force", false);
    if (auto bound = json.value("older_than", std::string{}); !bound.empty() || json.value("unused", false)) {
        return exit_result(xim::cmd_remove_unused(
            json.value("target", ""), bound, yes, json.value("dry_run", false), stream));
    }
    // `all`, `subos` (#593): what `remove --all`, `--subos <name>` and
    // `--all-subos` say; a named subos in a prefix domain removes there,
    // its events relayed (as install_packages does).
    const bool all = json.value("all", false);
    std::optional<std::string> subosScope;
    if (const auto name = json.value("subos", std::string{}); name == "*") {
        subosScope = "*";
    } else if (!name.empty()) {
        if (!std::filesystem::is_directory(Config::subos_dir(name))) {
            subos::say_absent(name, stream);
            return exit_result(1);
        }
        auto scope = home::domain_producer::read_scope(Config::paths().homeDir, name);
        if (!scope) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = scope.error(), .recoverable = false});
            return exit_result(1);
        }
        if (*scope) {
            auto rc = subos::relay_capability_((**scope).domain, "remove_package", json, std::nullopt, stream);
            if (!rc) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false});
                return exit_result(1);
            }
            return exit_result(*rc);
        }
        subosScope = name;
    }
    std::string target = json.value("target", "");
    if (!of_platform_(json, {&target, 1}, false, stream)) return exit_result(2);
    return exit_result(xim::cmd_remove(target, yes, stream, force, all, subosScope));
}

auto UpdatePackages::spec() const -> CapabilitySpec {
    return {
        .name = "update_packages",
        .description = "Update package index or upgrade a specific package to the latest declared version",
        .inputSchema = R"({"type":"object","properties":{"platform":{"type":"string","description":"The platform the package moves to: host, openkal, linux, macosx or windows"},"target":{"type":"string","description":"Package name to upgrade, or omit to refresh the index only"},"yes":{"type":"boolean","description":"Auto-confirm the upgrade prompt"}}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto UpdatePackages::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    bool yes = json.value("yes", false);
    std::string target = json.value("target", "");
    if (!target.empty() && !of_platform_(json, {&target, 1}, true, stream)) return exit_result(2);
    return exit_result(xim::cmd_update(target, yes, stream));
}

auto ListPackages::spec() const -> CapabilitySpec {
    return {
        .name = "list_packages",
        .description = "List installed packages. Filter is a plain package name keyword (fuzzy match, not regex)",
        .inputSchema = R"JSON({"type":"object","properties":{"filter":{"type":"string","description":"Plain package name to filter, e.g. gcc, node"},"all":{"type":"boolean","description":"Every subos, not only the current one"}}})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"installed_packages"},
    };
}

auto ListPackages::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(xim::cmd_list(json.value("filter", ""), stream, json.value("all", false)));
}

auto PackageInfo::spec() const -> CapabilitySpec {
    return {
        .name = "package_info",
        .description = "Get detailed package info: versions, install status, metadata. Use namespace:name format (e.g. xim:gcc)",
        .inputSchema = R"JSON({"type":"object","properties":{"target":{"type":"string","description":"Package in namespace:name format, e.g. xim:gcc"},"platform":{"type":"string","description":"Whose build is described: host, openkal, linux, macosx or windows (default: the one an install takes)"}},"required":["target"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"package_info"},
    };
}

auto PackageInfo::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(xim::cmd_info(json.value("target", ""), stream, false, json.value("platform", "")));
}

auto PayloadStatus::spec() const -> CapabilitySpec {
    return {
        .name = "payload_status",
        .description = "What each target resolves to and what its payload is here -- payload_dir, revision, origin "
                       "(local | upstream | absent), complete -- without installing anything",
        .inputSchema = R"JSON({"type":"object","properties":{"targets":{"type":"array","items":{"type":"string"},"description":"Targets, e.g. xim:gcc@16.1.0"}},"required":["targets"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"payload_status"},
    };
}

auto PayloadStatus::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    std::vector<std::string> targets;
    if (json.is_object() && json.contains("targets") && json["targets"].is_array())
        for (const auto& t : json["targets"]) if (t.is_string()) targets.push_back(t.get<std::string>());
    return exit_result(xim::cmd_payload_status(targets, stream));
}

auto SyncIndex::spec() const -> CapabilitySpec {
    return {
        .name = "sync_index",
        .description = "Sync one configured index into a directory (its own when dest is omitted): a caller "
                       "checks a staged index before swapping it into place",
        .inputSchema = R"JSON({"type":"object","properties":{"name":{"type":"string","description":"The index's name"},"dest":{"type":"string","description":"Directory to sync into"}},"required":["name"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto SyncIndex::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(xim::cmd_sync_index(json.value("name", ""), json.value("dest", ""), stream));
}

auto NetworkEndpoints::spec() const -> CapabilitySpec {
    return {.name = "network_endpoints",
            .description = "Configured index discovery endpoints, without any network requests or installation",
            .inputSchema = R"({"type":"object","properties":{}})",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"network_endpoints"}};
}

auto NetworkEndpoints::execute(Params, EventStream& stream) -> Result {
    return exit_result(xim::network::cmd_endpoints(stream));
}

auto ProbeUrl::spec() const -> CapabilitySpec {
    return {.name = "probe_url",
            .description = "Small GET through the download transport; caller owns the total process deadline",
            .inputSchema = R"({"type":"object","properties":{"url":{"type":"string"},"socket_timeout_ms":{"type":"integer"}},"required":["url"]})",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"network_probe"}};
}

auto ProbeUrl::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("url") || !args["url"].is_string()) return exit_result(2);
    int socketTimeout = 2000;
    if (args.contains("socket_timeout_ms")) {
        if (!args["socket_timeout_ms"].is_number_integer()) return exit_result(2);
        socketTimeout = args["socket_timeout_ms"].get<int>();
    }
    return exit_result(xim::network::cmd_probe(args["url"].get<std::string>(), socketTimeout, stream));
}

auto AdoptIndex::spec() const -> CapabilitySpec {
    return {.name = "adopt_index",
            .description = "Take a directory of one index's files as the home's copy of a configured index, exchanged in one step; a copy the home did not place is kept",
            .inputSchema = R"JSON({"type":"object","properties":{"name":{"type":"string"},"snapshot":{"type":"string"}},"required":["name","snapshot"]})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"index_adopted"}};
}

auto AdoptIndex::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("name") || !args["name"].is_string() || !args.contains("snapshot")
        || !args["snapshot"].is_string())
        return exit_result(2);
    return exit_result(xim::index_state::cmd_adopt(args["name"].get<std::string>(),
                                                   args["snapshot"].get<std::string>(), stream));
}

auto IndexMirror::spec() const -> CapabilitySpec {
    return {.name = "index_mirror", .description = "The region the home downloads from",
            .inputSchema = R"({"type":"object","properties":{}})",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"index_mirror"}};
}

auto IndexMirror::execute(Params, EventStream& stream) -> Result {
    return exit_result(xim::index_state::cmd_mirror(stream));
}

auto SetIndexMirror::spec() const -> CapabilitySpec {
    return {.name = "set_index_mirror", .description = "Set the region the home downloads from",
            .inputSchema = R"JSON({"type":"object","properties":{"mirror":{"type":"string"}},"required":["mirror"]})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"index_mirror"}};
}

auto SetIndexMirror::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("mirror") || !args["mirror"].is_string()) return exit_result(2);
    return exit_result(xim::index_state::cmd_set_mirror(args["mirror"].get<std::string>(), stream));
}

auto IndexStatus::spec() const -> CapabilitySpec {
    return {.name = "index_status",
            .description = "The configured indexes as they are on disk and how long ago the home last checked them",
            .inputSchema = R"JSON({"type":"object","properties":{"ttl_seconds":{"type":"integer"}}})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"index_status"}};
}

auto IndexStatus::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    std::int64_t ttl = Config::index_refresh_ttl();
    if (args.is_object() && args.contains("ttl_seconds")) {
        if (!args["ttl_seconds"].is_number_integer() || args["ttl_seconds"].get<std::int64_t>() < 0) return exit_result(2);
        ttl = args["ttl_seconds"].get<std::int64_t>();
    }
    return exit_result(xim::index_state::cmd_status(std::chrono::seconds(ttl), stream));
}

auto InitHome::spec() const -> CapabilitySpec {
    return {.name = "init_home",
            .description = "Lay out this home as `self init` does, or bring it to the current format, and state the indexes and the mirror it reads",
            .inputSchema = R"JSON({"type":"object","properties":{"indexes":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},"url":{"type":"string"},"dir":{"type":"string"},"store":{"type":"string"}},"required":["name","url"]}},"mirror":{"type":"string"},"bundle":{"type":"string"}}})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"home_created"}};
}

auto InitHome::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object()) return exit_result(2);
    std::vector<xself::IndexSeed> seeds;
    if (args.contains("indexes")) {
        if (!args["indexes"].is_array()) return exit_result(2);
        for (const auto& row : args["indexes"]) {
            if (!row.is_object()) return exit_result(2);
            xself::IndexSeed seed{row.value("name", std::string{}), row.value("url", std::string{}),
                                  row.value("dir", std::string{}), row.value("store", std::string{}),
                                  row.value("source", std::string{})};
            if (row.contains("artifact") && row["artifact"].is_object())
                for (const auto& region : row["artifact"].items())
                    if (region.value().is_string()) seed.artifact.emplace_back(region.key(), region.value().get<std::string>());
            seeds.push_back(std::move(seed));
        }
    }
    std::error_code ec;
    const bool created = !std::filesystem::exists(Config::paths().homeDir / ".xlings.json", ec);
    const auto create = [&] { return xself::cmd_create_home(seeds, args.value("mirror", std::string{}), created, stream); };
    // `bundle` (1.24): made from a bundle's index snapshots, as libxlings::CreateOptions::bundle.
    if (const auto bundle = args.value("bundle", std::string{}); !bundle.empty()) {
        auto rc = xim::with_bundle(bundle, create);
        if (!rc) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false,
                                   .hint = "a directory written by download_packages"});
            return exit_result(2);
        }
        return exit_result(*rc);
    }
    return exit_result(create());
}

auto EnvironmentInfo::spec() const -> CapabilitySpec {
    return {.name = "environment_info",
            .description = "What one environment is for the programs run in it: its directories, runtime and declared variables",
            .inputSchema = R"JSON({"type":"object","properties":{"name":{"type":"string","description":"The environment; empty: the one in force"}}})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"environment_info"}};
}

auto EnvironmentInfo::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    const auto name = args.is_object() ? args.value("name", std::string{}) : std::string{};
    return exit_result(environment_ops::cmd_info(name, stream));
}

auto PinRuntime::spec() const -> CapabilitySpec {
    return {.name = "pin_runtime",
            .description = "Pin the home's runtime of a family (glibc@VERSION, or glibc@latest for the newest installed)",
            .inputSchema = R"JSON({"type":"object","properties":{"runtime":{"type":"string"}},"required":["runtime"]})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"runtime_pinned"}};
}

auto PinRuntime::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("runtime") || !args["runtime"].is_string()) return exit_result(2);
    return exit_result(environment_ops::cmd_pin_runtime(args["runtime"].get<std::string>(), stream));
}

auto CollectStore::spec() const -> CapabilitySpec {
    return {.name = "collect_store",
            .description = "Remove the payloads of the home's own store that nothing holds, as `xlings self clean`; dry_run lists them",
            .inputSchema = R"JSON({"type":"object","properties":{"dry_run":{"type":"boolean"}}})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"store_collected"}};
}

auto CollectStore::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    const bool dryRun = args.is_object() && args.value("dry_run", false);
    return exit_result(xim::store_ops::cmd_collect(dryRun, stream));
}

auto StoreUpstreams::spec() const -> CapabilitySpec {
    return {.name = "store_upstreams", .description = "The homes this home borrows payloads from",
            .inputSchema = R"({"type":"object","properties":{}})",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"store_upstreams"}};
}

auto StoreUpstreams::execute(Params, EventStream& stream) -> Result {
    return exit_result(xim::store_ops::cmd_upstreams(stream));
}

auto SetStoreUpstreams::spec() const -> CapabilitySpec {
    return {.name = "set_store_upstreams", .description = "Replace the homes this home borrows payloads from",
            .inputSchema = R"JSON({"type":"object","properties":{"upstreams":{"type":"array","items":{"type":"object","properties":{"home":{"type":"string"},"store":{"type":"string"},"namespaces":{"type":"array","items":{"type":"string"}}},"required":["home"]}}},"required":["upstreams"]})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"store_upstreams"}};
}

auto SetStoreUpstreams::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("upstreams") || !args["upstreams"].is_array()) return exit_result(2);
    const auto list = parse_upstreams_json(args);
    return exit_result(xim::store_ops::cmd_set_upstreams(list, stream));
}

auto StoreDuplicates::spec() const -> CapabilitySpec {
    return {.name = "store_duplicates", .description = "The payloads this home holds that an upstream holds too",
            .inputSchema = R"({"type":"object","properties":{}})",
            .outputSchema = R"({"type":"object"})", .destructive = false, .reads = true, .records = {"store_duplicates"}};
}

auto StoreDuplicates::execute(Params, EventStream& stream) -> Result {
    return exit_result(xim::store_ops::cmd_duplicates(stream));
}

auto LinkToUpstream::spec() const -> CapabilitySpec {
    return {.name = "link_to_upstream",
            .description = "Put a link to the upstream's payload in the place of this home's copy, and remove the copy",
            .inputSchema = R"JSON({"type":"object","properties":{"local":{"type":"string"},"upstream":{"type":"string"}},"required":["local","upstream"]})JSON",
            .outputSchema = R"({"type":"object"})", .destructive = true, .records = {"store_linked"}};
}

auto LinkToUpstream::execute(Params params, EventStream& stream) -> Result {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("local") || !args["local"].is_string() || !args.contains("upstream")
        || !args["upstream"].is_string())
        return exit_result(2);
    return exit_result(xim::store_ops::cmd_link_to_upstream(args["local"].get<std::string>(),
                                                            args["upstream"].get<std::string>(), stream));
}

auto ListVersions::spec() const -> CapabilitySpec {
    return {
        .name = "list_installed_versions",
        .description = "List installed versions for a package and show which is active. Use plain name (e.g. gcc not xim:gcc)",
        .inputSchema = R"JSON({"type":"object","properties":{"target":{"type":"string","description":"Plain package name, e.g. gcc, node"}},"required":["target"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"installed_versions"},
    };
}

auto ListVersions::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(xvm::cmd_list_versions(json.value("target", ""), stream));
}

auto UseVersion::spec() const -> CapabilitySpec {
    return {
        .name = "use_version",
        .description = "Switch to a specific version of a package. Use plain name (e.g. gcc not xim:gcc)",
        .inputSchema = R"JSON({"type":"object","properties":{"platform":{"type":"string","description":"The platform whose release is used; the version may then be empty, the one in use: host, openkal, linux, macosx or windows"},"target":{"type":"string","description":"Plain package name, e.g. gcc, node"},"version":{"type":"string","description":"Version to switch to, e.g. 15, 22"}},"required":["target"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto UseVersion::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    const auto target = json.value("target", "");
    // As `use <target> <version> --platform <platform>`: the version in use where none is stated.
    std::string asked = std::format("{}@{}", target, json.value("version", ""));
    if (!of_platform_(json, {&asked, 1}, true, stream)) return exit_result(2);
    const int rc = xvm::cmd_use_in_scope(target, asked.substr(asked.find('@') + 1), stream);
    // Activation is a use site of the package's configuration (xpkg host_facts).
    if (rc == 0) xim::reconcile_host_facts({}, target, stream);
    return exit_result(rc);
}

auto ScopeRestore::spec() const -> CapabilitySpec {
    return {
        .name = "scope_restore",
        .description = "Restore a SubOS's packages as a content generation, or a root generation's record, recorded them; its presentation is its owner's",
        .inputSchema = R"JSON({"type":"object","properties":{"name":{"type":"string","description":"The SubOS"},"source":{"type":"string","enum":["content","record"]},"generation":{"type":"integer","minimum":1}},"required":["name","source","generation"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto ScopeRestore::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    const auto source = json.value("source", "");
    const int generation = json.value("generation", 0);
    if (!json.is_object() || (source != "content" && source != "record") || generation < 1) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = "scope_restore takes a name, a source (content or record) and a generation of 1 or more",
                               .recoverable = false});
        return exit_result(2);
    }
    const auto name = json.value("name", "");
    return exit_result(subos::restore_scope(name, source == "content" ? std::optional<int>{generation} : std::nullopt,
                                            source == "record" ? std::optional<int>{generation} : std::nullopt, stream));
}

namespace {

// A call about one system of the home: made there, where the system lives (its events relayed), or here.
Result on_system_(std::string_view capability, const nlohmann::json& call, EventStream& stream, const std::function<int(const std::string&)>& here) {
    const auto name = call.is_object() ? call.value("subos", std::string{}) : std::string{};
    if (name.empty()) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = std::format("{} takes `subos`, the system it is about", capability), .recoverable = false});
        return exit_result(2);
    }
    auto scope = home::domain_producer::read_scope(Config::paths().homeDir, name);
    if (!scope) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = scope.error(), .recoverable = false});
        return exit_result(1);
    }
    if (*scope) {
        auto rc = subos::relay_capability_((**scope).domain, capability, call, std::nullopt, stream);
        if (rc) return exit_result(*rc);
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false});
        return exit_result(1);
    }
    return exit_result(here(name));
}

// A number of a generation the call must give; what is missing is said.
std::optional<int> number_in_(const nlohmann::json& call, const char* key, int least, std::string_view capability, EventStream& stream) {
    if (const auto it = call.find(key); it != call.end() && it->is_number_integer() && it->get<int>() >= least) return it->get<int>();
    stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = std::format("{} takes `{}`, the number of a generation", capability, key), .recoverable = false});
    return std::nullopt;
}

}  // namespace

auto PrepareGeneration::spec() const -> CapabilitySpec {
    return {
        .name = "prepare_generation",
        .description = "Make a change of a system's packages as its next generation, whole and not in effect: `root` is where it can be tried, `take_generation` puts it in effect",
        .inputSchema = R"JSON({"type":"object","properties":{"subos":{"type":"string","description":"The system"},"change":{"type":"object","properties":{"install":{"type":"array","items":{"type":"string"}},"remove":{"type":"array","items":{"type":"string"}},"update":{"type":"array","items":{"type":"string"},"description":"Packages to bring up to date; \"*\": all"},"edition":{"type":"string","description":"The edition to move to: namespace:name[@version]"}}},"asked_by":{"type":"string","description":"Whoever asked for it, in the caller's word"},"reason":{"type":"string"},"bundle":{"type":"string","description":"A directory download_packages wrote"}},"required":["subos","change"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true, .records = {"generation"},
    };
}

auto PrepareGeneration::execute(Params params, EventStream& stream) -> Result { return execute(std::move(params), stream, nullptr); }

auto PrepareGeneration::execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result {
    const auto call = nlohmann::json::parse(params, nullptr, false);
    return on_system_("prepare_generation", call, stream, [&](const std::string& name) {
        const auto asked = call.value("change", nlohmann::json::object());
        const auto words = [&](const char* key) {
            std::vector<std::string> out;
            if (const auto it = asked.find(key); it != asked.end() && it->is_array())
                for (const auto& one : *it) if (one.is_string()) out.push_back(one.get<std::string>());
            return out;
        };
        const subos::GenerationChange change{.install = words("install"), .remove = words("remove"), .update = words("update"), .edition = asked.value("edition", std::string{})};
        const auto make = [&] { return subos::prepare_generation(name, change, call.value("asked_by", std::string{}), call.value("reason", std::string{}), stream, cancel); };
        const auto bundle = call.value("bundle", std::string{});
        if (bundle.empty()) return make();
        auto rc = xim::with_bundle(bundle, make);
        if (rc) return *rc;
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false, .hint = "a directory written by download_packages"});
        return 2;
    });
}

auto TakeGeneration::spec() const -> CapabilitySpec {
    return {
        .name = "take_generation",
        .description = "Put a generation of a system in effect where `expected` is: a prepared one, or an earlier one to go back to. 0 where none is in effect yet",
        .inputSchema = R"JSON({"type":"object","properties":{"subos":{"type":"string"},"number":{"type":"integer","minimum":1},"expected":{"type":"integer","minimum":0}},"required":["subos","number","expected"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true, .records = {"generation", "generation_refused"},
    };
}

auto TakeGeneration::execute(Params params, EventStream& stream) -> Result {
    const auto call = nlohmann::json::parse(params, nullptr, false);
    return on_system_("take_generation", call, stream, [&](const std::string& name) {
        const auto number = number_in_(call, "number", 1, "take_generation", stream);
        const auto expected = number ? number_in_(call, "expected", 0, "take_generation", stream) : std::nullopt;
        return expected ? subos::take_generation(name, *number, *expected, stream) : 2;
    });
}

auto DropGeneration::spec() const -> CapabilitySpec {
    return {
        .name = "drop_generation",
        .description = "Remove a generation of a system that is neither in effect nor kept",
        .inputSchema = R"JSON({"type":"object","properties":{"subos":{"type":"string"},"number":{"type":"integer","minimum":1}},"required":["subos","number"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true, .records = {"generation", "generation_refused"},
    };
}

auto DropGeneration::execute(Params params, EventStream& stream) -> Result {
    const auto call = nlohmann::json::parse(params, nullptr, false);
    return on_system_("drop_generation", call, stream, [&](const std::string& name) {
        const auto number = number_in_(call, "number", 1, "drop_generation", stream);
        return number ? subos::drop_generation(name, *number, stream) : 2;
    });
}

auto KeepGeneration::spec() const -> CapabilitySpec {
    return {
        .name = "keep_generation",
        .description = "Say whether a generation of a system is kept: one that is kept is not dropped",
        .inputSchema = R"JSON({"type":"object","properties":{"subos":{"type":"string"},"number":{"type":"integer","minimum":1},"keep":{"type":"boolean"}},"required":["subos","number","keep"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .records = {"generation", "generation_refused"},
    };
}

auto KeepGeneration::execute(Params params, EventStream& stream) -> Result {
    const auto call = nlohmann::json::parse(params, nullptr, false);
    return on_system_("keep_generation", call, stream, [&](const std::string& name) {
        const auto number = number_in_(call, "number", 1, "keep_generation", stream);
        return number ? subos::keep_generation(name, *number, call.value("keep", true), stream) : 2;
    });
}

auto DomainPrepare::spec() const -> CapabilitySpec {
    return {
        .name = "domain_prepare",
        .description = "Make or bring up to date the home of the systems whose prefix is `at`, and say what a program started in it is given; starts nothing",
        .inputSchema = R"JSON({"type":"object","properties":{"at":{"type":"string","description":"The home's path inside: /xlings"}},"required":["at"]})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true, .records = {"domain"},
    };
}

auto DomainPrepare::execute(Params params, EventStream& stream) -> Result {
    const auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(subos::prepare_domain(json.is_object() ? json.value("at", "") : std::string{}, stream));
}

auto SystemStatus::spec() const -> CapabilitySpec {
    return {
        .name = "system_status",
        .description = "Show xlings system configuration and status",
        .inputSchema = R"({"type":"object","properties":{}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"system_info", "binding_state"},
    };
}

auto SystemStatus::execute(Params, EventStream& stream) -> Result {
    return exit_result(status_ops::cmd_system_status(stream));
}

auto ListIndexVersions::spec() const -> CapabilitySpec {
    return {
        .name = "list_index_versions",
        .description = "List published index snapshots and which one is in use",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"}}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"index_versions"},
    };
}

auto ListIndexVersions::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    const auto filter = json.is_object() ? json.value("name", std::string{})
                                         : std::string{};
    auto views = xim::collect_index_sources();
    if (!filter.empty()) {
        std::erase_if(views, [&](const auto& v) { return v.name != filter; });
        if (views.empty()) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::NotFound,
                .message = std::format("no index source named '{}'", filter),
                .recoverable = false,
            });
            return exit_result(1);
        }
    }
    stream.emit(DataEvent{"index_versions",
                          xim::index_sources_json(views).dump()});
    return exit_result(0);
}

auto ListSubos::spec() const -> CapabilitySpec {
    return {
        .name = "list_subos",
        .description = "List all sub-OSs and which one is active",
        .inputSchema = R"({"type":"object","properties":{}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"subos_list"},
    };
}

auto ListSubos::execute(Params, EventStream& stream) -> Result {
    return exit_result(subos::list(stream));
}

auto ListSubosShims::spec() const -> CapabilitySpec {
    return {
        .name = "list_subos_shims",
        .description = "List installed shim binaries in the active sub-OS bin directory",
        .inputSchema = R"({"type":"object","properties":{}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"subos_shims"},
    };
}

auto ListSubosShims::execute(Params, EventStream& stream) -> Result {
    auto& p = Config::paths();
    const auto shims = xself::command_names_in(p.binDir);
    nlohmann::json payload;
    payload["shims"]  = shims;
    payload["binDir"] = p.binDir.string();
    stream.emit(DataEvent{"subos_shims", payload.dump()});
    return exit_result(0);
}

auto CreateSubos::spec() const -> CapabilitySpec {
    return {
        .name = "create_subos",
        .description = "Create a new sub-OS. The name must be alphanumeric (plus _ or -); 'current' is reserved",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"},"dir":{"type":"string","description":"Optional custom directory; defaults to $XLINGS_HOME/subos/<name>"},"yes":{"type":"boolean","description":"The user confirmed adopting a directory that already exists and holds files. Without it such a call changes nothing and reports what is there"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto CreateSubos::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    auto name = json.value("name", "");
    auto dir  = json.value("dir", "");
    return exit_result(subos::create(
        name,
        dir.empty() ? std::filesystem::path{} : std::filesystem::path{dir},
        subos::sandbox::StorageMode::Shared, "50G", "", explicit_yes_(json), "yes:true",
        stream));
}

auto SubosCommand::spec() const -> CapabilitySpec {
    return {
        .name = "subos_command",
        .description = "Run one `xlings subos` subcommand (argv after `subos`, e.g. [\"new\",\"box\",\"--from\",\"subos:luban-core\"]); "
                       "its log lines, progress, data and errors are the events. A confirmation it needs is given with \"yes\": true",
        .inputSchema = R"({"type":"object","properties":{"argv":{"type":"array","items":{"type":"string"},"description":"The subcommand and its arguments"},"yes":{"type":"boolean","description":"The user confirmed what the subcommand asks"}},"required":["argv"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto SubosCommand::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    std::vector<std::string> words{"xlings", "subos"};
    if (auto argv = json.find("argv"); argv != json.end() && argv->is_array())
        for (const auto& a : *argv)
            if (a.is_string()) words.push_back(a.get<std::string>());
    if (words.size() < 3) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = "argv names no subcommand", .recoverable = false});
        return nlohmann::json({{"exitCode", 2}}).dump();
    }
    if (explicit_yes_(json) && std::ranges::find(words, std::string("-y")) == words.end()
        && std::ranges::find(words, std::string("--yes")) == words.end())
        words.push_back("-y");
    std::vector<char*> argv;
    for (auto& w : words) argv.push_back(w.data());
    argv.push_back(nullptr);
    return exit_result(subos::run(static_cast<int>(words.size()), argv.data(), stream));
}

auto SwitchSubos::spec() const -> CapabilitySpec {
    return {
        .name = "switch_subos",
        .description = "Switch the active sub-OS to <name>",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto SwitchSubos::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(subos::use(json.value("name", ""), stream));
}

auto RemoveSubos::spec() const -> CapabilitySpec {
    return {
        .name = "remove_subos",
        .description = "Remove a sub-OS, deleting its home and every file in it. Refuses to remove 'default' or the currently active sub-OS. Deletes only with \"yes\": true -- the user's confirmation; without it nothing is removed and the error says what would be deleted",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"},"yes":{"type":"boolean","description":"The user confirmed deleting this sub-OS and its data"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto RemoveSubos::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    return exit_result(subos::remove(json.value("name", ""), explicit_yes_(json),
                                     "yes:true", stream));
}

auto ListRepos::spec() const -> CapabilitySpec {
    return {
        .name = "list_repos",
        .description = "List configured xim package index repositories (global + project)",
        .inputSchema = R"({"type":"object","properties":{}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"repo_list"},
    };
}

auto ListRepos::execute(Params, EventStream& stream) -> Result {
    return exit_result(xim::repo_ops::cmd_list(stream));
}

auto AddRepo::spec() const -> CapabilitySpec {
    return {
        .name = "add_repo",
        .description = "Add or update a global xim index repository. If the name already exists, the URL is updated in place",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"},"url":{"type":"string","description":"git URL of the index repository"}},"required":["name","url"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto AddRepo::execute(Params params, EventStream& stream) -> Result {
    const auto json = nlohmann::json::parse(params, nullptr, false);
    if (!json.is_object()) return exit_result(1);
    return exit_result(xim::repo_ops::cmd_add(json.value("name", ""), json.value("url", ""), stream));
}

auto RemoveRepo::spec() const -> CapabilitySpec {
    return {
        .name = "remove_repo",
        .description = "Remove a global xim index repository by name",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto RemoveRepo::execute(Params params, EventStream& stream) -> Result {
    const auto json = nlohmann::json::parse(params, nullptr, false);
    if (!json.is_object()) return exit_result(1);
    return exit_result(xim::repo_ops::cmd_remove(json.value("name", ""), stream));
}

auto Env::spec() const -> CapabilitySpec {
    return {
        .name = "env",
        .description = "Return effective xlings environment (home, active sub-OS, paths, mirror, lang)",
        .inputSchema = R"({"type":"object","properties":{}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"env"},
    };
}

auto Env::execute(Params, EventStream& stream) -> Result {
    auto& p = Config::paths();
    nlohmann::json payload;
    payload["xlingsHome"]  = p.homeDir.string();
    payload["dataDir"]     = p.dataDir.string();
    payload["subosDir"]    = p.subosDir.string();
    payload["binDir"]      = p.binDir.string();
    payload["libDir"]      = p.libDir.string();
    payload["activeSubos"] = p.activeSubos;
    payload["mirror"]      = Config::mirror();
    payload["lang"]        = Config::lang();
    stream.emit(DataEvent{"env", payload.dump()});
    return exit_result(0);
}

} // namespace xlings::capabilities


// ── sub-OS sessions over the interface ─────────────────────────

namespace xlings::capabilities {

namespace {

std::expected<luban::subos::HomeView, std::string> scope_home_(std::string_view name) {
    const auto owner = subos::home_view();
    auto scope = home::domain_producer::read_scope(owner.home, name);
    if (!scope) return std::unexpected(scope.error());
    return *scope ? luban::subos::HomeView{(**scope).domain.physicalHome} : owner;
}

// `xlings subos ...` as a child of this process, its stdout and stderr
// captured. The interface's own stdout is the NDJSON channel: a command's
// output must never reach it unframed, so it runs in a process of its own and
// comes back as events.
int run_subos_child_(std::vector<std::string> args, EventStream& stream, std::string_view kind,
                      luban::runtime::CancellationToken* cancel = nullptr) {
    args.insert(args.begin(), luban::platform::get_executable_path().string());
    const auto base64 = [](std::string_view bytes) {
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string encoded;
        unsigned value{}, bits{};
        for (const unsigned char byte : bytes) {
            value = (value << 8) | byte;
            bits += 8;
            while (bits >= 6) { bits -= 6; encoded += alphabet[(value >> bits) & 63]; }
        }
        if (bits) encoded += alphabet[(value << (6 - bits)) & 63];
        while (encoded.size() % 4) encoded += '=';
        return encoded;
    };
    const auto code = luban::platform::stream::run(args, [&](std::string_view channel, std::string_view bytes) {
        nlohmann::json payload{{"stream", channel}, {"data", std::string(bytes)}};
        std::string content;
        try { content = payload.dump(); }
        catch (const nlohmann::json::type_error&) {
            payload["encoding"] = "base64";
            payload["data"] = base64(bytes);
            content = payload.dump();
        }
        stream.emit(DataEvent{std::string(kind), std::move(content)});
    }, [&] { return cancel && cancel->is_cancelled(); });
    if (cancel) cancel->throw_if_cancelled();
    return code;
}

}  // namespace

auto SubosExec::spec() const -> CapabilitySpec {
    return {
        .name = "subos_exec",
        .description = "Run one command in a sub-OS from outside it, as argv (no shell quoting). Joins the sub-OS's running session when there is one. Output arrives as subos_exec_output data events; exitCode is the command's own, 125 when it never started, 126/127 when it cannot run / is not found, 124 on timeout, 128+n for signal n",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string","description":"Sub-OS name; omit with temp"},"argv":{"type":"array","items":{"type":"string"},"description":"The command and its arguments"},"sandbox":{"type":"boolean","description":"Run in the sub-OS's sandbox"},"cwd":{"type":"string"},"env":{"type":"object","additionalProperties":{"type":"string"}},"timeout":{"type":"string","description":"90, 30s, 10m, 2h"},"temp":{"type":"boolean","description":"A throwaway sub-OS, removed afterwards; its audit is kept"},"from":{"type":"string","description":"With temp: fork it from this sub-OS or package"}},"required":["argv"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = true,
    };
}

auto SubosExec::execute(Params params, EventStream& stream) -> Result {
    return execute(params, stream, nullptr);
}

auto SubosExec::execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    std::vector<std::string> args{"subos", "exec"};
    if (json.value("temp", false)) args.push_back("--temp");
    else args.push_back(json.value("name", ""));
    if (json.value("sandbox", false)) args.push_back("--sandbox");
    if (auto v = json.value("cwd", ""); !v.empty()) args.insert(args.end(), {"--cwd", v});
    if (auto v = json.value("timeout", ""); !v.empty()) args.insert(args.end(), {"--timeout", v});
    if (auto v = json.value("from", ""); !v.empty()) args.insert(args.end(), {"--from", v});
    if (auto env = json.value("env", nlohmann::json::object()); env.is_object()) {
        for (auto it = env.begin(); it != env.end(); ++it)
            if (it.value().is_string()) args.insert(args.end(), {"--env", it.key() + "=" + it.value().get<std::string>()});
    }
    args.push_back("--");
    for (auto& a : json.value("argv", nlohmann::json::array()))
        if (a.is_string()) args.push_back(a.get<std::string>());
    return exit_result(run_subos_child_(std::move(args), stream, "subos_exec_output", cancel));
}

auto SubosEnv::spec() const -> CapabilitySpec {
    return {
        .name = "subos_env",
        .description = "The variables a sub-OS declares for the programs run in it (its packages' environment: GL driver and EGL vendor paths and the like), resolved as `subos use` applies them: a subos_env data event with vars [{var, op (set | prepend), value}]. Omit name for the active sub-OS",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string","description":"Sub-OS name; omit for the active one"}}})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"subos_env"},
    };
}

auto SubosEnv::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    auto name = json.is_object() ? json.value("name", std::string{}) : std::string{};
    if (name.empty()) name = Config::subos_scope().name;
    if (!std::filesystem::is_directory(Config::subos_dir(name))) {
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound, .message = std::format("subos '{}' not found", name),
                               .recoverable = true, .hint = "xlings subos list"});
        return exit_result(1);
    }
    auto vars = nlohmann::json::array();
    // The environment's table (design 2026-12-11 §5.7): a person's vars and its packages', each with
    // its source.
    for (const auto& v : xlings::view::envs::table_of_env(Config::subos_dir(name))) {
        if (v.unresolved) continue;
        vars.push_back({{"var", v.name}, {"op", v.op}, {"value", v.value}, {"source", v.source}});
    }
    stream.emit(DataEvent{"subos_env", nlohmann::json{{"name", name}, {"vars", std::move(vars)}}.dump()});
    return exit_result(0);
}

auto ScopeEnvs::spec() const -> CapabilitySpec {
    return {
        .name = "scope_envs",
        .description = "A scope's variables (its envs), a person's and its packages' (each with its source): with `set` "
                       "(NAME: value, or NAME: {prepend: value}) and `unset` (names), a home SubOS's are "
                       "written first. A project's are its xlings.toml's [envs], taken by xlings install",
        .inputSchema = R"JSON({"type":"object","properties":{"subos":{"type":"string","description":"This SubOS; default: the scope this runs in"},"set":{"type":"object"},"unset":{"type":"array","items":{"type":"string"}}}})JSON",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false, .records = {"scope_envs"},
    };
}

auto ScopeEnvs::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    if (!json.is_object()) json = nlohmann::json::object();
    const auto named = json.value("subos", std::string{});
    const bool writes = json.contains("set") || json.contains("unset");
    const bool project = named.empty() && Config::has_project_config();
    if (project && writes) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = "a project's variables are declared in its xlings.toml ([envs])",
                               .recoverable = false, .hint = "edit [envs] there, then xlings install"});
        return exit_result(1);
    }
    const auto dir = named.empty() ? Config::subos_scope().root : Config::subos_dir(named);
    if (const auto set = json.find("set"); set != json.end() && set->is_object())
        for (auto it = set->begin(); it != set->end(); ++it)
            if (auto done = xlings::view::envs::write_env(dir, it.key(), *it); !done) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = done.error(), .recoverable = false});
                return exit_result(1);
            }
    if (const auto unset = json.find("unset"); unset != json.end() && unset->is_array())
        for (const auto& name : *unset)
            if (name.is_string())
                if (auto done = xlings::view::envs::write_env(dir, name.get<std::string>(), nullptr); !done) {
                    stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = done.error(), .recoverable = false});
                    return exit_result(1);
                }
    nlohmann::json envs = nlohmann::json::array();
    for (const auto& v : project ? xlings::view::envs::table() : xlings::view::envs::table_of_env(dir))
        envs.push_back({{"var", v.name}, {"op", v.op}, {"value", v.value}, {"source", v.source}});
    const auto scope = named.empty() ? xlings::view::transaction::scope_record()
                                     : nlohmann::json{{"kind", "subos"}, {"name", named}};
    stream.emit(DataEvent{"scope_envs", nlohmann::json{{"scope", scope},
                                                        {"envs", std::move(envs)}}.dump()});
    return exit_result(0);
}

auto SubosStart::spec() const -> CapabilitySpec {
    return {
        .name = "subos_start",
        .description = "Start a sub-OS session that runs without a terminal, for a series of subos_exec calls. ttl ends it after that long idle",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"},"ttl":{"type":"string","description":"90, 30s, 10m, 2h; omit to run until subos_stop"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false,
    };
}

auto SubosStart::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    std::vector<std::string> args{"subos", "start", json.value("name", "")};
    if (auto v = json.value("ttl", ""); !v.empty()) args.insert(args.end(), {"--ttl", v});
    return exit_result(run_subos_child_(std::move(args), stream, "subos_start_output"));
}

auto SubosStop::spec() const -> CapabilitySpec {
    return {
        .name = "subos_stop",
        .description = "End a sub-OS's running session. Succeeds when none is running",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
        .destructive = false,
    };
}

auto SubosStop::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    // A caller that names the SubOS here has decided: the question is for a person at a terminal.
    return exit_result(run_subos_child_({"subos", "stop", json.value("name", ""), "-y"}, stream,
                                        "subos_stop_output"));
}

auto SubosEvents::spec() const -> CapabilitySpec {
    return {
        .name = "subos_events",
        .description = "A sub-OS's audit events (sessions, commands, permission decisions), recorded outside its sandbox. Each event is a subos_event data event; variable values are never recorded, only names",
        .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"},"kind":{"type":"string","description":"ops, lifecycle, perm, exec, net or fs"},"session":{"type":"string"},"limit":{"type":"integer","description":"The last N events; default 200"}},"required":["name"]})",
        .outputSchema = R"({"type":"object","properties":{"exitCode":{"type":"integer"},"count":{"type":"integer"}}})",
        .destructive = false, .reads = true, .records = {"subos_event"},
    };
}

auto SubosEvents::execute(Params params, EventStream& stream) -> Result {
    auto json = nlohmann::json::parse(params, nullptr, false);
    const auto name = json.value("name", "");
    const auto kind = json.value("kind", "");
    const auto session = json.value("session", "");
    const auto limit = static_cast<std::size_t>(std::max(1, json.value("limit", 200)));
    const auto home = scope_home_(name);
    if (!home) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = home.error(), .recoverable = false });
        return exit_result(1);
    }
    auto events = luban::journal::read(home->logs_dir(name) / "events.ndjson");
    std::vector<nlohmann::json> shown;
    for (auto& e : events) {
        if (!kind.empty() && e.value("kind", "") != kind) continue;
        if (!session.empty() && e.value("session", "") != session) continue;
        shown.push_back(std::move(e));
    }
    const auto from = shown.size() > limit ? shown.size() - limit : 0;
    for (auto i = from; i < shown.size(); ++i)
        stream.emit(DataEvent{"subos_event", shown[i].dump()});
    return nlohmann::json({{"exitCode", 0}, {"count", shown.size() - from}}).dump();
}

}  // namespace xlings::capabilities
