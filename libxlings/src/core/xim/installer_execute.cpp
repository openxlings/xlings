module xlings.core.xim.installer;

import xlings.core.xim.hook_hold;
import xlings.core.xim.lua_boundary;
import xlings.core.xim.logical_home;
import xlings.core.xim.hook_context;
import xlings.core.utils;
import std;
import xlings.core.xim.stages;
import mcpplibs.os;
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
import xlings.store;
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

// A payload of the node's identity that is complete in a read-only upstream, and the upstream that holds it.
std::optional<std::pair<std::filesystem::path, const Upstream*>> upstream_payload_(const PlanNode& node) {
    namespace fs = std::filesystem;
    for (const auto& u : Config::upstreams()) {
        if (!u.namespaces.empty() && std::ranges::find(u.namespaces, node.namespaceName) == u.namespaces.end())
            continue;
        const auto dir = u.store / package_store_name(node.namespaceName, node.name) / node.version_key();
        std::error_code ec;
        if (fs::is_directory(dir, ec) && payload_has_content(dir) && !stamped_incomplete(dir)
            && stamped_revision(dir) != kRevisionUnrecorded && payload_revision_verdict(dir, node.revision, node.floor).usable
            && classify_payload_platform(dir) != PayloadPlatform::Foreign)
            return std::pair{dir, &u};
    }
    return std::nullopt;
}

// The home below this one, as execute() borrows from it: none when there is none or it is this home.
std::expected<std::optional<home::layers::Snapshot>, std::string> system_snapshot_() {
    auto layer = home::read_system_layer();
    if (!layer) return std::unexpected(layer.error());
    std::error_code ec;
    if (!*layer || std::filesystem::equivalent(**layer, Config::paths().homeDir, ec)) return std::nullopt;
    auto physicalHome = home::domain_producer_source::persisted_home(**layer);
    if (!physicalHome) return std::unexpected(physicalHome.error());
    auto snapshot = home::layers::read_source_snapshot(*physicalHome, Config::system_scope());
    if (!snapshot) return std::unexpected(snapshot.error());
    return std::optional(std::move(*snapshot));
}

}  // namespace

std::vector<DownloadTask> Installer::archives_to_fetch(const InstallPlan& plan, const DownloaderConfig& dlConfig) {
    std::vector<DownloadTask> tasks;
    const auto dataDir = Config::paths().dataDir;
    const std::string arch = mcpplibs::xpkg::normalize_arch(detail_::detect_arch_());
    const auto below = system_snapshot_();
    if (!below) return tasks;   // execute() says why
    for (const auto& node : plan.nodes) {
        if (node.alreadyInstalled) continue;
        if (*below && !node.isSystemPM && node.pkgType != 3) {
            const auto borrowed = home::layers::plan_borrow_package(**below, Config::versions(),
                node.canonicalName.empty() ? canonical_package_name(node.namespaceName, node.name) : node.canonicalName,
                node.version_key());
            if (!borrowed || *borrowed) continue;
        }
        std::error_code ec;
        if (!Config::upstreams().empty()
            && std::filesystem::symlink_status(node_payload_path(node, dataDir), ec).type() == std::filesystem::file_type::not_found
            && upstream_payload_(node))
            continue;
        const auto pkg = load_native_recipe(node.pkgFile, node.canonicalName);
        if (!pkg || !xpkg_spec_support(pkg->spec).supported
            || !check_target_compatibility(*pkg, find_entry(*pkg, platforms::named(node.platform), node.version), platforms::named(node.platform), arch).supported)
            continue;
        auto archive = archive_task_for(node, *pkg, platforms::named(node.platform), arch, dlConfig, dataDir);
        if (archive && *archive && !is_git_url((*archive)->url)) tasks.push_back(std::move(**archive));
    }
    return tasks;
}

std::expected<void, std::string> Installer::execute(const InstallPlan& requestedPlan, const DownloaderConfig& dlConfig, std::function<void(const InstallStatus&)> onStatus, InstallRequestHandler onInstallRequests, DownloadProgressSink onProgressState, luban::runtime::CancellationToken* cancel, bool useAfterInstall, bool reconfig, Fetched fetched) {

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
    const ServedBefore served(Config::effective_workspace());

    // Finish what an earlier, interrupted reinstall (#620) left parked
    // under <data>/stale/: PayloadReplacement's rollback is a C++
    // destructor, which never runs when the process is killed (SIGKILL,
    // power loss) instead of unwound, so nothing else ever revisits what it
    // parked there. Once per execute() call -- this is the store's first
    // touch for the install, not the per-node loop below -- and never on a
    // dry run, which returns before execute() is ever called.
    recover_parked_payloads(dataDir / "stale");

    auto below = filesOnly_ ? decltype(system_snapshot_()){} : system_snapshot_();
    if (!below) return std::unexpected(below.error());
    const auto systemSnapshot = std::move(*below);
    std::map<std::string, home::layers::BorrowPlan> borrowedPlans;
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
                log::debug("{}@{}: this view has its own payload ({})", node.name, node.version_key(), localPayload.string());
                continue;
            }
            const auto provider = node.canonicalName.empty()
                ? canonical_package_name(node.namespaceName, node.name) : node.canonicalName;
            auto choice = home::layers::plan_borrow_package(
                *systemSnapshot, Config::versions(), provider, node.version_key());
            if (!choice) return std::unexpected(choice.error());
            if (!*choice) {
                log::debug("{}@{}: the system's store ({}) registers no {}@{}", node.name, node.version_key(),
                           systemSnapshot->home.string(), provider, node.version_key());
                continue;
            }
            auto& selected = **choice;
            if (const auto revision = payload_revision_verdict(selected.requestedPayload, node.revision, node.floor);
                !revision.usable) {
                return std::unexpected(provider + "@" + node.version_key() + ": system payload " +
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
            describe_by_payload(node, selected.requestedPayload);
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
        // Files fetched are copies: a link into an upstream is of this machine.
        const auto upstreams = filesOnly_ ? std::decay_t<decltype(Config::upstreams())>{} : Config::upstreams();
        const auto within = [](const fs::path& root, const fs::path& p) {
            const auto rel = p.lexically_normal().lexically_relative(root.lexically_normal());
            return !rel.empty() && *rel.begin() != "..";
        };
        for (auto& node : plan.nodes) {
            if (node.isSystemPM || node.pkgType == 3 || !node.borrowedPayload.empty()) continue;
            const auto local = node_payload_path(node, dataDir);
            std::error_code ec;
            if (const auto target = luban::platform::dir_link_target(local)) {
                if (!fs::exists(local, ec)) {
                    log::info("{}@{}: its upstream payload is gone; installing it here", node.name, node.version_key());
                    fs::remove(local, ec);
                    node.alreadyInstalled = false;
                } else if (std::ranges::any_of(upstreams, [&](const Upstream& u) { return within(u.store, *target); })) {
                    node.upstreamPayload = *target;
                    continue;
                }
            }
            if (upstreams.empty() || fs::symlink_status(local, ec).type() != fs::file_type::not_found) continue;
            const auto held = upstream_payload_(node);
            if (!held) continue;
            const auto& [candidate, u] = *held;
            fs::create_directories(local.parent_path(), ec);
            std::string why;
            if (!luban::platform::create_dir_link(candidate, local, why)) {
                log::debug("{}@{}: cannot link {} ({}); installing it here", node.name, node.version_key(),
                           candidate.string(), why);
                continue;
            }
            node.upstreamPayload = candidate;
            describe_by_payload(node, candidate);
            log::debug("{}@{}: from upstream {}", node.name, node.version_key(), u->home.string());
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
                left += (left.empty() ? "" : " ") + (node.canonicalName.empty() ? node.name : node.canonicalName) + "@" + node.version_key();
        if (!left.empty())
            return std::unexpected("not in the system's store: " + left + " -- sudo xlings install " + left);
    }

    // Phase 1: Collect download tasks for non-installed packages
    log::debug("installer: {} node(s) in plan, dataDir={}", plan.nodes.size(), dataDir.string());
    std::vector<DownloadTask> dlTasks;
    std::unordered_set<std::string> plannedDownloads;
    // The checksum each downloaded archive was checked against (the recipe's), kept in the payload's install record.
    std::unordered_map<std::string, std::string> archiveSha256;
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
        const auto platform = platforms::named(node.platform);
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
        archiveSha256[(*archive)->name] = (*archive)->sha256;
        if ((*archive)->strip) landings[(*archive)->name] = *(*archive)->strip;
        dlTasks.push_back(std::move(**archive));
    }

    // Whether the entry a node installs names something to download. Asked of a node phase 1 planned nothing for, and
    // a recipe that cannot say counts as one that does.
    const auto states_a_resource_ = [&](const PlanNode& node) {
        const auto pkg = load_native_recipe(node.pkgFile, node.canonicalName);
        if (!pkg) return true;
        const auto archive = archive_task_for(node, *pkg, platforms::named(node.platform),
                                              mcpplibs::xpkg::normalize_arch(detail_::detect_arch_()), dlConfig, dataDir);
        return !archive || archive->has_value();
    };

    std::unordered_map<std::string, DownloadResult> downloadResults;
    // What was extracted before the home was locked, each taken once: a directory to be moved.
    std::unordered_map<std::string, Unpacked> unpackedBefore;
    const auto take_unpacked_ = [&](const std::string& key) -> std::optional<Unpacked> {
        auto one = unpackedBefore.extract(key);
        return one ? std::optional(std::move(one.mapped())) : std::nullopt;
    };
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
        // What was fetched before the lock is taken as it came: the same download, its file still there. A
        // failure is this run's too: asking the source again would hold the home for the network.
        std::vector<DownloadResult> results;
        std::vector<DownloadTask> asked;
        for (const auto& task : dlTasks) {
            const auto it = fetched.find(task.name);
            std::error_code ec;
            if (it != fetched.end() && it->second.task.url == task.url && it->second.task.sha256 == task.sha256
                && it->second.task.destDir == task.destDir
                && (!it->second.result.success || std::filesystem::exists(it->second.result.localFile, ec))) {
                results.push_back(it->second.result);
                if (it->second.unpacked && it->second.task.strip == task.strip)
                    unpackedBefore.emplace(task.name, std::move(*it->second.unpacked));
            } else
                asked.push_back(task);
        }
        std::optional<stages::Timed> fetching(stages::Stage::Fetch);
        auto more = download_all(asked, dlConfig, onProgressState,
            [&](std::string_view name, float progress) {
                if (onStatus && progress >= 0) {
                    InstallStatus status;
                    status.name = std::string(name);
                    status.phase = InstallPhase::Downloading;
                    status.progress = progress;
                    onStatus(status);
                }
            }, cancel);
        fetching.reset();
        std::ranges::move(more, std::back_inserter(results));
        // Said once by the caller, not as a failure of each package.
        if (luban::runtime::stop_requested() || (cancel && cancel->is_cancelled())) return std::unexpected(std::string("cancelled"));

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
    const auto ledgerIndex = home_ledger(Config::versions());

    // Phase 2: Install each package in topological order
    for (auto& node : plan.nodes) {
        currentPlanKey = detail_::plan_key_(node);
        // Refused by a gate in phase 1, or failed there. Skipping here rather
        // than there is what keeps the refusal per-package: the rest of the
        // plan installs normally.
        if (refusedNodes.contains(currentPlanKey) || failedThisRun.contains(currentPlanKey)) continue;
        if (luban::runtime::stop_requested() || (cancel && cancel->is_cancelled())) {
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
            .platform = node.platform,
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
        // A family a package states (openkal-<arch>) is bound the same way, on every system.
        std::optional<std::string> scopeFamily;
        bool scopeBinding = false;
        const auto needs = [&](const auto& of) {
            return std::ranges::any_of(node.runtime_deps, [&](const std::string& spec) {
                const auto* d = detail_::dep_node_for_(plan, node, spec);
                return d && d->platform == node.platform && of(*d);
            });
        };
        const auto states = [](const PlanNode& d) { return abi::states_family(d.name, d.exports.abi); };
        if (!filesOnly_) {
            if (needs(states)
                || (luban::platform::on_linux() && needs([](const PlanNode& d) { return abi::is_runtime(d.name); }))) {
                // Inside a root the runtime is its generation's, mounted at
                // <home>/abi: bound through it, never switched from here.
                const char* rootInstance = xlings::utils::env_cstr("XLINGS_ROOT_INSTANCE");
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
            if (!scopeBinding || !d || d->platform != node.platform || abi::is_cxx_runtime(d->name)) continue;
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
                // A program of another platform -- what starts this package's -- has no library for it to load.
                if (depNode.platform != node.platform) {
                    ctx.resolved_deps[dep_spec] = std::move(r);
                    continue;
                }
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
                // Inside a root a family its generation does not carry is not bound through: the dependent
                // names the dependency's own directory.
                if (std::error_code bec; scopeBinding && states(depNode)
                    && std::filesystem::exists(abi::dir(Config::paths().homeDir, depNode.exports.abi), bec)) {
                    const auto via = abi::dir(Config::paths().homeDir, depNode.exports.abi);
                    r.libdirs = {via.string()};
                    r.source = "scope";
                    scoped = mcpplibs::xpkg::DepExport{};
                    scoped->abi = depNode.exports.abi;
                    scoped->libdirs = {via.string()};
                } else if (scopeBinding && luban::platform::on_linux() && abi::is_runtime(depNode.name)) {
                    const auto provider = abi::provider_at(depNode.name, depNode.version, depInstallDir);
                    const auto family = provider ? abi::family_of(*provider) : std::nullopt;
                    const auto tag = family ? family->tag
                                   : scopeFamily ? *scopeFamily
                                   : std::format("linux-{}-glibc", Config::system().arch);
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

        // The build dependencies' records (libxpkg 0.0.76), for every hook of
        // this node: config() and a reconfiguration answer
        // `pkginfo.build_dep(name)` as install() does. Kept apart from
        // resolved_deps, from which elfpatch computes the closure.
        for (const auto& dep_spec : node.build_deps) {
            const auto* d = detail_::dep_node_for_(plan, node, dep_spec);
            if (!d) continue;
            const auto at = dep_spec.find('@');
            const auto dep_ver = at == std::string::npos ? std::string{} : dep_spec.substr(at + 1);
            mcpplibs::xpkg::ResolvedDep r;
            r.spec        = dep_spec;
            r.name        = d->canonicalName.empty() ? d->name : d->canonicalName;
            r.version     = d->version;
            r.install_dir = node_payload_path(*d, dataDir).string();
            r.source      = dep_ver.empty()        ? "plan-any"
                          : dep_ver == d->version  ? "plan-exact"
                                                   : "plan-range";
            ctx.resolved_build_deps[dep_spec] = std::move(r);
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
                    dep.version = std::string(platforms::bare(entry.at("version").get<std::string>()));
                    dep.install_dir = entry.at("install_dir").get<std::string>();
                    dep.libdirs = entry.at("libdirs").get<std::vector<std::string>>();
                    // Bound through the environment's runtime (part 3 §4): the
                    // record names the system's <home>/abi; here it is this
                    // home's, whichever runtime this home has. Not part of the
                    // checked closure, as the closure's evidence says.
                    if (entry.value("source", std::string{}) == "scope") {
                        const auto provider = abi::provider_at(dep.name, dep.version, dep.install_dir);
                        const auto family = provider ? abi::family_of(*provider) : std::nullopt;
                        const auto matching = std::ranges::find_if(plan.nodes, [&](const auto& candidate) {
                            return candidate.canonicalName == dep.name && candidate.version == dep.version;
                        });
                        const auto tag = family ? family->tag
                                       : matching != plan.nodes.end() && states(*matching) ? matching->exports.abi
                                       : std::format("linux-{}-glibc", Config::system().arch);
                        const auto via = abi::dir(Config::paths().homeDir, tag);
                        dep.source = "scope";
                        dep.libdirs = {via.string()};
                        mcpplibs::xpkg::DepExport exports;
                        exports.libdirs = dep.libdirs;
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
                node.version_key(), hook));
        }
        // A linked payload's config() runs as an installed payload's does on
        // every reconfigure -- it registers, it does not write the payload --
        // so it needs no sandbox of its own (one would make borrowing depend
        // on user namespaces). A system-layer payload keeps its confinement.
        // What a failed hook adds about the runtime at the standard loader
        // path it saw (#724 §4.1): empty when there is nothing to say.
        lua_boundary::Lent lent;
        auto execResult = lua_boundary::create_executor(node.pkgFile, ctx, hookLogs, borrowedPayload, &lent);
        const auto with_runtime_note = [&](std::string message) {
            if (!lent.runtime_note.empty()) message += "\n  " + lent.runtime_note;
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
                if (!dir.empty()) (void)mcpplibs::os::fs::remove_tree(dir);   // a repository's packs are read-only files
            }
        } nodeExtract;
        if (dlIt != downloadResults.end() && !hostLands) {
            // What is no archive is put there too where the hook is held: the download is not among its places.
            const bool unpacks = detail_::is_archive_(dlIt->second.localFile);
            if (hasInstallHook && (unpacks || !lent.unpack_in.empty())) {
                if (onStatus && unpacks) {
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
                const auto runtimeDir = !lent.unpack_in.empty() ? lent.unpack_in : archive.parent_path() / std::format(
                    "{}-{}-{}", node.namespaceName.empty() ? std::string("xim") : node.namespaceName,
                    node.name, node.version_key());
                std::error_code dirEc;
                (void)mcpplibs::os::fs::remove_tree(runtimeDir);
                // Extracted already, where it can be moved here whole: a hook's own scratch is another file system.
                auto before = take_unpacked_(planKey);
                if (before && before->root) {
                    std::error_code moveEc;
                    fs::rename(before->directory, runtimeDir, moveEc);
                    if (moveEc) before.reset();
                }
                fs::create_directories(runtimeDir, dirEc);
                nodeExtract.dir = runtimeDir;
                const auto own = runtimeDir / archive.filename();
                std::error_code linkEc = std::make_error_code(std::errc::operation_not_supported);
                std::string copyFailure;
                // One file, or the tree of a repository, is a copy: what the hook does to it is not done to the download,
                // which the next install takes.
                if (unpacks) fs::create_hard_link(archive, own, linkEc);
                if (linkEc)
                    if (auto given = hook_hold::give(archive, own); !given) copyFailure = given.error();
                if (dirEc || !copyFailure.empty()) {
                    const auto why = std::format("cannot prepare the extraction directory {}: {}",
                                                 runtimeDir.string(), dirEc ? dirEc.message() : copyFailure);
                    log::error("[{}] {}", node.name, why);
                    if (onStatus) onStatus({ node.name, InstallPhase::Failed, 0.0f, why });
                    continue;
                }
                ctx.install_file = own;
                std::expected<fs::path, ExtractError> extracted = own;
                if (unpacks) extracted = before ? std::move(before->root) : detail_::extract_timed_(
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
                      node.name, platforms::named(node.platform));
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
        else if (!payloadInstalled && !filesOnly_ && executor.has_hook(mcpplibs::xpkg::HookType::Installed)) {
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
        else if (!payloadInstalled && !filesOnly_) {
            const auto& db = Config::versions_view();
            // The node's version is the entry the plan chose: that version,
            // not one it is a prefix of -- a 2.44.3 this command just
            // installed is not the entry 2.44 (#739, design 2026-11-27 §7.1).
            auto resolved = xvm::key_of_package(db, node.name, node.canonicalName, node.version_key());
            if (resolved.empty())
                resolved = xvm::resolve_exact_version_key(db, node.name, node.version_key()).value_or(std::string{});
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
                    } else if (const auto root = store::payload_root(expanded);
                               root && !xvm::same_store(*root, ctx.install_dir)) {
                        // This package, as another index's store holds it.
                        payload_is_ours = false;
                        log::debug("{}: xvm entry {}@{} is of the copy in {} — not this one; running install hook",
                                   node.canonicalName, node.name, resolved, root->string());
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
        std::string unchanged = "the installed payload is unchanged";
        if (payloadInstalled && !foreignPayload && !readOnlyPayload) {
            const auto state = installation_state(
                ledgerIndex, node.namespaceName, node.name, node.version_key(),
                ctx.install_dir);
            if (state.is_incomplete()) {
                log::warn("[{}@{}] previous install left an incomplete "
                          "state ({}); running its install hook again",
                          node.name, node.version_key(), state.reason);
                payloadInstalled = false;
            }
        }

        // A payload of another packaging revision (#620). Asked again here,
        // not only by the planner, because the fast paths above -- the
        // `installed` hook and the version database -- each answer
        // "installed" about it, which is how `install` of an already
        // installed version returned without looking at the recipe.
        if (const auto revision = foreignPayload || readOnlyPayload
                ? RevisionVerdict{}
                : payload_revision_verdict(ctx.install_dir, node.revision, node.floor);
            revision.stale || (payloadInstalled && !node.rebindReason.empty())) {
            log::info("reinstalling {}@{}: {}", node.name, node.version_key(),
                      revision.stale ? revision.reason() : node.rebindReason);
            unchanged = std::format("the installed payload (revision {}) is unchanged", revision.recorded);
            payloadInstalled = false;
        }

        // The install hook is to run over a payload that is here: another
        // revision's, another platform's, an incomplete one's (design
        // 2026-12-27 D234). A hook starts by emptying its directory, and the
        // programs of every scope run from it, so the tree is moved aside.
        //
        // Only now: the artifact was downloaded and verified in phase 1 and
        // extracted above, so every step that can fail without touching the
        // store has already run. From here to
        // `commit` below, any early exit of this iteration destroys
        // `replacement`, which removes the partial tree and puts the old one
        // back (PayloadReplacement, payload.cppm).
        //
        // And only with what the hook installs from in hand. The planner
        // decides what is downloaded and this loop what is installed; where
        // the two answered differently, the hook had nothing to move in and
        // left the version empty.
        std::optional<PayloadReplacement> replacement;
        if (!payloadInstalled && !readOnlyPayload && node.pkgType != 3 /* Config */
            && payload_has_content(ctx.install_dir)) {
            std::string why;
            if (dlIt == downloadResults.end() && states_a_resource_(node)) {
                why = "its download is not part of this install";
            } else if (auto aside = set_aside_payload(ctx.install_dir); aside) {
                replacement.emplace(std::move(*aside));
            } else {
                why = std::move(aside).error();
            }
            if (!why.empty()) {
                const auto message = std::format("{}; {}", why, unchanged);
                log::error("[{}@{}] {}", node.name, node.version_key(), message);
                if (onStatus) onStatus({ node.name, InstallPhase::Failed, 0.0f, message });
                continue;
            }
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
                    node.namespaceName, node.name, node.version_key());
                const auto verdict = configured_verdict(
                    Config::configured_revision(identity),
                    node.revision, Config::scope_versions(),
                    Config::workspace_installed(),
                    node.namespaceName, node.name, node.version_key(),
                    node.hostFacts, Config::host_facts_record(identity));
                done = verdict.configured;
                if (!done) {
                    log::debug("[{}@{}] configuring in this scope: {}",
                               node.name, node.version_key(), verdict.reason);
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
                           node.name, node.version_key());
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
                                                  detail_::extract_options_(onStatus, node.name), take_unpacked_(planKey));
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
            std::string oldPath = utils::get_env_or_default("PATH");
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
                xlings::utils::set_env(envKey, bdDir.string());
                setEnvKeys.push_back(envKey);
                auto bdBin = (bdDir / "bin").string();
                if (std::filesystem::exists(bdDir / "bin")) {
                    newPath = bdBin + std::string(1, luban::platform::path_separator()) + newPath;
                }
                log::debug("[{}] build_dep {} -> {} (env {})",
                           node.name, bd, bdDir.string(), envKey);
            }
            if (!setEnvKeys.empty()) {
                xlings::utils::set_env("PATH", newPath);
            }

            // The commands the hook runs write to a log, not to the
            // terminal the progress output owns; a failure prints its tail.
            ctx.hook_log = detail_::hook_log_path_(
                node.canonicalName.empty() ? node.name : node.canonicalName,
                node.version_key(), "install");
            mcpplibs::xpkg::HookResult hookResult;
            {
                detail_::HookHeartbeat_ heartbeat(onStatus, node.name, planKey,
                                                  "install", ctx.hook_log);
                luban::journal::Timed timed(planKey + " install hook");
                (void)lua_boundary::take_refused_command();   // what another hook was refused is not this one's
                stages::Timed inHook(stages::Stage::Hooks);
                hookResult = executor.run_hook(
                    mcpplibs::xpkg::HookType::Install, ctx);
            }
            Config::reload_changed_state();   // a recipe may ask xlings itself for another package
            // A program of the package was refused (a home of another system): the hook has not done its work.
            if (auto refused = lua_boundary::take_refused_command()) {
                hookResult.success = false;
                hookResult.error = std::move(*refused);
            }
            const auto hookLog = std::exchange(ctx.hook_log, {});
            detail_::collect_hook_report_("install", hookResult, hookLog, nodeNotices, nodeHookLogs);

            // Restore env regardless of hook outcome
            if (!setEnvKeys.empty()) {
                xlings::utils::set_env("PATH", oldPath);
                for (auto& k : setEnvKeys) {
                    xlings::utils::set_env(k, "");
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
            auto before = take_unpacked_(planKey);
            const auto stageDir = before ? before->directory : detail_::private_stage_dir_(
                detail_::runtime_dir_(node, dataDir), planKey);
            detail_::ScopedStageDir_ stageGuard(stageDir);

            auto extracted = before ? std::move(before->root) : detail_::extract_timed_(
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
                                kRegisteredUnrecorded, node.revision, node.platform);
        }

        // Apply elfpatch auto-patching if the install hook enabled it. An image loads nothing of a system.
        const bool ofThisSystem = !platforms::foreign(node.platform);
        if (!payloadInstalled && ofThisSystem) {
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
            auto curPath = utils::get_env_or_default("PATH");
            if (!binDir.empty() && curPath.find(binDir) == std::string::npos) {
                xlings::utils::set_env("PATH",
                    binDir + std::string(1, luban::platform::path_separator()) + curPath);
                curPath = binDir + std::string(1, luban::platform::path_separator()) + curPath;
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
                    node.name, node.version_key(), bad.size());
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
            const auto sha = archiveSha256.find(detail_::plan_key_(node));
            if (auto evidence = detail_::save_resolution_(node, ctx, sha == archiveSha256.end() ? std::string() : sha->second); !evidence) {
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
                        Config::scope_versions(), node, dataDir))) {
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
                        Config::scope_versions(), node, dataDir))) {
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
        if (!payloadInstalled && ofThisSystem && node.pkgType != 3 /* Config */) {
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
                Config::versions_of_package(node.canonicalName.empty()
                    ? canonical_package_name(node.namespaceName, node.name) : node.canonicalName),
                node.namespaceName, node.name, node.version_key());
            if (!readOnlyPayload) {
                write_payload_stamp(ctx.install_dir, node.version, registered,
                                    node.revision, node.platform);
            }

            // Only here, after every step that can fail: the record is what
            // lets the next install skip this node, so it must never say
            // "configured" about a config that did not finish. Saved now
            // rather than at the end of the plan -- a run killed halfway
            // keeps what it finished, and whatever it did not record simply
            // configures again next time.
            if (node.kind != DepKind::Build) {
                const auto identity = configured_identity(
                    node.namespaceName, node.name, node.version_key());
                Config::mark_configured(identity, node.revision);
                // The facts config() just read, as they read now: the record
                // a use site checks them against (xim::host_facts).
                Config::mark_host_facts(identity, host_facts::read(node.hostFacts));
                Config::save_configured(identity.substr(0, identity.rfind('@')));
            }
        }

        if (catalog_) {
            catalog_->mark_installed(PackageMatch{
                .rawName = node.rawName,
                .name = node.name,
                .version = node.version,
                .platform = node.platform,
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
        if (!filesOnly_) {
            const char* rootInstance = xlings::utils::env_cstr("XLINGS_ROOT_INSTANCE");
            if (((luban::platform::on_linux() && abi::is_runtime(node.name))
                 || abi::states_family(node.name, node.exports.abi))
                && !(rootInstance && *rootInstance))
                if (auto refreshed = abi::refresh(Config::paths().homeDir, std::format("install {}", node.name)))
                    for (const auto& w : refreshed->what) log::info("runtime {}", w);
        }

        // A home made for another place states that place in what was written into the payload, once its
        // hooks have run (design 2026-12-25 §12.2).
        const std::array payload{ctx.install_dir};
        if (const auto restated = relocate_to_logical(payload, Config::paths().homeDir, Config::logical_home());
            !restated)
            return std::unexpected(std::format("{}: {}", node.name, restated.error()));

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
            log::debug("{}@{} mapping to current subos", node.name, node.version_key());
        } else {
            log::debug("{}@{} installed successfully", node.name, node.version_key());
        }
    }

    // The runtime loader's cache (design 2026-12-18, D167): brought to what
    // the home declares when a package declaring host libraries was installed
    // or configured, or a runtime payload installed. Unchanged declarations
    // write nothing. Inside a root the runtime is its generation's. It is made
    // by running the runtime's ldconfig over paths as they are on this machine:
    // a home of another system, or one that lies elsewhere there, has it made
    // in that system.
    const bool elsewhere = Config::made_for_elsewhere();
    if (luban::platform::on_linux() && !elsewhere && !filesOnly_) {
        const char* rootInstance = xlings::utils::env_cstr("XLINGS_ROOT_INSTANCE");
        const bool declares = std::ranges::any_of(plan.nodes, [](const PlanNode& n) {
            return !n.exports.host_libdirs.empty() || (abi::is_runtime(n.name) && !n.alreadyInstalled);
        });
        if (declares && !(rootInstance && *rootInstance)) {
            const auto cache = abi::host_cache(Config::paths().homeDir, "install");
            for (const auto& w : cache.what) log::info("loader cache {}", w);
            for (const auto& f : cache.findings)
                // warn-ok: the packages are installed; what the cache lacks is `self doctor`'s finding
                log::warn("loader cache: {}", f);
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
    // Fetched files register nothing.
    if (auto broken = filesOnly_ ? std::vector<std::string>{}
                                 : detail_::unfulfilled_program_promises_(plan, failedKeys);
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

    // What the run wrote of the home itself states where it lies, as each payload does (above).
    if (const auto restated = relocate_home(Config::paths().homeDir, Config::logical_home()); !restated)
        return std::unexpected(restated.error());

    return {};
}


}  // namespace xlings::xim
