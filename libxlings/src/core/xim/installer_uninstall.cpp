module xlings.core.xim.installer;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import xlings.core.xim.stages;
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
import xlings.core.platforms;
import xlings.core.xvm.shim;
import xlings.core.xim.libxpkg.types.script;
import xlings.core.xim.libxpkg.types.subos;
import luban.runtime.cancellation;
import luban.subos.home_view;


namespace xlings::xim {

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
        const auto of = xvm::coordinate_from_identity(identity);
        if (!of || of->package != wantName || (!wantNs.empty() && of->ns != wantNs)) continue;
        if (!wantVersion.empty() && of->version != wantVersion) continue;
        found.emplace_back(of->ns, of->package, of->version);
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
    match.version = std::string(platforms::bare(ver));
    match.platform = platforms::named(platforms::split(ver).platform);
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

std::expected<Installer::UninstallOutcome, std::string> Installer::uninstall(const std::string& name) {
    auto currentWorkspacePath = Config::workspace_config_path();

    auto parse_target = [](std::string target) {
        auto at = target.find('@');
        if (at == std::string::npos) return std::pair{target, std::string{}};
        return std::pair{target.substr(0, at), target.substr(at + 1)};
    };

    auto [targetName, requestedVersion] = parse_target(name);
    if (requestedVersion.empty()) {
        requestedVersion = xvm::get_active_version(Config::effective_workspace(), targetName.substr(targetName.rfind(':') + 1));
    }
    std::string resolvedTarget;
    if (requestedVersion.empty()) {
        resolvedTarget = targetName;
    } else {
        auto [ns, bareVersion] = xvm::parse_ns_version(requestedVersion);
        if (ns.empty() || targetName.contains(':')) {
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
        auto match = catalog_->resolve_target(resolvedTarget, platforms::own());
        if (match) {
            resolvedMatch = *match;
            pkgFile = match->pkgFile;
            installDir = (match->storeRoot.empty() ? (Config::paths().dataDir / "xpkgs") : match->storeRoot)
                / detail_::effective_store_name_(*match)
                / match->version_key();
        } else if (auto recorded = installed_from_records_(targetName, requestedVersion)) {
            // No index has it, the scope's records do: the removal runs from
            // them and the payload's kept recipe.
            resolvedMatch = *recorded;
            pkgFile = recorded->pkgFile;
            installDir = recorded->storeRoot / detail_::effective_store_name_(*recorded) / recorded->version_key();
            // A payload of a client that kept no recipe beside it: there is
            // none to run, which is not a recipe that cannot be read.
            recipeUnavailable = pkgFile.empty() && kept_recipe(installDir).has_value();
        } else {
            // The recipe is gone from every index the catalog knows about --
            // deleted upstream, an index repo pointed elsewhere, whatever.
            // The version record and the payload it names both outlive the
            // recipe that wrote them. Read the identity from what the
            // installer already wrote instead of asking a recipe that is no
            // longer there to re-derive it.
            const auto& db = Config::versions_mut();
            const auto command = targetName.substr(targetName.rfind(':') + 1);
            const auto* vinfo = xvm::get_vinfo(db, command);
            std::string dbVersion = xvm::key_of_package(db, command, targetName, xvm::strip_namespace(requestedVersion));
            if (dbVersion.empty()) dbVersion = requestedVersion;
            if (dbVersion.empty() && vinfo && vinfo->versions.size() == 1) {
                // Only when unambiguous. A caller with several versions and
                // no version pinned has to say which one; cmd_remove is
                // where that ambiguity gets surfaced to the user.
                dbVersion = vinfo->versions.begin()->first;
            }
            const xvm::VData* vdata = (vinfo && !dbVersion.empty())
                ? xvm::get_vdata(db, command, dbVersion)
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

    auto detachTarget = resolvedMatch ? resolvedMatch->name : targetName.substr(targetName.rfind(':') + 1);
    auto executingProvider = resolvedMatch
        ? (resolvedMatch->canonicalName.empty()
            ? canonical_package_name(
                resolvedMatch->namespaceName,
                resolvedMatch->name)
            : resolvedMatch->canonicalName)
        : (recipeUnavailable ? recipeUnavailableProvider : targetName);
    auto detachVersion = resolvedMatch ? resolvedMatch->version_key() : requestedVersion;
    // The registrations the scope sees: in a project the home's too, where a package the shell has as well is registered.
    // The project's alone gave another package's registration for it, or none, and the scope's selection stayed.
    // One copy for the scans below: `Config::versions()` returns it by value, and asking it once per entry made one of
    // them quadratic: 24 s of a `remove` on a home of 5,000 entries.
    const auto versionDb = Config::versions();
    if (resolvedMatch) {
        // The spelling the records were WRITTEN with, not the one today's
        // verdict would mint: a package installed while the default index
        // sat in position 0 has bare keys, and asking for `xim:2.1.222`
        // when the store holds `2.1.222` is how `remove claude` refused on
        // a home where three subos were using it.
        // What the record says it registered comes first: a flavored one is
        // under `<version>-<flavor>`, which neither spelling below is, and a
        // package need not register its own name (`tealdeer` is `tldr`).
        // Asked for its own name alone, one in use in another SubOS was used
        // by nobody, and its payload was deleted there.
        if (auto at = xvm::registration_of_package(versionDb, executingProvider, resolvedMatch->version_key()))
            std::tie(detachTarget, detachVersion) = std::move(*at);
        else detachVersion = xvm::make_ns_version(
            detail_::effective_version_namespace_(
                versionDb,
                resolvedMatch->namespaceName,
                resolvedMatch->name,
                resolvedMatch->canonicalName,
                resolvedMatch->version_key(),
                installDir),
            resolvedMatch->version_key());
    }
    auto executingProviderVersion = resolvedMatch
        ? resolvedMatch->version_key()
        : (recipeUnavailable ? recipeUnavailableProviderVersion
                             : xvm::strip_namespace(detachVersion));

    bool borrowedRemoval = false;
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
    // A payload in the system layer's store is the layer's, also of a package
    // that registers nothing and so has no registration to say it was lent:
    // a user's view takes back its own choice.
    if (const auto& layer = Config::paths().systemLayer; !borrowedRemoval && !layer.empty())
        borrowedRemoval = xvm::same_store(installDir, layer / "data" / "xpkgs" / installDir.parent_path().filename()
                                                          / installDir.filename());

    auto removalSnapshot = snapshot_xpkg_removal_context(
        versionDb, Config::workspace(), {},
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
    // Narrow deliberately: only VersionNotFound, or the version another
    // provider owns, and only when the executing provider owns no version for
    // this target. A mismatched version owned by this provider still fails
    // loudly; another provider's version neither blocks this hook nor enters
    // its removal selection. An aggregate entry (xim:gcc on Windows, docs of
    // xim-pkgindex "Programs, versions and flavors") registers nothing, and
    // the package its deps chose registers the target at the same version.
    xvm::RemovalContext removalContext;
    const auto notThisProviders = [&](xvm::RemovalErrorKind kind) {
        return kind == xvm::RemovalErrorKind::VersionNotFound
            || kind == xvm::RemovalErrorKind::ProviderMismatch;
    };
    if (removalSnapshot) {
        removalContext = std::move(*removalSnapshot);
    } else if (notThisProviders(removalSnapshot.error().kind)
               && detail_::executing_provider_owns_no_version(
                      versionDb, detachTarget,
                      executingProvider, installDir)) {
        log::info("{}: registers no xvm version; running its uninstall hook "
                  "and removing the payload",
                  executingProvider);
        // The version is the chosen package's registration: neither this
        // removal's to detach from the scope nor one that keeps this payload.
        if (removalSnapshot.error().kind == xvm::RemovalErrorKind::ProviderMismatch)
            detachVersion.clear();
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

    const auto package = xvm::coordinate_from_identity(executingProvider + "@" + executingProviderVersion)
                             .value_or(xvm::InstallCoordinate{});
    auto stillReferenced = borrowedRemoval
        || detail_::is_version_referenced_anywhere_(detachTarget, detachVersion, package, currentWorkspacePath);
    // A user's view that chose it keeps the payload (design 2026-10-20 §4.7).
    if (!stillReferenced && !detachVersion.empty() && !views_choosing(detachTarget, detachVersion).empty())
        stillReferenced = true;

    // The `configured` record (#632) describes a binding in THIS scope, so it
    // goes with the binding on both paths below: a later install here must
    // configure again rather than find a record for something taken out.
    const auto forget_configured_here = [&] {
        if (!resolvedMatch) return Config::forget_configured(executingProvider + "@" + executingProviderVersion);
        return Config::forget_configured(configured_identity(
            resolvedMatch->namespaceName, resolvedMatch->name,
            resolvedMatch->version_key()));
    };

    if (stillReferenced) {
        if (auto detached = detail_::detach_current_subos_(detachTarget, detachVersion, removalContext.members); !detached)
            return std::unexpected(detached.error());
        if (forget_configured_here()) Config::save_workspace();
        log::debug("{}@{} detached from current subos; payload retained",
                  detachTarget, detachVersion);
        // Reported, not just logged at debug: this is the branch whose
        // silence made a no-op look like a removal (#443). Who keeps it is
        // the same scan's answer (version_users_), named.
        std::vector<std::string> keptFor;
        if (borrowedRemoval) keptFor.push_back("the layer that lent it");
        auto found = detail_::version_users_(detachTarget, detachVersion, package, currentWorkspacePath);
        keptFor.insert(keptFor.end(), found.users.begin(), found.users.end());
        for (const auto& scope : found.unreadable) keptFor.push_back(scope.name + " (unreadable)");
        if (!detachVersion.empty())
            for (const auto& user : views_choosing(detachTarget, detachVersion))
                keptFor.push_back(user + "'s own choice");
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
            .platform = resolvedMatch ? resolvedMatch->platform : std::string{},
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
            (void)lua_boundary::take_refused_command();
            auto result = executor.run_hook(
                mcpplibs::xpkg::HookType::Uninstall, ctx);
            Config::reload_changed_state();
            if (auto refused = lua_boundary::take_refused_command()) {
                result.success = false;
                result.error = std::move(*refused);
            }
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
        if (resolvedMatch) xvm_ops = operations_of_platform(std::move(xvm_ops), resolvedMatch->platform);
    } else {
        // Said to the user once, with the outcome (cmd_remove).
        log::debug("{}: no index provides its recipe anymore; withdrawing its "
                   "registration and payload directly", executingProvider);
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
    if (const auto back = detail_::take_back_home_registration_(executingProvider, executingProviderVersion); !back)
        // warn-ok: derived state: the package is removed, and doctor finds and repairs the entry left
        log::warn("the home still registers {}@{}, which is removed: {}; `xlings self doctor --fix` takes it back",
                  executingProvider, executingProviderVersion, back.error());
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
            if (const auto bare = xvm::strip_namespace(executingProvider); executingProvider != bare) {
                for (const auto& binding :
                         mf::providers_named(*doc, bare)) {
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
        // No match: no index has the recipe, and none states whether it is installed.
        if (resolvedMatch) catalog_->mark_installed(*resolvedMatch, false);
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

