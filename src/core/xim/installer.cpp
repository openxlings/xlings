module xlings.core.xim.installer;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import luban.journal;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.compat;
import mcpplibs.xpkg.executor;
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

namespace {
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
           package_store_name(node.namespaceName, node.name) / node.version;
}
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
            .providerVersion = node.version,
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
                .version = xvm::make_ns_version(versionNamespace, node.version),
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
            ? node.version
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

namespace {
void normalize_scope_metadata(xvm::Workspace& active, xvm::WorkspaceInstalled& installed) {
    xvm::SubosWorkspace scope;
    scope.active = active;
    scope.installed = installed;
    const auto saved = xvm::subos_workspace_from_json(xvm::subos_workspace_to_json(scope));
    active = saved.active;
    installed = saved.installed;
}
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
        const std::string_view shimExtension = luban::platform::exe_suffix();
        std::string shimName = target;
        if (!shimExtension.empty() && !shimName.ends_with(shimExtension)) {
            shimName += shimExtension;
        }
        const auto shimPath = binDir / shimName;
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
struct ExtractWireError {
    std::string code;
    std::string hint;
};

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
    options.copyFileSymlinksWhenUnavailable = luban::platform::on_windows();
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
        if (const char* e = std::getenv("XLINGS_HOOK_OUTPUT");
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
    if (const char* e = std::getenv("XLINGS_HOOK_HEARTBEAT"); e && *e) {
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
        db, node.namespaceName, node.name, node.canonicalName, node.version,
        payloadDir);
}

std::string plan_key_(const PlanNode& node) {
    auto name = node.canonicalName.empty()
        ? canonical_package_name(node.namespaceName, node.name)
        : node.canonicalName;
    if (node.version.empty()) return name;
    return name + "@" + node.version;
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
    return dataRoot / "runtimedir";
}

std::expected<void, std::string>
save_resolution_(const PlanNode& node, const mcpplibs::xpkg::ExecutionContext& ctx) {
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
                                  ? configured_identity(node.namespaceName, node.name, node.version)
                                  : std::format("{}@{}", node.canonicalName, node.version);
        record["package"] = identity;
        record["deps"] = nlohmann::json::array();
        std::vector<std::string> specs;
        for (const auto& [spec, dep] : ctx.resolved_deps) {
            specs.push_back(spec);
        }
        std::ranges::sort(specs);
        for (const auto& spec : specs) {
            const auto& dep = ctx.resolved_deps.at(spec);
            record["deps"].push_back({{"spec", dep.spec},
                                      {"name", dep.name},
                                      {"version", dep.version},
                                      {"install_dir", dep.install_dir},
                                      {"libdirs", dep.libdirs},
                                      {"source", dep.source}});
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
    return std::string(luban::platform::build().arch);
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
        fs::copy(source, dest,
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing,
                 ec);
        if (ec) return false;
        ec.clear();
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
std::expected<void, ExtractError> land_download_(const std::filesystem::path& download,
                                                 const std::filesystem::path& installDir,
                                                 const std::filesystem::path& runtimeDir,
                                                 std::string_view planKey, int strip,
                                                 ExtractOptions options) {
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
                std::error_code copy;
                fs::copy(it->path(), installDir / it->path().filename(),
                         fs::copy_options::recursive | fs::copy_options::copy_symlinks, copy);
                if (copy) {
                    ec = copy;
                    return failed(std::format("cannot copy {} into {}", it->path().string(), installDir.string()));
                }
            }
            if (ec) return failed(std::format("cannot read {}", download.string()));
            return {};
        }
        fs::copy_file(download, installDir / download.filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) return failed(std::format("cannot copy {} into {}", download.string(), installDir.string()));
        return {};
    }
    const auto stageDir = private_stage_dir_(runtimeDir, planKey);
    ScopedStageDir_ stageGuard(stageDir);
    options.strip = strip;
    auto extracted = extract_archive_detailed(download, stageDir, options);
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
            move.clear();
            fs::copy(it->path(), dest, fs::copy_options::recursive | fs::copy_options::copy_symlinks, move);
            if (move) {
                ec = move;
                return failed(std::format("cannot move {} into {}", it->path().filename().string(),
                                          installDir.string()));
            }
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
    record_finding_(node.canonicalName.empty() ? node.name : node.canonicalName, node.version, rule, text,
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
    fs::copy_file(tempFile, installPath / fileName, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    ec.clear();
    fs::remove(tempFile, ec);
    return !ec;
}

// Distinguishes "read fine, and the workspace is genuinely empty" from
// "could not be read". A caller that has other evidence this file OUGHT to
// contain something (its own scan found this exact subos pinning a version)
// needs that distinction: nullopt says "do not trust the empty result you
// would otherwise get".
//
// The same rule now applies to the two other places that read a workspace --
// `Config::read_workspace_file_` and `xvm::ProjectContribution::readable`.
// Three independent rediscoveries of one rule is what a missing rule looks
// like; see .agents/docs/2026-09-20-scope-truth-ldd-analysis-and-plan.md §3.2.
//
// The lossy sibling that used to live here (`load_workspace_file_`, returning
// an empty workspace for an unreadable file) had no callers left and is gone.
std::optional<xvm::SubosWorkspace>
load_workspace_file_checked_(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return std::nullopt;
    try {
        auto content = luban::platform::read_file_to_string(path.string());
        auto json = nlohmann::json::parse(content, nullptr, false);
        if (json.is_discarded() || !json.is_object()) return std::nullopt;
        if (!json.contains("workspace") || !json["workspace"].is_object())
            return std::nullopt;
        return xvm::subos_workspace_from_json(json["workspace"]);
    } catch (...) {
        return std::nullopt;
    }
}

std::vector<std::filesystem::path> workspace_config_paths_for_scope_(PackageScope scope) {
    namespace fs = std::filesystem;
    (void)scope;
    std::vector<fs::path> paths;
    auto push = [&](fs::path p) {
        if (p.empty()) return;
        if (std::ranges::find(paths, p) != paths.end()) return;
        paths.push_back(std::move(p));
    };

    if (Config::has_project_config()) {
        auto projectRoot = Config::project_dir();
        if (!projectRoot.empty()) {
            push(Config::project_manifest_path());
            push(Config::project_state_path());
            auto subosRoot = view::ProjectPlace{projectRoot}.environments();
            std::error_code ec;
            if (fs::exists(subosRoot, ec) && fs::is_directory(subosRoot, ec)) {
                for (auto& entry : luban::platform::dir_entries(subosRoot)) {
                    if (entry.is_directory()) {
                        push(entry.path() / ".xlings.json");
                    }
                }
            }
        }
    }

    auto subosRoot = ::luban::subos::HomeView{Config::paths().homeDir}.subos_root();
    std::error_code ec;
    if (fs::exists(subosRoot, ec) && fs::is_directory(subosRoot, ec)) {
        for (auto& entry : luban::platform::dir_entries(subosRoot)) {
            if (entry.is_directory()) {
                auto name = entry.path().filename().string();
                if (name != "current") {
                    push(entry.path() / ".xlings.json");
                }
            }
        }
    }
    return paths;
}

bool is_version_referenced_anywhere_(PackageScope scope, const std::string& target, const std::string& version, const std::filesystem::path& excludePath, bool force);
VersionUsers version_users_(const std::string& target, const std::string& version, const std::filesystem::path& excludePath);

}  // namespace detail_

std::vector<std::string> views_choosing(const std::string& target, const std::string& version) {
    namespace fs = std::filesystem;
    std::vector<std::string> users;
    const auto& paths = Config::paths();
    if (!paths.systemLayer.empty()) return users;   // a view itself has no views
    std::error_code ec;
    const auto self = fs::weakly_canonical(paths.homeDir, ec);
    const char* override_ = std::getenv("XLINGS_ETC_PASSWD");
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

namespace detail_ {

// A scope's file, named the way a person finds the scope again.
std::string scope_label_(const std::filesystem::path& configPath) {
    namespace fs = std::filesystem;
    const auto dir = configPath.parent_path();
    std::error_code ec;
    const auto homeSubos = fs::weakly_canonical(::luban::subos::HomeView{Config::paths().homeDir}.subos_root(), ec);
    if (fs::weakly_canonical(dir.parent_path(), ec) == homeSubos) return dir.filename().string();
    const auto project = Config::project_dir();
    if (!project.empty()) {
        if (dir.parent_path().filename() == "subos" && dir.parent_path().parent_path().filename() == ".xlings")
            return std::format("project {} (subos {})", project.string(), dir.filename().string());
        return std::format("project {}", project.string());
    }
    return dir.string();
}

VersionUsers version_users_(const std::string& target, const std::string& version, const std::filesystem::path& excludePath) {
    VersionUsers out;
    std::error_code ec;
    auto excludeCanonical = excludePath.empty() ? std::filesystem::path{} : std::filesystem::weakly_canonical(excludePath, ec);
    for (auto& configPath : workspace_config_paths_for_scope_(PackageScope::Global)) {
        auto canonical = std::filesystem::weakly_canonical(configPath, ec);
        if (!excludeCanonical.empty() && !ec && canonical == excludeCanonical) continue;
        // A scope whose file does not exist has never referenced anything.
        std::error_code existsEc;
        if (!std::filesystem::exists(configPath, existsEc)) continue;
        // An unreadable scope "might still use it" (the controller ruling of
        // 2026.9.12, see is_version_referenced_anywhere_): recorded, and the
        // scan continues.
        auto checkedSws = load_workspace_file_checked_(configPath);
        if (!checkedSws) {
            out.unreadable.push_back(scope_label_(configPath));
            continue;
        }
        // Both spellings of a key name the same record (xvm::version_key_matches);
        // installed[] pins the payload as hard as active does.
        auto matches = [&](std::string_view stored) { return xvm::version_key_matches(version, stored); };
        const auto& sws = *checkedSws;
        bool uses = false;
        if (auto it = sws.active.find(target); it != sws.active.end() && matches(it->second)) uses = true;
        if (auto it = sws.installed.find(target); !uses && it != sws.installed.end())
            uses = std::ranges::any_of(it->second, matches);
        if (uses) {
            auto label = scope_label_(configPath);
            if (std::ranges::find(out.users, label) == out.users.end()) out.users.push_back(std::move(label));
        }
    }
    return out;
}

bool is_version_referenced_anywhere_(PackageScope scope, const std::string& target, const std::string& version, const std::filesystem::path& excludePath, bool force) {
    (void)scope;
    // Collected across the WHOLE scan before any decision is reported --
    // not returned on the first hit, so the decision-time diagnostic and the
    // report of who keeps the payload name the same scopes. An unreadable
    // subos must be treated as "might still use this payload", not as "does
    // not use it": reading it the second way is how `xlings remove` deleted a
    // payload a corrupted sibling subos was still using. `--force` does NOT
    // override this -- deleting a payload a DIFFERENT subos may need is
    // damaging that subos, not forcing this removal.
    const auto found = version_users_(target, version, excludePath);
    if (!found.users.empty()) return true;
    const auto& unreadable = found.unreadable;
    if (unreadable.empty()) return false;

    std::string names;
    std::string commands;
    for (const auto& n : unreadable) {
        if (!names.empty()) names += ", ";
        names += n;
        if (!commands.empty()) commands += "; ";
        // One runnable command per subos, not a "<name>" placeholder: a
        // printed remedy has to be something the reader can paste, and
        // "repair each of these" is not that when there is more than one.
        commands += std::format("xlings self doctor --subos {}", n);
    }
    log::warn(
        "{} — {} workspace file could not be read, so it is not known "
        "whether {} still uses {}@{} -- treating it as still referencing "
        "the payload and keeping it (detach-only) rather than risk "
        "deleting something {} needs.{} Run `{}` to repair it.",
        names,
        unreadable.size() == 1 ? "its" : "their",
        unreadable.size() == 1 ? "it" : "one of them",
        target, version,
        unreadable.size() == 1 ? "it" : "one of them",
        force ? " --force does not override this: deleting a "
                "payload another subos may need is not \"force "
                "removing this package\", it is damaging that "
                "other subos."
              : "",
        commands);
    return true;
}

// Members of the release `target@version` belongs to, plus the coordinate
// itself.
//
// The fallback matters as much as the resolution: a release that no longer
// resolves -- a legacy edge pointing at a version that is gone -- must still
// be removable, or the user has no command that gets them out. Same direction
// `snapshot_removal_context` takes, and for the same reason.
std::map<std::string, std::string>
release_members_(const xvm::VersionDB& db,
                 const std::string& target,
                 const std::string& version) {
    std::map<std::string, std::string> members;
    if (auto selection = xvm::resolve_binding_selection(db, target, version)) {
        members = std::move(selection->members);
    }
    members.emplace(target, version);
    return members;
}

void detach_selection_(const xvm::VersionDB& db, xvm::Workspace& active,
                       xvm::WorkspaceInstalled& installed, const std::string& target,
                       const std::string& version) {
    const auto members = release_members_(db, target, version);
    for (const auto& [name, key] : members) {
        if (auto it = installed.find(name); it != installed.end()) {
            std::erase(it->second, key);
            if (it->second.empty())
                installed.erase(it);
        }
    }
    const auto selected = active.find(target);
    if (selected == active.end() || selected->second != version)
        return;
    std::string fallback;
    if (const auto it = installed.find(target); it != installed.end() && !it->second.empty())
        fallback = it->second.back();
    for (const auto& [name, key] : members) {
        if (const auto it = active.find(name); it != active.end() && it->second == key)
            active.erase(it);
    }
    if (!fallback.empty()) {
        for (const auto& [name, key] : release_members_(db, target, fallback))
            active[name] = key;
    }
}

std::expected<void, std::string>
publish_removal_state_(xvm::VersionDB candidateDb, xvm::Workspace candidateWorkspace,
                       xvm::WorkspaceInstalled candidateInstalled,
                       const std::vector<mcpplibs::xpkg::XvmOp>& operations = {}) {
    normalize_scope_metadata(candidateWorkspace, candidateInstalled);
    auto repaired = drop_dangling_references_(candidateDb, candidateWorkspace, candidateInstalled);
    namespace mat = xvm::materialize;
    const auto beforeDb = Config::versions();
    const auto beforeWorkspace = Config::workspace();
    const auto beforeInstalled = Config::workspace_installed();
    const auto root = Config::xvm_artifact_subos_dir();
    const auto homeDir = Config::paths().homeDir.string();
    std::vector<std::filesystem::path> released;
    for (const auto& op : operations)
        if (op.op == "remove_headers")
            released.push_back(xvm::expand_path(op.includedir, homeDir));
    auto prepared = mat::prepare_projection_change(beforeDb, beforeInstalled, beforeWorkspace, candidateDb,
                                                   candidateInstalled, candidateWorkspace, {}, root, root / "lib",
                                                   homeDir, released);
    if (!prepared)
        return std::unexpected(prepared.error());
    const auto removals = prepared->removals();
    const auto versionPath = &Config::versions_mut() == &Config::global_versions()
                                 ? Config::paths().homeDir / ".xlings.json"
                                 : Config::project_state_path();
    const auto workspacePath = Config::workspace_config_path(false);
    auto oldVersions = home::read_json_for_update(versionPath);
    auto oldWorkspace = home::read_json_for_update(workspacePath);
    if (!oldVersions || !oldWorkspace)
        return std::unexpected("cannot observe metadata before removal");
    auto applied = prepared->execute();
    if (!applied)
        return std::unexpected(applied.error());
    Config::assign_scope_versions(std::move(candidateDb));
    Config::workspace_mut() = std::move(candidateWorkspace);
    Config::workspace_installed_mut() = std::move(candidateInstalled);
    try {
        Config::save_versions();
        Config::save_workspace();
        auto versions = home::read_json_for_update(versionPath);
        auto workspace = home::read_json_for_update(workspacePath);
        if (!versions || !workspace ||
            versions->value("versions", nlohmann::json::object()) !=
                xvm::versions_to_record(Config::scope_versions(), Config::paths().homeDir.string()))
            throw std::runtime_error("version metadata was not saved");
        const auto persisted = xvm::subos_workspace_from_json(workspace->at("workspace"));
        if (persisted.active != Config::workspace() ||
            persisted.installed != Config::workspace_installed())
            throw std::runtime_error("scope metadata was not saved");
        if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty())
            throw std::runtime_error(sync.root_error);
    } catch (const std::exception& error) {
        std::string failure = error.what();
        Config::assign_scope_versions(beforeDb);
        Config::workspace_mut() = beforeWorkspace;
        Config::workspace_installed_mut() = beforeInstalled;
        try {
            luban::platform::write_file_atomic(versionPath.string(), oldVersions->dump(2));
            if (workspacePath != versionPath)
                luban::platform::write_file_atomic(workspacePath.string(), oldWorkspace->dump(2));
        } catch (const std::exception& rollback) {
            failure += "; metadata rollback failed: " + std::string(rollback.what());
        }
        if (const auto rollback = applied->rollback(); !rollback)
            failure += "; asset rollback failed: " + rollback.error();
        if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty())
            failure += "; root rollback failed: " + sync.root_error;
        return std::unexpected(std::move(failure));
    }
    auto committed = applied->commit();
    if (!committed) return committed;
    for (const auto& removed : removals)
        xvm::prune_empty_asset_dirs(removed, root);
    publish_scope_repairs_(std::move(repaired));
    return {};
}

std::expected<void, std::string> detach_current_subos_(const std::string& target,
                                                       const std::string& version) {
    auto active = Config::workspace();
    auto installed = Config::workspace_installed();
    detach_selection_(Config::versions(), active, installed, target, version);
    return publish_removal_state_(Config::versions(), std::move(active), std::move(installed));
}

std::expected<void, std::string> apply_subos_env_ops_(const std::vector<mcpplibs::xpkg::XvmOp>& operations,
                                                      const PlanNode& node) {
    namespace mf = luban::subos::manifest;

    std::vector<const mcpplibs::xpkg::XvmOp*> declarations;
    for (const auto& op : operations)
        if (op.op == "subos_env") declarations.push_back(&op);
    if (declarations.empty()) return {};

    const auto canonical = node.canonicalName.empty()
        ? canonical_package_name(node.namespaceName, node.name)
        : node.canonicalName;

    const auto subosDir = Config::xvm_artifact_subos_dir();
    auto docPath = mf::config_path(subosDir);
    auto doc = mf::read_document(subosDir);
    if (!doc) {
        // Absent is recoverable (an old subos predates the block); unreadable
        // is not, and must not be papered over by starting from {} -- that
        // would discard a workspace we never managed to parse.
        std::error_code ec;
        if (std::filesystem::exists(docPath, ec)) {
            return std::unexpected(std::format("[xim] {} is not readable JSON; refusing to record "
                       "subos env declarations for {}@{}",
                       docPath.string(), canonical, node.version));
        }
        nlohmann::json fresh;
        fresh["workspace"] = nlohmann::json::object();
        // Describe, not Create. This is `install` finding a subos whose
        // config file is missing -- an OLD or damaged subos, never a fresh
        // one: `subos new` writes the block before any install runs. And
        // there is no `--runtime` on `install` to have declined, so a
        // constant here would record "the user took the default" about a
        // question nobody was asked. The sysroot may still answer it.
        fresh[std::string(mf::BLOCK)] = mf::describe_block(
            subosDir, fresh, std::format("xlings {}", Info::VERSION),
            luban::platform::host_glibc_version());
        doc = std::move(fresh);
    }
    if (!doc->contains(std::string(mf::BLOCK))
        || !doc->at(std::string(mf::BLOCK)).is_object()) {
        // The file is here and carries a workspace -- which routinely names
        // the active runtime. Writing the default over it was the whole of
        // openxlings/xlings#547: 17 subos on one measured home record
        // glibc@2.39 right here and were being declared glibc@2.44.
        (*doc)[std::string(mf::BLOCK)] = mf::describe_block(
            subosDir, *doc, std::format("xlings {}", Info::VERSION),
            luban::platform::host_glibc_version());
    }

    // C1 -- the subos layer's "exactly one", for the case where nothing else
    // can supply it.
    //
    // The store keeps many versions by design; each consumer freezes one into
    // its own RPATH; the subos in between holds exactly one. Nothing enforced
    // that, so installing a second version appended a second provider section
    // and BOTH contributed. Measured: mesa@25.0.7 and mesa@25.0.7.1 both bound
    // in one subos, both on __EGL_VENDOR_LIBRARY_DIRS, EGL enumerating the
    // device twice, doctor silent. The two records agreed -- on an answer the
    // model forbids.
    //
    // The live version is normally decided by xvm and read back at activation
    // (manifest::select_effective), so a package WITH an active version needs
    // nothing here: installing a second version leaves the first live until
    // `xlings use` says otherwise, which is what install and use have meant
    // since 2026.7.31. Superseding here as well would make install a second
    // selector -- another answerer to a question that has one, which is the
    // defect, not the fix.
    //
    // What is left is the case where xvm has no answer at all. Measured: a bare
    // `xvm.add(name)` DOES record an active version, so an ordinary install
    // never reaches this branch -- it covers a manifest whose workspace record
    // was lost while its declarations survived (a payload pruned out from under
    // it, a subos config copied between homes, a hand edit). There every
    // provider contributes, so a second version really does double the
    // environment, and the only moment anything can choose is now, while a
    // human is naming a version. So: supersede only when nothing else can.
    //
    // Before the ownership checks below, deliberately: those return false on a
    // malformed declaration, and unbinding first would leave the subos holding
    // neither version.
    std::vector<std::string> superseded;
    {
        const auto active = mf::active_versions(*doc);
        std::set<std::string> ownNames;
        for (const auto* op : declarations) {
            if (!mf::is_binding(op->binding)) continue;
            ownNames.insert(std::string(mf::binding_name(op->binding)));
        }
        for (const auto& name : ownNames) {
            if (active.contains(name)) continue;   // xvm decides, not install
            for (const auto& existing : mf::providers_named(*doc, name)) {
                const bool sameBinding = std::ranges::any_of(
                    declarations, [&](const auto* op) {
                        return op->binding == existing;
                    });
                if (sameBinding) continue;     // re-install of the same version
                superseded.push_back(existing);
            }
        }
    }

    bool changed = false;
    // Collected per binding first, so each section can be written as a whole.
    // std::map, not unordered: the write order of sections shows up in the file
    // a user reads and in diffs of it.
    std::map<std::string, std::vector<mf::EnvDecl>> perBinding;
    // What each binding's section says BEFORE this run replaces it -- the
    // other side of the comparison the privileged-env notice below needs.
    const auto recorded = mf::parse(*doc).envs;
    const auto already_recorded = [&](const mcpplibs::xpkg::XvmOp& op) {
        for (const auto& provider : recorded) {
            // The package's, whichever version recorded it: a new version
            // declaring the same is not news (J27).
            if (mf::binding_name(provider.binding) != mf::binding_name(op.binding)) continue;
            for (const auto& decl : provider.decls) {
                if (decl.var == op.var && decl.op == op.mode
                    && decl.value == op.value) {
                    return true;
                }
            }
        }
        return false;
    };
    for (const auto* op : declarations) {
        if (!mf::is_binding(op->binding)) {
            return std::unexpected(std::format("[xim] {}@{} declared env '{}' with binding '{}' "
                       "(expected <name>@<version>); nothing recorded",
                       canonical, node.version, op->var, op->binding));
        }
        const auto owner = mf::binding_name(op->binding);
        if (owner != node.name && owner != canonical) {
            return std::unexpected(std::format("[xim] {}@{} declared env '{}' for '{}', which it does "
                       "not own; nothing recorded",
                       canonical, node.version, op->var, op->binding));
        }
        // B5 / B3: a declaration that can put our code into someone else's
        // process is a privileged operation, and install is the only moment a
        // human is watching. Reported, not refused -- nvidia-gl-host-link
        // legitimately needs one today, and refusing would leave the user with
        // no GPU and no way forward. What must not happen is that it lands
        // silently: the last one did, and `xlings subos use` returned a
        // /bin/bash that died of SIGSEGV before printing a character.
        //
        // Default-deny by variable name (manifest::names_only_data), so a
        // variable nobody has classified reads as privileged. See AD-3.
        //
        // Said when the declaration is NEW to this binding's section, not on
        // every re-record of it (#632 §4): a config that runs again records
        // the same lines, and eight identical warnings on every install whose
        // closure reaches the graphics stack taught users to skip them. The
        // human-is-watching moment is the first one, and a CHANGED value is a
        // new declaration by this test.
        if (mf::is_privileged_env(op->var, op->value) && !already_recorded(*op)) {
            log::warn("[xim] {}@{} declares {} = {}", canonical, node.version,
                      op->var, op->value);
            // warn-ok: the declaration is applied; this is its risk, said to the user
            log::warn("      This variable can load code from our payload into "
                      "processes we do not own, including host binaries running "
                      "under the host loader. Prefer RPATH on the consumer; use "
                      "this only where RPATH cannot reach (a library that opens "
                      "its plugins itself), and say why in the recipe.");
        }
        perBinding[op->binding].push_back(
            {.var = op->var, .op = op->mode, .value = op->value});
    }

    // Written as a REPLACEMENT of each binding's section, not a union with it.
    //
    // `add_env` is idempotent per (var, op, value) triple, which keeps a re-run
    // of the same declarations steady and silently accumulates a second
    // generation when the recipe's declarations CHANGE. Measured while moving
    // mesa's discovery paths from `${pkgdir}` to `${subosdir}`: the section held
    // both, so LIBGL_DRIVERS_PATH resolved to the new subos directory followed
    // by a stale payload path and __EGL_VENDOR_LIBRARY_DIRS listed one directory
    // twice -- with nothing reporting it, and the stale entry becoming a dead
    // directory as soon as that payload is collected.
    //
    // Only bindings that declared something THIS run are touched. A binding
    // belonging to another package keeps its section; that is the same
    // ownership-by-binding rule that lets uninstall need no recipe cleanup.
    //
    // A package that stops declaring env entirely is NOT handled here and must
    // not be: `declarations` is empty then, this function returns before the
    // ownership checks, and the stale section is removed by uninstall or by
    // `superseded` above. Clearing on an empty batch would delete a live
    // section every time an unrelated dependent's install re-ran a hook that
    // happens to declare nothing.
    for (const auto& [binding, decls] : perBinding) {
        changed |= mf::set_env_section(*doc, binding, decls);
    }

    // Only now that every declaration passed. Reported at info level, not
    // debug: a version silently leaving a subos is exactly the kind of state
    // change users later cannot account for.
    for (const auto& binding : superseded) {
        if (!mf::remove_provider(*doc, binding)) continue;
        changed = true;
        // The unbound version's `configured` record (#632) goes with it, in
        // memory and in the document this function writes back -- which is the
        // same subos file, read before any of this, so an erase made in memory
        // alone would be overwritten by the write below.
        Config::forget_configured_binding(binding);
        if (auto it = doc->find("configured"); it != doc->end() && it->is_object()) {
            for (auto e = it->begin(); e != it->end();) {
                const auto& key = e.key();
                const auto colon = key.find(':');
                const std::string_view bare = colon == std::string::npos
                    ? std::string_view(key) : std::string_view(key).substr(colon + 1);
                if (bare == binding) e = it->erase(e);
                else ++e;
            }
        }
        log::info("[xim] subos '{}' now holds {}@{}; unbound {} (it declares no "
                  "xvm version, so nothing else could say which is live)",
                  Config::paths().activeSubos.empty()
                      ? std::string{"default"} : Config::paths().activeSubos,
                  canonical, node.version, binding);
        log::info("      Its payload is untouched -- the store keeps every "
                  "installed version. To keep both active, use separate subos.");
    }

    if (!changed) return {};

    if (auto findings = mf::validate_block(*doc); !findings.empty()) {
        return std::unexpected(std::format("[xim] recording env declarations for {}@{} would leave an "
                   "invalid subos manifest: {}", canonical, node.version,
                   mf::describe(findings.front().kind)));
    }

    try {
        luban::platform::write_string_to_file(docPath.string(), doc->dump(2));
    } catch (const std::exception& e) {
        return std::unexpected(std::format("[xim] failed to write {}: {}", docPath.string(), e.what()));
    }
    log::debug("[xim] recorded {} subos env declaration(s) for {}@{}",
               declarations.size(), canonical, node.version);
    return {};
}

// Every refusal carries its reason to the caller, which reports it as the
// package's failure (InstallStatus.message): a reason only in the log is a
// failure an interface client cannot show (#652).
std::expected<void, std::string> process_xvm_operations_(const PlanNode& node, const std::filesystem::path& dataDir,
                                                         mcpplibs::xpkg::PackageExecutor& executor, bool useAfterInstall,
                                                         const home::layers::BorrowPlan* borrowed) {
    namespace mat = xvm::materialize;
    const auto xvmOps = executor.xvm_operations();
    const auto dbBefore = Config::versions();
    const auto workspaceBefore = Config::workspace();
    const auto installedBefore = Config::workspace_installed();
    auto candidateDb = dbBefore;
    auto candidateWorkspace = workspaceBefore;
    auto candidateInstalled = installedBefore;
    // First, before this package's registration reads the scope: the
    // transaction starts from a scope whose every reference resolves, so the
    // only thing that can refuse it is this package's own change (P4).
    auto repaired = drop_dangling_references_(dbBefore, candidateWorkspace, candidateInstalled);
    const auto scope = Config::xvm_artifact_subos_dir();
    const auto homeDir = Config::paths().homeDir.string();
    const auto versionNamespace = effective_version_namespace_(candidateDb, node, dataDir);
    auto registration =
        normalize_xpkg_registration_plan(node, xvmOps, versionNamespace, dataDir, useAfterInstall);
    if (!registration) {
        return std::unexpected(std::format("xvm registration refused for {}@{}: {}", node.name, node.version,
                   registration.error().message));
    }
    // A program that answers the cmdline completion protocol gets its
    // adapters in its payload before they are placed (design 2026-11-27
    // §22.3 item 8). One that cannot be written is said, never a failure.
    for (const auto& file : completion_adapters::write(
             completion_adapters::declared(xvmOps, node_payload_path(node, dataDir))))
        log::info("{}: its shell completion could not be written ({})", node.name, file.string());
    const bool declarativeBorrow =
        borrowed && xvmOps.empty() && (node.pkgType == 1 || node.pkgType == 4);
    if (borrowed) {
        auto source = home::layers::read_source_snapshot(node.sourceHome, node.sourceScope);
        if (!source) {
            return std::unexpected(std::format("{}", source.error()));
        }
        auto checked = home::layers::plan_borrow_package(
            *source, dbBefore, registration->batch.provider, node.version);
        if (!checked || !*checked || (**checked).requestedPayload != node.borrowedPayload) {
            return std::unexpected(std::format("{}: the checked system release changed before configuration", node.name));
        }
        for (const auto& [target, imported] : borrowed->registrations) {
            const bool requested = borrowed->requestedMembers.contains(target);
            if (requested && !declarativeBorrow)
                continue;
            auto& into = candidateDb[target];
            into.type = imported.type;
            into.filename = imported.filename;
            for (const auto& [key, value] : imported.versions)
                into.versions[key] = value;
            for (const auto& [peer, edges] : imported.bindings)
                for (const auto& [key, linked] : edges)
                    into.bindings[peer][key] = linked;
        }
        for (const auto& [target, key] : borrowed->members) {
            if (borrowed->requestedMembers.contains(target) && !declarativeBorrow)
                continue;
            auto& versions = candidateInstalled[target];
            if (std::ranges::find(versions, key) == versions.end())
                versions.push_back(key);
            if (useAfterInstall || !candidateWorkspace.contains(target))
                candidateWorkspace[target] = key;
        }
    }
    xvm::RemovalContext removal;
    if (std::ranges::any_of(
            xvmOps, [](const auto& op) { return op.op == "remove" || op.op == "remove_all"; })) {
        auto selected = snapshot_xpkg_removal_context(candidateDb, candidateWorkspace, xvmOps,
                                                      registration->batch.provider,
                                                      registration->batch.providerVersion);
        if (!selected) {
            return std::unexpected(std::format("{}", xvm::render(xvm::describe(selected.error(), node.name), true)));
        }
        removal = std::move(*selected);
    }
    auto metadata = apply_xpkg_xvm_metadata_batch(
        candidateDb, candidateWorkspace, candidateInstalled, xvmOps, removal, *registration);
    // Either failure stops the configuration: nothing was applied, and there
    // is no result to read on (a removal's failure was logged and the empty
    // result read on).
    if (!metadata) {
        if (std::holds_alternative<xvm::RemovalError>(metadata.error()))
            return std::unexpected(std::format("{}",
                       xvm::render(xvm::describe(std::get<xvm::RemovalError>(metadata.error()), node.name),
                                   true)));
        return std::unexpected(std::format("{}",
                   xvm::render(xvm::describe(std::get<xvm::RegistrationError>(metadata.error()),
                                             node.name),
                               true)));
    }
    for (const auto& member : metadata->withdrawn)
        log::debug("{}: its recipe no longer registers {}@{}; withdrawn", node.name, member.target,
                   member.version);
    if (!node.sourceHome.empty()) {
        for (const auto& member : metadata->registered) {
            auto target = candidateDb.find(member.target);
            if (target == candidateDb.end())
                return std::unexpected(std::format("{}: the borrowed registration {} vanished before configuration",
                                                   node.name, member.target));
            auto version = target->second.versions.find(member.version);
            if (version == target->second.versions.end())
                return std::unexpected(std::format("{}: the borrowed registration {}@{} vanished before configuration",
                                                   node.name, member.target, member.version));
            version->second.sourceHome = node.sourceHome.string();
            version->second.sourceScope = node.sourceScope;
        }
    }
    attach_legacy_header_dir(candidateDb, node.name,
                             xvm::make_ns_version(versionNamespace, node.version),
                             metadata->effects);
    // What this package's own registration restored is not a repair: gcc's
    // reinstall registers `c++@16.1.0` again, and the scope ends where it
    // began. Only what stays dropped is reported.
    std::erase_if(repaired, [&](const ScopeRepair& r) {
        if (r.wasActive) {
            const auto it = candidateWorkspace.find(r.target);
            return it != candidateWorkspace.end() && it->second == r.version;
        }
        const auto it = candidateInstalled.find(r.target);
        return it != candidateInstalled.end() && std::ranges::find(it->second, r.version) != it->second.end();
    });
    xvm::Workspace selectedFiles;
    for (const auto& member : metadata->registered) {
        const auto active = candidateWorkspace.find(member.target);
        if (active != candidateWorkspace.end() && active->second == member.version)
            selectedFiles[member.target] = member.version;
    }
    xvm::reclaim_conflicting_file_bindings(candidateDb, candidateWorkspace, selectedFiles, homeDir);

    // The registered release's assets are placed again (and whatever its
    // registration moved); every other active package stays as it is.
    std::set<std::string> reconfigured;
    for (const auto& member : metadata->registered) reconfigured.insert(member.target);
    auto changes_for = [&](const std::filesystem::path& root,
                           const xvm::Workspace& activeBefore, const xvm::WorkspaceInstalled& installedOld,
                           const xvm::Workspace& activeAfter, const xvm::WorkspaceInstalled& installedNew)
        -> std::expected<mat::Prepared, std::string> {
        return mat::prepare_projection_change(dbBefore, installedOld, activeBefore, candidateDb, installedNew,
                                              activeAfter, reconfigured, root, root / "lib", homeDir);
    };
    auto prepared = changes_for(scope, workspaceBefore, installedBefore, candidateWorkspace, candidateInstalled);
    if (!prepared) {
        return std::unexpected(std::format("{}: sysroot update refused before metadata changed: {}", node.name,
                   prepared.error()));
    }
    std::vector<mat::Applied> applied;
    auto current = prepared->execute();
    if (!current) {
        return std::unexpected(std::format("{}", current.error()));
    }
    applied.push_back(std::move(*current));

    std::vector<std::string> unreadable;
    const auto pinning = profile::find_subos_pinning_version(Config::paths().homeDir, node.name,
                                                             node.version, &unreadable);
    for (const auto& name : unreadable)
        log::warn("{}: unreadable workspace; its sysroot was not refreshed; run xlings self doctor --subos {}", name, name);
    for (const auto& name : pinning) {
        if (name == Config::paths().activeSubos)
            continue;
        const auto root = ::luban::subos::HomeView{Config::paths().homeDir}.instance(name);
        if (root == scope)
            continue;
        auto workspace = load_workspace_file_checked_(root / ".xlings.json");
        if (!workspace) {
            return std::unexpected(std::format("{}: unreadable workspace", name));
        }
        // That subos's own dangling references are its own problem, reported
        // by doctor there; they do not refuse this package's projection.
        auto otherActive = workspace->active;
        auto otherInstalled = workspace->installed;
        (void)drop_dangling_references_(dbBefore, otherActive, otherInstalled);
        auto other = changes_for(root, otherActive, otherInstalled, otherActive, otherInstalled);
        if (!other) {
            return std::unexpected(std::format("{}: {}", name, other.error()));
        }
        auto changed = other->execute();
        if (!changed) {
            return std::unexpected(std::format("{}: {}", name, changed.error()));
        }
        applied.push_back(std::move(*changed));
    }
    if (auto declared = apply_subos_env_ops_(xvmOps, node); !declared)
        return std::unexpected(declared.error());

    const auto versionPath = &Config::versions_mut() == &Config::global_versions()
                                 ? Config::paths().homeDir / ".xlings.json"
                                 : Config::project_state_path();
    const auto workspacePath = Config::workspace_config_path(false);
    luban::journal::Timed publishTimed(node.name + " metadata (read, save, verify)");
    auto oldVersionDocument = home::read_json_for_update(versionPath);
    auto oldWorkspaceDocument = home::read_json_for_update(workspacePath);
    if (!oldVersionDocument || !oldWorkspaceDocument) {
        return std::unexpected(std::format("cannot observe metadata before publishing {}", node.name));
    }
    // Rolling back is not succeeding: after the rollback the publish still
    // fails with its own failure, the rollback's failures appended (the shape
    // of the removal's publish above). Returning nothing here let an install
    // whose root refused the new generation say "installed" (design
    // 2026-11-21 #724 §4.5).
    auto roll_back = [&](std::string failure) {
        Config::assign_scope_versions(dbBefore);
        Config::workspace_mut() = workspaceBefore;
        Config::workspace_installed_mut() = installedBefore;
        try {
            luban::platform::write_file_atomic(versionPath.string(), oldVersionDocument->dump(2));
            if (workspacePath != versionPath)
                luban::platform::write_file_atomic(workspacePath.string(), oldWorkspaceDocument->dump(2));
        } catch (const std::exception& error) {
            failure += "; metadata rollback failed: " + std::string(error.what());
        }
        for (auto& changed : applied)
            if (const auto rollback = changed.rollback(); !rollback)
                failure += "; derived rollback failed: " + rollback.error();
        if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty())
            failure += "; root rollback refresh failed: " + sync.root_error;
        return failure;
    };
    Config::assign_scope_versions(std::move(candidateDb));
    Config::workspace_mut() = std::move(candidateWorkspace);
    Config::workspace_installed_mut() = std::move(candidateInstalled);
    try {
        Config::save_versions();
        Config::save_workspace();
        auto versions = home::read_json_for_update(versionPath);
        auto workspace = home::read_json_for_update(workspacePath);
        if (!versions || !workspace ||
            versions->value("versions", nlohmann::json::object()) !=
                xvm::versions_to_record(Config::scope_versions(), Config::paths().homeDir.string()))
            throw std::runtime_error("version metadata was not saved");
        const auto persisted = xvm::subos_workspace_from_json(workspace->at("workspace"));
        if (persisted.active != Config::workspace() ||
            persisted.installed != Config::workspace_installed())
            throw std::runtime_error("scope metadata was not saved");
        if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty())
            throw std::runtime_error(sync.root_error);
    } catch (const std::exception& error) {
        return std::unexpected(roll_back(std::format("{}: not published: {}", node.name, error.what())));
    }
    // One copy of the database and workspace for every effect: both are
    // returned by value, and per effect that was a copy of the whole home's
    // registrations for each program a package registers.
    const auto effectDb = Config::versions();
    const auto effectWorkspace = Config::workspace();
    for (const auto& effect : metadata->effects) {
        if (effect.kind != XpkgFilesystemEffectKind::ProgramShim)
            continue;
        const auto resolved =
            resolve_xpkg_filesystem_effect(effectDb, effectWorkspace, effect);
        if (!resolved || !resolved->active || !xvm::is_xlings_binary(resolved->target))
            continue;
        const auto entry = Config::paths().homeDir / "bin" / ("xlings" + std::string(luban::platform::exe_suffix()));
        auto sourceName = resolved->sourceName;
        if (!sourceName.ends_with(luban::platform::exe_suffix()))
            sourceName += luban::platform::exe_suffix();
        const auto source = std::filesystem::path(resolved->path) / sourceName;
        if (std::filesystem::exists(source) &&
            !xself::replace_entry_binary(source, entry, resolved->target + "@" + effect.version,
                                         effect.version,
                                         {registration->batch.provider, node.sourceHome})) {
            return std::unexpected(roll_back(std::format("{}: the entry binary {} was not replaced",
                                                         node.name, entry.string())));
        }
    }
    for (auto& changed : applied) {
        if (const auto committed = changed.commit(); !committed) {
            return std::unexpected(std::format("{}: derived backup cleanup failed: {}", node.name, committed.error()));
        }
    }
    publish_scope_repairs_(std::move(repaired));
    for (const auto& member : metadata->registered)
        if (member.adoptedLegacy)
            log::warn("[xvm] adopted a pre-ownership registration: {}@{}", member.target,
                      member.version);
    for (const auto& member : metadata->detachedLegacy)
        log::warn("[xvm] detached legacy registration {}; run `xlings self doctor`", member.target);
    return {};
}

// Rule M (design 2026-11-27 §5.4), before the registration is published:
// what the host would run or load from this payload is of its machine. The
// failure is the node's, E_FOREIGN_MACHINE; nothing is registered.
std::optional<std::string> foreign_machine_(const PlanNode& node, const std::filesystem::path& dataDir,
                                            mcpplibs::xpkg::PackageExecutor& executor, bool useAfterInstall) {
    if (!luban::platform::on_linux()) return std::nullopt;
    const auto payload = node_payload_path(node, dataDir);
    auto registration = normalize_xpkg_registration_plan(
        node, executor.xvm_operations(),
        effective_version_namespace_(Config::versions(), node, dataDir), dataDir, useAfterInstall);
    // A registration that cannot be normalized is refused by the publish
    // that follows, with its own reason.
    if (!registration) return std::nullopt;
    const auto foreign = machine_rule::foreign(machine_rule::of_registration(
        payload, registration->batch, node.exports.loader, node.exports.libdirs,
        Config::paths().homeDir.string(), node.exports.libdirs_declared));
    if (foreign.empty()) return std::nullopt;
    return machine_rule::describe(std::format("{}@{}", node.name, node.version), foreign);
}

bool run_config_hook_(const PlanNode& node, const std::filesystem::path& dataDir, mcpplibs::xpkg::PackageExecutor& executor, mcpplibs::xpkg::ExecutionContext& ctx, std::function<void(const InstallStatus&)> onStatus, bool useAfterInstall, std::string* failureMessage,
                      const home::layers::BorrowPlan* borrowed, int* findings,
                      std::vector<HookNoticeLine>* notices, std::vector<std::string>* hookLogs,
                      std::string* failureCode) {
    const auto refuse_foreign = [&]() {
        auto foreign = foreign_machine_(node, dataDir, executor, useAfterInstall);
        if (!foreign) return false;
        if (failureMessage) *failureMessage = std::move(*foreign);
        if (failureCode) *failureCode = "E_FOREIGN_MACHINE";
        return true;
    };
    if (!executor.has_hook(mcpplibs::xpkg::HookType::Config)) {
        if (refuse_foreign()) return false;
        auto processed = process_xvm_operations_(node, dataDir, executor, useAfterInstall, borrowed);
        if (!processed && failureMessage) *failureMessage = processed.error();
        return processed.has_value();
    }
    if (onStatus) {
        onStatus({ node.name, InstallPhase::Configuring, 0.8f, "" });
    }
    ScopedCurrentDir_ configCwd(borrowed ? std::filesystem::path{} : ctx.install_dir);
    ctx.hook_log = hook_log_path_(
        node.canonicalName.empty() ? node.name : node.canonicalName,
        node.version, "config");
    mcpplibs::xpkg::HookResult hookResult;
    {
        HookHeartbeat_ heartbeat(onStatus, node.name, plan_key_(node),
                                 "config", ctx.hook_log);
        luban::journal::Timed timed(plan_key_(node) + " config hook");
        hookResult = executor.run_hook(mcpplibs::xpkg::HookType::Config, ctx);
    }
    const auto hookLog = std::exchange(ctx.hook_log, {});
    if (notices && hookLogs) collect_hook_report_("config", hookResult, hookLog, *notices, *hookLogs);
    // The compatibility layer's calls that failed: findings (design 2026-11-27 §9.6).
    for (const auto& f : hookResult.call_failures) {
        record_finding_(node, "hook-call-failed",
                        std::format("config(): {}({}) failed: {}", f.call, f.what, f.why), ctx.install_dir);
        if (findings) ++*findings;
    }
    if (!hookResult.success) {
        if (failureMessage) {
            *failureMessage = format_hook_failure("config", hookResult, hookLog);
        }
        return false;
    }
    if (refuse_foreign()) return false;
    if (auto processed = process_xvm_operations_(node, dataDir, executor, useAfterInstall, borrowed); !processed) {
        if (failureMessage) *failureMessage = processed.error();
        return false;
    }
    return true;
}

// A registered program that is a shell script must be a shell script that
// PARSES. Checked at install time, which is where a bad artifact is still
// cheap to reject (R4: assert on the artifact, not on the intent).
//
// This exists because a shipped payload proved it can be needed. The
// `xim-x-glibc` 2.39 fromsource build carries a `bin/ldd` whose `RTLDLIST="`
// assignment was eaten by a hand-rolled path rewrite; the dangling quote
// swallows the next nine lines and bash dies on line 38. The install reported
// success, the package registered `ldd`, and the first sign of trouble was
// Steam claiming a 32-bit libc was missing (#522, #608).
//
// It is NOT a second copy of `elfpatch.relocate_build_paths`'s assertion, which
// already syntax-checks what it rewrites. That one protects the recipes that
// CALL it; 2.39 is the proof that a recipe can simply not call it. This is the
// acceptance gate: it protects the user from the recipe. Different scope, so
// one does not stand in for the other.
//
// Scope is deliberately narrow -- only files this package registered as
// programs, only when they start with a shell shebang -- so the cost does not
// grow with payload size. It cannot see a build-host path that happens to be
// syntactically valid; only the marker assertion inside the rewrite can, and
// re-deriving that here would be the second answerer this avoids.
std::vector<std::string> unfulfilled_program_promises_(
        const InstallPlan& plan, const std::unordered_set<std::string>& failed) {
    std::vector<std::string> broken;
    // By value, per Config::versions()'s contract -- it merges global and
    // project state into a fresh map, so a reference into the temporary would
    // dangle at the end of the full expression.
    const auto db = Config::versions();

    for (const auto& node : plan.nodes) {
        // Build-only deps are intentionally never registered or shimmed.
        if (node.kind == DepKind::Build) continue;
        if (node.programs.empty()) continue;
        if (failed.contains(plan_key_(node))) continue;

        const bool anyRegistered = std::ranges::any_of(
            node.programs,
            [&](const std::string& prog) { return xvm::has_target(db, prog); });
        if (anyRegistered) continue;

        std::string names;
        for (const auto& prog : node.programs) {
            if (!names.empty()) names += ", ";
            names += prog;
        }
        log::error("{} installed but registered none of the programs it "
                   "declares: {}", node.name, names);
        broken.push_back(node.name);
    }
    return broken;
}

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

std::expected<void, std::string> Installer::execute(const InstallPlan& requestedPlan, const DownloaderConfig& dlConfig, std::function<void(const InstallStatus&)> onStatus, InstallRequestHandler onInstallRequests, DownloadProgressSink onProgressState, luban::runtime::CancellationToken* cancel, bool useAfterInstall, bool reconfig) {

    auto plan = requestedPlan;
    if (plan.has_errors()) {
        return std::unexpected(
            std::format("plan has errors: {}", plan.first_error()));
    }

    // Every status this function forwards carries the plan key of the node it
    // is about -- filled here, once, instead of at the eighteen emission sites
    // spread across this file and its helpers. A caller that has to match a
    // status back to what it requested by bare NAME gets it wrong as soon as
    // one plan carries two versions of a package, and "forgot to set it at one
    // of eighteen sites" is the same defect with a narrower blast radius.
    std::string currentPlanKey;
    // The plan keys that failed in this run, each with the code it failed
    // with. A node one of whose dependencies is here is not installed: its
    // hooks would run against a payload that is not there, and what they
    // report ("glibc not found", "installed but registered none of its
    // programs") buries the one failure that matters under its consequences.
    std::unordered_map<std::string, std::string> failedThisRun;
    if (onStatus) {
        onStatus = [inner = std::move(onStatus), &currentPlanKey, &failedThisRun]
                   (const InstallStatus& raw) {
            auto filled = raw;
            if (filled.planKey.empty()) filled.planKey = currentPlanKey;
            // Only the installing thread reports failures; a hook heartbeat
            // (another thread) reports Installing and never reaches this.
            if (filled.phase == InstallPhase::Failed && !filled.planKey.empty())
                failedThisRun.try_emplace(filled.planKey, filled.errorCode);
            inner(filled);
        };
    }

    auto dataDir = Config::paths().dataDir;

    // Finish what an earlier, interrupted reinstall (#620) left parked
    // under <data>/stale/: PayloadReplacement's rollback is a C++
    // destructor, which never runs when the process is killed (SIGKILL,
    // power loss) instead of unwound, so nothing else ever revisits what it
    // parked there. Once per execute() call -- this is the store's first
    // touch for the install, not the per-node loop below -- and never on a
    // dry run, which returns before execute() is ever called.
    recover_parked_payloads(dataDir / "stale");

    auto platform = detect_platform_();

    std::optional<home::layers::Snapshot> systemSnapshot;
    std::map<std::string, home::layers::BorrowPlan> borrowedPlans;
    auto systemLayer = home::read_system_layer();
    if (!systemLayer) return std::unexpected(systemLayer.error());
    if (*systemLayer) {
        std::error_code ec;
        if (!std::filesystem::equivalent(**systemLayer, Config::paths().homeDir, ec)) {
            auto physicalHome = home::domain_producer_source::persisted_home(**systemLayer);
            if (!physicalHome) return std::unexpected(physicalHome.error());
            auto snapshot = home::layers::read_source_snapshot(*physicalHome);
            if (!snapshot) return std::unexpected(snapshot.error());
            systemSnapshot.emplace(std::move(*snapshot));
        }
    }
    if (systemSnapshot) {
        for (auto& node : plan.nodes) {
            if (node.isSystemPM || node.pkgType == 3) continue;
            const auto localPayload = node_payload_path(node, dataDir);
            std::error_code ec;
            const auto localStatus = std::filesystem::symlink_status(localPayload, ec);
            if (ec && ec != std::errc::no_such_file_or_directory)
                return std::unexpected(localPayload.string() + ": " + ec.message());
            auto sourceMount = home::domain_producer_source::borrowed_mount(localPayload);
            if (!sourceMount) return std::unexpected(sourceMount.error());
            // A view reads the system's store as its own (design 2026-10-20
            // §4.13): a payload there is the system's, borrowed -- only one
            // elsewhere is the view's.
            const auto rel = localPayload.lexically_normal().lexically_relative(
                (systemSnapshot->sourceHome / "data" / "xpkgs").lexically_normal());
            const bool systems = !rel.empty() && *rel.begin() != "..";
            if (localStatus.type() != std::filesystem::file_type::not_found && !*sourceMount && !systems) {
                log::debug("{}@{}: this view has its own payload ({})", node.name, node.version, localPayload.string());
                continue;
            }
            const auto provider = node.canonicalName.empty()
                ? canonical_package_name(node.namespaceName, node.name) : node.canonicalName;
            auto choice = home::layers::plan_borrow_package(
                *systemSnapshot, Config::versions(), provider, node.version);
            if (!choice) return std::unexpected(choice.error());
            if (!*choice) {
                log::debug("{}@{}: the system's store ({}) registers no {}@{}", node.name, node.version,
                           systemSnapshot->home.string(), provider, node.version);
                continue;
            }
            auto& selected = **choice;
            if (const auto revision = payload_revision_verdict(selected.requestedPayload, node.revision);
                revision.stale) {
                return std::unexpected(provider + "@" + node.version + ": system payload " +
                    revision.reason() + "; its owner must reinstall with --reconfig");
            }
            if (classify_payload_platform(selected.requestedPayload) == PayloadPlatform::Foreign)
                return std::unexpected(provider + ": system payload is for another platform");
            if (stamped_incomplete(selected.requestedPayload))
                return std::unexpected(provider + ": system payload has a recorded failure; its owner must --reconfig");
            node.borrowedPayload = selected.requestedPayload;
            node.sourceHome = systemSnapshot->sourceHome;
            node.sourceScope = systemSnapshot->scope;
            node.storeRoot = selected.requestedPayload.parent_path().parent_path();
            borrowedPlans.emplace(detail_::plan_key_(node), std::move(selected));
        }
    }

    // Upstreams (design mcpp 2026-10-16 §14 X3): a payload of the same
    // identity that is complete in a read-only upstream is published here as
    // a link entry and configured here; nothing is downloaded and no hook
    // runs in it. A link whose upstream let the payload go is removed -- only
    // the link -- and the node installs as usual, at the same path.
    {
        namespace fs = std::filesystem;
        const auto& upstreams = Config::upstreams();
        const auto within = [](const fs::path& root, const fs::path& p) {
            const auto rel = p.lexically_normal().lexically_relative(root.lexically_normal());
            return !rel.empty() && *rel.begin() != "..";
        };
        const auto complete = [](const fs::path& dir, int revision) {
            std::error_code ec;
            return fs::is_directory(dir, ec) && payload_has_content(dir) && !stamped_incomplete(dir)
                && stamped_revision(dir) != kRevisionUnrecorded && !payload_revision_verdict(dir, revision).stale
                && classify_payload_platform(dir) != PayloadPlatform::Foreign;
        };
        for (auto& node : plan.nodes) {
            if (node.isSystemPM || node.pkgType == 3 || !node.borrowedPayload.empty()) continue;
            const auto local = node_payload_path(node, dataDir);
            std::error_code ec;
            if (const auto target = luban::platform::dir_link_target(local)) {
                if (!fs::exists(local, ec)) {
                    log::info("{}@{}: its upstream payload is gone; installing it here", node.name, node.version);
                    fs::remove(local, ec);
                    node.alreadyInstalled = false;
                } else if (std::ranges::any_of(upstreams, [&](const Upstream& u) { return within(u.store, *target); })) {
                    node.upstreamPayload = *target;
                    continue;
                }
            }
            if (upstreams.empty() || fs::symlink_status(local, ec).type() != fs::file_type::not_found) continue;
            for (const auto& u : upstreams) {
                if (!u.namespaces.empty() && std::ranges::find(u.namespaces, node.namespaceName) == u.namespaces.end())
                    continue;
                const auto candidate = u.store / package_store_name(node.namespaceName, node.name) / node.version;
                if (!complete(candidate, node.revision)) continue;
                fs::create_directories(local.parent_path(), ec);
                std::string why;
                if (!luban::platform::create_dir_link(candidate, local, why)) {
                    log::debug("{}@{}: cannot link {} ({}); installing it here", node.name, node.version,
                               candidate.string(), why);
                    break;
                }
                node.upstreamPayload = candidate;
                log::debug("{}@{}: from upstream {}", node.name, node.version, u.home.string());
                break;
            }
        }
    }

    // A user's view never installs a package itself (design 2026-10-20
    // §4.13 V2): everything is borrowed from the system's store, which the
    // command filled first. What is left would run a recipe here.
    if (systemSnapshot && !Config::paths().systemLayer.empty()) {
        std::string left;
        for (const auto& node : plan.nodes)
            if (!node.isSystemPM && node.pkgType != 3 && node.borrowedPayload.empty() && node.upstreamPayload.empty()
                && !node.alreadyInstalled)
                left += (left.empty() ? "" : " ") + (node.canonicalName.empty() ? node.name : node.canonicalName) + "@" + node.version;
        if (!left.empty())
            return std::unexpected("not in the system's store: " + left + " -- sudo xlings install " + left);
    }

    // Phase 1: Collect download tasks for non-installed packages
    log::debug("installer: {} node(s) in plan, dataDir={}", plan.nodes.size(), dataDir.string());
    std::vector<DownloadTask> dlTasks;
    std::unordered_set<std::string> plannedDownloads;
    // Nodes a gate below refused. Phase 2 walks plan.nodes again and is
    // otherwise unaware of anything decided here, so `continue` alone
    // only skips the download -- the package still runs install() and
    // config() and ends up registered. This set is what makes a refusal
    // mean refused.
    std::unordered_set<std::string> refusedNodes;
    // Nodes whose download the host lands in install_dir before install()
    // runs -- the recipes of spec "3" (design 2026-11-27 §9.7) -- with the
    // entry's `strip`. A recipe of spec 1 or 2 keeps the old path: extracted
    // beside the archive for its hook, staged after it when the hook left
    // install_dir empty.
    std::unordered_map<std::string, int> landings;
    // Findings made before the node is installed, by plan key.
    std::unordered_map<std::string, int> earlyFindings;
    // What a gate decided, as the node's outcome (design 2026-11-27 C1). A
    // refusal changed nothing; a failure here means the node is not run in
    // phase 2 and its dependents are reported failed because of it.
    const auto refuse = [&](const PlanNode& node, std::string why, std::string hint) {
        refusedNodes.insert(currentPlanKey);
        if (onStatus) {
            onStatus({ .name = node.name, .phase = InstallPhase::Refused, .progress = 0.0f,
                       .message = std::move(why), .errorCode = "E_UNSUPPORTED", .hint = std::move(hint) });
        } else {
            log::error("{}: {}", node.name, why);
        }
    };
    const auto fail_early = [&](const PlanNode& node, std::string why) {
        failedThisRun.try_emplace(currentPlanKey, std::string{});
        if (onStatus) {
            onStatus({ .name = node.name, .phase = InstallPhase::Failed, .progress = 0.0f,
                       .message = std::move(why) });
        } else {
            log::error("{}: {}", node.name, why);
        }
    };
    for (auto& node : plan.nodes) {
        currentPlanKey = detail_::plan_key_(node);
        if (node.alreadyInstalled || !node.borrowedPayload.empty() || !node.upstreamPayload.empty()) continue;

        const std::string hostArch =
            mcpplibs::xpkg::normalize_arch(detail_::detect_arch_());
        auto pkg = load_native_recipe(node.pkgFile, node.canonicalName);
        if (!pkg) {
            // Failed, not skipped (design 2026-11-27 §6.2): the node cannot
            // be installed, and phase 2 does not run it.
            fail_early(node, std::format("its recipe could not be read: {}", pkg.error()));
            continue;
        }

        // Refuse a recipe written against a spec this build does not
        // implement, rather than falling through to V1 semantics.
        //
        // Install only. An already-installed package whose recipe later
        // moved past us must still be removable -- taking something out
        // needs no understanding of the spec that put it in.
        const auto specSupport = xpkg_spec_support(pkg->spec);
        if (!specSupport.supported) {
            if (specSupport.declared > 0) {
                refuse(node, std::format("xpackage spec \"{}\" is newer than this xlings understands (max {})",
                                   pkg->spec, max_supported_xpkg_spec),
                       "xlings self update");
            } else {
                refuse(node, std::format("unreadable xpackage spec \"{}\"", pkg->spec), {});
            }
            continue;
        }

        // Asked of the resource this node is about to download, not of
        // the package-level `archs` union: a recipe whose macOS entry is a
        // darwin-arm64 tarball is installable on arm64 no matter what the
        // union says, and a V1 recipe with an under-declared union must
        // not be refused on the strength of a field nothing ever enforced.
        const auto* entry = find_entry(*pkg, platform, node.version);
        const auto compatibility = check_target_compatibility(
            *pkg, entry, platform, hostArch);
        if (!compatibility.supported) {
            refuse(node, compatibility_error(node.canonicalName, compatibility), {});
            continue;
        }
        // A single artifact whose architecture the entry does not state:
        // the finding `arch-unstated` (design 2026-11-27 §4), not a warn.
        if (!compatibility.advisory.empty()) {
            ++earlyFindings[currentPlanKey];
            detail_::record_finding_(node, "arch-unstated", compatibility.advisory, {});
        }

        auto archive = archive_task_for(node, *pkg, platform, hostArch, dlConfig, dataDir);
        if (!archive) {
            // Its hooks would run with no download and could leave an empty
            // payload recorded as installed (design 2026-11-27 §6.2).
            fail_early(node, std::format("its download could not be resolved: {}", archive.error()));
            continue;
        }
        if (!*archive) {
            log::debug("{}: no download source declared; "
                       "install hooks only", node.name);
            continue;
        }
        plannedDownloads.insert((*archive)->name);
        if (const auto spec = mcpplibs::xpkg::spec_number(pkg->spec); spec && *spec >= 3) {
            const auto resolved = mcpplibs::xpkg::resolve_resource(pkg->xpm, {
                .name = node.name, .version = node.version,
                .platform = std::string(platform), .arch = hostArch});
            landings[(*archive)->name] = resolved ? resolved->strip : 0;
        }
        dlTasks.push_back(std::move(**archive));
    }

    std::unordered_map<std::string, DownloadResult> downloadResults;
    // Plan keys whose download failed and has been reported as such.
    std::unordered_set<std::string> downloadFailed;

    // Download all
    if (!dlTasks.empty()) {
        log::debug("downloading {} package(s)...", dlTasks.size());
        // A failed download is reported once, below, with its reason. The
        // progress callback's -1 only marks the row in the download panel
        // (that is the TaskProgress state); turning it into a Failed status
        // as well produced a second, reasonless "[<pkg>] failed:" line in
        // the middle of the progress frames.
        auto results = download_all(dlTasks, dlConfig, onProgressState,
            [&](std::string_view name, float progress) {
                if (onStatus && progress >= 0) {
                    InstallStatus status;
                    status.name = std::string(name);
                    status.phase = InstallPhase::Downloading;
                    status.progress = progress;
                    onStatus(status);
                }
            }, cancel);

        // What no source had, once and together, before each node's failure.
        archives::report_unavailable(dlTasks, results);
        for (auto& r : results) {
            if (!r.success) {
                downloadFailed.insert(r.name);
                if (onStatus) {
                    InstallStatus status;
                    status.name = r.name;
                    // Set here: this is before the per-node loop, where the
                    // forwarding wrapper would fill in no key at all, and the
                    // outcome table is keyed by it.
                    status.planKey = r.name;   // a download task is named by its plan key
                    status.phase = InstallPhase::Failed;
                    status.message = std::format("download failed: {}", r.error);
                    status.errorCode = r.errorCode;
                    status.hint = r.hint;
                    onStatus(status);
                } else {
                    log::error("download failed for {}: {}", r.name, r.error);
                }
            } else {
                downloadResults[r.name] = r;
            }
        }
    }

    // The host glibc this subos recorded at creation, for rule A of the
    // closure check below. Read once per plan: the manifest cannot change
    // mid-install, and unknown (empty) stays unknown.
    std::optional<std::string> hostGlibcCache;
    auto host_glibc_recorded = [&]() -> const std::string& {
        if (!hostGlibcCache) {
            namespace mf = luban::subos::manifest;
            hostGlibcCache.emplace();
            if (auto doc = mf::read_document(Config::xvm_artifact_subos_dir()))
                *hostGlibcCache = mf::parse(*doc).host_glibc;
        }
        return *hostGlibcCache;
    };

    // Every payload the ledger references, built once for the whole plan.
    // Rebuilt per node it would be O(nodes x DB); the plan cannot register
    // anything before phase 2 starts, so one snapshot is correct for the
    // skip decision -- and the decision is about what a PREVIOUS run left
    // behind, which is exactly what this snapshot holds.
    const auto ledgerIndex = LedgerIndex(
        Config::versions(), Config::paths().homeDir.string());

    // Phase 2: Install each package in topological order
    for (auto& node : plan.nodes) {
        currentPlanKey = detail_::plan_key_(node);
        // Refused by a gate in phase 1, or failed there. Skipping here rather
        // than there is what keeps the refusal per-package: the rest of the
        // plan installs normally.
        if (refusedNodes.contains(currentPlanKey) || failedThisRun.contains(currentPlanKey)) continue;
        if (cancel && cancel->is_cancelled()) {
            return std::unexpected(std::string("cancelled"));
        }
        // A dependency failed earlier in this run (the plan is in topological
        // order, so every dependency has been tried): this node is reported
        // failed for that reason, with that code, and nothing of it runs.
        {
            std::string failedDep;
            for (const auto& spec : node.deps) {   // runtime and build
                const auto* dep = detail_::dep_node_for_(plan, node, spec);
                if (!dep) continue;
                const auto key = detail_::plan_key_(*dep);
                if (failedThisRun.contains(key) || refusedNodes.contains(key)
                    || downloadFailed.contains(key)) {
                    failedDep = key;
                    break;
                }
            }
            if (!failedDep.empty()) {
                const auto it = failedThisRun.find(failedDep);
                const auto code = it == failedThisRun.end() ? std::string{} : it->second;
                const auto message = std::format("not installed: its dependency {} failed", failedDep);
                if (onStatus) {
                    onStatus({ .name = node.name,
                               .phase = InstallPhase::Failed,
                               .progress = 0.0f,
                               .message = message,
                               .errorCode = code });
                } else {
                    log::error("{}: {}", node.name, message);
                }
                failedThisRun.try_emplace(currentPlanKey, code);
                continue;
            }
        }
        if (onStatus) {
            onStatus({ node.name, InstallPhase::Installing, 0.5f, "" });
        }

        // Build execution context (the one constructor, #566); what only an
        // install knows -- its dependencies and their exports -- is added below.
        auto targetRoot = node.storeRoot.empty() ? (dataDir / "xpkgs") : node.storeRoot;
        auto ctx = make_execution_context({
            .pkg_name = node.name,
            .version = node.version,
            .recipe = node.pkgFile,
            .install_dir = node_payload_path(node, dataDir),
            .xpkg_dir = node.pkgFile.parent_path(),
            .store = targetRoot,
        });
        const bool borrowedPayload = !node.sourceHome.empty();
        // Neither kind is this home's to write: no hook runs in it, nothing
        // is recorded in it.
        const bool linkedPayload = !node.upstreamPayload.empty();
        const bool readOnlyPayload = borrowedPayload || linkedPayload;
        std::error_code libsEc;
        if (!std::filesystem::is_directory(std::filesystem::path(ctx.pkgindex_dir) / "libs", libsEc)) {
            // Loud, because the alternative is a package that installs
            // "successfully" with none of its sysroot assets declared -- for
            // a recipe of spec 1 or 2 that imports an index lib, whose import
            // then answers with a stub. In spec 3 the import is an error, and
            // a recipe importing none has nothing to miss.
            const auto text = luban::platform::read_file_to_string(node.pkgFile.string());
            const bool importsLib = mcpplibs::xpkg::recipe_code(text).find("import(") != std::string::npos
                && text.find("xim.pkgindex.") != std::string::npos;
            if (importsLib && mcpplibs::xpkg::declared_spec(text).value_or("1") != "3") {
                // warn-ok: the modules are what a recipe may call; a call of a missing one is what fails
                log::warn("{}: no pkgindex libs/ found -- every "
                          "`xim.pkgindex.*` call in this recipe will be a "
                          "silent no-op (sysroot assets, driver dirs and "
                          "EGL/Vulkan manifests will NOT be declared)",
                          node.name);
            }
        }
        ctx.deps_list = node.deps;                  // legacy union (compat)
        ctx.runtime_deps_list = node.runtime_deps;  // split form
        ctx.build_deps_list   = node.build_deps;

        // self_exports: pre-resolve relative paths to absolute by
        // joining with this package's own install_dir.
        if (!node.exports.loader.empty()) {
            ctx.self_exports.loader = (ctx.install_dir / node.exports.loader).string();
        }
        ctx.self_exports.abi = node.exports.abi;
        ctx.self_exports.libdirs_declared = node.exports.libdirs_declared;
        for (auto& d : node.exports.libdirs) {
            ctx.self_exports.libdirs.push_back((ctx.install_dir / d).string());
        }

        // deps_exports: walk the topo plan to find each runtime dep
        // node and pull its exports (already populated by resolver).
        // Resolve relative paths against THAT dep's install_dir, not
        // ours. Strip @version when matching dep_spec → dep node, so
        // a runtime_deps entry "xim:glibc@2.39" matches the plan
        // node whose canonicalName == "xim:glibc" + version "2.39".
        //
        // The version half is a RANGE, not a literal. `xim:glibc@>=2.38`
        // resolves to the node at 2.39, and comparing the two as strings
        // makes them unequal -- so the dep matched no node, contributed no
        // exports, and elfpatch's predicate concluded "no loader provider
        // in deps" and patched nothing at all. The package installs
        // reporting success and is unusable: its own libraries keep a
        // build-time RPATH, so anything dlopen'd out of it fails to find
        // its siblings. Nothing in the output says so.
        //
        // Every recipe in the index pinned exactly, which is why this held
        // for as long as it did. Ranges are the documented syntax, and the
        // resolver already honours them -- this one comparison did not.
        // One default runtime per environment (part 3 §4): a runtime dep --
        // the libc, the C++ runtime beside it -- is bound through the home's
        // indirection, <home>/abi/<family>, not by its payload's path. The
        // links are made current first, so this node's hooks run against
        // them. A home whose links cannot be made binds by path, as before.
        std::optional<std::string> scopeFamily;
        bool scopeBinding = false;
        if (luban::platform::on_linux()) {
            if (std::ranges::any_of(node.runtime_deps, [&](const std::string& spec) {
                    const auto* d = detail_::dep_node_for_(plan, node, spec);
                    return d && abi::is_runtime(d->name);
                })) {
                // Inside a root the runtime is its generation's, mounted at
                // <home>/abi: bound through it, never switched from here.
                const char* rootInstance = std::getenv("XLINGS_ROOT_INSTANCE");
                if (std::error_code iec; rootInstance && *rootInstance
                                         && std::filesystem::exists(Config::paths().homeDir / "abi", iec)) {
                    scopeBinding = true;
                } else if (auto refreshed = abi::refresh(Config::paths().homeDir, std::format("install {}", node.name))) {
                    scopeBinding = true;
                    for (const auto& w : refreshed->what) log::info("runtime {}", w);
                } else {
                    // warn-ok: a fallback that works: the dependency is bound by its path
                    log::warn("{}: the home's runtime links could not be made ({}); binding by path",
                              node.name, refreshed.error());
                }
            }
        }
        for (auto& dep_spec : node.runtime_deps) {
            const auto* d = detail_::dep_node_for_(plan, node, dep_spec);
            if (!scopeBinding || !d || abi::is_cxx_runtime(d->name)) continue;
            if (auto p = abi::provider_at(d->name, d->version, node_payload_path(*d, dataDir)))
                if (auto f = abi::family_of(*p)) scopeFamily = f->tag;
        }
        for (auto& dep_spec : node.runtime_deps) {
            std::string dep_ver;
            if (auto at = dep_spec.find('@'); at != std::string::npos) {
                dep_ver = dep_spec.substr(at + 1);
            }
            {
                const auto* chosen = detail_::dep_node_for_(plan, node, dep_spec);
                if (!chosen) continue;
                const auto& depNode = *chosen;
                auto depInstallDir = node_payload_path(depNode, dataDir);

                // Recorded for EVERY runtime dep, declared exports or not.
                //
                // This used to `break` here when a dep declared nothing,
                // throwing away the depInstallDir just computed — and the
                // consumer then re-derived it from the dep's name, which
                // is a second answer to a question that has one. With two
                // versions of a package installed the two answers differ,
                // and the product is a binary whose interpreter comes from
                // one payload and whose RUNPATH from another. It faults
                // before main and blames a GLIBC_PRIVATE symbol.
                //
                // Design and the six edge cases the assertion below must
                // honour:
                // .agents/docs/2026-08-05-dependency-resolution-single-source.md
                mcpplibs::xpkg::ResolvedDep r;
                r.spec        = dep_spec;
                r.name        = depNode.canonicalName.empty()
                                    ? depNode.name : depNode.canonicalName;
                r.version     = depNode.version;
                r.install_dir = depInstallDir.string();
                r.source      = dep_ver.empty()            ? "plan-any"
                              : dep_ver == depNode.version ? "plan-exact"
                                                           : "plan-range";
                if (!depNode.exports.libdirs.empty() || depNode.exports.libdirs_declared) {
                    // Declared: these, and `{}` is none (a sysroot's target
                    // libraries are on no consumer's search path).
                    for (auto& d : depNode.exports.libdirs) {
                        r.libdirs.push_back((depInstallDir / d).string());
                    }
                } else {
                    // The {lib64, lib} convention, applied HERE and only
                    // here. It used to be applied by each consumer, which
                    // is how a convention becomes a second resolver.
                    for (const auto* sub : {"lib64", "lib"}) {
                        auto cand = depInstallDir / sub;
                        if (std::filesystem::is_directory(cand)) {
                            r.libdirs.push_back(cand.string());
                            break;
                        }
                    }
                }
                // Bound through the environment's runtime: the record says so
                // (`source: scope`), and its search path is the indirection.
                std::optional<mcpplibs::xpkg::DepExport> scoped;
                if (scopeBinding && abi::is_runtime(depNode.name)) {
                    const auto provider = abi::provider_at(depNode.name, depNode.version, depInstallDir);
                    const auto family = provider ? abi::family_of(*provider) : std::nullopt;
                    const auto tag = family ? family->tag
                                   : scopeFamily ? *scopeFamily
                                   : std::format("linux-{}-glibc", luban::platform::build().arch);
                    const auto via = abi::dir(Config::paths().homeDir, tag);
                    if (provider && (family || abi::is_cxx_runtime(depNode.name))) {
                        r.libdirs = {via.string()};
                        r.source = "scope";
                        mcpplibs::xpkg::DepExport e;
                        if (family) e.loader = abi::loader_path(Config::paths().homeDir, tag, provider->loader).string();
                        e.abi = depNode.exports.abi;
                        e.libdirs = {via.string()};
                        scoped = std::move(e);
                    }
                }
                ctx.resolved_deps[dep_spec] = std::move(r);
                if (scoped) {
                    ctx.deps_exports[dep_spec] = std::move(*scoped);
                    continue;
                }

                if (depNode.exports.loader.empty() && depNode.exports.libdirs.empty()) {
                    // Nothing declared: no DepExport entry, by design.
                    // The resolved record above is what consumers use.
                    continue;
                }
                mcpplibs::xpkg::DepExport e;
                if (!depNode.exports.loader.empty()) {
                    e.loader = (depInstallDir / depNode.exports.loader).string();
                }
                e.abi = depNode.exports.abi;
                for (auto& d : depNode.exports.libdirs) {
                    e.libdirs.push_back((depInstallDir / d).string());
                }
                ctx.deps_exports[dep_spec] = std::move(e);
            }
        }

        auto planKey = detail_::plan_key_(node);
        if (borrowedPayload) {
            const auto& selected = borrowedPlans.at(planKey);
            auto record = home::read_json_for_update(ctx.install_dir / ".xlings-resolution.json");
            if (!record) return std::unexpected(record.error());
            try {
                ctx.resolved_deps.clear();
                ctx.deps_exports.clear();
                ctx.runtime_deps_list.clear();
                for (const auto& entry : record->at("deps")) {
                    mcpplibs::xpkg::ResolvedDep dep;
                    dep.spec = entry.at("spec").get<std::string>();
                    dep.name = entry.at("name").get<std::string>();
                    dep.version = entry.at("version").get<std::string>();
                    dep.install_dir = entry.at("install_dir").get<std::string>();
                    dep.libdirs = entry.at("libdirs").get<std::vector<std::string>>();
                    // Bound through the environment's runtime (part 3 §4): the
                    // record names the system's <home>/abi; here it is this
                    // home's, whichever runtime this home has. Not part of the
                    // checked closure, as the closure's evidence says.
                    if (entry.value("source", std::string{}) == "scope") {
                        const auto provider = abi::provider_at(dep.name, dep.version, dep.install_dir);
                        const auto family = provider ? abi::family_of(*provider) : std::nullopt;
                        const auto tag = family ? family->tag
                                       : std::format("linux-{}-glibc", luban::platform::build().arch);
                        const auto via = abi::dir(Config::paths().homeDir, tag);
                        dep.source = "scope";
                        dep.libdirs = {via.string()};
                        mcpplibs::xpkg::DepExport exports;
                        exports.libdirs = dep.libdirs;
                        const auto matching = std::ranges::find_if(plan.nodes, [&](const auto& candidate) {
                            return candidate.canonicalName == dep.name && candidate.version == dep.version;
                        });
                        if (matching != plan.nodes.end()) exports.abi = matching->exports.abi;
                        if (family && provider)
                            exports.loader = abi::loader_path(Config::paths().homeDir, tag, provider->loader).string();
                        ctx.deps_exports[dep.spec] = std::move(exports);
                        ctx.runtime_deps_list.push_back(dep.spec);
                        ctx.resolved_deps[dep.spec] = std::move(dep);
                        continue;
                    }
                    dep.source = "system-layer-recorded";
                    std::error_code ec;
                    const auto actual = std::filesystem::canonical(dep.install_dir, ec);
                    if (ec || std::ranges::find(selected.payloads, actual) == selected.payloads.end())
                        return std::unexpected("recorded dependency escaped the checked system closure");
                    mcpplibs::xpkg::DepExport exports;
                    exports.libdirs = dep.libdirs;
                    const auto matching = std::ranges::find_if(plan.nodes, [&](const auto& candidate) {
                        return candidate.canonicalName == dep.name && candidate.version == dep.version;
                    });
                    if (matching != plan.nodes.end()) {
                        exports.abi = matching->exports.abi;
                        if (!matching->exports.loader.empty())
                            exports.loader = (actual / matching->exports.loader).string();
                    }
                    if (!exports.loader.empty() || !exports.libdirs.empty())
                        ctx.deps_exports[dep.spec] = std::move(exports);
                    ctx.runtime_deps_list.push_back(dep.spec);
                    ctx.resolved_deps[dep.spec] = std::move(dep);
                }
                ctx.deps_list = ctx.runtime_deps_list;
                for (const auto& spec : ctx.build_deps_list)
                    if (std::ranges::find(ctx.deps_list, spec) == ctx.deps_list.end()) ctx.deps_list.push_back(spec);
            } catch (const std::exception& error) {
                return std::unexpected("cannot read checked system dependency context: " +
                                       std::string(error.what()));
            }
        }
        auto dlIt = downloadResults.find(planKey);

        if (plannedDownloads.contains(planKey) && dlIt == downloadResults.end()) {
            // Already reported with its reason when the download failed.
            if (downloadFailed.contains(planKey)) continue;
            // A planned download with neither a result nor a failure is this
            // installer's own inconsistency, not something the user can act on.
            log::error("download artifact missing for {}", node.name);
            if (onStatus) {
                onStatus({ node.name, InstallPhase::Failed, 0.0f,
                           "internal: the planned download produced no result" });
            }
            continue;
        }
        // run_dir is the user's working directory (where xlings was invoked),
        // not the download/runtime directory. Hooks use it for resolving
        // relative paths and determining project install locations.
        ctx.run_dir = std::filesystem::current_path();

        if (dlIt != downloadResults.end()) ctx.install_file = dlIt->second.localFile;
        // Create executor and run hooks
        std::vector<std::filesystem::path> hookLogs;
        for (const auto hook : {"installed", "build", "install", "config", "uninstall"}) {
            hookLogs.push_back(detail_::hook_log_path_(
                node.canonicalName.empty() ? node.name : node.canonicalName,
                node.version, hook));
        }
        // A linked payload's config() runs as an installed payload's does on
        // every reconfigure -- it registers, it does not write the payload --
        // so it needs no sandbox of its own (one would make borrowing depend
        // on user namespaces). A system-layer payload keeps its confinement.
        // What a failed hook adds about the runtime at the standard loader
        // path it saw (#724 §4.1): empty when there is nothing to say.
        std::string runtimeNote;
        auto execResult = lua_boundary::create_executor(node.pkgFile, ctx, hookLogs, borrowedPayload, &runtimeNote);
        const auto with_runtime_note = [&](std::string message) {
            if (!runtimeNote.empty()) message += "\n  " + runtimeNote;
            return message;
        };
        if (!execResult) {
            log::error("failed to create executor for {}: {}",
                       node.name, execResult.error());
            if (onStatus) {
                onStatus({ node.name, InstallPhase::Failed, 0.0f,
                           execResult.error() });
            }
            continue;
        }

        auto& executor = *execResult;
        executor.set_log_level(std::string(log::level_string()));

        // Whether install() will run for this node. Extracting beside the
        // archive in the shared runtime directory is the install hook's
        // contract, not a general one: the example at xpkg-manifest-v1 §8.2
        // derives the extracted directory from install_file() (e.g.
        // `install_file():replace(".tar.xz", "")`), which only resolves to
        // something if extraction happened there first. A package with no
        // install hook never gets that shared-directory extraction -- it
        // stages from a private one instead, at the point staging actually
        // runs (below), and per xpkg-manifest-v1 §6 that is the only thing
        // it receives.
        const bool hasInstallHook =
            executor.has_hook(mcpplibs::xpkg::HookType::Install);
        // spec "3": the host lands the download, before install() (below).
        const auto landing = landings.find(planKey);
        const bool hostLands = landing != landings.end();

        // #736 (design 2026-11-27 §8.4): the directory a node's archive is
        // extracted into is its own, removed when the node ends -- whatever
        // way it ends -- so nothing of it is left for the next package.
        struct NodeExtractDir {
            std::filesystem::path dir;
            ~NodeExtractDir() {
                std::error_code ec;
                if (!dir.empty()) std::filesystem::remove_all(dir, ec);
            }
        } nodeExtract;
        if (dlIt != downloadResults.end() && !hostLands) {
            if (hasInstallHook && detail_::is_archive_(dlIt->second.localFile)) {
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Extracting, 0.35f, "" });
                }
                // Beside the download, in a directory of this node's own: a
                // flat archive used to merge into one shared tree, and a
                // recipe moving its `lib/` took every flat package's `lib/`
                // installed before it. The archive is linked into the
                // directory (copied where a link cannot be made) and
                // install_file() names that one, so both of a recipe's
                // readings hold: `install_file():replace(".tar.gz", "")` is the
                // extracted directory of a wrapped archive, and
                // `path.directory(install_file())` holds only this package's
                // files.
                // Beside install_file() as it is now: the download, or the
                // private copy a hook worker was given (its scratch).
                namespace fs = std::filesystem;
                const auto archive = ctx.install_file;
                const auto runtimeDir = archive.parent_path() / std::format(
                    "{}-{}-{}", node.namespaceName.empty() ? std::string("xim") : node.namespaceName,
                    node.name, node.version);
                std::error_code dirEc;
                fs::remove_all(runtimeDir, dirEc);
                fs::create_directories(runtimeDir, dirEc);
                nodeExtract.dir = runtimeDir;
                const auto own = runtimeDir / archive.filename();
                std::error_code linkEc;
                fs::create_hard_link(archive, own, linkEc);
                if (linkEc) {
                    linkEc.clear();
                    fs::copy_file(archive, own, fs::copy_options::overwrite_existing, linkEc);
                }
                if (dirEc || linkEc) {
                    const auto why = std::format("cannot prepare the extraction directory {}: {}",
                                                 runtimeDir.string(), (dirEc ? dirEc : linkEc).message());
                    log::error("[{}] {}", node.name, why);
                    if (onStatus) onStatus({ node.name, InstallPhase::Failed, 0.0f, why });
                    continue;
                }
                ctx.install_file = own;
                auto extracted = extract_archive_detailed(
                    ctx.install_file, runtimeDir,
                    detail_::extract_options_(onStatus, node.name));
                if (!extracted) {
                    auto error = std::move(extracted).error();
                    if (evict_invalid_archive_cache_(
                            dlIt->second.localFile, error)) {
                        // warn-ok: said before the failure it belongs to (Failed, next)
                        log::warn(
                            "evicted invalid archive cache for {}: {}",
                            node.name, dlIt->second.localFile.string());
                    }
                    log::error("extract failed for {}: {}",
                               node.name, error.message);
                    if (onStatus) {
                        auto wire = extract_wire_error_(error);
                        onStatus({
                            .name = node.name,
                            .phase = InstallPhase::Failed,
                            .progress = 0.0f,
                            .message = error.message,
                            .errorCode = std::move(wire.code),
                            .hint = std::move(wire.hint)});
                    }
                    continue;
                }
            }
        }
        // No download artifact: install_file stays empty (type-only packages
        // like auto-config don't need a payload).  Do NOT fall back to
        // node.pkgFile — that is the package *definition* file; an install
        // hook calling os.mv(install_file, install_dir) would move it out
        // of the package index, destroying the index entry.

        // Ensure install_dir exists so hooks can mv/cp into it
        if (!readOnlyPayload) {
            std::error_code ec;
            std::filesystem::create_directories(ctx.install_dir, ec);
            // A genuine failure here (commonly EACCES on a root-owned
            // dir left by a prior `sudo` install) used to be swallowed,
            // surfacing later as a confusing hook failure. Surface it.
            if (ec && !std::filesystem::is_directory(ctx.install_dir)) {
                // warn-ok: the hook's failure is the outcome; this names its cause first
                log::warn("create install dir {} failed: {}",
                          ctx.install_dir.string(), ec.message());
            }
        }

        // A payload that belongs to another platform is not installed,
        // whatever the records say. Only a PROVABLE mismatch overrides
        // them: Unknown (scripts, data, a type-only package) keeps the
        // fast path, so nothing that works today starts reinstalling.
        const auto payloadVerdict =
            classify_payload_platform(ctx.install_dir);
        const bool foreignPayload =
            payloadVerdict == PayloadPlatform::Foreign;
        if (foreignPayload && borrowedPayload) {
            const auto message = "system-layer payload is for another platform; reinstall it in its owner home";
            if (onStatus) onStatus({node.name, InstallPhase::Failed, 0.0f, message});
            continue;
        }
        if (foreignPayload) {
            log::warn("{}: installed payload is not for {} — reinstalling",
                      node.name, host_platform_tag());
            // warn-ok: says why the reinstall that follows happens
            log::warn("  payload: {}",
                      Config::display_path(ctx.install_dir));
        }

        bool payloadInstalled = (node.alreadyInstalled || readOnlyPayload) && !foreignPayload;

        // Check if already installed via hook
        if (foreignPayload) {
            // The hooks below all answer "is it installed", and every one
            // of them would say yes about the wrong platform's files.
        }
        else if (!payloadInstalled && executor.has_hook(mcpplibs::xpkg::HookType::Installed)) {
            auto hookResult = executor.check_installed(ctx);
            if (hookResult.success && !hookResult.version.empty()) {
                log::debug("{} already installed (version {})",
                          node.name, hookResult.version);
                payloadInstalled = true;
            }
        }
        // Default: check xvm version database when no installed hook.
        //
        // Trust-but-verify, in two directions, because this lookup crosses a
        // namespace boundary that the rest of the file does not.
        //
        // THE DB IS KEYED BY xvm TARGET -- A PROGRAM NAME. Everything else
        // that answers "is this installed" is keyed by PACKAGE identity:
        // `match.installed` (catalog.cpp) stats
        // `<store>/<ns>-x-<name>/<version>`, and `installation_state` below
        // takes a namespace argument. This lookup takes `node.name` alone, and
        // a short name is not an identity -- `xim:libdrm` and `compat:libdrm`
        // are two packages, and a store holding Mesa always has the first.
        //
        // What that cost, measured (mcpp#533): a source-build `compat:libdrm`
        // at the same upstream version as the `xim:libdrm` Mesa pulls in was
        // reported already-installed on the strength of Mesa's payload, its
        // `install()` never ran, and the tree it was supposed to build did not
        // exist. The consumer's build then failed four layers away, in a
        // linker command line, naming nothing that had anything to do with
        // package identity. The rule it silently imposed on index authors was
        // that no package may share a `<short name>@<version>` with any
        // package in any other namespace -- which is not knowable when the
        // descriptor is written, and which the ecosystem already violates 20
        // short names wide.
        //
        // ⭐ THE PAYLOAD PATH IS THE ANSWER, and `coordinate_from_payload_path`
        // is the code that already knows it: the installer WROTE that path, so
        // `<...>/xpkgs/<ns>-x-<package>/<version>` is not evidence about the
        // package, it is the package identity recorded at install time. Asking
        // it here costs one parse of a string we already have in hand.
        //
        // Compatibility is why this rejects rather than requires. A record
        // whose path does not parse as a store coordinate -- a self-managed
        // tool, a relocated payload, anything installed outside `xpkgs/` --
        // yields no coordinate and is accepted exactly as before. The
        // behaviour changes only where a DIFFERENT package's ownership can be
        // proven, which is the case that was wrong.
        //
        // The second direction is the older one: a DB entry alone isn't
        // enough. If the payload directory the entry points to is missing or
        // empty (payload manually rm'd, partial uninstall, FS corruption),
        // fall through and let the install hook re-create the payload.
        // Without this fall-through, `xlings install <pkg>@<ver>` reports
        // success without actually doing anything — the user can never recover
        // from a broken payload via the obvious command.
        else if (!payloadInstalled) {
            auto db = Config::versions();
            // The node's version is the entry the plan chose: that version,
            // not one it is a prefix of -- a 2.44.3 this command just
            // installed is not the entry 2.44 (#739, design 2026-11-27 §7.1).
            auto resolved = xvm::resolve_exact_version_key(db, node.name, node.version).value_or(std::string{});
            if (!resolved.empty()) {
                bool payload_ok = true;
                bool payload_is_ours = true;
                if (auto* vdata = xvm::get_vdata(db, node.name, resolved);
                    vdata && !vdata->path.empty()) {
                    auto expanded = xvm::expand_path(
                        vdata->path, Config::paths().homeDir.string());
                    if (xvm::payload_path_names_another_package(
                            expanded, node.namespaceName, node.name)) {
                        payload_is_ours = false;
                        auto owner =
                            xvm::coordinate_from_payload_path(expanded);
                        log::debug("{}: xvm entry {}@{} belongs to {} — "
                                   "not this package; running install hook",
                                   node.canonicalName, node.name, resolved,
                                   owner ? owner->canonical()
                                         : std::string("another package"));
                    }
                    std::error_code ec;
                    payload_ok = std::filesystem::is_directory(expanded, ec)
                              && payload_has_content(expanded);
                }
                if (payload_is_ours && payload_ok) {
                    log::debug("{} already installed in xvm (version {})",
                              node.name, resolved);
                    payloadInstalled = true;
                } else if (payload_is_ours) {
                    log::debug("{} registered as {} in xvm but payload "
                              "missing — re-running install hook",
                              node.name, resolved);
                }
            }
        }

        // The one that closes #541 ①.
        //
        // Everything above answers "is there a payload here". A hook that
        // failed halfway leaves one, so every check above says yes and the
        // hook is never re-run: the repair command's own precondition is
        // satisfied by the wreckage it exists to clear. `installation_state`
        // asks whether the payload and the records AGREE, and re-runs the
        // hook when they do not.
        //
        // Positive evidence only -- a stamp that predates the `registered`
        // field yields no verdict, so a home installed by an older client
        // does not start reinstalling itself. See install_state.cppm.
        if (payloadInstalled && !foreignPayload && !readOnlyPayload) {
            const auto state = installation_state(
                ledgerIndex, node.namespaceName, node.name, node.version,
                ctx.install_dir);
            if (state.is_incomplete()) {
                log::warn("[{}@{}] previous install left an incomplete "
                          "state ({}); running its install hook again",
                          node.name, node.version, state.reason);
                payloadInstalled = false;
            }
        }

        // A payload of another packaging revision (#620). Asked again here,
        // not only by the planner, because the fast paths above -- the
        // `installed` hook and the version database -- each answer
        // "installed" about it, which is how `install` of an already
        // installed version returned without looking at the recipe.
        //
        // The old tree is moved aside only now: the artifact was downloaded
        // and verified in phase 1 and extracted above, so every step that
        // can fail without touching the store has already run. From here to
        // `commit` below, any early exit of this iteration destroys
        // `replacement`, which removes the partial tree and puts the old one
        // back (PayloadReplacement, payload.cppm).
        std::optional<PayloadReplacement> replacement;
        if (const auto revision = foreignPayload || readOnlyPayload
                ? RevisionVerdict{}
                : payload_revision_verdict(ctx.install_dir, node.revision);
            revision.stale || (payloadInstalled && !node.rebindReason.empty())) {
            log::info("reinstalling {}@{}: {}", node.name, node.version,
                      revision.stale ? revision.reason() : node.rebindReason);
            auto aside = set_aside_payload(ctx.install_dir);
            if (!aside) {
                const auto message = std::format(
                    "{}; the installed payload (revision {}) is unchanged",
                    aside.error(), revision.recorded);
                log::error("[{}@{}] {}", node.name, node.version, message);
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f, message });
                }
                continue;
            }
            replacement.emplace(std::move(*aside));
            payloadInstalled = false;
        }

        // Nothing left to do (#632): the payload is current, and its config()
        // already ran in the scope this command writes, at this revision. Same
        // function the planner asked, asked again now because an earlier node
        // of this run may have changed the scope's state. A build-only dep
        // never configures, so a present one is always done. `--reconfig`
        // takes every node down the path below, which is what every install
        // did before -- 89 nodes of config and ~85 s for an app that was
        // already installed, with nothing printed.
        if (payloadInstalled && !reconfig && node.pkgType != 3 /* Config */
            && !node.migrateRecord && node.rebindReason.empty()) {
            bool done = node.kind == DepKind::Build;
            if (!done) {
                const auto identity = configured_identity(
                    node.namespaceName, node.name, node.version);
                const auto verdict = configured_verdict(
                    Config::configured_revision(identity),
                    node.revision, Config::versions_mut(),
                    Config::workspace_installed(),
                    Config::paths().homeDir.string(),
                    node.namespaceName, node.name, node.version,
                    node.hostFacts, Config::host_facts_record(identity));
                done = verdict.configured;
                if (!done) {
                    log::debug("[{}@{}] configuring in this scope: {}",
                               node.name, node.version, verdict.reason);
                }
            }
            if (done) {
                if (onStatus) {
                    onStatus({ .name = node.name,
                               .phase = InstallPhase::Done,
                               .progress = 1.0f,
                               .message = "already configured",
                               .payloadReused = true });
                }
                log::debug("{}@{} already configured in this scope",
                           node.name, node.version);
                continue;
            }
        }

        // spec "3": the download's content is in install_dir before
        // install() runs, laid out as the entry's `strip` says (design
        // 2026-11-27 §9.7). install() only adjusts it, and may be absent.
        // The same private extraction and staging a package without an
        // install hook has always had; a download that is not an archive
        // is placed as it is, under its own name.
        if (hostLands && !payloadInstalled && dlIt != downloadResults.end()) {
            if (onStatus) onStatus({ node.name, InstallPhase::Extracting, 0.35f, "" });
            auto landed = detail_::land_download_(dlIt->second.localFile, ctx.install_dir,
                                                  detail_::runtime_dir_(node, dataDir), planKey,
                                                  landing->second,
                                                  detail_::extract_options_(onStatus, node.name));
            if (!landed) {
                if (landed.error().kind == ExtractErrorKind::InvalidInputArchive
                    && evict_invalid_archive_cache_(dlIt->second.localFile, landed.error())) {
                    // warn-ok: said before the failure it belongs to (Failed, next)
                    log::warn("evicted invalid archive cache for {}: {}",
                              node.name, dlIt->second.localFile.string());
                }
                log::error("cannot place the download of {}: {}", node.name, landed.error().message);
                write_payload_failure_marker(ctx.install_dir, node.version, landed.error().message);
                if (onStatus) {
                    auto wire = extract_wire_error_(landed.error());
                    onStatus({ .name = node.name,
                               .phase = InstallPhase::Failed,
                               .progress = 0.0f,
                               .message = landed.error().message,
                               .errorCode = std::move(wire.code),
                               .hint = std::move(wire.hint) });
                }
                continue;
            }
        }

        // The compatibility layer's calls of install() that did not do what
        // they name (design 2026-11-27 §9.6), for the empty-payload rule below.
        std::vector<mcpplibs::xpkg::HookCallFailure> installCallFailures;
        // What the node's hooks said, and where their output is (§9.2).
        std::vector<HookNoticeLine> nodeNotices;
        std::vector<std::string> nodeHookLogs;
        // Run install hook
        if (!payloadInstalled && executor.has_hook(mcpplibs::xpkg::HookType::Install)) {
            log::debug("installing {}...", node.name);
            log::debug("installer: install_dir={}", ctx.install_dir.string());
            // Set cwd to the download/runtime directory so hooks can
            // find downloaded files via relative paths.  ctx.run_dir
            // (user's original cwd) is exposed via system.rundir().
            // When there is no download artifact we fall back to the
            // runtime dir rather than install_dir: hooks commonly start
            // with os.tryrm(install_dir) to get a clean slate, which
            // would delete the CWD and cause subsequent getcwd() calls
            // to fail.
            auto hookCwd = (dlIt != downloadResults.end())
                ? ctx.install_file.parent_path()
                : detail_::runtime_dir_(node, dataDir); // fallback to runtime dir
            detail_::ScopedCurrentDir_ installCwd(hookCwd);

            // Inject XLINGS_BUILDDEP_<UPPER>_PATH for every build_dep
            // declared by this node, and prepend their bin/ dirs to
            // PATH for the duration of the hook. The hook (and any
            // subprocess it spawns) sees both forms; xpkg-side
            // pkginfo.build_dep() picks the env path first.
            std::string oldPath = std::getenv("PATH") ? std::getenv("PATH") : "";
            std::vector<std::string> setEnvKeys;
            std::string newPath = oldPath;
            for (auto& bd : node.build_deps) {
                auto bdDir = locate_dep_install_dir_(plan, node, dataDir, bd);
                if (bdDir.empty()) {
                    log::debug("[{}] build_dep '{}' not found in plan",
                               node.name, bd);
                    continue;
                }
                std::string nameOnly = bd;
                if (auto a = nameOnly.find('@'); a != std::string::npos)
                    nameOnly.resize(a);
                if (auto c = nameOnly.find(':'); c != std::string::npos)
                    nameOnly = nameOnly.substr(c + 1);
                std::string upper;
                upper.reserve(nameOnly.size());
                for (char c : nameOnly) {
                    upper += std::isalnum(static_cast<unsigned char>(c))
                        ? static_cast<char>(std::toupper(static_cast<unsigned char>(c)))
                        : '_';
                }
                auto envKey = "XLINGS_BUILDDEP_" + upper + "_PATH";
                luban::platform::set_env_variable(envKey, bdDir.string());
                setEnvKeys.push_back(envKey);
                auto bdBin = (bdDir / "bin").string();
                if (std::filesystem::exists(bdDir / "bin")) {
                    newPath = bdBin + std::string(1, luban::platform::path_separator()) + newPath;
                }
                log::debug("[{}] build_dep {} -> {} (env {})",
                           node.name, bd, bdDir.string(), envKey);
            }
            if (!setEnvKeys.empty()) {
                luban::platform::set_env_variable("PATH", newPath);
            }

            // The commands the hook runs write to a log, not to the
            // terminal the progress output owns; a failure prints its tail.
            ctx.hook_log = detail_::hook_log_path_(
                node.canonicalName.empty() ? node.name : node.canonicalName,
                node.version, "install");
            mcpplibs::xpkg::HookResult hookResult;
            {
                detail_::HookHeartbeat_ heartbeat(onStatus, node.name, planKey,
                                                  "install", ctx.hook_log);
                luban::journal::Timed timed(planKey + " install hook");
                hookResult = executor.run_hook(
                    mcpplibs::xpkg::HookType::Install, ctx);
            }
            const auto hookLog = std::exchange(ctx.hook_log, {});
            detail_::collect_hook_report_("install", hookResult, hookLog, nodeNotices, nodeHookLogs);

            // Restore env regardless of hook outcome
            if (!setEnvKeys.empty()) {
                luban::platform::set_env_variable("PATH", oldPath);
                for (auto& k : setEnvKeys) {
                    luban::platform::set_env_variable(k, "");
                }
            }

            // Each failed call is a finding (`hook-call-failed`), whatever the
            // outcome: the hook's behaviour is the frozen layer's.
            for (const auto& f : hookResult.call_failures) {
                ++earlyFindings[planKey];
                detail_::record_finding_(node, "hook-call-failed",
                                         std::format("install(): {}({}) failed: {}", f.call, f.what, f.why),
                                         ctx.install_dir);
            }
            installCallFailures = hookResult.call_failures;

            if (!hookResult.success) {
                auto message = with_runtime_note(detail_::format_hook_failure(
                    "install", hookResult, hookLog));
                // Record the failure ON the payload. Without this the next
                // `xlings install` finds a non-empty directory, concludes
                // "already installed", skips the hook, and reports success
                // -- the state #541 ① calls permanently stuck. The payload
                // is the only place the next run is guaranteed to look.
                write_payload_failure_marker(
                    ctx.install_dir, node.version, message);
                if (onStatus) {
                    onStatus({ .name = node.name, .phase = InstallPhase::Failed, .progress = 0.0f,
                               .message = std::move(message), .notices = nodeNotices,
                               .hookLogs = nodeHookLogs });
                }
                continue;
            }
        } else if (!payloadInstalled && node.pkgType == 1 /* Script */) {
            log::debug("installing script {}...", node.name);
            if (!script::default_install(node, ctx)) {
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               "default script install failed" });
                }
                continue;
            }
        } else if (!payloadInstalled && node.pkgType == 4 /* Subos */) {
            log::debug("installing subos base {}...", node.name);
            if (!subos::default_install(node, ctx)) {
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               "default subos install failed" });
                }
                continue;
            }
        }

        // Staging: install_dir is still empty after every hook that ran
        // above. Two shapes reach here -- a package with no install hook at
        // all, and one whose hook left install_dir empty (a tarball with no
        // top-level directory of its own, e.g. the patchelf case noted below
        // at the auto-stamp comment, where the hook's own os.mv has nothing
        // to move). Either way the archive is (re-)extracted into a private
        // directory unique to this installation and staged from there. This
        // deliberately never reads the shared runtime directory: that
        // directory holds every package's downloads and sidecars, and
        // stage_extracted_payload_ moves EVERY entry it is given
        // (xpkg-manifest-v1 §6).
        if (!payloadInstalled && !hostLands && !detail_::has_directory_entries_(ctx.install_dir)
            && dlIt != downloadResults.end()
            && detail_::is_archive_(dlIt->second.localFile)) {
            if (onStatus) {
                onStatus({ node.name, InstallPhase::Extracting, 0.35f, "" });
            }
            const auto stageDir = detail_::private_stage_dir_(
                detail_::runtime_dir_(node, dataDir), planKey);
            detail_::ScopedStageDir_ stageGuard(stageDir);

            auto extracted = extract_archive_detailed(
                dlIt->second.localFile, stageDir,
                detail_::extract_options_(onStatus, node.name));
            if (!extracted) {
                auto error = std::move(extracted).error();
                if (evict_invalid_archive_cache_(
                        dlIt->second.localFile, error)) {
                    // warn-ok: said before the failure it belongs to (Failed, next)
                    log::warn("evicted invalid archive cache for {}: {}",
                              node.name, dlIt->second.localFile.string());
                }
                log::error("extract failed for {}: {}",
                           node.name, error.message);
                if (onStatus) {
                    auto wire = extract_wire_error_(error);
                    onStatus({ .name = node.name,
                               .phase = InstallPhase::Failed,
                               .progress = 0.0f,
                               .message = error.message,
                               .errorCode = std::move(wire.code),
                               .hint = std::move(wire.hint) });
                }
                continue;
            }

            if (!detail_::stage_extracted_payload_(*extracted, ctx.install_dir)) {
                log::error("failed to stage extracted payload for {}", node.name);
                write_payload_failure_marker(
                    ctx.install_dir, node.version,
                    "failed to stage extracted payload");
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               "failed to stage extracted payload" });
                }
                continue;
            }
        }

        // E16 (design 2026-11-27 §9.6): install() reported success, some of
        // its calls did not do what they name, and install_dir is still empty
        // after the staging above -- the payload that was to be moved is not
        // there. Failed, naming the calls. An empty payload with no failed
        // call is a package whose payload lives elsewhere, as before.
        if (!payloadInstalled && !installCallFailures.empty()
            && !detail_::has_directory_entries_(ctx.install_dir)) {
            std::string calls;
            for (std::size_t i = 0; i < installCallFailures.size() && i < 5; ++i) {
                const auto& f = installCallFailures[i];
                calls += std::format("\n  {}({}): {}", f.call, f.what, f.why);
            }
            if (installCallFailures.size() > 5)
                calls += std::format("\n  and {} more", installCallFailures.size() - 5);
            const auto message = std::format(
                "install() reported success, but its payload is empty and these calls failed:{}", calls);
            write_payload_failure_marker(ctx.install_dir, node.version, message);
            if (onStatus) onStatus({ .name = node.name, .phase = InstallPhase::Failed, .progress = 0.0f,
                                     .message = message, .notices = nodeNotices, .hookLogs = nodeHookLogs });
            continue;
        }

        if (!payloadInstalled && !detail_::normalize_file_install_(ctx.install_dir)) {
            log::error("failed to normalize file install layout for {}", node.name);
            write_payload_failure_marker(
                ctx.install_dir, node.version,
                "failed to normalize file install layout");
            if (onStatus) {
                onStatus({ node.name, InstallPhase::Failed, 0.0f,
                           "failed to normalize file install layout" });
            }
            continue;
        }

        // Auto-stamp: drop a `.xim-installed` marker in install_dir if
        // it's still empty after every install path (hook + extracted-
        // payload fallback + script default). Wrapper packages
        // (linux-headers, fromsource:* aliases) legitimately leave
        // install_dir empty because their real payload lives in a
        // separately-installed dep — without a stamp, xlings's
        // installed-probe (`is_directory && !is_empty`) reports
        // "not installed" and re-runs install + config on every
        // dependent install. Critical: this MUST come after
        // stage_extracted_payload_ above; otherwise a stamp written
        // earlier would falsely make install_dir look "non-empty"
        // and skip the extracted-payload fallback (which exists for
        // packages whose hook silently no-ops, e.g. patchelf where
        // the tarball has no top-level dir).
        if (!payloadInstalled && node.pkgType != 3 /* Config */) {
            // TODO(config): formalize config packages as repeatable,
            // no-install procedures in libxpkg/spec. Keep current hook
            // semantics for now; just avoid xlings-owned markers that
            // would make an otherwise empty config directory look
            // installed.
            executor.apply_install_stamp_if_empty(ctx);
        }

        // Record which platform produced this payload. Written on every
        // path that just installed one, and also when the fast path was
        // taken and the heuristic had to be consulted -- that second case
        // is the self-heal: a pre-stamp payload is classified once and
        // never again.
        // Record which platform produced this payload -- but ONLY after a
        // path that actually installed one, and only if the files on disk
        // agree. Stamping unconditionally is worse than not stamping at
        // all: an install hook that started with os.tryrm(install_dir) and
        // then had no artifact to unpack (the shape a foreign payload
        // reaches here in) would leave an empty directory carrying this
        // platform's stamp, and every later run would believe it.
        if (!payloadInstalled && node.pkgType != 3 /* Config */
            && classify_payload_content(ctx.install_dir)
                   != PayloadPlatform::Foreign) {
            write_payload_stamp(ctx.install_dir, node.version,
                                kRegisteredUnrecorded, node.revision);
        }

        // Apply elfpatch auto-patching if the install hook enabled it
        if (!payloadInstalled) {
            // Ensure binDir is in PATH so elfpatch can find patchelf.
            //
            // Deliberately left in place for the rest of the process, and now
            // load-bearing beyond elfpatch: every later hook of this plan sees
            // the scope's bin/ first on PATH, and recipes rely on running a
            // dependency installed EARLIER IN THE SAME PLAN by name through
            // it -- musl-gcc runs `patchelf`, media-crawler `uv`,
            // mcpp-vscode-clangd `mcpp`, claude-llm `claude`; gcc's config
            // even calls <bindir>/gcc-specs-config by path. Which is why the
            // routing table is rebuilt after each node rather than once at the
            // end of the plan (measured 2026-09-29, #632 §1).
            auto binDir = ctx.bin_dir.string();
            auto curPath = std::string(std::getenv("PATH") ? std::getenv("PATH") : "");
            if (!binDir.empty() && curPath.find(binDir) == std::string::npos) {
                luban::platform::set_env_variable("PATH",
                    binDir + std::string(1, luban::platform::path_separator()) + curPath);
                curPath = binDir + std::string(1, luban::platform::path_separator()) + curPath;
            }
            // The patchelf this plan installs is the one the later nodes are
            // relocated with -- from its payload, since a home that was
            // never initialised has no shim for it. (One the user removed
            // is not used: only this plan's.)
            if (node.name == "patchelf" && std::filesystem::is_regular_file(ctx.install_dir / "bin" / "patchelf")) {
                luban::platform::set_env_variable("PATH", (ctx.install_dir / "bin").string()
                    + std::string(1, luban::platform::path_separator()) + curPath);
            }
            // elfpatch decides what would change before it looks for a tool
            // (design 2026-11-27 §9.3, libxpkg 0.0.68): files to relocate and
            // no tool to do it is a failed install, said with how to get the
            // tool (the tools table); nothing to relocate passes, tool or not.
            // This replaces the fail-closed guess of part 2 §2.4 G1b, which
            // refused a payload that linked the xlings glibc whether or not
            // anything in it needed relocating. The node's context goes with
            // it: a recipe with no install hook (spec 3's declarative install,
            // placed above) ran no hook that could have handed it over.
            auto epResult = executor.apply_elfpatch_auto(ctx);
            if (epResult.elfpatch && epResult.elfpatch->outcome == "failed") {
                const auto& ep = *epResult.elfpatch;
                const auto why = std::format("its ELF files could not be relocated: {}", ep.reason);
                write_payload_failure_marker(ctx.install_dir, node.version, why);
                if (onStatus) {
                    onStatus({ .name = node.name, .phase = InstallPhase::Failed, .progress = 0.0f,
                               .message = why,
                               .hint = ep.tool_missing.empty() ? std::string{}
                                                               : ::luban::subos::tools::how_to_get(ep.tool_missing),
                               .notices = nodeNotices, .hookLogs = nodeHookLogs });
                }
                continue;
            }
            if (epResult.elfpatch) {
                const auto& ep = *epResult.elfpatch;
                log::debug("{}: elfpatch: {} ({} scanned, {} patched, {} skipped for another machine, "
                           "{} with nothing to resolve, {} listed){}", node.name, ep.outcome, ep.scanned,
                           ep.patched, ep.skipped_foreign, ep.skipped_static, ep.skipped_listed,
                           ep.reason.empty() ? std::string{} : ": " + ep.reason);
            } else if (epResult.success && !epResult.output.empty()) {
                log::debug("{}: elfpatch auto: {}", node.name, epResult.output);
            } else if (!epResult.success) {
                log::debug("{}: elfpatch auto failed: {}", node.name, epResult.error);
            }

            // The invariant, checked on what elfpatch actually wrote
            // rather than on what it was asked to write.
            //
            // Everything above is supposed to make a violation
            // unconstructible. This is the layer that does not take that
            // on trust — and it is cheap, a string compare per ELF. What
            // it replaces is a segmentation fault in the user's terminal
            // days later, reported as an undefined GLIBC_PRIVATE symbol
            // that names neither a package nor a version.
            if (auto bad = elfcheck::scan_payload(ctx.install_dir);
                !bad.empty()) {
                for (const auto& f : bad) {
                    log::error("{}", elfcheck::describe(f));
                }
                log::error("  this is a resolution defect, not a bad "
                           "payload -- report it with the two paths above");
                const auto failure = std::format(
                    "{}@{}: loader/libc payload mismatch in {} binary(ies)",
                    node.name, node.version, bad.size());
                // One node's refusal, reported as one node's failure.
                //
                // This used to `return std::unexpected(...)`, the shape the
                // caller documents as "cancel or a plan-level error". One
                // refused dependency therefore took the whole plan down
                // (`install bun` died on node), the caller emitted a
                // non-recoverable Internal error, no install_summary was
                // sent, and -- unlike every other hook failure -- no marker
                // was written: the payload sat on disk with nothing saying
                // why. Same marker, same status event and same `continue` as
                // the install and config hooks; the exit code follows from
                // failedCount as it does for them.
                write_payload_failure_marker(ctx.install_dir, node.version,
                                             failure);
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               failure });
                }
                continue;
            }
        }

        if (!readOnlyPayload && node.pkgType != 3 /* Config */
            && (!payloadInstalled || reconfig || node.migrateRecord)) {
            if (auto evidence = detail_::save_resolution_(node, ctx); !evidence) {
                log::error("failed to record resolution for {}: {}", node.name, evidence.error());
                write_payload_failure_marker(ctx.install_dir, node.version, evidence.error());
                if (onStatus) {
                    onStatus({node.name, InstallPhase::Failed, 0.0f, evidence.error()});
                }
                continue;
            }
        }

        // The recipe kept beside the payload before its config publishes it: what the payload
        // declares (a presenter's `presents`) is read from there by the publication itself.
        if (!readOnlyPayload && node.pkgType != 3 /* Config */) {
            // TODO(config): same soft policy as the install stamp. A
            // config package with no author-created payload must not
            // become installed solely because xlings copied metadata into
            // install_dir. Future libxpkg/spec work should define the
            // stricter config contract.
            if (auto snapshot = detail_::save_xpkg_snapshot_(node.pkgFile, ctx.install_dir);
                !snapshot) {
                log::error("failed to save xpkg snapshot for {}: {}",
                           node.name, snapshot.error());
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               snapshot.error() });
                }
                continue;
            }
        }

        std::size_t appliedInstallRequests = 0;
        // Process deferred pkgmanager.install()/remove() requests synchronously
        // before config hook, so config can access sub-dependencies
        {
            auto reqs = executor.install_requests();
            if (!reqs.empty() && onInstallRequests) {
                for (auto& req : reqs) {
                    log::debug("[{}] deferred {}: {}", node.name, req.op, req.target);
                }
                onInstallRequests(reqs);
                appliedInstallRequests = reqs.size();
            }
        }

        if (node.kind == DepKind::Build) {
            // Build-only deps: payload is on disk and resolvable via
            // pkginfo.build_dep() / XLINGS_BUILDDEP_*_PATH. We skip
            // config hook + xvm operations entirely so the dep does
            // NOT take over a workspace slot or get a PATH shim.
            log::debug("[{}] kind=Build: skipping config hook / workspace activation",
                       node.name);
        } else if (!executor.has_hook(mcpplibs::xpkg::HookType::Config) && node.pkgType == 1 /* Script */ && !borrowedPayload) {
            if (!script::default_config(
                    node,
                    dataDir,
                    detail_::effective_version_namespace_(
                        Config::versions_mut(), node, dataDir))) {
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               "default script config failed" });
                }
                continue;
            }
        } else if (!executor.has_hook(mcpplibs::xpkg::HookType::Config) && node.pkgType == 4 /* Subos */ && !borrowedPayload) {
            if (!subos::default_config(
                    node,
                    dataDir,
                    detail_::effective_version_namespace_(
                        Config::versions_mut(), node, dataDir))) {
                if (onStatus) {
                    onStatus({ node.name, InstallPhase::Failed, 0.0f,
                               "default subos config failed" });
                }
                continue;
            }
        } else {
            std::string configFailure;
            std::string configCode;
            if (!detail_::run_config_hook_(
                    node, dataDir, executor, ctx, onStatus,
                    useAfterInstall, &configFailure,
                    borrowedPayload ? &borrowedPlans.at(planKey) : nullptr,
                    &earlyFindings[planKey], &nodeNotices, &nodeHookLogs, &configCode)) {
                // Same reason as the install hook above, and this one
                // matters more: config is where registration happens, so
                // its failure is exactly "payload on disk, ledger empty" --
                // the state that used to be indistinguishable from a
                // package that legitimately registers nothing.
                if (configFailure.starts_with("config hook failed"))
                    configFailure = with_runtime_note(std::move(configFailure));
                std::string hint;
                if (configCode == "E_FOREIGN_MACHINE") {
                    // Rule M: another machine's payload is not kept. One this
                    // run set aside comes back (`replacement`); one it found
                    // installed is left to `self doctor`, which reports it.
                    hint = machine_rule::hint();
                    if (!payloadInstalled && !readOnlyPayload && !replacement)
                        (void)remove_payload_dir(ctx.install_dir, node.version);
                } else if (!readOnlyPayload) {
                    write_payload_failure_marker(ctx.install_dir, node.version, configFailure);
                }
                if (onStatus) {
                    onStatus({ .name = node.name, .phase = InstallPhase::Failed, .progress = 0.0f,
                               .message = std::move(configFailure), .errorCode = configCode,
                               .hint = std::move(hint), .notices = nodeNotices,
                               .hookLogs = nodeHookLogs });
                }
                continue;
            }
        }

        const auto allRequests = executor.install_requests();
        if (allRequests.size() < appliedInstallRequests) {
            return std::unexpected("hook install request snapshot regressed");
        }
        if (onInstallRequests && allRequests.size() > appliedInstallRequests) {
            std::vector<mcpplibs::xpkg::InstallRequest> pendingRequests(
                allRequests.begin() + static_cast<std::ptrdiff_t>(appliedInstallRequests),
                allRequests.end());
            onInstallRequests(pendingRequests);
        }

        // C2, execution point 2 (warn-only): the closure predicate the
        // index CI enforces, evaluated where the payload actually lands.
        // mcpp#392 happened on a machine no CI ever saw. Fresh installs
        // only -- a re-mapped payload was scanned when it first arrived,
        // and re-scanning a 400MB payload on every dependent install
        // would price the check out of existence.
        // What they find is a finding, not a warn: it does not change the
        // outcome (§15 item 6 of design 2026-11-27); the command counts them,
        // `-v` shows each, and <home>/logs/findings.ndjson keeps them.
        int nodeFindings = 0;
        if (!payloadInstalled && node.pkgType != 3 /* Config */) {
            const auto rep = closurecheck::scan_payload(
                ctx.install_dir, dataDir / "xpkgs", host_glibc_recorded());
            const auto finding = [&](std::string_view rule, const std::string& text) {
                ++nodeFindings;
                detail_::record_finding_(node, rule, text, ctx.install_dir);
            };
            for (const auto& m : rep.missing)
                finding("closure-missing", closurecheck::describe_missing(m));
            if (rep.floor)
                finding("closure-glibc-floor", closurecheck::describe_floor(*rep.floor));
            if (rep.nonTransitive)
                finding("closure-non-transitive", closurecheck::describe_non_transitive(*rep.nonTransitive));
            // Rule P (§8.2): no build machine path in what a consumer reads.
            std::vector<std::filesystem::path> homes{Config::paths().homeDir, dataDir};
            for (const auto& store : Config::stores()) homes.push_back(store);
            if (!Config::paths().systemLayer.empty()) homes.push_back(Config::paths().systemLayer);
            if (const auto paths = build_paths::scan(ctx.install_dir, homes); paths.files > 0)
                finding("payload-build-path", build_paths::describe(paths, ctx.install_dir));
        }

        // Re-stamp with what the install actually REGISTERED.
        //
        // The stamp above was written before the config hook ran, because
        // its other job -- recording which platform produced the payload --
        // has to happen on the install path. The registration count can
        // only be known here, after the hook and after xvm accepted (or
        // silently dropped) what it produced.
        //
        // This is the observation that makes a finished install checkable.
        // Without it, "the run reached the end" and "the run did its work"
        // are the same output, which is how a stack that wired nothing
        // reported `installed` on a real home.
        //
        // The recipe's revision is recorded on this path too. A payload this
        // run did not install reached here either current by the revision
        // check above, which makes the two numbers equal, or with no stamp
        // and so no verdict, which the recipe's revision now adopts.
        if (node.pkgType != 3 /* Config */) {
            const auto registered = count_ledger_registrations(
                Config::versions(), Config::paths().homeDir.string(),
                node.namespaceName, node.name, node.version);
            if (!readOnlyPayload) {
                write_payload_stamp(ctx.install_dir, node.version, registered,
                                    node.revision);
            }

            // Only here, after every step that can fail: the record is what
            // lets the next install skip this node, so it must never say
            // "configured" about a config that did not finish. Saved now
            // rather than at the end of the plan -- a run killed halfway
            // keeps what it finished, and whatever it did not record simply
            // configures again next time.
            if (node.kind != DepKind::Build) {
                const auto identity = configured_identity(
                    node.namespaceName, node.name, node.version);
                Config::mark_configured(identity, node.revision);
                // The facts config() just read, as they read now: the record
                // a use site checks them against (xim::host_facts).
                Config::mark_host_facts(identity, host_facts::read(node.hostFacts));
                Config::save_workspace();
            }
        }

        if (catalog_) {
            catalog_->mark_installed(PackageMatch{
                .rawName = node.rawName,
                .name = node.name,
                .version = node.version,
                .namespaceName = node.namespaceName,
                .canonicalName = node.canonicalName,
                .repoName = node.repoName,
                .pkgFile = node.pkgFile,
                .storeRoot = node.storeRoot,
                .scope = node.scope,
                .installed = true,
            }, true);
        } else {
            index_->mark_installed(node.name, true);
        }

        // Every step that can fail has run: the stale payload, if one was set
        // aside, is no longer needed.
        if (replacement) replacement->commit();

        // A runtime itself installed: the home's runtime links (<home>/abi)
        // name what the home now has, as a removal moves them (cmd_remove).
        // A toolchain bound through them starts, whether or not anything
        // installed after it had a runtime dep. Inside a root they are its
        // generation's, never switched from here.
        if (luban::platform::on_linux()) {
            const char* rootInstance = std::getenv("XLINGS_ROOT_INSTANCE");
            if (abi::is_runtime(node.name) && !(rootInstance && *rootInstance))
                if (auto refreshed = abi::refresh(Config::paths().homeDir, std::format("install {}", node.name)))
                    for (const auto& w : refreshed->what) log::info("runtime {}", w);
        }

        if (onStatus) {
            onStatus({ .name = node.name,
                       .phase = InstallPhase::Done,
                       .progress = 1.0f,
                       .message = payloadInstalled ? "already installed" : "",
                       .payloadReused = payloadInstalled,
                       .configured = node.kind != DepKind::Build,
                       .findings = nodeFindings + earlyFindings[planKey],
                       .notices = std::move(nodeNotices),
                       .hookLogs = std::move(nodeHookLogs) });
        }
        if (payloadInstalled) {
            log::debug("{}@{} mapping to current subos", node.name, node.version);
        } else {
            log::debug("{}@{} installed successfully", node.name, node.version);
        }
    }

    // Every hook returned success; that is not the same as the packages
    // being usable. Fail the install rather than let a checkmark stand for
    // a package that registered none of the programs it promised.
    // A node that failed has already said so; that it registered nothing is
    // a consequence, not a second failure.
    std::unordered_set<std::string> failedKeys(refusedNodes.begin(), refusedNodes.end());
    failedKeys.insert(downloadFailed.begin(), downloadFailed.end());
    for (const auto& [key, code] : failedThisRun) failedKeys.insert(key);
    if (auto broken = detail_::unfulfilled_program_promises_(plan, failedKeys);
        !broken.empty()) {
        for (const auto& name : broken) {
            if (onStatus) {
                onStatus({ .name = name,
                           .phase = InstallPhase::Failed,
                           .progress = 0.0f,
                           .message = "declared programs were not registered" });
            }
        }
        return std::unexpected(std::format(
            "{} installed but registered none of its declared programs",
            broken.front()));
    }

    return {};
}


namespace {

// What this scope recorded of an installed package, when no index resolves it
// (design 2026-11-27 §21.2 item 4, #749): the scope's `configured` record names
// it ("<ns>:<name>@<version>"), the payload is where the store keeps that
// identity, and the payload keeps its recipe (§20.1). A removal works from
// these; the index is not asked about a package it may never have had.
// `target` is `[<ns>:]<name>`; `version` may be empty or namespaced. Nothing
// when the records do not name exactly one installed version.
std::optional<PackageMatch> installed_from_records_(std::string_view target, std::string_view version) {
    const auto colon = target.find(':');
    const auto wantNs = colon == std::string_view::npos ? std::string_view{} : target.substr(0, colon);
    const auto wantName = colon == std::string_view::npos ? target : target.substr(colon + 1);
    const auto wantVersion = xvm::strip_namespace(std::string(version));
    std::vector<std::tuple<std::string, std::string, std::string>> found;
    for (const auto& identity : Config::configured_identities()) {
        const auto at = identity.rfind('@');
        if (at == std::string::npos) continue;
        const auto coordinate = std::string_view(identity).substr(0, at);
        const auto c = coordinate.find(':');
        const auto ns = c == std::string_view::npos ? std::string_view{} : coordinate.substr(0, c);
        const auto name = c == std::string_view::npos ? coordinate : coordinate.substr(c + 1);
        const auto ver = identity.substr(at + 1);
        if (name != wantName || (!wantNs.empty() && ns != wantNs)) continue;
        if (!wantVersion.empty() && ver != wantVersion) continue;
        found.emplace_back(std::string(ns), std::string(name), ver);
    }
    if (found.size() != 1) return std::nullopt;
    const auto& [ns, name, ver] = found.front();
    const auto store = Config::paths().dataDir / "xpkgs";
    const auto payload = store / package_store_name(ns, name) / ver;
    std::error_code ec;
    if (!std::filesystem::is_directory(payload, ec)) return std::nullopt;
    PackageMatch match;
    match.query = std::string(target);
    match.rawName = name;
    match.name = name;
    match.version = ver;
    match.namespaceName = ns;
    match.canonicalName = canonical_package_name(ns, name);
    match.repoName = "installed";
    match.storeRoot = store;
    match.installed = true;
    // The kept recipe runs the removal's hooks; one that cannot be read is
    // the hook's failure, named there (uninstall_xpkg_file_), not a reason to
    // keep the package.
    if (auto kept = kept_recipe(payload); kept && *kept) match.pkgFile = **kept;
    return match;
}

}  // namespace

std::expected<Installer::UninstallOutcome, std::string> Installer::uninstall(const std::string& name, bool force) {
    auto platform = detect_platform_();
    auto currentWorkspacePath = Config::workspace_config_path();

    auto parse_target = [](std::string target) {
        auto at = target.find('@');
        if (at == std::string::npos) return std::pair{target, std::string{}};
        return std::pair{target.substr(0, at), target.substr(at + 1)};
    };

    auto [targetName, requestedVersion] = parse_target(name);
    if (requestedVersion.empty()) {
        requestedVersion = xvm::get_active_version(Config::effective_workspace(), targetName);
    }
    std::string resolvedTarget;
    if (requestedVersion.empty()) {
        resolvedTarget = targetName;
    } else {
        auto [ns, bareVersion] = xvm::parse_ns_version(requestedVersion);
        if (ns.empty()) {
            resolvedTarget = targetName + "@" + bareVersion;
        } else {
            resolvedTarget = ns + ":" + targetName + "@" + bareVersion;
        }
    }

    std::filesystem::path pkgFile;
    std::filesystem::path installDir;
    std::optional<PackageMatch> resolvedMatch;
    // True when no index could resolve a recipe at all -- the version
    // record and its payload are the only evidence left, and removal has
    // to work from those instead of refusing (openxlings/xlings#578 and the
    // rule that "remove --all --force must always work").
    bool recipeUnavailable = false;
    // The record's OWN provider/providerVersion (its bindingGroup, when it
    // has one) -- read here because there is no PackageMatch to derive it
    // from below. A record installed through a namespaced index writes a
    // provider like "xim:plain", not the bare target name; presenting the
    // bare name as the executing provider to snapshot_xpkg_removal_context
    // reads as a DIFFERENT provider trying to remove someone else's version
    // ("selected version is owned by provider 'xim:plain', not 'plain'").
    std::string recipeUnavailableProvider;
    std::string recipeUnavailableProviderVersion;

    if (catalog_) {
        auto match = catalog_->resolve_target(resolvedTarget, platform);
        if (match) {
            resolvedMatch = *match;
            pkgFile = match->pkgFile;
            installDir = (match->storeRoot.empty() ? (Config::paths().dataDir / "xpkgs") : match->storeRoot)
                / detail_::effective_store_name_(*match)
                / match->version;
        } else if (auto recorded = installed_from_records_(targetName, requestedVersion)) {
            // No index has it, the scope's records do: the removal runs from
            // them and the payload's kept recipe.
            resolvedMatch = *recorded;
            pkgFile = recorded->pkgFile;
            installDir = recorded->storeRoot / detail_::effective_store_name_(*recorded) / recorded->version;
        } else {
            // The recipe is gone from every index the catalog knows about --
            // deleted upstream, an index repo pointed elsewhere, whatever.
            // The version record and the payload it names both outlive the
            // recipe that wrote them. Read the identity from what the
            // installer already wrote instead of asking a recipe that is no
            // longer there to re-derive it.
            const auto& db = Config::versions_mut();
            const auto* vinfo = xvm::get_vinfo(db, targetName);
            std::string dbVersion = requestedVersion;
            if (dbVersion.empty() && vinfo && vinfo->versions.size() == 1) {
                // Only when unambiguous. A caller with several versions and
                // no version pinned has to say which one; cmd_remove is
                // where that ambiguity gets surfaced to the user.
                dbVersion = vinfo->versions.begin()->first;
            }
            const xvm::VData* vdata = (vinfo && !dbVersion.empty())
                ? xvm::get_vdata(db, targetName, dbVersion)
                : nullptr;
            std::optional<std::filesystem::path> derivedInstallDir;
            if (vdata) {
                derivedInstallDir = detail_::store_version_dir_from_recorded_path_(
                    xvm::expand_path(vdata->path, Config::paths().homeDir.string()),
                    Config::paths().dataDir);
            }
            if (!derivedInstallDir) {
                // Genuinely nothing to go on: no recipe, no record. The
                // catalog's own "not found" is still the right message.
                return std::unexpected(match.error());
            }
            recipeUnavailable = true;
            requestedVersion  = dbVersion;
            installDir        = *derivedInstallDir;
            if (vdata->bindingGroup) {
                recipeUnavailableProvider = vdata->bindingGroup->provider;
                recipeUnavailableProviderVersion =
                    vdata->bindingGroup->providerVersion;
            }
            if (recipeUnavailableProvider.empty()) {
                recipeUnavailableProvider = targetName;
            }
            if (recipeUnavailableProviderVersion.empty()) {
                recipeUnavailableProviderVersion = dbVersion;
            }
        }
    } else {
        auto* entry = index_->find_entry(name);
        if (!entry) {
            return std::unexpected(std::format("package '{}' not found", name));
        }
        pkgFile = entry->path;
        installDir = Config::paths().dataDir / "xpkgs" / name;
    }

    auto detachTarget = resolvedMatch ? resolvedMatch->name : targetName;
    auto executingProvider = resolvedMatch
        ? (resolvedMatch->canonicalName.empty()
            ? canonical_package_name(
                resolvedMatch->namespaceName,
                resolvedMatch->name)
            : resolvedMatch->canonicalName)
        : (recipeUnavailable ? recipeUnavailableProvider : targetName);
    auto detachVersion = resolvedMatch ? resolvedMatch->version : requestedVersion;
    if (resolvedMatch) {
        // The spelling the records were WRITTEN with, not the one today's
        // verdict would mint: a package installed while the default index
        // sat in position 0 has bare keys, and asking for `xim:2.1.222`
        // when the store holds `2.1.222` is how `remove claude` refused on
        // a home where three subos were using it.
        detachVersion = xvm::make_ns_version(
            detail_::effective_version_namespace_(
                Config::versions_mut(),
                resolvedMatch->namespaceName,
                resolvedMatch->name,
                resolvedMatch->canonicalName,
                resolvedMatch->version,
                installDir),
            resolvedMatch->version);
    }
    auto executingProviderVersion = resolvedMatch
        ? resolvedMatch->version
        : (recipeUnavailable ? recipeUnavailableProviderVersion
                             : xvm::strip_namespace(detachVersion));

    bool borrowedRemoval = false;
    // One copy of the database for the whole scan. `Config::versions()`
    // returns it by value, and asking it once per entry made this loop
    // quadratic: 24 s of a `remove` on a home of 5,000 entries.
    const auto versionDb = Config::versions();
    for (const auto& [registeredTarget, info] : versionDb) {
        for (const auto& [key, data] : info.versions) {
            const auto owner = xvm::recorded_owner(versionDb, registeredTarget, key);
            if (!owner || (owner->ns.empty() ? owner->package : owner->ns + ":" + owner->package) !=
                              executingProvider || owner->version != executingProviderVersion ||
                data.sourceHome.empty())
                continue;
            auto executionHome = home::domain_producer_source::execution_home(data.sourceHome);
            if (!executionHome) return std::unexpected(executionHome.error());
            auto physical = home::evidence::physical_store_root(
                *executionHome, xvm::expand_path(data.path, executionHome->string()));
            if (!physical)
                return std::unexpected(physical.error());
            auto source = home::layers::read_source_snapshot(data.sourceHome, data.sourceScope);
            if (!source)
                return std::unexpected(source.error());
            // Taking back a borrowed choice deletes nothing (the payload is
            // the layer's): it needs no proof that the layer still offers the
            // release -- root may have let it go meanwhile (design 2026-10-20
            // §4.7), and the user's own choice must still be removable.
            auto proof = home::layers::plan_borrow_package(
                *source, versionDb, executingProvider, executingProviderVersion);
            if (!proof || !*proof || (**proof).requestedPayload != physical->root)
                log::debug("{}@{}: its layer no longer offers it as borrowed ({}); taking back the choice only",
                           executingProvider, executingProviderVersion,
                           proof ? "the payload changed" : proof.error());
            installDir = physical->root;
            detachTarget = registeredTarget;
            detachVersion = key;
            borrowedRemoval = true;
            break;
        }
        if (borrowedRemoval)
            break;
    }

    auto removalSnapshot = snapshot_xpkg_removal_context(
        Config::versions_mut(), Config::workspace(), {},
        executingProvider, executingProviderVersion,
        detachTarget, detachVersion);

    // Removing a package that registered no version is a NO-OP, not a
    // failure (openxlings/xlings#506).
    //
    // The old code failed here with
    //
    //   xvm removal selection failed for local:gcc@15.1.0:
    //   exact removal version is not registered (target='gcc', ...)
    //
    // and returned before the recipe's `uninstall()` hook could run -- so the
    // package could be installed but never removed, and its own cleanup never
    // executed.
    //
    // The asymmetry is the argument: the package registered no version at
    // INSTALL time and install succeeded. Failing removal over the same fact
    // punishes a shape the installer already accepted. `type = "config"` and
    // `type = "script"` recipes are in that state by design.
    //
    // Narrow deliberately: only VersionNotFound, and only when the executing
    // provider owns no version for this target. A mismatched version owned by
    // this provider still fails loudly; another provider's version neither
    // blocks this hook nor enters its removal selection.
    xvm::RemovalContext removalContext;
    if (removalSnapshot) {
        removalContext = std::move(*removalSnapshot);
    } else if (removalSnapshot.error().kind
                   == xvm::RemovalErrorKind::VersionNotFound
               && detail_::executing_provider_owns_no_version(
                      Config::versions_mut(), detachTarget,
                      executingProvider, installDir)) {
        log::info("{}: registers no xvm version; running its uninstall hook "
                  "and removing the payload",
                  executingProvider);
    } else {
        return std::unexpected(std::format(
            "xvm removal selection failed for {}@{}: {} "
            "(target='{}', version='{}')",
            executingProvider, executingProviderVersion,
            removalSnapshot.error().message,
            removalSnapshot.error().target,
            removalSnapshot.error().version));
    }
    if (auto memberIt = removalContext.members.find(detachTarget);
        memberIt != removalContext.members.end()) {
        detachVersion = memberIt->second;
    }

    auto stillReferenced = borrowedRemoval || (!detachVersion.empty()
        && detail_::is_version_referenced_anywhere_(
            resolvedMatch ? resolvedMatch->scope : PackageScope::Global,
            detachTarget,
            detachVersion,
            currentWorkspacePath,
            force));
    // A user's view that chose it keeps the payload (design 2026-10-20 §4.7).
    if (!stillReferenced && !detachVersion.empty() && !views_choosing(detachTarget, detachVersion).empty())
        stillReferenced = true;

    // The `configured` record (#632) describes a binding in THIS scope, so it
    // goes with the binding on both paths below: a later install here must
    // configure again rather than find a record for something taken out.
    const auto forget_configured_here = [&] {
        if (!resolvedMatch) return false;
        return Config::forget_configured(configured_identity(
            resolvedMatch->namespaceName, resolvedMatch->name,
            resolvedMatch->version));
    };

    if (stillReferenced) {
        if (auto detached = detail_::detach_current_subos_(detachTarget, detachVersion); !detached)
            return std::unexpected(detached.error());
        if (forget_configured_here()) Config::save_workspace();
        log::debug("{}@{} detached from current subos; payload retained",
                  detachTarget, detachVersion);
        // Reported, not just logged at debug: this is the branch whose
        // silence made a no-op look like a removal (#443). Who keeps it is
        // the same scan's answer (version_users_), named.
        std::vector<std::string> keptFor;
        if (borrowedRemoval) keptFor.push_back("the layer that lent it");
        if (!detachVersion.empty()) {
            auto found = detail_::version_users_(detachTarget, detachVersion, currentWorkspacePath);
            keptFor.insert(keptFor.end(), found.users.begin(), found.users.end());
            for (auto& name : found.unreadable) keptFor.push_back(name + " (unreadable)");
            for (const auto& user : views_choosing(detachTarget, detachVersion))
                keptFor.push_back(user + "'s own choice");
        }
        return UninstallOutcome{
            .detachedOnly = true,
            .keptFor      = std::move(keptFor),
            .target       = detachTarget,
            .version      = detachVersion,
        };
    }

    // The one constructor (#566). The artifact paths are there whether or not a
    // recipe was found: they are purely Config::xvm_artifact_subos_dir(), and
    // the cleanup passes below (shim sync, subos env section, headers) need
    // them regardless of the recipe.
    auto ctx = make_execution_context({});
    const std::filesystem::path artifactSubosDir = ctx.subos_sysrootdir;

    // The recipe the removal runs: the one the payload kept (design §20.1).
    // One that cannot be read fails the hook, named -- the live index's is
    // not run in its place -- and the withdrawal below still runs.
    std::filesystem::path executorPkgFile;
    std::string keptFailure;
    if (!recipeUnavailable) {
        if (auto chosen = detail_::uninstall_xpkg_file_(pkgFile, installDir)) executorPkgFile = *chosen;
        else keptFailure = std::move(chosen).error();
    }
    bool useDefaultRemoval = recipeUnavailable || !keptFailure.empty();
    std::string hookFailure = keptFailure.empty() ? std::string{} : std::format("uninstall(): {}", keptFailure);
    std::vector<mcpplibs::xpkg::XvmOp> xvm_ops;

    if (!recipeUnavailable && keptFailure.empty()) {
        if (executorPkgFile != pkgFile) {
            log::debug("using xpkg snapshot for uninstall: {}", executorPkgFile.string());
        }

        auto selectedStore = resolvedMatch
            ? (resolvedMatch->storeRoot.empty()
                ? Config::paths().dataDir / "xpkgs"
                : resolvedMatch->storeRoot)
            : Config::paths().dataDir / "xpkgs";
        ctx = make_execution_context({
            .pkg_name = resolvedMatch ? resolvedMatch->name : name,
            .version = resolvedMatch ? resolvedMatch->version : std::string{},
            .recipe = pkgFile,
            .install_dir = installDir,
            .xpkg_dir = pkgFile.parent_path(),
            .store = selectedStore,
        });


        auto execResult = lua_boundary::create_executor(executorPkgFile, ctx, {
            detail_::hook_log_path_(
                resolvedMatch && !resolvedMatch->canonicalName.empty()
                    ? resolvedMatch->canonicalName : name,
                ctx.version, "uninstall")});
        if (!execResult) {
            return std::unexpected(execResult.error());
        }

        auto& executor = *execResult;
        executor.set_log_level(std::string(log::level_string()));


        if (executor.has_hook(mcpplibs::xpkg::HookType::Uninstall)) {
            log::debug("uninstalling {}...", name);
            ctx.hook_log = detail_::hook_log_path_(
                resolvedMatch && !resolvedMatch->canonicalName.empty()
                    ? resolvedMatch->canonicalName : name,
                ctx.version, "uninstall");
            auto result = executor.run_hook(
                mcpplibs::xpkg::HookType::Uninstall, ctx);
            const auto hookLog = std::exchange(ctx.hook_log, {});
            // The compatibility layer's calls that failed, as for config()
            // and install() (design 2026-11-27 §9.6): findings.
            for (const auto& f : result.call_failures)
                detail_::record_finding_(
                    resolvedMatch && !resolvedMatch->canonicalName.empty() ? resolvedMatch->canonicalName : name,
                    ctx.version, "hook-call-failed",
                    std::format("uninstall(): {}({}) failed: {}", f.call, f.what, f.why), installDir);
            if (!result.success) {
                // The recipe's own cleanup failed. Before this change that
                // was fatal HERE, before the version DB entry, the
                // workspace binding, the shim or the payload had been
                // touched -- a thrown uninstall() left the package
                // registered as installed with no way to retry it (the
                // next `install` sees the payload and skips straight past
                // config()). Record the failure and keep going: withdrawal
                // below runs regardless, and the caller (cmd_remove)
                // decides whether "state withdrawn, hook unhappy" is enough
                // to call this a success.
                hookFailure = detail_::format_hook_failure("uninstall", result, hookLog);
                useDefaultRemoval = true;
            }
        } else {
            // Check if this is a script-type or subos-type package and run default uninstall
            bool isScriptType = false;
            bool isSubosType  = false;
            if (catalog_ && resolvedMatch) {
                auto pkg = catalog_->load_package(*resolvedMatch);
                if (pkg) {
                    isScriptType = (pkg->type == mcpplibs::xpkg::PackageType::Script);
                    isSubosType  = (pkg->type == mcpplibs::xpkg::PackageType::Subos);
                }
            } else if (index_) {
                auto* entry = index_->find_entry(targetName);
                if (entry) {
                    isScriptType = (entry->type == mcpplibs::xpkg::PackageType::Script);
                    isSubosType  = (entry->type == mcpplibs::xpkg::PackageType::Subos);
                }
            }
            useDefaultRemoval = isScriptType || isSubosType;
        }

        xvm_ops = executor.xvm_operations();
    } else {
        log::info("{}: no index provides its recipe anymore; withdrawing its "
                  "registration and payload directly", detachTarget);
    }

    // Process xvm operations collected by the uninstall hook, or synthesise
    // the default removal op when there was no hook to ask (script/subos
    // type, or no recipe at all), or the one there was threw.
    if (useDefaultRemoval && removalContext.hasSelection) {
        xvm_ops.push_back({
            .op = "remove",
            .name = detachTarget,
            .version = detachVersion,
        });
    }
    auto candidateDb = Config::versions();
    auto candidateWorkspace = Config::workspace();
    auto candidateInstalled = Config::workspace_installed();
    auto removalResult = apply_xpkg_removal_operations(
        candidateDb,
        candidateWorkspace,
        candidateInstalled,
        xvm_ops,
        removalContext,
        xvm::RemovalBatchOptions{
            .purgeSelection = true,
        });
    if (!removalResult) {
        return std::unexpected(std::format(
            "xvm removal batch failed for {}@{}: {} "
            "(target='{}', version='{}')",
            executingProvider, executingProviderVersion,
            removalResult.error().message,
            removalResult.error().target,
            removalResult.error().version));
    }

    bool detachedByBatch = false;
    for (const auto& removed : removalResult->removed) {
        if (removed.target == detachTarget && removed.version == detachVersion)
            detachedByBatch = true;
    }
    if (!detachedByBatch && !detachVersion.empty())
        detail_::detach_selection_(candidateDb, candidateWorkspace, candidateInstalled,
                                  detachTarget, detachVersion);
    auto published = detail_::publish_removal_state_(
        std::move(candidateDb), std::move(candidateWorkspace), std::move(candidateInstalled), xvm_ops);
    if (!published)
        return std::unexpected(published.error());
    if (forget_configured_here()) {
        try {
            Config::save_workspace();
        } catch (const std::exception& error) {
            return std::unexpected(std::string("removal committed; configured record update failed: ") +
                                   error.what());
        }
    }

    // Drop this package's subos env section. Keyed by binding, so it takes
    // exactly what the package added and leaves every other provider's
    // alone -- the recipe's uninstall() writes nothing for this.
    //
    // Matched by package *name* rather than the exact binding: the removal
    // above resolves versions through namespaces and group members, so the
    // binding recorded at install time is not reliably reconstructible
    // here. A home that installed two versions of the same package can
    // hold a section for each, and leaving the other one behind would
    // point a driver search at a payload that is being deleted.
    {
        namespace mf = luban::subos::manifest;
        if (auto doc = mf::read_document(artifactSubosDir)) {
            bool changed = false;
            for (const auto& binding :
                     mf::providers_named(*doc, executingProvider)) {
                changed |= mf::remove_provider(*doc, binding);
            }
            // providers_named matches the bare name; a namespaced install
            // records the canonical one, so ask again under it.
            if (executingProvider != detachTarget) {
                for (const auto& binding :
                         mf::providers_named(*doc, detachTarget)) {
                    changed |= mf::remove_provider(*doc, binding);
                }
            }
            if (changed) {
                try {
                    luban::platform::write_string_to_file(
                        mf::config_path(artifactSubosDir).string(),
                        doc->dump(2));
                } catch (const std::exception& e) {
                    // Not fatal to the uninstall -- the payload is already
                    // going -- but it must be said. A stale section points
                    // at a directory that no longer exists, which doctor
                    // D2/D3 will report.
                    // warn-ok: derived state: doctor reports and rebuilds a stale section
                    log::warn("[xim] could not clear subos env "
                              "declarations for {}: {}",
                              executingProvider, e.what());
                }
            }
        }
    }

    if (catalog_) {
        catalog_->mark_installed(*resolvedMatch, false);
    } else {
        index_->mark_installed(name, false);
    }
    std::error_code ec;
    // A retained root generation that links into this payload holds it too
    // (SubOS design part 3 §7.1): rolling back to that generation must find
    // its files. Everything else of the removal is done; the directory waits
    // in the retained ledger until the last such generation is pruned.
    if (const auto pins = retention::generation_pins(installDir); pins.held()) {
        if (auto kept = retention::retain(installDir, detachTarget, detachVersion); !kept)
            log::warn("[xim] {}", kept.error());
        // The removal itself is said by the caller; why the files stay, in -v.
        log::debug("{} removed; its files stay for rollback until {} {} pruned", name,
                  retention::describe(pins),
                  pins.holders.size() + pins.unreadable.size() == 1 ? "is" : "are");
    } else {
    // Sweep first: whatever an earlier removal had to park is dead weight,
    // and clearing it here is the "removed on a later run" this strategy
    // promises. Cheap -- an empty or absent trash directory is one stat.
    sweep_payload_trash(payload_trash_root(installDir));
    if (remove_payload_dir(installDir, resolvedMatch ? resolvedMatch->version
                                                     : std::string{})
            == RemoveOutcome::Partial) {
        // A warning, not an error: the package IS uninstalled -- unregistered,
        // and its leftovers stamped incomplete so a reinstall rebuilds rather
        // than adopting them. What the user needs to know is that the disk is
        // not free yet and why, which is a fact about another process.
        log::warn("some files under {} could not be removed -- something is "
                  "still holding one (on Windows a compiler leaves vctip.exe / "
                  "mspdbsrv.exe running inside its own toolset for a while "
                  "after it exits)", installDir.string());
        // warn-ok: the package is removed (unregistered, leftovers stamped incomplete); the disk is freed by a later run
        log::warn("  they are marked incomplete, so nothing will mistake them "
                  "for an install; re-run `xlings remove {}` once that process "
                  "has gone", name);
    }
    }

    // installDir is the version directory (e.g. .../xim-x-node/22.17.1).
    // Its parent is the per-package directory (.../xim-x-node) which
    // holds one subdirectory per installed version of the same package.
    // After we delete the version we just uninstalled, the package
    // directory may be left as an empty stub if this was its last
    // version — sweep it.
    //
    // Why "list-then-remove" instead of "remove and tolerate ENOTEMPTY":
    // fs::remove (non-recursive) silently returns false for non-empty
    // directories, which would conflate the "still has versions, leave
    // it alone" expected case with real errors (permission denied, IO
    // failure). It is also a maintenance trap — the next reader can
    // upgrade it to fs::remove_all and wipe sibling versions. So check
    // emptiness explicitly first.
    //
    // Cross-platform: directory_iterator and fs::remove are part of
    // std::filesystem and behave identically on Linux/macOS/Windows
    // for the cases we care about (empty dir → end iterator; remove of
    // an empty directory → succeeds; non-existent or unreadable parent
    // → ec set, we skip). One platform-specific edge case worth naming:
    // file managers occasionally drop hidden metadata into the dir
    // (.DS_Store on macOS, Thumbs.db on Windows). Those count as
    // non-empty, so we will leave the package directory alone — that
    // is the right behavior; never silently delete files we did not
    // create.
    auto parent = installDir.parent_path();
    std::error_code listEc;
    auto first = std::filesystem::directory_iterator(parent, listEc);
    if (!listEc && first == std::default_sentinel) {
        std::error_code rmEc;
        if (std::filesystem::remove(parent, rmEc)) {
            log::debug("swept empty package dir: {}", parent.string());
        } else if (rmEc) {
            // warn-ok: an empty directory left behind; nothing reads it
            log::warn("failed to sweep empty package dir {}: {}",
                      parent.string(), rmEc.message());
        }
    }

    log::debug("{} uninstalled", resolvedTarget);
    return UninstallOutcome{
        .detachedOnly      = false,
        .target            = detachTarget,
        .version           = detachVersion,
        .hookFailure       = hookFailure,
        .recipeUnavailable = recipeUnavailable,
    };
}

std::string Installer::detect_platform_() {
    return std::string(host_platform_tag());
}

} // namespace xlings::xim

namespace xlings::xim {

bool patchelf_reachable() {
    namespace fs = std::filesystem;
    if (!luban::platform::on_linux()) return true;
    std::error_code ec;
    if (fs::exists(Config::paths().binDir / "patchelf", ec)) return true;
    const char* path = std::getenv("PATH");
    std::string_view rest = path ? path : "";
    while (!rest.empty()) {
        const auto c = rest.find(luban::platform::path_separator());
        const auto dir = rest.substr(0, c);
        if (!dir.empty() && fs::exists(fs::path(std::string(dir)) / "patchelf", ec)) return true;
        if (c == std::string_view::npos) break;
        rest.remove_prefix(c + 1);
    }
    return false;
}

}  // namespace xlings::xim
