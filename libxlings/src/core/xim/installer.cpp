module xlings.core.xim.installer;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import xlings.core.xim.stages;
import mcpplibs.os;
import xlings.core.utils;
import luban.journal;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.compat;
import mcpplibs.xpkg.executor;
import mcpplibs.xpkg.platform;
import xlings.core.platforms;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.compatibility;
import xlings.core.xim.machine_rule;
import xlings.core.xim.build_paths;
import xlings.core.xim.payload;
import xlings.core.xim.retention;
import xlings.core.xim.install_state;
import xlings.core.xim.host_facts;
import xlings.core.xim.index;
import xlings.core.xim.catalog;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.archives;
import xlings.core.xim.completion_adapters;
import xlings.core.log;
import luban.platform;
import luban.platform.target;
import xlings.core.config;
import xlings.core.system;
import xlings.core.view.scope;
import xlings.core.home;
import xlings.core.home.layers;
import xlings.core.home.evidence;
import xlings.core.home.domain_producer_source;
import xlings.core.semver;
import xlings.core.entry_binary;
import xlings.core.elf_same_source;
import xlings.core.closure_check;
import xlings.core.abi;
import nlohmann.json;
import xlings.core.xself;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import xlings.core.xvm.bindings;
import xlings.core.xvm.removal;
import xlings.core.xvm.shim_table;   // shim_filename
import xlings.core.xvm.registration;
import xlings.core.xvm.materialize;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.errors;
import xlings.core.xvm.inspect;
import luban.subos.manifest;
import luban.subos.tools;
import xlings.core.profile;
import xlings.core.xvm.commands;
import xlings.core.xvm.shim;
import xlings.core.xim.libxpkg.types.script;
import xlings.core.xim.libxpkg.types.subos;
import luban.runtime.cancellation;
import luban.subos.home_view;

namespace xlings::xim {

// What the units share is declared in installer.cppm.
void normalize_scope_metadata(xvm::Workspace& active, xvm::WorkspaceInstalled& installed);

std::vector<ScopeRepair> gScopeRepairs;

// X2: a candidate scope without its references into nothing, through the
// function doctor's repair uses (xvm::plan_scope_reference_repair). What it
// dropped is returned for the caller to publish once its transaction commits:
// a repair reported for a transaction that then rolled back did not happen.
std::vector<ScopeRepair> drop_dangling_references_(const xvm::VersionDB& db, xvm::Workspace& active,
                                                   xvm::WorkspaceInstalled& installed) {
    const auto plan = xvm::plan_scope_reference_repair(db, active, installed);
    std::vector<ScopeRepair> dropped;
    for (const auto& target : plan.deactivate)
        dropped.push_back({.target = target, .version = active.at(target), .wasActive = true});
    for (const auto& [target, version] : plan.dropInstalled)
        dropped.push_back({.target = target, .version = version, .wasActive = false});
    if (dropped.empty()) return dropped;
    xvm::SubosWorkspace scope{.active = std::move(active), .installed = std::move(installed)};
    xvm::apply_subos_metadata_repair(scope, plan);
    active = std::move(scope.active);
    installed = std::move(scope.installed);
    return dropped;
}

void publish_scope_repairs_(std::vector<ScopeRepair> dropped) {
    for (auto& repair : dropped) {
        if (repair.wasActive)
            log::warn("[xvm] {} was active at a version with no registration; deactivated "
                      "(`xlings use {} <version>` selects one)",
                      xvm::display_coordinate(repair.target, repair.version), repair.target);
        else
            log::info("[xvm] dropped {} from this subos: it has no registration",
                      xvm::display_coordinate(repair.target, repair.version));
        gScopeRepairs.push_back(std::move(repair));
    }
}

std::filesystem::path node_payload_path(const PlanNode& node,
                                        const std::filesystem::path& dataDir) {
    if (!node.borrowedPayload.empty()) {
        return node.borrowedPayload;
    }
    return (node.storeRoot.empty() ? dataDir / "xpkgs" : node.storeRoot) /
           package_store_name(node.namespaceName, node.name) / node.version_key();
}


std::vector<ScopeRepair> take_scope_repairs() {
    return std::exchange(gScopeRepairs, {});
}

XpkgSpecSupport xpkg_spec_support(std::string_view spec) {
    if (spec.empty()) return {.supported = true, .declared = 1};
    int value = 0;
    const auto* first = spec.data();
    const auto* last  = spec.data() + spec.size();
    auto [ptr, ec] = std::from_chars(first, last, value);
    if (ec != std::errc{} || ptr != last || value < 1) {
        return {.supported = false, .declared = 0};
    }
    return {.supported = value <= max_supported_xpkg_spec, .declared = value};
}

std::optional<XpkgResolvedFilesystemEffect>
resolve_xpkg_filesystem_effect(
        const xvm::VersionDB& db,
        const xvm::Workspace& workspace,
        const XpkgFilesystemEffect& effect) {
    XpkgResolvedFilesystemEffect resolved{
        .kind = effect.kind,
        .target = effect.target,
        .version = effect.version,
        .sourceDir = effect.sourceDir,
    };
    if (effect.kind == XpkgFilesystemEffectKind::InstallHeaders
        || effect.kind == XpkgFilesystemEffectKind::RemoveHeaders) {
        // Headers have no program payload to resolve, but they do have an
        // owner, and whether that owner is the active version decides
        // whether these headers belong in the sysroot right now.
        if (!effect.target.empty()) {
            auto headerActiveIt = workspace.find(effect.target);
            resolved.active = headerActiveIt != workspace.end()
                && headerActiveIt->second == effect.version;
        } else {
            // No owner recorded (older plan shape): keep the previous
            // unconditional behavior rather than silently skipping.
            resolved.active = true;
        }
        return resolved;
    }

    auto targetIt = db.find(effect.target);
    if (targetIt == db.end()) return std::nullopt;
    auto versionIt =
        targetIt->second.versions.find(effect.version);
    if (versionIt == targetIt->second.versions.end()) {
        return std::nullopt;
    }
    const auto& data = versionIt->second;
    const auto kind =
        data.kind.empty() ? targetIt->second.type : data.kind;
    // Three kinds, not two. This read `program` or else `lib`, which meant a
    // FileAsset effect was compared against "lib" and could never match an
    // entry registered as "files" -- so every declared file asset resolved to
    // nullopt, the caller logged "validated xvm effect target disappeared or
    // changed kind", and the FileAsset branch below was dead code. The assets
    // still landed, because the activation pass places them separately, so
    // the only visible symptom was a warning on a correct install. It stayed
    // hidden until a real recipe declared one.
    const auto expectedKind =
        effect.kind == XpkgFilesystemEffectKind::ProgramShim
            ? std::string_view{"program"}
        : effect.kind == XpkgFilesystemEffectKind::FileAsset
            ? std::string_view{"files"}
            : std::string_view{"lib"};
    if (kind != expectedKind) return std::nullopt;

    resolved.path = data.path;
    resolved.sourceName = !data.sourceName.empty()
        ? data.sourceName
        : (!targetIt->second.filename.empty()
            ? targetIt->second.filename
            : effect.target);
    resolved.destinationName = !data.destinationName.empty()
        ? data.destinationName
        : (effect.kind == XpkgFilesystemEffectKind::ProgramShim
            ? effect.target
            : resolved.sourceName);
    auto activeIt = workspace.find(effect.target);
    resolved.active =
        activeIt != workspace.end()
        && activeIt->second == effect.version;
    return resolved;
}

std::size_t attach_legacy_header_dir(
        xvm::VersionDB& db,
        const std::string& target,
        const std::string& version,
        const std::vector<XpkgFilesystemEffect>& effects) {
    const std::string* sourceDir = nullptr;
    for (const auto& effect : effects) {
        // Last one wins, matching how the installer used to assign per op.
        if (effect.kind == XpkgFilesystemEffectKind::InstallHeaders
            && !effect.sourceDir.empty()) {
            sourceDir = &effect.sourceDir;
        }
    }
    if (!sourceDir) return 0;

    auto targetIt = db.find(target);
    if (targetIt == db.end()) return 0;
    auto versionIt = targetIt->second.versions.find(version);
    if (versionIt == targetIt->second.versions.end()) return 0;

    versionIt->second.includedir = *sourceDir;
    return 1;
}

std::vector<mcpplibs::xpkg::XvmOp> operations_of_platform(std::vector<mcpplibs::xpkg::XvmOp> operations, std::string_view platform) {
    if (!platforms::foreign(platform)) return operations;
    const auto keyed = [&](std::string& version) {
        const auto [ns, bare] = xvm::parse_ns_version(version);
        if (!bare.empty() && platforms::split(bare).platform.empty()) version = xvm::make_ns_version(ns, platforms::key(platform, bare));
    };
    for (auto& operation : operations) {
        keyed(operation.version);
        if (const auto at = operation.binding.find('@'); at != std::string::npos) {
            auto version = operation.binding.substr(at + 1);
            keyed(version);
            operation.binding.replace(at + 1, std::string::npos, version);
        }
    }
    return operations;
}

std::vector<mcpplibs::xpkg::XvmOp> operations_of_platform(std::vector<mcpplibs::xpkg::XvmOp> operations, const PlanNode& node,
                                                          const std::filesystem::path& payload) {
    operations = operations_of_platform(std::move(operations), node.platform);
    if (!platforms::foreign(node.platform)) return operations;
    for (auto& operation : operations) {
        if (operation.op != "add" || (!operation.type.empty() && operation.type != "program") || !operation.alias.empty()) continue;
        if (operation.format.empty()) operation.format = mcpplibs::xpkg::platform::format_of(node.platform, Config::system().arch);
        if (operation.file.empty()) {
            const auto dir = operation.bindir.empty() ? payload : std::filesystem::path(operation.bindir);
            operation.file = (dir / (operation.filename.empty() ? operation.name : operation.filename)).lexically_relative(payload).generic_string();
        }
        if (operation.runner.empty()) operation.runner = node.runner;
    }
    return operations;
}

std::expected<XpkgRegistrationPlan, XpkgRegistrationError>
normalize_xpkg_registration_plan(
        const PlanNode& node,
        const std::vector<mcpplibs::xpkg::XvmOp>& operations,
        const std::string& versionNamespace,
        const std::filesystem::path& dataDir,
        bool useAfterInstall) {
    auto normalizeVersion = [&](
            const std::string& version,
            std::size_t operationIndex,
            const std::string& target)
        -> std::expected<std::string, XpkgRegistrationError> {
        if (version.empty()) {
            return std::unexpected(XpkgRegistrationError{
                .kind = XpkgRegistrationErrorKind::InvalidVersion,
                .operationIndex = operationIndex,
                .target = target,
                .version = version,
                .message = "xvm registration version is empty",
            });
        }
        const auto separator = version.find(':');
        if (separator == std::string::npos) {
            return xvm::make_ns_version(versionNamespace, version);
        }
        const auto actualNamespace = version.substr(0, separator);
        const auto bareVersion = version.substr(separator + 1);
        if (actualNamespace.empty()
            || bareVersion.empty()
            || bareVersion.contains(':')
            || actualNamespace != versionNamespace) {
            return std::unexpected(XpkgRegistrationError{
                .kind = XpkgRegistrationErrorKind::InvalidVersion,
                .operationIndex = operationIndex,
                .target = target,
                .version = version,
                .message = std::format(
                    "xvm registration version namespace '{}' "
                    "does not match expected namespace '{}'",
                    actualNamespace, versionNamespace),
            });
        }
        return version;
    };
    const auto fallbackPath = node_payload_path(node, dataDir);
    XpkgRegistrationPlan plan{
        .batch = {
            .provider = node.canonicalName.empty()
                ? canonical_package_name(node.namespaceName, node.name)
                : node.canonicalName,
            .providerVersion = node.version_key(),
            // Owner hint for headers that do not name a group. Recipes
            // conventionally register a target under the package's own name,
            // so that target identifies which group the package's headers
            // belong to when several groups exist.
            .primaryTarget = node.name,
            .useAfterInstall = useAfterInstall,
        },
    };

    for (std::size_t index = 0; index < operations.size(); ++index) {
        const auto& operation = operations[index];
        if (operation.op == "add" && operation.name == "xlings" &&
            plan.batch.provider != "xim:xlings" && plan.batch.provider != "xlings") {
            return std::unexpected(XpkgRegistrationError{
                .kind = XpkgRegistrationErrorKind::InvalidBinding,
                .operationIndex = index,
                .target = operation.name,
                .version = operation.version,
                .message = "only the xlings package may register the shared client",
            });
        }
        if (operation.op == "headers") {
            plan.batch.headers.push_back({
                .sourceDir = operation.includedir,
            });
            // Carry the owning target and version so materialization can be
            // gated on the version actually becoming active. Installing a
            // version that does not become active used to copy its headers
            // into the sysroot anyway, leaving the active release's headers
            // overwritten by an inactive one.
            plan.effects.push_back({
                .kind = XpkgFilesystemEffectKind::InstallHeaders,
                .target = node.name,
                .version = xvm::make_ns_version(versionNamespace, node.version_key()),
                .sourceDir = operation.includedir,
            });
            continue;
        }
        if (operation.op == "remove_headers") {
            plan.effects.push_back({
                .kind = XpkgFilesystemEffectKind::RemoveHeaders,
                .sourceDir = operation.includedir,
            });
            continue;
        }
        if (operation.op != "add") continue;
        const auto rawVersion = operation.version.empty()
            ? node.version_key()
            : operation.version;
        const auto kind =
            operation.type.empty() ? std::string{"program"} : operation.type;
        // A `files` asset names no artifact to dispatch, so it carries no
        // source or destination *name* -- what it carries is a src/dst pair,
        // below. Treating it like a program would invent a sourceName from
        // the target and then look for an executable that does not exist.
        const auto namesAnArtifact = kind != "group" && kind != "files";
        const auto sourceName = namesAnArtifact
            ? (operation.filename.empty()
                ? operation.name
                : operation.filename)
            : std::string{};
        xvm::RegistrationNode registrationNode{
            .target = operation.name,
            .version = {},
            .path = operation.bindir.empty()
                ? fallbackPath.string()
                : operation.bindir,
            .kind = kind,
            .sourceName = sourceName,
            .destinationName = namesAnArtifact
                ? (kind == "program" ? operation.name : sourceName)
                : std::string{},
            .fileSrc = kind == "files" ? operation.src : std::string{},
            .fileDst = kind == "files" ? operation.dst : std::string{},
            .file = kind == "program" ? operation.file : std::string{},
            .format = kind == "program" ? operation.format : std::string{},
            .runner = kind == "program" ? operation.runner : std::string{},
            .flavor = operation.flavor,
        };
        // The formats this program runs, as its package declares them.
        if (kind == "program")
            for (const auto& [format, command] : node.runs)
                if (command.first == operation.name)
                    registrationNode.runs[format] = {.program = command.first, .command = command.second};
        auto exactVersion =
            normalizeVersion(rawVersion, index, operation.name);
        if (!exactVersion) {
            return std::unexpected(std::move(exactVersion.error()));
        }
        registrationNode.version = std::move(*exactVersion);
        // Is there a command behind this name, or is it a pure anchor?
        //
        // The registration layer cannot ask -- it never touches the
        // filesystem -- and nothing else in the record distinguishes the two:
        // an anchor registered with no bindir still gets the package install
        // dir as its `path`, still defaults to kind "program", and still has a
        // sourceName derived from its own target. The payload has run by the
        // time config() does, so the file either is there or it is not, and
        // this is the layer that can look.
        //
        // Same helper the shim dispatches through, so "registration thinks
        // there is a program here" and "the shim finds one" cannot disagree.
        // An alias-mode entry runs something else by definition and is
        // runnable regardless.
        // `operation.alias`, not `registrationNode.alias`: the latter is
        // filled in further down and is still empty here.
        if (kind == "program" && operation.alias.empty()) {
            // A program format with its own payload file (design 2026-12-11 X4a: an okb or
            // another image) has no native executable under the payload root to resolve.
            if (!operation.format.empty() && operation.format != "native" && !operation.file.empty())
                registrationNode.runnable = true;
            else
                registrationNode.runnable = !xvm::resolve_executable(
                    sourceName.empty() ? operation.name : sourceName,
                    registrationNode.path,
                    Config::paths().homeDir.string()).empty();
        }
        // Stored verbatim. The core does not rewrite what a recipe wrote --
        // it only expands its OWN marker at execution time
        // (kSubosPlaceholder). A recipe that needs the active subos writes
        // the marker; one that writes a concrete subos path gets the legacy
        // treatment (normalize_subos_paths at dispatch) and a doctor finding
        // telling it so.
        if (!operation.alias.empty()) {
            registrationNode.alias.push_back(operation.alias);
        }
        for (const auto& [key, value] : operation.envs) {
            auto [environmentIt, inserted] =
                registrationNode.envs.emplace(key, value);
            if (!inserted && environmentIt->second != value) {
                return std::unexpected(XpkgRegistrationError{
                    .kind = XpkgRegistrationErrorKind::ConflictingEnvironment,
                    .operationIndex = index,
                    .target = operation.name,
                    .version = key,
                    .message = std::format(
                        "xvm registration environment '{}' has "
                        "conflicting values",
                        key),
                });
            }
        }
        if (!operation.binding.empty()) {
            const auto separator = operation.binding.find('@');
            if (separator == std::string::npos
                || separator == 0
                || separator + 1 == operation.binding.size()
                || operation.binding.find('@', separator + 1)
                    != std::string::npos) {
                return std::unexpected(XpkgRegistrationError{
                    .kind = XpkgRegistrationErrorKind::InvalidBinding,
                    .operationIndex = index,
                    .target = operation.name,
                    .version = operation.binding,
                    .message =
                        "xvm registration binding must be '<root>@<version>'",
                });
            }
            const auto rootTarget =
                operation.binding.substr(0, separator);
            auto rootVersion = normalizeVersion(
                operation.binding.substr(separator + 1),
                index, rootTarget);
            if (!rootVersion) {
                return std::unexpected(std::move(rootVersion.error()));
            }
            registrationNode.binding = xvm::RegistrationBinding{
                .rootTarget = rootTarget,
                .rootVersion = std::move(*rootVersion),
            };
        }
        if (kind == "program" || kind == "lib" || kind == "files") {
            plan.effects.push_back({
                .kind = kind == "program"
                    ? XpkgFilesystemEffectKind::ProgramShim
                    : (kind == "lib"
                        ? XpkgFilesystemEffectKind::Library
                        : XpkgFilesystemEffectKind::FileAsset),
                .target = operation.name,
                .version = registrationNode.version,
            });
        }
        plan.batch.nodes.push_back(std::move(registrationNode));
    }
    return plan;
}

std::expected<xvm::RemovalContext, xvm::RemovalError>
snapshot_xpkg_removal_context(const xvm::VersionDB& db, const xvm::Workspace& workspace, const std::vector<mcpplibs::xpkg::XvmOp>& operations, const std::string& executingProvider, const std::string& executingProviderVersion, const std::string& preferredTarget, const std::string& preferredVersion) {
    xvm::RemovalContext legacyContext;
    std::optional<xvm::RemovalContext> providerContext;
    std::set<std::pair<std::string, std::string>> seeds;

    auto mergeSeed = [&](const std::string& target,
                         const std::string& version)
        -> std::expected<void, xvm::RemovalError> {
        if (target.empty() || version.empty()
            || !seeds.emplace(target, version).second) {
            return {};
        }
        auto exactVersion =
            xvm::resolve_exact_version_key(db, target, version);
        if (!exactVersion) {
            return std::unexpected(std::move(exactVersion.error()));
        }
        const auto& info = db.at(target);
        const auto& data = info.versions.at(*exactVersion);
        const auto hasOutgoingEdge = std::ranges::any_of(
            info.bindings,
            [&](const auto& peer) {
                return peer.second.contains(*exactVersion);
            });
        const auto hasIncomingEdge = std::ranges::any_of(
            db,
            [&](const auto& peer) {
                auto edgeIt = peer.second.bindings.find(target);
                if (edgeIt == peer.second.bindings.end()) return false;
                return std::ranges::any_of(
                    edgeIt->second,
                    [&](const auto& edge) {
                        return edge.second == *exactVersion;
                    });
            });
        const auto isUnboundLegacySingleton =
            !data.bindingGroup
            && !data.bindingMembersDeclared
            && data.bindingMembers.empty()
            && !data.bindingHeadersDeclared
            && data.bindingHeaders.empty()
            && data.bindingIntegrityIssues.empty()
            && !hasOutgoingEdge
            && !hasIncomingEdge;
        if (isUnboundLegacySingleton) {
            auto [it, inserted] =
                legacyContext.members.emplace(target, *exactVersion);
            if (!inserted && it->second != *exactVersion) {
                return std::unexpected(xvm::RemovalError{
                    .kind = xvm::RemovalErrorKind::SelectionInvalid,
                    .target = target,
                    .version = *exactVersion,
                    .message =
                        "legacy removal selections conflict on target version",
                });
            }
            legacyContext.hasSelection = true;
            return {};
        }
        auto selection =
            xvm::snapshot_removal_context(db, target, *exactVersion);
        if (!selection) {
            return std::unexpected(std::move(selection.error()));
        }
        if (!selection->provider.empty()) {
            if (!executingProvider.empty()
                && selection->provider != executingProvider) {
                return std::unexpected(xvm::RemovalError{
                    .kind = xvm::RemovalErrorKind::ProviderMismatch,
                    .target = target,
                    .version = version,
                    .message = std::format(
                        "selected version is owned by provider '{}', not '{}'",
                        selection->provider, executingProvider),
                });
            }
            if (!providerContext) {
                providerContext = std::move(*selection);
            }
            return {};
        }
        if (providerContext) return {};

        for (const auto& [memberTarget, memberVersion] :
             selection->members) {
            auto [it, inserted] =
                legacyContext.members.emplace(memberTarget, memberVersion);
            if (!inserted && it->second != memberVersion) {
                return std::unexpected(xvm::RemovalError{
                    .kind = xvm::RemovalErrorKind::SelectionInvalid,
                    .target = memberTarget,
                    .version = memberVersion,
                    .message =
                        "legacy removal selections conflict on target version",
                });
            }
        }
        legacyContext.hasSelection = true;
        return {};
    };

    if (!preferredTarget.empty() && db.contains(preferredTarget)) {
        auto merged = mergeSeed(preferredTarget, preferredVersion);
        if (!merged) return std::unexpected(std::move(merged.error()));
    }

    for (const auto& operation : operations) {
        if (operation.op != "remove") continue;
        std::string version = operation.version;
        if (version.empty()) {
            auto activeIt = workspace.find(operation.name);
            if (activeIt != workspace.end()) {
                version = activeIt->second;
            }
        }
        if (version.empty() || !db.contains(operation.name)) continue;
        auto merged = mergeSeed(operation.name, version);
        if (!merged) return std::unexpected(std::move(merged.error()));
    }

    if (!providerContext
        && !legacyContext.hasSelection
        && !executingProvider.empty()
        && !executingProviderVersion.empty()) {
        bool foundProviderRelease = false;
        for (const auto& [target, info] : db) {
            for (const auto& [version, data] : info.versions) {
                if (!data.bindingGroup
                    || data.bindingGroup->provider != executingProvider
                    || data.bindingGroup->providerVersion
                        != executingProviderVersion) {
                    continue;
                }
                foundProviderRelease = true;
                auto merged = mergeSeed(target, version);
                if (!merged) {
                    return std::unexpected(std::move(merged.error()));
                }
                break;
            }
            if (foundProviderRelease) break;
        }
    }

    if (providerContext) return std::move(*providerContext);
    return legacyContext;
}

std::expected<xvm::RemovalBatchResult, xvm::RemovalError>
apply_xpkg_removal_operations(xvm::VersionDB& db, xvm::Workspace& workspace, xvm::WorkspaceInstalled& installed, const std::vector<mcpplibs::xpkg::XvmOp>& operations, const xvm::RemovalContext& context, const xvm::RemovalBatchOptions& options) {
    std::vector<xvm::RemovalOperation> removals;
    for (const auto& operation : operations) {
        if (operation.op != "remove" && operation.op != "remove_all") {
            continue;
        }
        removals.push_back({
            .op = operation.op,
            .name = operation.name,
            .version = operation.version,
        });
    }
    return xvm::apply_removal_batch(
        db, workspace, installed, removals, context, options);
}

std::expected<XpkgXvmMetadataResult, XpkgXvmMetadataError>
apply_xpkg_xvm_metadata_batch(xvm::VersionDB& db, xvm::Workspace& workspace, xvm::WorkspaceInstalled& installed, const std::vector<mcpplibs::xpkg::XvmOp>& operations, const xvm::RemovalContext& removalContext, const XpkgRegistrationPlan& registration, const xvm::RemovalBatchOptions& removalOptions) {
    auto candidateDb = db;
    auto candidateWorkspace = workspace;
    auto candidateInstalled = installed;

    auto removal = apply_xpkg_removal_operations(
        candidateDb,
        candidateWorkspace,
        candidateInstalled,
        operations,
        removalContext,
        removalOptions);
    if (!removal) {
        return std::unexpected(XpkgXvmMetadataError{
            std::in_place_type<xvm::RemovalError>,
            std::move(removal.error()),
        });
    }

    // A reinstall of the same release -- a revision change, --reconfig, a
    // repair -- registers what its config() registers now: the members the
    // release had and this batch leaves out are withdrawn first, through the
    // removal path, in this transaction (#754; docs/specs/derived-state.md §6). The
    // guard in apply_registration_batch stays for every other batch: it stops
    // another package or release from rewriting part of this group, not the
    // release from rewriting itself.
    std::vector<xvm::RemovedVersion> withdrawn;
    if (const auto left = xvm::members_left_out(candidateDb, registration.batch); !left.empty()) {
        std::vector<xvm::RemovalOperation> operations;
        for (const auto& [target, version] : left)
            operations.push_back({.op = "remove", .name = target, .version = version});
        auto result = xvm::apply_removal_batch(candidateDb, candidateWorkspace, candidateInstalled,
                                               operations, {}, {});
        if (!result) {
            return std::unexpected(XpkgXvmMetadataError{
                std::in_place_type<xvm::RemovalError>,
                std::move(result.error()),
            });
        }
        withdrawn = std::move(result->removed);
    }

    std::vector<xvm::RegisteredMember> registered;
    std::vector<xvm::DetachedLegacyMember> detachedLegacy;
    if (!registration.batch.nodes.empty()
        || !registration.batch.headers.empty()) {
        auto registrationResult = xvm::apply_registration_batch(
            candidateDb,
            candidateWorkspace,
            candidateInstalled,
            registration.batch,
            &detachedLegacy);
        if (!registrationResult) {
            return std::unexpected(XpkgXvmMetadataError{
                std::in_place_type<xvm::RegistrationError>,
                std::move(registrationResult.error()),
            });
        }
        registered = std::move(*registrationResult);
    }

    normalize_scope_metadata(candidateWorkspace, candidateInstalled);
    db.swap(candidateDb);
    workspace.swap(candidateWorkspace);
    installed.swap(candidateInstalled);
    return XpkgXvmMetadataResult{
        .removal = std::move(*removal),
        .registered = std::move(registered),
        .detachedLegacy = std::move(detachedLegacy),
        .withdrawn = std::move(withdrawn),
        .effects = registration.effects,
    };
}


void normalize_scope_metadata(xvm::Workspace& active, xvm::WorkspaceInstalled& installed) {
    // As a SubOS's file states them: a version in use is one it has, each list sorted, nothing empty.
    std::erase_if(active, [](const auto& one) { return one.second.empty(); });
    for (const auto& [target, version] : active)
        if (auto& has = installed[target]; !std::ranges::contains(has, version)) has.push_back(version);
    for (auto& [target, versions] : installed) std::ranges::sort(versions);
    std::erase_if(installed, [](const auto& one) { return one.second.empty(); });
}


std::expected<void, std::string> cleanup_removed_xvm_library_artifacts(
    const std::filesystem::path& libDir, const xvm::VersionDB& dbBeforeRemoval,
    const xvm::VersionDB& currentDb, const xvm::RemovalBatchResult& removalResult,
    std::span<const xvm::materialize::AssetClaim> claims) {
    auto destinationName = [](const std::string& target, const xvm::VInfo& info,
                              const xvm::VData& data) {
        if (!data.destinationName.empty()) {
            return data.destinationName;
        }
        if (!info.filename.empty())
            return info.filename;
        return target;
    };

    std::set<std::string> destinations;
    for (const auto& removed : removalResult.removed) {
        auto targetIt = dbBeforeRemoval.find(removed.target);
        if (targetIt == dbBeforeRemoval.end())
            continue;
        auto versionIt = targetIt->second.versions.find(removed.version);
        if (versionIt == targetIt->second.versions.end())
            continue;
        const auto& data = versionIt->second;
        const auto kind = data.kind.empty() ? targetIt->second.type : data.kind;
        if (kind != "lib")
            continue;
        destinations.insert(destinationName(removed.target, targetIt->second, data));
    }

    for (const auto& name : destinations) {
        const auto hasSurvivingOwner = std::ranges::any_of(currentDb, [&](const auto& targetEntry) {
            return std::ranges::any_of(targetEntry.second.versions, [&](const auto& versionEntry) {
                const auto& data = versionEntry.second;
                const auto kind = data.kind.empty() ? targetEntry.second.type : data.kind;
                return kind == "lib" &&
                       destinationName(targetEntry.first, targetEntry.second, data) == name;
            });
        });
        if (hasSurvivingOwner)
            continue;

        const auto destination = libDir / name;
        const auto claim = std::ranges::find_if(
            claims, [&](const auto& proof) { return proof.destination == destination; });
        std::vector<xvm::materialize::AssetChange> changes{
            {claim == claims.end() ? std::filesystem::path{} : claim->source, destination, true}};
        auto prepared =
            xvm::materialize::preflight_materialization(changes, claims, libDir.parent_path());
        if (!prepared)
            return std::unexpected(prepared.error());
        auto applied = prepared->execute();
        if (!applied)
            return std::unexpected(applied.error());
        if (auto committed = applied->commit(); !committed)
            return committed;
    }
    return {};
}

std::expected<void, std::string> cleanup_removed_xvm_program_artifacts(
    const std::filesystem::path& binDir, const xvm::VersionDB& dbBeforeRemoval,
    const xvm::VersionDB& currentDb, const xvm::WorkspaceInstalled& installed,
    const xvm::RemovalBatchResult& removalResult) {
    std::set<std::string> removedPrograms;
    for (const auto& removed : removalResult.removed) {
        auto targetIt = dbBeforeRemoval.find(removed.target);
        if (targetIt == dbBeforeRemoval.end())
            continue;
        auto versionIt = targetIt->second.versions.find(removed.version);
        if (versionIt == targetIt->second.versions.end())
            continue;
        const auto kind =
            versionIt->second.kind.empty() ? targetIt->second.type : versionIt->second.kind;
        if (kind == "program") {
            removedPrograms.insert(removed.target);
        }
    }

    for (const auto& target : removedPrograms) {
        if (xvm::has_usable_workspace_version(currentDb, installed, target)) {
            continue;
        }
        const auto shimPath = binDir / xvm::shim_filename(target);
        std::error_code ec;
        if (!std::filesystem::exists(shimPath, ec) && !std::filesystem::is_symlink(shimPath, ec)) {
            continue;
        }
        return std::unexpected("program shim cleanup requires sync_shim_tables: " +
                               shimPath.string());
    }
    return {};
}

// The third member of the cleanup family, missing since declared assets
// shipped in 2026.7.27.0 (openxlings/xlings#423).
//
// `cleanup_removed_xvm_library_artifacts` handles `kind == "lib"` and
// `cleanup_removed_xvm_program_artifacts` handles `kind == "program"`. Both
// iterate `removalResult.removed`, which -- because a declared asset IS a
// member of the release and `purgeSelection` deletes every member -- lists
// every leaked asset by name. Both then `continue` past them. So the data
// needed to clean the sysroot flowed right past the two functions that skip
// it, and a removal that reclaimed nothing printed exactly what one that
// reclaimed everything prints.
//
// Measured on the reporter's home before the fix: `glib` left 274 header
// links and 5 pkg-config links behind; `libxkbcommon` left 6, in two
// different subos, pointing at a payload that no longer existed.
//
// What to do with each destination is `reclaim_declared_assets`'s decision,
// shared with the detach and `use` paths. All this adds is the question of
// which destinations are being given up.
std::expected<void, std::string> cleanup_removed_xvm_file_artifacts(
    const std::filesystem::path& subosDir, const std::filesystem::path& payloadRoot,
    const xvm::VersionDB& dbBeforeRemoval, const xvm::VersionDB& currentDb,
    const xvm::Workspace& currentWorkspace, const xvm::RemovalBatchResult& removalResult,
    std::span<const xvm::materialize::AssetClaim> claims) {
    std::set<std::string> removedDestinations;
    for (const auto& removed : removalResult.removed) {
        auto targetIt = dbBeforeRemoval.find(removed.target);
        if (targetIt == dbBeforeRemoval.end())
            continue;
        auto versionIt = targetIt->second.versions.find(removed.version);
        if (versionIt == targetIt->second.versions.end())
            continue;
        const auto& data = versionIt->second;
        if (xvm::effective_kind(targetIt->second, data) != "files")
            continue;
        // Re-checked rather than trusted: a hand-edited record must not be
        // able to steer a delete outside the subos.
        if (!xvm::is_permitted_file_destination(data.fileDst))
            continue;
        removedDestinations.insert(data.fileDst);
    }
    return xvm::reclaim_declared_assets(subosDir, payloadRoot, removedDestinations, currentDb,
                                        currentWorkspace, claims);
}

// What an extraction failure means on the wire.
//
// `ExtractError::kind` used to stop here: every extraction failure reached the
// client as E_INTERNAL with no hint, so "the archive is corrupt, retry and it
// re-downloads" and "your disk is full" were the same event (#376). The kind
// was already computed; it was simply dropped.
//
// No new ErrorCode is minted. The three existing ones cover the practical
// cases, and adding a wire code is a compatibility event for every consumer.
ExtractWireError extract_wire_error_(const ExtractError& error) {
    switch (error.kind) {
        case ExtractErrorKind::InvalidInputArchive:
            // The hint states what `evict_invalid_archive_cache_` just did, so
            // "retry" is actionable rather than hopeful.
            return { "E_INVALID_INPUT",
                     "the archive is corrupt or contains unsupported entries; "
                     "its cache entry was dropped, so a retry re-downloads it" };
        // A write failure is classified by its errno (extract.cppm). Each
        // class asks for one thing; "check free space and permissions" for
        // every one of them sent a user with a full disk and a user whose
        // filesystem refuses hard links to the same wrong place.
        case ExtractErrorKind::NoSpace:
            return { "E_DISK_FULL",
                     "free space on the filesystem that holds the xlings home, then retry" };
        case ExtractErrorKind::PermissionDenied:
            return { "E_PERMISSION",
                     "the file named above could not be written: check the owner and "
                     "permissions of its directory (one left by a `sudo` install is a common cause)" };
        case ExtractErrorKind::LocalWriteFailure:
            return { "E_INTERNAL",
                     "the file named above could not be written; the reason is in parentheses" };
        default:
            return { "E_INTERNAL", "" };
    }
}

bool evict_invalid_archive_cache_(
        const std::filesystem::path& archive,
        const ExtractError& error) {
    if (error.kind != ExtractErrorKind::InvalidInputArchive) return false;
    std::error_code ec;
    bool removed = std::filesystem::remove(archive, ec);
    auto sidecar = archive;
    sidecar += ".meta";
    ec.clear();
    std::filesystem::remove(sidecar, ec);
    return removed;
}

namespace detail_ {

// Recover `<dataDir>/xpkgs/<store>/<version>` from a version record's
// (already-expanded) `path`, when there is no recipe left to re-derive it
// from `PackageMatch`. One parser for store paths: `coordinate_from_payload_path`
// (xvm/owner.cpp) already does the right-to-left "two components after the
// LAST xpkgs" walk and is used by five other files; this just re-encodes its
// answer back into a directory with the same `-x-` join `package_store_name`
// writes, rather than re-deriving the cut here a second time.
std::optional<std::filesystem::path> store_version_dir_from_recorded_path_(
        const std::string& expandedPath,
        const std::filesystem::path& dataDir) {
    auto coord = xvm::coordinate_from_payload_path(expandedPath);
    if (!coord) return std::nullopt;
    return dataDir / "xpkgs" / package_store_name(coord->ns, coord->package)
        / coord->version;
}

// What an extraction tells the user while it runs (X3) and once it is done.
// The installer reported Extracting once, at the start; a payload that takes
// minutes to unpack on a slow phone was then indistinguishable from a hang.
// Progress is forwarded each time another percent of the archive is read;
// how often a frontend shows it is the frontend's choice.
ExtractOptions extract_options_(const std::function<void(const InstallStatus&)>& onStatus,
                                const std::string& name) {
    ExtractOptions options;
    options.faithful = Config::made_for_elsewhere();
    options.copyFileSymlinksWhenUnavailable = luban::platform::on_windows() && !options.faithful;
    if (onStatus) {
        options.onProgress = [&onStatus, name](const ExtractProgress& p) {
            const auto fraction = static_cast<float>(p.consumed) / static_cast<float>(p.total);
            InstallStatus status;
            status.name = name;
            status.phase = InstallPhase::Extracting;
            status.progress = fraction;
            status.message = std::format("extracting {}%", static_cast<int>(fraction * 100.0f));
            onStatus(status);
        };
    }
    options.onNote = [name](std::string_view note) { log::debug("{}: {}", name, note); };
    return options;
}

std::filesystem::path hook_log_path_(std::string_view coordinate,
                                     std::string_view version,
                                     std::string_view hook) {
    if (!luban::platform::is_tui_mode()) {
        if (log::get_level() <= log::Level::Debug) return {};
        if (const char* e = xlings::utils::env_cstr("XLINGS_HOOK_OUTPUT");
            e && std::string_view(e) == "inherit") {
            return {};
        }
    }
    auto file = std::format("{}@{}.{}.log", coordinate, version, hook);
    for (auto& c : file) {
        if (c == ':' || c == '/' || c == '\\') c = '-';
    }
    auto dir = Config::paths().homeDir / "logs" / "hooks";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / file;
}

std::string log_last_line_(const std::filesystem::path& log, std::size_t maxBytes) {
    std::ifstream in(log, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    const auto size = static_cast<std::int64_t>(in.tellg());
    const std::int64_t window = 4096;
    in.seekg(std::max<std::int64_t>(0, size - window));
    std::string tail((std::istreambuf_iterator<char>(in)), {});

    // A progress bar redraws with '\r'; its last state is the line that
    // counts, so '\r' ends a line too.
    std::string line;
    std::size_t end = tail.size();
    while (end > 0) {
        auto start = tail.find_last_of("\r\n", end - 1);
        auto from = start == std::string::npos ? 0 : start + 1;
        std::string candidate;
        for (auto i = from; i < end; ++i) {
            const auto ch = static_cast<unsigned char>(tail[i]);
            if (ch >= 0x20 && ch != 0x7f) candidate.push_back(static_cast<char>(ch));
        }
        while (!candidate.empty() && candidate.back() == ' ') candidate.pop_back();
        std::size_t lead = 0;
        while (lead < candidate.size() && candidate[lead] == ' ') ++lead;
        candidate.erase(0, lead);
        // The header libxpkg writes names the hook, which the status line
        // already does.
        if (!candidate.empty() && !candidate.starts_with("# ")) {
            line = std::move(candidate);
            break;
        }
        if (start == std::string::npos) break;
        end = start;
    }
    if (line.size() > maxBytes) {
        auto cut = maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xc0) == 0x80) --cut;
        line.resize(cut);
        line += "...";
    }
    return line;
}

HookHeartbeat_::HookHeartbeat_(std::function<void(const InstallStatus&)> onStatus,
                               std::string name, std::string planKey,
                               std::string hook, std::filesystem::path log) {
    int firstSec = 10, everySec = 30;
    if (const char* e = xlings::utils::env_cstr("XLINGS_HOOK_HEARTBEAT"); e && *e) {
        std::string_view v = e;
        if (v == "off" || v == "0") return;
        if (auto colon = v.find(':'); colon != std::string_view::npos) {
            int a = 0, b = 0;
            auto [p1, e1] = std::from_chars(v.data(), v.data() + colon, a);
            auto [p2, e2] = std::from_chars(v.data() + colon + 1, v.data() + v.size(), b);
            if (e1 == std::errc{} && e2 == std::errc{} && a > 0 && b > 0) {
                firstSec = a;
                everySec = b;
            }
        }
    }
    told_.emplace(log);
    if (!onStatus) return;
    thread_ = std::thread([this, onStatus = std::move(onStatus),
                           name = std::move(name), planKey = std::move(planKey),
                           hook = std::move(hook), log = std::move(log),
                           firstSec, everySec] {
        const auto start = std::chrono::steady_clock::now();
        auto next = start + std::chrono::seconds(firstSec);
        std::unique_lock lock(mutex_);
        while (!cv_.wait_until(lock, next, [this] { return stop_; })) {
            const auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - start).count();
            auto elapsed = secs < 60 ? std::format("{}s", secs)
                                     : std::format("{}m{:02}s", secs / 60, secs % 60);
            auto last = log.empty() ? std::string{} : log_last_line_(log);
            InstallStatus status;
            status.name = name;
            // Set explicitly: the forwarding wrapper's key belongs to the
            // installing thread.
            status.planKey = planKey;
            status.phase = InstallPhase::Installing;
            status.message = last.empty()
                ? std::format("{} hook running {}", hook, elapsed)
                : std::format("{} hook running {}: {}", hook, elapsed, last);
            lock.unlock();
            onStatus(status);
            lock.lock();
            next += std::chrono::seconds(everySec);
        }
    });
}

HookHeartbeat_::~HookHeartbeat_() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

std::string format_hook_failure(
        std::string_view hookName,
        const mcpplibs::xpkg::HookResult& result,
        const std::filesystem::path& log) {
    auto trim = [](std::string_view text) {
        while (!text.empty()
               && std::isspace(static_cast<unsigned char>(text.front()))) {
            text.remove_prefix(1);
        }
        while (!text.empty()
               && std::isspace(static_cast<unsigned char>(text.back()))) {
            text.remove_suffix(1);
        }
        return text;
    };

    auto error = trim(result.error);
    auto output = trim(result.output);
    // A hook run with a log starts it with "# <hook> hook of <pkg>@<ver>",
    // which this message's first line already says.
    if (!log.empty() && output.starts_with("# ")) {
        auto nl = output.find('\n');
        output = trim(nl == std::string_view::npos ? std::string_view{}
                                                   : output.substr(nl + 1));
    }
    std::string message = std::format("{} hook failed", hookName);
    if (!error.empty()) {
        message += ": ";
        message.append(error);
    }
    if (!output.empty() && output != error) {
        // The tail is what identifies a failure; the whole record is in the
        // log, and 16 KB of an archiver's listing in an error helps nobody.
        constexpr std::size_t kTailLines = 20;
        std::size_t cut = output.size();
        std::size_t lines = 0;
        while (cut > 0 && lines < kTailLines) {
            auto nl = output.rfind('\n', cut - 1);
            ++lines;
            if (nl == std::string_view::npos) { cut = 0; break; }
            cut = nl;
        }
        message.push_back('\n');
        if (cut > 0) message.append("...\n");
        message.append(cut > 0 ? output.substr(cut + 1) : output);
    }
    if (!log.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(log, ec)) {
            message.append(std::format("\n  full log: {}", log.string()));
        }
    }
    return message;
}

bool dep_version_matches_(std::string_view nodeVersion,
                          std::string_view depVersion) {
    if (depVersion.empty()) return true;
    if (nodeVersion == depVersion) return true;
    return semver::satisfies_expr(nodeVersion, depVersion);
}

std::filesystem::path
configure_xpkg_execution_artifact_paths_(
        mcpplibs::xpkg::ExecutionContext& context) {
    return configure_hook_artifact_paths(context);
}

void configure_dependency_store_roots_(
        mcpplibs::xpkg::ExecutionContext& context,
        const std::filesystem::path& selectedStore) {
    configure_hook_dependency_stores(context, selectedStore);
}

std::string pkgindex_root_for_(const std::filesystem::path& pkgFile, bool* outHasLibs) {
    return pkgindex_root_for(pkgFile, outHasLibs);
}

bool executing_provider_owns_no_version(
        const xvm::VersionDB& db,
        std::string_view target,
        std::string_view executingProvider,
        const std::filesystem::path& payloadDir) {
    if (executingProvider.empty()) return false;
    auto it = db.find(std::string(target));
    if (it == db.end()) return true;
    const auto root = xvm::normalized_payload_path(payloadDir.string());
    for (const auto& [_, data] : it->second.versions) {
        if (data.bindingGroup) {
            if (data.bindingGroup->provider == executingProvider) return false;
            continue;
        }
        // An owner-less record whose payload is this package's own directory
        // IS this package's registration -- one written before providers
        // were recorded. "No record names me" and "an older record of mine
        // exists" used to be the same answer here, and the wrong one sent a
        // fully registered claude down the "registers no xvm version" path.
        if (xvm::payload_path_covers(
                root, xvm::normalized_payload_path(data.path))) {
            return false;
        }
    }
    return true;
}

std::string effective_store_name_(std::string_view namespaceName, std::string_view name) {
    return package_store_name(namespaceName, name);
}

std::string effective_store_name_(const PlanNode& node) {
    return effective_store_name_(node.namespaceName, node.name);
}

std::string effective_store_name_(const PackageMatch& match) {
    return effective_store_name_(match.namespaceName, match.name);
}

std::string version_namespace_(std::string_view namespaceName) {
    // The default index is the entry NAMED `xim`, never the entry in
    // position 0. #575 made the sync side say so; this was the last place
    // that still read `index_repos.front()`, and it decided something far
    // more permanent than a download directory: the spelling of every
    // version key this package will ever write. One `index use` or
    // `config --index-repo` moved the default entry down the array, and from
    // then on the same package keyed its versions two ways on one machine.
    if (namespaceName.empty()
        || namespaceName == Config::DEFAULT_INDEX_REPO_NAME) {
        return {};
    }
    return std::string(namespaceName);
}

std::string effective_version_namespace_(
        const xvm::VersionDB& db,
        std::string_view namespaceName,
        std::string_view name,
        std::string_view canonicalName,
        std::string_view version,
        const std::filesystem::path& payloadDir) {
    // What is already on disk wins. A release this provider registered
    // before keeps the spelling of those records, whatever today's verdict
    // says, so a reinstall lands on the same keys instead of minting a second
    // set beside them -- and a removal asks for the keys that exist. Only a
    // release nobody has registered takes the verdict.
    const auto provider = canonicalName.empty()
        ? canonical_package_name(namespaceName, name)
        : std::string(canonicalName);
    if (const auto recorded = xvm::registered_namespace_for(
            db, provider, std::string(version), std::string(name),
            payloadDir.string())) {
        return *recorded;
    }
    return version_namespace_(namespaceName);
}

std::string effective_version_namespace_(
        const xvm::VersionDB& db,
        const PlanNode& node,
        const std::filesystem::path& dataDir) {
    const auto payloadDir = node_payload_path(node, dataDir);
    return effective_version_namespace_(
        db, node.namespaceName, node.name, node.canonicalName, node.version_key(),
        payloadDir);
}

bool planned_(const InstallPlan& plan, const std::string& key) {
    return std::ranges::any_of(plan.nodes, [&](const PlanNode& node) { return plan_key_(node) == key; });
}

bool relies_on_(const InstallPlan& plan, const std::string& key, const std::string& on) {
    std::set<std::string> seen;
    std::vector<std::string> next{key};
    while (!next.empty()) {
        const auto one = std::move(next.back());
        next.pop_back();
        if (!seen.insert(one).second) continue;
        const auto node = std::ranges::find_if(plan.nodes, [&](const PlanNode& n) { return plan_key_(n) == one; });
        if (node == plan.nodes.end()) continue;
        for (const auto& spec : node->deps)
            if (const auto* dep = dep_node_for_(plan, *node, spec)) next.push_back(plan_key_(*dep));
    }
    return key != on && seen.contains(on);
}

std::string plan_key_(const PlanNode& node) {
    auto name = node.canonicalName.empty()
        ? canonical_package_name(node.namespaceName, node.name)
        : node.canonicalName;
    if (node.version.empty()) return name;
    return name + "@" + node.version_key();
}

// The plan node that `consumer`'s dependency `spec` resolved to.
//
// The resolver chose it and recorded the choice as an edge; this reads the
// edge. It used to be re-derived here by matching `spec` against every node's
// name and taking the FIRST hit -- so with `scode:ncurses` and `xim:ncurses`
// both in one plan, which one a consumer's bare `ncurses` got depended on the
// order the plan happened to be walked in.
//
// A plan with no edges (hand-built by a test, or by a caller that skipped
// resolve()) still gets the old name match, which is right exactly when the
// name is unique in the plan.
const PlanNode* dep_node_for_(const InstallPlan& plan, const PlanNode& consumer,
                              std::string_view spec) {
    for (const auto& edge : consumer.depEdges) {
        if (edge.spec != spec) continue;
        for (const auto& candidate : plan.nodes) {
            if (plan_key_(candidate) == edge.nodeKey) return &candidate;
        }
        // An edge to a node the plan does not hold is a resolver defect;
        // guessing by name here would hide it behind a plausible answer.
        return nullptr;
    }

    auto at = spec.find('@');
    auto baseRef = at == std::string_view::npos ? spec : spec.substr(0, at);
    auto version = at == std::string_view::npos ? std::string_view{} : spec.substr(at + 1);
    auto colon = baseRef.find(':');
    auto ns = colon == std::string_view::npos ? std::string_view{} : baseRef.substr(0, colon);
    auto bare = colon == std::string_view::npos ? baseRef : baseRef.substr(colon + 1);
    for (const auto& candidate : plan.nodes) {
        bool match = candidate.canonicalName == baseRef
                  || candidate.name == bare
                  || candidate.rawName == spec;
        if (!ns.empty()) match = match && candidate.namespaceName == ns;
        if (!match || !dep_version_matches_(candidate.version, std::string(version))) continue;
        return &candidate;
    }
    return nullptr;
}

std::filesystem::path data_root_for_(const std::filesystem::path& targetRoot) {
    if (targetRoot.filename() == "xpkgs") return targetRoot.parent_path();
    return targetRoot;
}

std::filesystem::path runtime_dir_(const PlanNode& node,
                                   const std::filesystem::path& fallbackDataDir) {
    auto targetRoot = node.storeRoot.empty() ? (fallbackDataDir / "xpkgs") : node.storeRoot;
    auto dataRoot = data_root_for_(targetRoot);
    return Config::downloads_dir(dataRoot);
}

std::expected<void, std::string>
save_resolution_(const PlanNode& node, const mcpplibs::xpkg::ExecutionContext& ctx, std::string sha256) {
    namespace fs = std::filesystem;
    try {
        for (const auto& spec : node.runtime_deps) {
            if (!ctx.resolved_deps.contains(spec)) {
                return std::unexpected("missing resolved runtime dependency: " + spec);
            }
        }
        std::error_code ec;
        const auto payload = fs::symlink_status(ctx.install_dir, ec);
        if (ec || !fs::is_directory(payload)) {
            return std::unexpected("cannot record resolution in a non-directory payload: " +
                                   ctx.install_dir.string());
        }
        const auto path = ctx.install_dir / ".xlings-resolution.json";
        const auto status = fs::symlink_status(path, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) {
            return std::unexpected("cannot inspect resolution record: " + ec.message());
        }
        if (status.type() != fs::file_type::not_found && !fs::is_regular_file(status)) {
            return std::unexpected("resolution record is not a regular file: " + path.string());
        }
        nlohmann::json record;
        const auto identity = node.canonicalName.empty()
                                  ? configured_identity(node.namespaceName, node.name, node.version_key())
                                  : std::format("{}@{}", node.canonicalName, node.version_key());
        record["package"] = identity;
        // What the archive was checked against: the lock's proof that the same bytes come again.
        if (!sha256.empty()) record["sha256"] = sha256;
        record["deps"] = nlohmann::json::array();
        // As its record has it: a dependency may be of another platform (what starts an image is).
        const auto version_of = [](const mcpplibs::xpkg::ResolvedDep& dep) {
            return platforms::key(platforms::split(fs::path(dep.install_dir).filename().string()).platform, dep.version);
        };
        std::vector<std::string> specs;
        for (const auto& [spec, dep] : ctx.resolved_deps) {
            specs.push_back(spec);
        }
        std::ranges::sort(specs);
        for (const auto& spec : specs) {
            const auto& dep = ctx.resolved_deps.at(spec);
            const auto edge = std::ranges::find_if(node.depEdges, [&](const auto& e) {
                return e.spec == spec && e.kind == DepKind::Runtime;
            });
            record["deps"].push_back({{"spec", dep.spec},
                                      {"name", dep.name},
                                      {"version", version_of(dep)},
                                      {"install_dir", dep.install_dir},
                                      {"libdirs", dep.libdirs},
                                      {"source", dep.source},
                                      // How the dependent is bound to it (libxpkg 0.0.73): the
                                      // graph of the home is read from these records.
                                      {"bind", edge != node.depEdges.end() && !edge->bind.empty() ? edge->bind : "bound"}});
        }
        // The family this package provides (design 2026-12-25 §12.1): the home's run-time links are made
        // from these records (xlings::abi), relative to the payload so that it holds wherever the home lies.
        if (abi::states_family(node.name, node.exports.abi))
            record["runtime"] = {{"abi", node.exports.abi}, {"libdirs", node.exports.libdirs}};
        // What the runtime's loader serves to every process by name (libxpkg
        // 0.0.76): the ABI layer writes the loader's cache from these records
        // (xlings::abi::host_cache), as the version graph is read from them.
        if (!node.exports.host_libdirs.empty()) {
            auto dirs = nlohmann::json::array();
            for (const auto& d : node.exports.host_libdirs) dirs.push_back((ctx.install_dir / d).generic_string());
            record["host_libdirs"] = std::move(dirs);
        }
        luban::platform::write_file_atomic(path.string(), record.dump(2) + "\n");
        return {};
    } catch (const std::exception& error) {
        return std::unexpected("cannot record payload resolution: " + std::string(error.what()));
    }
}

// <dir>/<name>.lua of a recipe in an index: where its kept copy goes under
// the payload's .xpkg/pkgs/ (kept_recipe).
std::filesystem::path kept_recipe_rel_(const std::filesystem::path& recipe) {
    const auto dir = recipe.parent_path().filename();
    return (dir.empty() ? std::filesystem::path("x") : dir) / recipe.filename();
}

// The libs directory of the index a recipe is read from (the one its hooks
// get), or empty when that index has none.
std::filesystem::path index_libs_of_(const std::filesystem::path& recipe) {
    bool hasLibs = false;
    const auto root = pkgindex_root_for(recipe, &hasLibs);
    return hasLibs ? std::filesystem::path(root) / "libs" : std::filesystem::path{};
}

std::expected<void, std::string>
save_xpkg_snapshot_(const std::filesystem::path& sourcePkgFile,
                    const std::filesystem::path& installDir) {
    namespace fs = std::filesystem;
    std::error_code ec;

    if (sourcePkgFile.empty()
        || !fs::exists(sourcePkgFile, ec)
        || !fs::is_regular_file(sourcePkgFile, ec)) {
        return std::unexpected(
            std::format("xpkg snapshot source not found: {}", sourcePkgFile.string()));
    }

    fs::create_directories(installDir, ec);
    if (ec) {
        return std::unexpected(
            std::format("failed to create install dir for xpkg snapshot: {}", ec.message()));
    }

    // Run from the kept recipe itself: it is already what it keeps.
    const auto keptRoot = installDir / std::string(kKeptIndexDir);
    const auto rel = sourcePkgFile.lexically_relative(keptRoot);
    if (!rel.empty() && *rel.begin() != "..") return {};

    // The recipe as it ran: with the template its index declares appended
    // (index-compat.json `recipes.template`, design 2026-11-27 §9.8), and the
    // index libs it imports (§20.1), so a removal read from the payload has
    // the hooks and the libs the install had.
    auto text = mcpplibs::xpkg::recipe_text(sourcePkgFile);
    if (!text) {
        return std::unexpected(
            std::format("failed to read the recipe {} for its snapshot: {}",
                        sourcePkgFile.string(), text.error()));
    }
    return keep_recipe(installDir, *text, kept_recipe_rel_(sourcePkgFile), index_libs_of_(sourcePkgFile));
}

std::expected<std::filesystem::path, std::string>
uninstall_xpkg_file_(const std::filesystem::path& indexPkgFile, const std::filesystem::path& installDir) {
    namespace fs = std::filesystem;
    const auto found = kept_recipe(installDir);
    if (!found) return std::unexpected(found.error());
    if (!*found) return indexPkgFile;
    const auto kept = **found;
    if (kept.filename() != kLegacyKeptRecipe) return kept;
    // A payload a client before §20.1 installed kept the recipe alone. Brought
    // forward once, with the libs of the package's index now (the best this
    // client can know of them); a payload it cannot write keeps the old file,
    // whose missing libs now fail the hook that calls them instead of
    // succeeding silently.
    std::string text;
    try {
        text = luban::platform::read_file_to_string(kept.string());
    } catch (const std::exception& e) {
        return std::unexpected(std::format("cannot read the kept recipe at {}: {}", kept.string(), e.what()));
    }
    const auto rel = indexPkgFile.empty() ? fs::path("x") / "recipe.lua" : kept_recipe_rel_(indexPkgFile);
    if (auto moved = keep_recipe(installDir, text, rel, indexPkgFile.empty() ? fs::path{} : index_libs_of_(indexPkgFile));
        !moved) {
        log::debug("the kept recipe of {} stays in the previous layout: {}", installDir.string(), moved.error());
        return kept;
    }
    const auto now = kept_recipe(installDir);
    if (!now) return std::unexpected(now.error());
    return now->value_or(kept);
}

bool is_archive_(const std::filesystem::path& path) {
    auto filename = path.filename().string();
    return filename.ends_with(".tar")
        || filename.ends_with(".tar.gz")
        || filename.ends_with(".tar.xz")
        || filename.ends_with(".tar.bz2")
        || filename.ends_with(".tgz")
        || filename.ends_with(".zip");
}

std::string detect_arch_() {
    return Config::system().arch;
}

std::string default_res_server_() {
    auto server = Config::resource_server();
    if (!server.empty()) return server;
    return "https://github.com/xlings-res";
}

std::string build_xlings_res_url_with_server_(std::string_view server,
                                              std::string_view pkgName,
                                              std::string_view version,
                                              std::string_view platform) {
    auto ext = std::string(platform) == "windows" ? "zip" : "tar.gz";
    return std::format("{}/{}/releases/download/{}/{}-{}-{}-{}.{}",
                       server,
                       pkgName,
                       version,
                       pkgName,
                       version,
                       platform,
                       detect_arch_(),
                       ext);
}

std::string build_xlings_res_url_(std::string_view pkgName,
                                  std::string_view version,
                                  std::string_view platform) {
    return build_xlings_res_url_with_server_(default_res_server_(), pkgName, version, platform);
}

std::vector<std::string> build_xlings_res_fallback_urls_(std::string_view pkgName,
                                                         std::string_view version,
                                                         std::string_view platform) {
    auto selected = default_res_server_();
    auto candidates = Config::resource_servers_with_cross_region();
    std::vector<std::string> fallbacks;
    for (auto& server : candidates) {
        if (server != selected) {
            fallbacks.push_back(
                build_xlings_res_url_with_server_(server, pkgName, version, platform));
        }
    }
    return fallbacks;
}

std::expected<DownloadResource_, std::string> resolve_download_resource_(
        const mcpplibs::xpkg::PlatformMatrix& matrix,
        std::string_view name,
        std::string_view requestedVersion,
        std::string_view platform,
        std::string_view arch,
        std::string_view preferredMirror) {
    auto resolved = mcpplibs::xpkg::resolve_resource(matrix, {
        .name = std::string(name),
        .version = std::string(requestedVersion),
        .platform = std::string(platform),
        .arch = std::string(arch),
    });
    if (!resolved) return std::unexpected(resolved.error());

    DownloadResource_ result {
        .version = resolved->version,
        .url = resolved->url,
        .sha256 = resolved->sha256,
        .mirrors = resolved->mirrors,
        .useResFallbacks = resolved->kind
            == mcpplibs::xpkg::SourceKind::XlingsRes,
        .strip = resolved->strip,
    };
    if (result.useResFallbacks) {
        result.url = build_xlings_res_url_(name, result.version, platform);
    }

    auto preferred = preferredMirror.empty()
        ? std::string_view{"GLOBAL"}
        : preferredMirror;
    if (auto it = result.mirrors.find(std::string(preferred));
            it != result.mirrors.end()) {
        result.url = it->second;
    }
    if (result.url.empty())
        return std::unexpected("resolved resource URL is empty");
    return result;
}

bool has_directory_entries_(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return false;
    return std::filesystem::directory_iterator(dir, ec) != std::default_sentinel;
}

bool stage_extracted_payload_(const std::filesystem::path& extractRoot,
                              const std::filesystem::path& installDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(extractRoot, ec) || !fs::is_directory(extractRoot, ec)) return false;

    std::vector<fs::path> entries;
    for (fs::directory_iterator it(extractRoot, ec);
         !ec && it != std::default_sentinel; it.increment(ec)) {
        entries.push_back(it->path());
    }
    if (ec || entries.empty()) return false;

    if (fs::exists(installDir, ec)) {
        if (fs::is_empty(installDir, ec)) {
            ec.clear();
            fs::remove_all(installDir, ec);
            if (ec) return false;
        } else {
            return true;
        }
    }

    fs::create_directories(installDir, ec);
    if (ec) return false;

    // Every entry of extractRoot is staged as-is, archive top-level
    // directory included: xpkg-manifest-v1 §6 is explicit that a hookless
    // install's layout is the archive's own, unstripped. There used to be
    // a branch here that collapsed a single top-level directory onto
    // installDir directly -- dead code as long as extractRoot was the
    // shared runtime directory (a download always sat beside it, so
    // entries.size() was never 1), and wrong now that extractRoot is a
    // private, single-archive extraction where that branch would actually
    // run and strip the very layout this function exists to preserve. See
    // the staging call site for why extractRoot is always private.
    auto move_entry = [&](const fs::path& source) -> bool {
        auto dest = installDir / source.filename();
        fs::rename(source, dest, ec);
        if (!ec) return true;
        ec.clear();
        // The fallback for a rename keeps links as the rename would.
        if (!mcpplibs::os::fs::copy_tree(source, dest)) return false;
        fs::remove_all(source, ec);
        return !ec;
    };

    for (auto& entry : entries) {
        if (!move_entry(entry)) return false;
    }
    return true;
}

std::filesystem::path private_stage_dir_(const std::filesystem::path& runtimeDir,
                                         std::string_view planKey) {
    std::string sanitized;
    sanitized.reserve(planKey.size());
    for (char c : planKey) {
        sanitized += (std::isalnum(static_cast<unsigned char>(c))
                      || c == '-' || c == '.')
            ? c : '_';
    }
    if (sanitized.empty()) sanitized = "pkg";
    return runtimeDir / ".stage"
        / std::format("{}-{}", sanitized, luban::platform::get_pid());
}

// spec "3": the download's content in `installDir` before install() runs
// (design 2026-11-27 §9.7). An archive is extracted in a private directory
// under `runtimeDir` with the entry's `strip` components dropped, then moved
// in -- the path a package without an install hook has always taken; a
// repository's checkout (a git URL) is copied in without its .git, the clone
// staying where downloads are kept for the next pull; any other download is
// copied in under its own name. What `installDir` held is the leftovers of an
// attempt that did not finish (a payload being replaced was set aside before
// this) and goes first.
std::expected<std::filesystem::path, ExtractError> extract_timed_(const std::filesystem::path& archive,
                                                                  const std::filesystem::path& into,
                                                                  const ExtractOptions& options) {
    stages::Timed timed(stages::Stage::Unpack);
    return extract_archive_detailed(archive, into, options);
}

std::expected<void, ExtractError> land_download_(const std::filesystem::path& download,
                                                 const std::filesystem::path& installDir,
                                                 const std::filesystem::path& runtimeDir,
                                                 std::string_view planKey, int strip,
                                                 ExtractOptions options, std::optional<Unpacked> unpacked) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto failed = [&](std::string what) {
        return std::unexpected(ExtractError{write_failure_kind(ec), std::format("{}: {}", what, ec.message())});
    };
    const auto clear = [&]() -> std::expected<void, ExtractError> {
        fs::remove_all(installDir, ec);
        if (ec) return failed(std::format("cannot clear {}", installDir.string()));
        fs::create_directories(installDir, ec);
        if (ec) return failed(std::format("cannot create {}", installDir.string()));
        return {};
    };
    if (!is_archive_(download)) {
        if (strip > 0)
            return std::unexpected(ExtractError{ExtractErrorKind::InvalidInputArchive,
                std::format("strip = {} is for an archive, and {} is not one", strip,
                            download.filename().string())});
        if (auto cleared = clear(); !cleared) return cleared;
        std::error_code kind;
        if (fs::is_directory(download, kind)) {
            for (fs::directory_iterator it(download, ec); !ec && it != std::default_sentinel; it.increment(ec)) {
                if (it->path().filename() == ".git") continue;
                if (auto copied = mcpplibs::os::fs::copy_tree(it->path(), installDir / it->path().filename()); !copied)
                    return failed(std::format("cannot copy {} into {}: {}", it->path().string(), installDir.string(),
                                              copied.error().message()));
            }
            if (ec) return failed(std::format("cannot read {}", download.string()));
            return {};
        }
        if (auto copied = mcpplibs::os::fs::copy_file(download, installDir / download.filename()); !copied)
            return failed(std::format("cannot copy {} into {}: {}", download.string(), installDir.string(),
                                      copied.error().message()));
        return {};
    }
    const auto stageDir = unpacked ? unpacked->directory : private_stage_dir_(runtimeDir, planKey);
    ScopedStageDir_ stageGuard(stageDir);
    options.strip = strip;
    auto extracted = unpacked ? std::move(unpacked->root) : extract_timed_(download, stageDir, options);
    if (!extracted) return std::unexpected(std::move(extracted).error());
    if (auto cleared = clear(); !cleared) return cleared;
    // Each top-level entry of the extraction is moved in (a rename on the
    // same volume); an empty archive places nothing, and the empty payload
    // is judged after install() like any other.
    for (fs::directory_iterator it(*extracted, ec); !ec && it != std::default_sentinel; it.increment(ec)) {
        const auto dest = installDir / it->path().filename();
        std::error_code move;
        fs::rename(it->path(), dest, move);
        if (move) {
            if (auto copied = mcpplibs::os::fs::copy_tree(it->path(), dest); !copied)
                return failed(std::format("cannot move {} into {}: {}", it->path().filename().string(),
                                          installDir.string(), copied.error().message()));
        }
    }
    if (ec) return failed(std::format("cannot read {}", extracted->string()));
    return {};
}

// What one hook run said to the user (design 2026-11-27 §9.2): its notices,
// for the summary, and the log that has its whole output. With no log file
// (-v, XLINGS_HOOK_OUTPUT=inherit) the output is printed here: before, it
// reached neither the terminal nor a file (E5).
void collect_hook_report_(std::string_view hook, const mcpplibs::xpkg::HookResult& result,
                          const std::filesystem::path& hookLog,
                          std::vector<HookNoticeLine>& notices, std::vector<std::string>& logs) {
    for (const auto& n : result.notices)
        notices.push_back({ .level = n.level, .text = n.text, .hook = std::string(hook) });
    if (!hookLog.empty()) {
        if (std::ranges::find(logs, hookLog.string()) == logs.end()) logs.push_back(hookLog.string());
    } else if (!result.output.empty()) {
        log::println("{}", result.output.ends_with('\n')
            ? std::string_view(result.output).substr(0, result.output.size() - 1)
            : std::string_view(result.output));
    }
}

// A finding (design 2026-11-27 §4): what a check found about a node, which
// does not change its outcome. Each is in `-v` and in
// <home>/logs/findings.ndjson; the command says how many there were.
void record_finding_(std::string_view package, std::string_view version, std::string_view rule,
                     const std::string& text, const std::filesystem::path& payload) {
    log::debug("[{}@{}] {}: {}", package, version, rule, text);
    luban::journal::append_json(Config::paths().homeDir / "logs" / "findings.ndjson",
        {{"ts", luban::journal::utc_now()},
         {"package", package},
         {"version", version}, {"rule", rule}, {"message", text},
         {"payload", payload.generic_string()}});
}

void record_finding_(const PlanNode& node, std::string_view rule, const std::string& text,
                     const std::filesystem::path& payload) {
    record_finding_(node.canonicalName.empty() ? node.name : node.canonicalName, node.version_key(), rule, text,
                    payload);
}

bool normalize_file_install_(const std::filesystem::path& installPath) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(installPath, ec) || !fs::is_regular_file(installPath, ec)) return true;

    auto parent = installPath.parent_path();
    auto fileName = installPath.filename();
    auto tempFile = parent / (fileName.string() + ".xlings.tmp");

    fs::rename(installPath, tempFile, ec);
    if (ec) return false;

    fs::create_directories(installPath, ec);
    if (ec) {
        ec.clear();
        fs::rename(tempFile, installPath, ec);
        return false;
    }

    fs::rename(tempFile, installPath / fileName, ec);
    if (!ec) return true;

    ec.clear();
    if (!mcpplibs::os::fs::copy_file(tempFile, installPath / fileName)) return false;
    fs::remove(tempFile, ec);
    return !ec;
}


}  // namespace detail_

std::vector<std::string> views_choosing(const std::string& target, const std::string& version) {
    namespace fs = std::filesystem;
    std::vector<std::string> users;
    const auto& paths = Config::paths();
    if (!paths.systemLayer.empty()) return users;   // a view itself has no views
    std::error_code ec;
    const auto self = fs::weakly_canonical(paths.homeDir, ec);
    const char* override_ = xlings::utils::env_cstr("XLINGS_ETC_PASSWD");
    std::ifstream passwd(override_ && *override_ ? override_ : "/etc/passwd");
    for (std::string line; std::getline(passwd, line);) {
        std::vector<std::string> f;
        for (std::string_view rest = line;;) {
            const auto colon = rest.find(':');
            f.emplace_back(rest.substr(0, colon));
            if (colon == std::string_view::npos) break;
            rest.remove_prefix(colon + 1);
        }
        if (f.size() < 6 || f[5].empty()) continue;
        const auto view = fs::path(f[5]) / ".xlings";
        if (fs::equivalent(view, self, ec)) continue;
        // Another user's file, unreadable or absent for most: nothing chosen.
        nlohmann::json config;
        try {
            if (!fs::is_regular_file(view / ".xlings.json", ec)) continue;
            config = nlohmann::json::parse(luban::platform::read_file_to_string((view / ".xlings.json").string()), nullptr, false);
        } catch (...) {
            continue;
        }
        if (!config.is_object()) continue;
        const auto entry = config.value("versions", nlohmann::json::object()).value(target, nlohmann::json::object())
                               .value("versions", nlohmann::json::object());
        bool chosen = false;
        for (auto it = entry.begin(); it != entry.end(); ++it) {
            const auto& key = it.key();
            const auto& data = it.value();
            if (!data.is_object() || !xvm::version_key_matches(version, key)) continue;
            const auto layer = data.value("layer", nlohmann::json::object()).value("home", std::string{});
            if (!layer.empty() && fs::weakly_canonical(layer, ec) == self) chosen = true;
        }
        if (chosen) users.push_back(f[0]);
    }
    return users;
}


}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::xim::detail_ {

ScopedCurrentDir_::ScopedCurrentDir_(const std::filesystem::path& newDir) {
    std::error_code ec;
    oldDir_ = std::filesystem::current_path(ec);
    if (ec || newDir.empty()) return;
    std::filesystem::create_directories(newDir, ec);
    if (ec) return;
    std::filesystem::current_path(newDir, ec);
    changed_ = !ec;
}

ScopedCurrentDir_::~ScopedCurrentDir_() {
    if (!changed_) return;
    std::error_code ec;
    std::filesystem::current_path(oldDir_, ec);
}

ScopedStageDir_::ScopedStageDir_(std::filesystem::path dir) : dir_(std::move(dir)) {}

ScopedStageDir_::~ScopedStageDir_() {
    if (dir_.empty()) return;
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
}

} // namespace xlings::xim::detail_

namespace xlings::xim {

Installer::Installer(IndexManager& index) : index_(&index) {}

Installer::Installer(PackageCatalog& catalog) : catalog_(&catalog) {}

std::filesystem::path Installer::locate_dep_install_dir_(const InstallPlan& plan,
                            const PlanNode& consumer,
                            const std::filesystem::path& dataDir,
                            std::string_view depRef) {
    const auto* n = detail_::dep_node_for_(plan, consumer, depRef);
    if (!n) return {};
    return node_payload_path(*n, dataDir);
}

std::expected<std::optional<DownloadTask>, std::string>
archive_task_for(const PlanNode& node, const mcpplibs::xpkg::Package& pkg, std::string_view platform,
                 std::string_view arch, const DownloaderConfig& dlConfig, const std::filesystem::path& dataDir) {
    auto resource = detail_::resolve_download_resource_(
        pkg.xpm, node.name, node.version, platform, arch, dlConfig.preferredMirror);
    if (!resource) {
        // A payload-free package is not a failure, and saying it is was
        // noise on every install of one. `declares_no_download_source`
        // asks the recipe rather than reading libxpkg's error text; see
        // the note on it in compatibility.cppm for why that distinction
        // is load-bearing rather than cosmetic.
        //
        // Nothing else changes for an install: only the DOWNLOAD is skipped.
        // The node still installs, its hooks still run, and the checks that
        // would catch a recipe which merely FORGOT its url -- an empty
        // payload, declared programs that never registered, a failed
        // install hook recording itself -- all still run and all still
        // report.
        if (declares_no_download_source(pkg, find_entry(pkg, platform, node.version), platform))
            return std::optional<DownloadTask>{};
        return std::unexpected(resource.error());
    }

    DownloadTask task;
    task.name = detail_::plan_key_(node);
    task.url = resource->url;
    task.sha256 = resource->sha256;
    task.cacheIdentity = std::format(
        "{}/{}/{}/{}/{}",
        node.name, resource->version, platform, arch,
        resource->useResFallbacks ? "xlings-res" : resource->url);
    task.destDir = detail_::runtime_dir_(node, dataDir);
    task.incoming = detail_::data_root_for_(node.storeRoot.empty() ? dataDir / "xpkgs" : node.storeRoot) / "incoming";
    if (const auto spec = mcpplibs::xpkg::spec_number(pkg.spec); spec && *spec >= 3) task.strip = resource->strip;
    task.package = node.canonicalName.empty()
        ? canonical_package_name(node.namespaceName, node.name) : node.canonicalName;
    task.version = node.version;
    task.host = std::format("{}-{}", platform, mcpplibs::xpkg::normalize_arch(std::string(arch)));

    if (resource->useResFallbacks) {
        task.fallbackUrls = detail_::build_xlings_res_fallback_urls_(
            node.name, resource->version, platform);
    }

    // Add remaining mirrors as fallbacks
    for (auto& [key, mirrorUrl] : resource->mirrors) {
        if (mirrorUrl != resource->url) task.fallbackUrls.push_back(mirrorUrl);
    }
    return std::optional<DownloadTask>(std::move(task));
}

}  // namespace xlings::xim
