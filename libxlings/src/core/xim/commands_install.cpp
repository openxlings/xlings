module;

// For `stdout`. The `std::println` calls below name their stream explicitly:
// stream-less `std::println("{}", x)` makes clang instantiate
// `basic_format_string` with the format string itself as an argument and fail
// with "call to deleted constructor of formatter<basic_format_string<...>>".
// Whether it does depends on what else the TU imports, so it is not something
// a reader can predict from this file -- naming the stream removes the
// deduction rather than relying on the current import set.

module xlings.core.xim.commands;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import xlings.core.xim.stages;
import xlings.core.view.transaction;
import mcpplibs.mwrap.libc.macros;
import luban.journal;
import xlings.core.xim.index;
import xlings.core.xim.libxpkg.types.type;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import mcpplibs.xpkg.loader;
import xlings.core.xim.catalog;
import xlings.core.xim.payload;
import xlings.core.xim.install_state;
import xlings.core.xim.host_facts;
import xlings.core.xim.compatibility;
import xlings.core.xim.inventory;
import xlings.core.xim.repo;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.route;
import xlings.core.mirror.adaptive;
import xlings.core.xim.installer;
import xlings.core.xself.init;
import xlings.core.xim.overlay;
// A leaf module -- it imports only std and the json wrapper -- so reading the
// subos's own declaration here closes no cycle. The alternative was a second
// manifest reader living in xim, and this repo has paid for "the same decision
// derived in two places" often enough to not add another.
import luban.subos.manifest;
import luban.subos.door;
import luban.subos.broker;
import luban.subos.home_view;
import xlings.core.log;
import xlings.core.update_notice;
import xlings.core.diag;
import xlings.core.xvm.errors;
import xlings.core.config;
import xlings.core.xim.unpack;
import xlings.core.xim.extract;
import xlings.core.xself.scope_change;
import xlings.core.view.scope;
import xlings.core.home;
import xlings.core.home.layers;
import xlings.core.home_health;
import xlings.core.home.domain_producer_source;
import xlings.core.profile;
import xlings.runtime;
import nlohmann.json;
import xlings.i18n;
import luban.platform;
import luban.platform.target;
import luban.http;
import xlings.core.xvm.db;
import xlings.core.xvm.runner;
import xlings.core.platforms;
import xlings.core.xvm.owner;
import xlings.core.xvm.lock;
import xlings.core.xvm.commands;
import xlings.core.xvm.shim;
import xlings.core.profile;
import luban.runtime.cancellation;
import xlings.core.version_order;
import xlings.core.semver;
import xlings.core.destructive_log;
import xlings.core.utils;
import xlings.core.admin_steps;
import xlings.core.abi;

using mcpplibs::mwrap::libc::macros::stdout;

namespace xlings::xim {

namespace subosmf = luban::subos::manifest;

namespace {

constexpr std::chrono::seconds kBeforeAnAnswer{20};

// A constraint no version of an existing package meets (design 2026-12-15 D128): the newest ones there are,
// the index they are of, and the two ways on. False when the target is no constraint on a package of the index.
// The versions a package of the index has on the platform it is taken from -- the one `name` states, else the first of
// the scope's order that has it --, newest first; empty when it has none or is not there.
std::vector<std::string> index_versions_(PackageCatalog& catalog, const std::string& name,
                                         std::optional<PackageMatch>* found = nullptr) {
    std::vector<std::string> versions;
    const auto any = catalog.resolve_target(name, {});
    if (!any) return versions;
    if (found) *found = *any;
    const auto pkg = catalog.load_package(*any);
    if (!pkg) return versions;
    if (const auto entries = pkg->xpm.entries.find(any->platform); entries != pkg->xpm.entries.end())
        for (const auto& [version, resource] : entries->second)
            if (!version_order::is_internal_key(version) && resource.ref.empty()) versions.push_back(version);
    version_order::sort_desc(versions);
    return versions;
}

bool constraint_unsatisfied_(PackageCatalog& catalog, const std::string& target) {
    const auto at = target.find('@');
    if (at == std::string::npos) return false;
    const auto [platform, constraint] = platforms::split(target.substr(at + 1));
    const auto name = target.substr(0, at);
    if (!semver::parse_range(constraint)) return false;
    std::optional<PackageMatch> any;
    const auto versions = index_versions_(catalog, platform.empty() ? name : platforms::stated(name, platform), &any);
    if (versions.empty() || !any) return false;
    const auto newest = versions.front();
    diag::emit({
        .code    = "xvm.constraint_unsatisfied",
        .summary = platforms::foreign(platform) ? std::format("no version of {} for {} satisfies \"{}\"", name, platform, constraint)
                                                : std::format("no version of {} satisfies \"{}\"", name, constraint),
        .facts   = { diag::candidates("newest", versions, 2), { "index", any->repoName.empty() ? "xim" : any->repoName } },
        .actions = { { "fetch the newest index", "xlings update" },
                     { "take the newest", std::format("xlings install {}@{}", name, newest) } },
        .nothingChanged = true,
    });
    return true;
}

}  // namespace

std::string newest_within(const std::string& package, const std::string& constraint, EventStream& stream) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Synced);
    if (!loaded) return {};
    const auto [platform, asked] = platforms::split(constraint);
    if (!semver::parse_range(asked)) {
        if (const auto found = loaded->resolve_target(package + "@" + constraint, {}); found && !found->version.empty())
            return platforms::key(found->platform, asked);
    }
    std::optional<PackageMatch> of;
    for (const auto& version : index_versions_(*loaded, platform.empty() ? package : platforms::stated(package, platform), &of))
        if (semver::satisfies_expr(version, asked)) return platforms::key(of->platform, version);
    constraint_unsatisfied_(*loaded, package + "@" + constraint);
    return {};
}

std::optional<Repackaged> repackaged(PackageCatalog& catalog, const PackageMatch& match) {
    const auto package = catalog.load_package(match);
    const auto* entry = package ? find_entry(*package, match.platform, match.version) : nullptr;
    if (!entry) return std::nullopt;
    const auto store = match.storeRoot.empty() ? Config::paths().dataDir / "xpkgs" : match.storeRoot;
    const auto verdict = payload_revision_verdict(store / package_store_name(match.namespaceName, match.name) / match.version_key(), entry->revision, entry->floor);
    return verdict.stale ? std::optional(Repackaged{ verdict.recorded, verdict.recipe }) : std::nullopt;
}

bool UpdateChoice::newer() const { return !newest.empty() && version_order::compare(newest, within) > 0; }

std::optional<PackageMatch> newer_beside(PackageCatalog& catalog, const PackageMatch& match) {
    for (const auto& platform : Config::platforms()) {
        if (platform == match.platform) continue;
        auto other = catalog.resolve_target(match.canonicalName, platform);
        if (other && version_order::compare(other->version, match.version) > 0) return *other;
    }
    return std::nullopt;
}

std::optional<UpdateChoice> update_choice(const std::string& package, const std::string& constraint, EventStream& stream) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Synced);
    if (!loaded) return std::nullopt;
    // What is used stays on its platform while the package has something for it (xpkg §4.10).
    const auto here = version_in_use(loaded->full_name(package)).version;
    auto used = here.empty() || !platforms::split(constraint).platform.empty() ? platforms::split(constraint).platform
                                                                              : platforms::named(platforms::split(here).platform);
    if (!used.empty() && !loaded->resolve_target(package, used)) used.clear();
    UpdateChoice choice{.within = newest_within(package, used.empty() ? constraint : platforms::with(platforms::bare(constraint), used), stream)};
    if (choice.within.empty()) return std::nullopt;
    const auto match = loaded->resolve_target(package, used);
    if (!match) {
        log::error("{}", match.error());
        return std::nullopt;
    }
    choice.package = match->canonicalName;
    choice.name = match->name;
    choice.newest = match->version_key();
    if (const auto other = newer_beside(*loaded, *match)) choice.beside = other->version_key();
    const auto now = version_in_use(match->canonicalName);
    choice.active = now.version;
    choice.serves = now.serves || now.version.empty();
    choice.pinned = platforms::bare(choice.within) == platforms::bare(constraint) && semver::parse(platforms::bare(constraint)).has_value();
    if (choice.active == choice.within) {
        auto used = *match;
        used.version = platforms::bare(choice.within);
        choice.repackaged = repackaged(*loaded, used);
    }
    return choice;
}

// An install that a hook asks for runs inside the one it belongs to. Its plan and its summary say so, and a
// frontend shows the two as one.
struct Nesting_ {
    static inline int depth = 0;
    Nesting_() { ++depth; }
    ~Nesting_() { --depth; }
    Nesting_(const Nesting_&) = delete;
    [[nodiscard]] static bool nested() { return depth > 1; }
};

namespace {

// What was fetched before the home was locked, by one install or for the installs of one change (FetchAhead).
struct Fetching {
    std::set<std::string> agreed;   // the packages shown, and agreed to
    Fetched archives;
    Unpacking unpacking;            // what it extracted is moved from it, and what is left goes with it
};
std::unique_ptr<Fetching>& ahead_() {
    static std::unique_ptr<Fetching> one;
    return one;
}
bool gFetchingAlone = false;

}  // namespace

FetchAhead::FetchAhead() : outermost_(!ahead_()) {
    if (outermost_) ahead_() = std::make_unique<Fetching>();
}
FetchAhead::~FetchAhead() {
    if (outermost_) ahead_().reset();
}
bool FetchAhead::fetching() { return gFetchingAlone; }
int FetchAhead::fetch(const std::function<int()>& steps) {
    if (!outermost_) return fetching() ? steps() : 0;
    struct Alone {
        Alone() { gFetchingAlone = true; }
        ~Alone() { gFetchingAlone = false; }
    } alone;
    return steps();
}

int install_(std::span<const std::string> targets, bool yes, bool noDeps,
             EventStream& stream, bool forceGlobal, luban::runtime::CancellationToken* cancel,
             bool dryRun, bool useAfterInstall, bool reconfig,
             std::vector<InstallTargetReport_>* report) {
    const Nesting_ nesting;
    // An emulated build installs emulated packages -- correctly, since they
    // have to match this process's ABI, and slowly, since every one of them
    // then runs under Rosetta / WOW64 / qemu. The user is the only one who can
    // decide to switch, and cannot decide if nobody says it. Said at install
    // time because that is when the cost is being incurred.
    // What served each program when the command started: a version asked for takes a program nothing
    // served then, also when a dependency of this same command took it first.
    const auto servedBefore = Config::effective_workspace();
    if (luban::platform::is_emulated() && !Config::foreign_system()) {
        // warn-ok: a fact about this machine, said once; nothing is decided by it
        log::warn("this xlings is a {} build running on {} hardware; packages "
                  "will match the build, not the machine. A native {} release "
                  "avoids the emulation.",
                  luban::platform::build().arch, luban::platform::host().arch,
                  luban::platform::host().str());
    }

    // A named subos that does not exist (XLINGS_ACTIVE_SUBOS mistyped, a
    // subos deleted while still the active one) is not created by installing
    // into it (design 2026-11-27 §21.2 item 2): said before any download, with
    // the two commands that answer it. The home's `default` is the exception:
    // a home that has never been laid out gets it from its first install.
    if (!dryRun) {
        if (auto missing = Config::absent_named_subos()) {
            diag::emit({
                .level   = diag::Level::Error,
                .code    = "xim.subos_absent",
                .summary = std::format("subos '{}' does not exist, so nothing was installed", *missing),
                .actions = { { "see the subos there are", "xlings subos list" },
                             { "make it", std::format("xlings subos new {}", *missing) } },
            });
            return 2;
        }
    }

    // Load the index BEFORE taking the home lock.
    //
    // The lock protects this home's version database and workspace. The
    // catalog is a read of the INDEX -- a different tree, with its own
    // synchronisation -- and `sync_all_repos` below can spend many seconds on
    // the network. Holding the home lock across that made a second `xlings
    // install` wait on the first one's index fetch even when the two were
    // installing unrelated packages and neither had written anything yet.
    //
    // This is the safe half of narrowing the lock. The expensive half --
    // downloading and extracting outside it -- is a real change to what two
    // concurrent installs may observe and is deliberately NOT done here; see
    // .agents/docs/2026-08-14-four-perf-and-output-defects-plan.md §2 (L2).
    auto* loaded = ensure_catalog(stream, CatalogNeed::Synced);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    // #374: surface any index repos skipped during the best-effort catalog
    // build so a degraded multi-repo config is visible to interface consumers
    // (mcpp) instead of silently ignored. Non-fatal — healthy repos still
    // resolve; this only makes the skip observable on the wire.
    for (auto& w : catalog.load_warnings()) {
        stream.emit(LogEvent{LogLevel::warn,
            "index repo '" + w.name + "' skipped ("
            + (w.scope == PackageScope::Project ? "project" : "global")
            + " scope): " + w.error});
    }

    const std::string platform;   // the scope's order, but where a target states one
    std::vector<std::string> targetVec(targets.begin(), targets.end());
    std::vector<PackageMatch> requestedMatches;
    // C2 (#366 UX): allow at most one on-demand index refresh per install call.
    bool refreshedForMissing = false;

    // Idempotency: `install` is NOT supposed to be a silent upgrader.
    // If the package already has a version active in the current sub-OS
    // that satisfies the user's request — bare name (no @ver) accepts
    // anything, `name@<prefix>` accepts any active version starting with
    // the prefix — pin the resolution to that exact version. The existing
    // "all packages already installed" fast path takes it from there.
    // For deliberate upgrades, users should run `xlings update <pkg>`.
    // What is active in the workspace this install is about to write into.
    // Top-level targets and expanded dependencies both resolve through it, so
    // "already satisfied" means the same thing on both paths -- it used to be
    // applied here only, with a `starts_with` test of its own, which made
    // `@1.1` match an active `1.10` and left every dependency resolving to the
    // index's newest version.
    // ── the precedence: declared > active > index ────────────────────────
    //
    // A subos DECLARES which runtime it runs on. That declaration is the
    // strongest statement in this graph -- everything installed here links
    // against it -- and until now it took no part in resolution at all.
    // Measured: `runtime_for`, the function that reads it, appears in four
    // files and none of them is under libxlings/src/core/xim/.
    //
    // What went wrong without it: on a fresh home nothing is active yet, so
    // tier 2 has nothing to say, and the first package with a `glibc@>=2.39`
    // style dependency resolved through select_best -- which takes the MAXIMUM
    // satisfying version and does not look at `latest`. The subos declared one
    // libc and ran another. `latest` and "the maximum entry" are two different
    // questions asked of the same table, and they disagree whenever a
    // maintainer holds a version back: musl on the index today is
    // `latest = 1.2.5` with 1.2.6 in the table.
    //
    // Read once. Nothing registers while a plan is being computed, so one
    // snapshot is correct for every node in it.
    const auto read_declared_runtime_ = [] -> std::string {
        auto doc = subosmf::read_document(Config::paths().subosDir);
        if (!doc) return {};
        auto runtime = subosmf::parse(*doc).runtime;
        // Absent is legal and means "we looked and could not tell" -- not a
        // reason to invent one here. Malformed is likewise not this function's
        // problem to report; doctor owns that.
        return subosmf::is_binding(runtime) ? runtime : std::string{};
    };
    std::string declaredRuntime_ = read_declared_runtime_();
    // The versions and the selection of the scope, read once per plan for the same reason.
    struct Here_ {
        xvm::VersionDB versions;
        xvm::Workspace active;
    };
    const auto read_here_ = [] { return Here_{Config::versions(), Config::effective_workspace()}; };
    auto here_ = read_here_();

    bool declaredConflictReported_ = false;

    // Idempotency: `install` is NOT supposed to be a silent upgrader.
    // If the package already has a version active in the current sub-OS
    // that satisfies the user's request — bare name (no @ver) accepts
    // anything, `name@<prefix>` accepts any active version starting with
    // the prefix — pin the resolution to that exact version. The existing
    // "all packages already installed" fast path takes it from there.
    // For deliberate upgrades, users should run `xlings update <pkg>`.
    // Top-level targets and expanded dependencies both resolve through it, so
    // "already satisfied" means the same thing on both paths -- it used to be
    // applied here only, with a `starts_with` test of its own, which made
    // `@1.1` match an active `1.10` and left every dependency resolving to the
    // index's newest version.
    const auto version_here_ = [&](const std::string& package, const std::string& name) -> std::string {
        const auto& db = here_.versions;
        const auto active = xvm::get_active_version(here_.active, name);
        if (active.empty()) return {};
        // A value that names no record is a declaration's (`^16`, or a version not installed yet), written for the
        // package of its namespace.
        if (!xvm::has_version(db, name, active)) {
            const auto ns = xvm::get_namespace(active);
            return xvm::normalized_package(ns.empty() ? name : ns + ":" + name) == package ? xvm::strip_namespace(active)
                                                                                           : std::string{};
        }
        const auto of = [&](const std::string& key) -> std::string {
            const auto owner = xvm::package_of(db, name, key);
            return xvm::normalized_package(owner.ns + ":" + owner.package) == package ? platforms::exact(owner.version) : std::string{};
        };
        if (auto version = of(active); !version.empty()) return version;
        // Another package provides the command here; the newest of this one that this scope took in is what it has.
        std::string newest;
        const auto& installed = Config::workspace_installed();
        if (const auto it = installed.find(name); it != installed.end())
            for (const auto& key : it->second)
                if (auto version = of(key); !version.empty() && (newest.empty() || semver::compare(version, newest) > 0))
                    newest = std::move(version);
        return newest;
    };
    auto subos_version_of_ = [&](const std::string& asked) -> std::string {
        const auto package = xvm::normalized_package(catalog.full_name(asked));
        // What the environment's lock keeps comes first: an install resolves a locked package to the
        // locked version while the declaration still admits it (design 2026-12-15 D117).
        if (const auto& pins = install_context().pins; !pins.empty())
            if (const auto it = pins.find(package); it != pins.end()) return platforms::exact(it->second);
        const auto name = package.substr(package.rfind(':') + 1);
        auto active = version_here_(package, name);
        // A package asked for by another name of it may serve the command of that name alone.
        if (const auto spelled = asked.substr(asked.rfind(':') + 1); active.empty() && spelled != name)
            active = version_here_(package, spelled);
        // In use in another scope, and not what this one's order of platforms gives.
        if (!active.empty() && !Config::declared_platforms().empty() && !catalog.stands(package, active, Config::platforms())) active.clear();

        // Scoped by construction rather than by consulting a list of runtime
        // package names: the only name this tier answers for is the one this
        // subos declares, and a subos can only declare a runtime.
        if (!declaredRuntime_.empty()
            && xvm::normalized_package(subosmf::binding_name(declaredRuntime_)) == package) {
            const std::string declared{subosmf::binding_version(declaredRuntime_)};
            if (!active.empty() && platforms::bare(active) != platforms::bare(declared)
                && !declaredConflictReported_) {
                // Said out loud rather than resolved silently. Reaching here
                // means something already installed a different libc into a
                // subos that declares this one -- the declaration wins, but
                // the disagreement is a fact about this machine that no later
                // error message would mention.
                declaredConflictReported_ = true;
                // warn-ok: the declared version is used; this says why
                log::warn("subos declares {} but {}@{} is active here; "
                          "resolving to the declared one. `xlings subos "
                          "runtime set <binding>` to change what this subos "
                          "runs on.",
                          declaredRuntime_, name, platforms::bare(active));
            }
            return platforms::exact(declared);
        }
        return active;
    };
    auto pin_to_subos_if_satisfies_ = [&](const std::string& t) -> std::string {
        return pin_target_to_subos(t, subos_version_of_, [&](const std::string& target) {
            const auto at = target.find('@');
            if (at == std::string::npos) return false;
            const auto exact = catalog.resolve_target(target, platform);
            return exact && exact->version == platforms::bare(xvm::strip_namespace(target.substr(at + 1)));
        });
    };

    // An update takes a package from the platform it is of here, while it has something for it.
    const auto platform_kept_ = [&](const std::string& target) -> std::string {
        if (!install_context().keeps_platform) return {};
        const auto here = version_in_use(catalog.full_name(target.substr(0, target.find('@')))).version;
        return here.empty() ? std::string{} : platforms::named(platforms::split(here).platform);
    };
    const auto resolve_pinned_ = [&](const std::string& target, const std::string& pinned) {
        if (const auto kept = platform_kept_(target); !kept.empty())
            if (auto same = catalog.resolve_target(target, kept)) return same;
        auto match = catalog.resolve_target(pinned, platform);
        if (!match && pinned != target) {
            // Active version no longer in the catalog (xpm declaration changed
            // since install) — fall back to the original target so the user
            // still gets a useful resolve / error / fuzzy-match path.
            match = catalog.resolve_target(target, platform);
        }
        return match;
    };


    // What the plan would install, as it is shown.
    //
    // Each entry is `[coordinate, note, revision]`. The note says why a
    // payload that is on disk is installed again (#620); the third element is
    // the recipe's packaging revision, appended so that readers of the first
    // two are unaffected.
    const auto show_plan_ = [&](const InstallPlan& shown) {
        nlohmann::json planPackages = nlohmann::json::array();
        for (auto& node : shown.nodes) {
            if (!node.alreadyInstalled) {
                std::string nameVer = node.canonicalName;
                if (!node.version.empty()) nameVer += "@" + node.version_key();
                std::string note;
                if (!node.staleReason.empty()) {
                    note = "reinstall: " + node.staleReason;
                } else if (!node.rebindReason.empty()) {
                    note = "reinstall: " + node.rebindReason;
                } else if (node.kind == DepKind::Build && node_key_(node.canonicalName, node.version_key()) == shown.hookTools) {
                    note = "runs the hooks: this system has no /bin/sh";
                }
                planPackages.push_back({nameVer, note, node.revision});
            }
        }
        nlohmann::json planPayload;
        planPayload["packages"] = std::move(planPackages);
        // What others need and stays as it is, though the index has it packaged again since.
        for (const auto& node : shown.nodes) {
            if (!node.newerRevision) continue;
            const auto name = detail_::plan_key_(node);
            planPayload["kept"].push_back({ {"package", name}, {"revision", node.revision}, {"available", *node.newerRevision} });
            log::debug("{} is kept at revision {}; the index has revision {}, which `xlings install {}` brings", name, node.revision,
                       *node.newerRevision, node.canonicalName);
        }
        if (!install_context().scope.empty()) planPayload["scope"] = install_context().scope;
        if (Nesting_::nested()) planPayload["nested"] = true;
        stream.emit(DataEvent{"install_plan", planPayload.dump()});
    };
    const auto pending_keys_ = [](const InstallPlan& of) {
        std::set<std::string> keys;
        for (const auto& node : of.nodes)
            if (!node.alreadyInstalled) keys.insert(detail_::plan_key_(node));
        return keys;
    };
    const auto proceeds_ = [&](int& rc) {
        return confirmed_or_refused_(stream, "confirm_install",
                                     std::string(i18n::tr("Proceed with installation?")), "y",
                                     "install the packages listed above",
                                     WhenNobodyCanAnswer::Proceed, &rc);
    };
    DownloaderConfig dlConfig;
    if (const auto mirror = Config::mirror(); !mirror.empty()) dlConfig.preferredMirror = mirror;
    // -g is the shell's scope from the start (cmd_install), and every answer above and below is read in it. A package
    // only the project's index has is the exception: registered in the shell's scope, its removal would not find it.
    // The plan is what names one, a dependency included; it is said, and the command goes on in the project's scope,
    // whose plan the caller makes again.
    const auto left_to_project_ = [&](const InstallPlan& of) {
        if (!forceGlobal) return false;
        for (const auto& node : of.nodes)
            if (node.scope == PackageScope::Project) {
                log::warn("-g ignored for '{}': only exists in project-local index", node.name);
                forceGlobal = false;
            }
        if (forceGlobal) return false;
        // warn-ok: -g is dropped for the reason it names; the install goes on in its scope
        log::warn("-g disabled: cannot globally register project-only packages (uninstall would fail)");
        Config::set_force_global_scope(false);
        declaredRuntime_ = read_declared_runtime_();
        here_ = read_here_();
        return true;
    };
    // Download progress: a batch's state as data on the EventStream
    // (protocol 1.3). The CLI consumer draws it, the agent TUI summarises it,
    // and each keeps its own frame state under the batch's stream id. The id
    // is per batch rather than per command because a hook can start a nested
    // install, whose downloads are a second batch drawn as their own frame.
    const auto progress_sink_ = [&] {
        static std::atomic<int> installBatches{0};
        return download_progress_sink(stream, std::format("install:{}", ++installBatches));
    };

    // #801: what the plan downloads is fetched before the state lock is taken, so the home is locked for what
    // writes it and not for what a source answers. This first resolution decides only what to fetch, and what
    // to ask before fetching it; the one under the lock resolves again and is what is installed. An archive
    // only that one needs is fetched there.
    Fetching own;
    auto& [agreed, fetched, unpacking] = ahead_() ? *ahead_() : own;
    // An extraction's progress reaches the interface at every percent; the terminal gets a line on the hook heartbeat's
    // cadence (after 10 s, then every 30 s), so a short extraction prints nothing. An archive may be extracted again under
    // the lock (where the hook's place is another file system): that is a second one, with a clock of its own.
    struct ExtractClock { std::chrono::steady_clock::time_point start, next; };
    std::map<std::string, ExtractClock> extractClocks;
    std::mutex extractMutex;   // several at once, before the home is locked
    const auto extraction_begins = [&](const std::string& what) {
        std::lock_guard guard(extractMutex);
        extractClocks.erase(what);
    };
    const auto said_extracting = [&](const std::string& what, const std::string& message, std::size_t done, std::size_t total) {
        std::lock_guard guard(extractMutex);
        stream.emit(ProgressEvent{ .phase = "extract", .percent = static_cast<float>(done) / static_cast<float>(std::max<std::size_t>(total, 1)),
                                   .message = std::format("{} {}", what, message) });
        const auto now = std::chrono::steady_clock::now();
        auto& clock = extractClocks.try_emplace(what, ExtractClock{ now, now + std::chrono::seconds(10) }).first->second;
        if (now < clock.next) return;
        log::pulse("{} {} ({}s)", what, message, std::chrono::duration_cast<std::chrono::seconds>(now - clock.start).count());
        clock.next = now + std::chrono::seconds(30);
    };
    // A view inside a Luban system installs nothing of its own; a home that cannot be read is the lock's to say.
    if (!dryRun && !Nesting_::nested() && Config::paths().systemLayer.empty()
            && home_health::healthy(Config::paths().homeDir)) {
        std::vector<PackageMatch> matches;
        std::vector<std::string> pinned;
        const auto resolve_targets_ = [&] {
            matches.clear();
            pinned.clear();
            for (const auto& target : targetVec) {
                // A name this does not resolve is left to the locked part: it refreshes the index, asks, or refuses.
                const auto match = resolve_pinned_(target, pin_to_subos_if_satisfies_(target));
                if (!match) break;
                matches.push_back(*match);
                pinned.push_back(match->target());
            }
        };
        resolve_targets_();
        // Where everything asked for is here already, the locked part is the whole of the install, as it was: a
        // second resolution is not spent on finding nothing to fetch.
        const bool missing = std::ranges::any_of(matches, [](const PackageMatch& match) {
            return !match.installed || match.payloadForeign;
        });
        if (missing && pinned.size() == targetVec.size()) {
            auto first = resolve(catalog, pinned, platform, subos_version_of_, host_architecture(), reconfig);
            if (first && left_to_project_(*first)) {
                resolve_targets_();
                first = resolve(catalog, pinned, platform, subos_version_of_, host_architecture(), reconfig);
            }
            auto tasks = first && !first->has_errors()
                ? Installer(catalog).archives_to_fetch(*first, dlConfig) : std::vector<DownloadTask>{};
            std::erase_if(tasks, [&](const DownloadTask& task) { return fetched.contains(task.name); });
            if (!tasks.empty()) {
                show_plan_(*first);
                if (int rc = 0; !yes && !proceeds_(rc)) {
                    for (std::size_t i = 0; report && i < matches.size() && i < report->size(); ++i) {
                        (*report)[i].namespaceName = matches[i].namespaceName;
                        (*report)[i].name = matches[i].name;
                        (*report)[i].version = matches[i].version_key();
                    }
                    return rc;
                }
                agreed.insert_range(pending_keys_(*first));
                luban::journal::Timed fetchTimed("fetch (before the state lock)");
                std::mutex unpackedMutex;
                std::map<std::string, Unpacked> unpacked;
                const auto extracting = [&](const InstallStatus& status) { said_extracting(status.name, status.message, 0, tasks.size()); };
                const std::function<void(const InstallStatus&)> onExtract = extracting;
                stages::Timed fetching(stages::Stage::Fetch);
                const auto results = download_all(tasks, dlConfig, progress_sink_(), nullptr, cancel,
                                                  [&](std::size_t i, const DownloadResult& got) {
                    if (!detail_::is_archive_(got.localFile)) return;
                    auto options = detail_::extract_options_(onExtract, tasks[i].name);
                    options.strip = tasks[i].strip.value_or(0);
                    auto one = unpacking.unpack(tasks[i].incoming, tasks[i].name, got.localFile, options);
                    if (one.root) said_extracting(tasks[i].name, "extracted", 0, tasks.size());
                    std::lock_guard guard(unpackedMutex);
                    unpacked.emplace(tasks[i].name, std::move(one));
                });
                for (std::size_t i = 0; i < tasks.size() && i < results.size(); ++i) {
                    auto one = unpacked.extract(tasks[i].name);
                    fetched.emplace(tasks[i].name, FetchedArchive{ tasks[i], results[i],
                                                                   one ? std::optional(std::move(one.mapped())) : std::nullopt });
                }
                if (Config::home_context().user_owned())
                    luban::subos::door::give_to_invoker(Config::paths().homeDir);
                if (luban::runtime::stop_requested() || (cancel && cancel->is_cancelled())) {
                    stream.emit(ErrorEvent{.code = ErrorCode::Cancelled, .message = "cancelled; nothing was installed",
                                           .recoverable = true});
                    return 1;
                }
            }
        }
    }

    if (FetchAhead::fetching()) return 0;

    // A project's own index is a file of the project, which whoever works in here writes: its recipes are not run
    // outside, where the store is written (design 2026-12-30 D322).
    if (!Config::paths().systemLayer.empty())
        for (const auto& target : targetVec)
            if (const auto colon = target.find(':'); colon != std::string::npos
                && std::ranges::contains(Config::project_index_repos(), target.substr(0, colon), &IndexRepo::name)) {
                diag::emit({
                    .code    = "xim.project_index_in_view",
                    .summary = std::format("{} is of an index this project names, and it cannot be installed from in here", target),
                    .source  = Config::display_path(Config::project_manifest_path()),
                    .facts   = { { "why", "the store is written outside, and the recipes of a project are not run there" } },
                    .actions = { { "outside, in the project's directory", "xlings install" } },
                    .nothingChanged = true,
                });
                return 1;
            }

    // Everything that writes THIS HOME, and every answer that is acted on, is below this line.
    auto stateLock = Config::begin_change();
    if (!stateLock) {
        log::error("{}", stateLock.error());
        return 1;
    }
    xself::finish_pending();
    // M83: a home with no xlings program can hold no command. It is placed before anything is installed, and an
    // install that cannot have its commands does nothing.
    if (!dryRun && !Nesting_::nested()) {
        if (const auto placed = xself::ensure_home_entry(); !placed) {
            log::error("no command can be made in {}: {}", Config::display_path(Config::paths().homeDir), placed.error());
            log::next("xlings self install", "from a release package, then install again");
            return 1;
        }
    }
    declaredRuntime_ = read_declared_runtime_();
    here_ = read_here_();

    for (auto& target : targetVec) {
        auto pinned = pin_to_subos_if_satisfies_(target);
        auto match = resolve_pinned_(target, pinned);
        // C2 (#366 UX): a target absent from the current catalog may simply be
        // newer than the local index (package/version just published). Refresh
        // the index once and retry before giving up, so `install <fresh-pkg>`
        // — including explicit-namespace targets like `scode:linux-headers` —
        // works without a manual `xlings update`. Debounced by a per-call guard
        // + a process-wide cooldown; ambiguous errors are not "missing".
        if (!match && !refreshedForMissing && Config::paths().systemLayer.empty()
                && !Config::index_snapshots_in_use()
                && !match.error().contains("ambiguous") && !match.error().contains("could not be read")
                && !refreshed_just_now()) {
            refreshedForMissing = true;
            log::pulse("'{}' not in current index; refreshing index...", target);
            // The pointer is read and an index that is current is not fetched again, so this costs a
            // request when nothing was published (design 2026-12-14 D101).
            // It is a question before the answer, and has twenty seconds in all (design 2026-12-31 D338): a
            // name typed wrong on a train is answered from the index that is here, with its date and the hosts
            // that did not answer.
            const route::Until until(route::Clock::now() + kBeforeAnAnswer);
            SyncReport synced;
            const bool usable = sync_all_repos(true, nullptr, nullptr, &synced);
            if (usable) {
                catalog.rebuild(synced.needs_rebuild());
                match = catalog.resolve_target(pinned, platform);
                if (!match && pinned != target) {
                    match = catalog.resolve_target(target, platform);
                }
            }
            // Hosts that did not answer are part of the answer where the name was not found (not_found_event).
            if (match || mirror::adaptive::silent_hosts().empty())
                for (const auto& line : synced.trouble()) log::warn("[index] {}", line);   // warn-ok: the index that is here answers
        }
        if (!match) {
            // The package is there and nothing in it meets the constraint: the newest versions, and the way on.
            if (constraint_unsatisfied_(catalog, target)) return 1;
            // A recipe there and not readable: why, and where to look -- never
            // a guess among other names (design 2026-10-20 WuXian §13.2, H26).
            if (match.error().contains("could not be read")) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = match.error(),
                    .recoverable = true,
                    .hint = "xlings self doctor",
                });
                return 1;
            }
            // Ambiguous matches: show error directly, don't fall through to fuzzy
            if (match.error().contains("ambiguous")) {
                // #374: structured error on the wire (was a swallowed log::error)
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = match.error(),
                    .recoverable = true,
                    .hint = "xlings info <namespace:name> says what each one is",
                });
                return 1;
            }
            // Explicit namespace (e.g. scode:linux-headers) -- don't fuzzy-match
            // across other namespaces, which can cause infinite recursion
            if (target.find(':') != std::string::npos) {
                // #374: structured error on the wire (was a swallowed log::error)
                stream.emit(not_found_event(catalog, target, platform, match.error()));
                return 1;
            }
            // Try fuzzy search for suggestions
            auto fuzzy = catalog.search(target, platform);
            if (fuzzy.empty()) {
                // #374: structured error on the wire (was a swallowed log::error)
                stream.emit(not_found_event(catalog, target, platform, match.error()));
                return 1;
            }
            // Nearest first, stably (WuXian §13.2): the name itself, then
            // names it begins, then names holding it, then the rest; ten at
            // most, the others counted.
            sort_by_closeness(fuzzy, target);
            std::size_t more = 0;
            if (fuzzy.size() > 10) {
                more = fuzzy.size() - 10;
                fuzzy.resize(10);
            }

            if (fuzzy.size() == 1) {
                // Single fuzzy match -- use it directly
                match = fuzzy.front();
            } else {
                // A name that matches several packages. Ask when somebody is
                // there; when nobody is, REFUSE -- installing the wrong
                // package is worse than installing nothing, and the previous
                // code silently did neither:
                //
                //   $ xlings install gc          # matches gcc, musl-gcc, ...
                //   cancelled
                //   $ echo $?
                //   0
                //
                // It tested `chosen.empty()` for "cancelled" and let the
                // cannot-ask sentinel -- which is not empty -- fall into the
                // lookup below, where nothing could match it. Nobody was
                // asked, nobody cancelled, nothing was installed, and the
                // exit code said success. See EventStream::Outcome.
                std::vector<std::string> options;
                for (auto& f : fuzzy) {
                    options.push_back(f.canonicalName + "@" + f.version);
                }
                PromptEvent req;
                req.id = "select_package";
                req.question = std::string(i18n::tr("Multiple matches found. Select a package:"));
                req.options = options;
                req.kind = PromptEvent::Kind::Select;

                std::optional<std::string> picked;
                int earlyRc = -1;
                std::visit(EventStream::on{
                    [&](EventStream::Chosen&& c) { picked = std::move(c.value); },
                    [&](EventStream::Cancelled&&) {
                        log::println("cancelled");
                        earlyRc = 0;
                    },
                    [&](EventStream::NobodyToAsk&&) {
                        // Only a full coordinate: "take the first" (-y)
                        // installed packages nobody named (H26).
                        std::vector<diag::Action> actions{
                            { "name one", std::format("xlings install {}", options.front()) }};
                        if (more > 0)
                            actions.push_back({ "the rest", std::format("xlings search {}", target) });
                        diag::emit({
                            .code    = "xim.ambiguous_target",
                            .summary = std::format(
                                "'{}' matches more than one package", target),
                            .facts   = { diag::listed("candidates", options, options.size()) },
                            .actions = std::move(actions),
                            .nothingChanged = true,
                        });
                        earlyRc = 2;
                    },
                }, stream.prompt(std::move(req)));
                if (earlyRc >= 0) return earlyRc;

                for (auto& f : fuzzy) {
                    if ((f.canonicalName + "@" + f.version) == *picked) {
                        match = f;
                        break;
                    }
                }
                if (!match) {
                    // An answer that names none of the options. Not a cancel:
                    // somebody said something and it did not fit.
                    diag::emit({
                        .code    = "xim.ambiguous_target",
                        .summary = std::format(
                            "'{}' is not one of the offered packages", *picked),
                        .facts   = { diag::listed("candidates", options, options.size()) },
                        .actions = { { "name one",
                            std::format("xlings install {}", options.front()) } },
                        .nothingChanged = true,
                    });
                    return 2;
                }
            }
        }
        // Update target to the canonical "<ns:name>@<version>" form so that
        // the downstream dependency resolver (which calls resolve_target
        // again on each item in targetVec) lands on this exact version.
        // Without this, pin_to_subos_if_satisfies_ above is silently undone
        // when the resolver picks the catalog's highest-declared version for
        // bare-name targets.
        target = match->target();
        // One match per request, in request order, so the count so far is
        // this request's index.
        if (report && requestedMatches.size() < report->size()) {
            auto& entry = (*report)[requestedMatches.size()];
            entry.namespaceName = match->namespaceName;
            entry.name = match->name;
            entry.version = match->version_key();
        }
        requestedMatches.push_back(*match);
    }

    // Inside a Luban system a user's home is a view of the system's store
    // (design 2026-10-20 §4.3, §4.13 V2): what the system provides is not
    // installed again -- a bare name the system has is the system's, said;
    // a version the store lacks is added to it once, as the administrator,
    // through the one door; then the install borrows from the store, and
    // nothing runs in the view.
    if (const auto& paths = Config::paths(); !paths.systemLayer.empty() && !requestedMatches.empty() && !dryRun) {
        std::error_code ec;
        if (!std::filesystem::equivalent(paths.systemLayer, paths.homeDir, ec)) {
            auto physical = home::domain_producer_source::persisted_home(paths.systemLayer);
            auto system = physical ? home::layers::read_source_snapshot(*physical, Config::system_scope())
                                   : std::expected<home::layers::Snapshot, std::string>(std::unexpected(physical.error()));
            if (!system) {
                stream.emit(ErrorEvent{.code = ErrorCode::NotFound,
                                       .message = "the system's store could not be read: " + system.error(),
                                       .recoverable = true,
                                       .hint = "sudo xlings self doctor"});
                return 1;
            }
            std::vector<std::size_t> provided;
            std::vector<std::string> missing;
            for (std::size_t i = 0; i < requestedMatches.size(); ++i) {
                auto& m = requestedMatches[i];
                const std::size_t asked_at = i;
                const bool versioned = asked_at < targets.size() && targets[asked_at].find('@') != std::string::npos;
                // Its command there may be another package's: then this one is not provided (D244).
                const auto is_this = [&](const xvm::InstallCoordinate& of) {
                    return xvm::normalized_package(of.ns + ":" + of.package) == xvm::normalized_package(m.canonicalName);
                };
                if (const auto it = system->workspace.active.find(m.name); it != system->workspace.active.end()
                    && is_this(xvm::package_of(system->versions, m.name, it->second))
                    && (!versioned || xvm::version_key_matches(m.version_key(), it->second))) {
                    // The system's own: a bare name takes the version it has.
                    if (!versioned) {
                        const auto v = xvm::package_of(system->versions, m.name, it->second).version;
                        m.version = std::string(platforms::bare(v));
                        m.platform = platforms::named(platforms::split(v).platform);
                        targetVec[i] = m.target();
                    }
                    provided.push_back(i);
                    continue;
                }
                // In the store is the system's registering it, not a payload
                // being there: systems that share a store (one home's) each
                // take a payload in for themselves, and a view borrows only
                // what its system registers.
                const auto payload = system->sourceHome / "data" / "xpkgs" / package_store_name(m.namespaceName, m.name) / m.version_key();
                // Its programs in the system's workspace, or -- a package with
                // none (a library, data) -- its configuration recorded there.
                const auto installed = system->workspace.installed.find(m.name);
                const bool registered = (installed != system->workspace.installed.end()
                    && std::ranges::any_of(installed->second, [&](const std::string& v) {
                           return xvm::version_key_matches(m.version_key(), v) && is_this(xvm::package_of(system->versions, m.name, v));
                       }))
                    || system->workspace.configured.contains(m.canonicalName + "@" + m.version_key());
                if (!(registered && std::filesystem::is_directory(payload, ec) && payload_has_content(payload)
                      && !stamped_incomplete(payload)))
                    missing.push_back(m.canonicalName + "@" + m.version_key());
            }
            // A project takes even what the system provides: the version it declares is its own once it is set up there.
            if (provided.size() == requestedMatches.size() && !Config::changes_a_project()) {
                for (const auto i : provided)
                    log::result("{} {} is provided by the system; another version: `xlings install {}@<version>`",
                                requestedMatches[i].name, requestedMatches[i].version, requestedMatches[i].name);
                return 0;
            }
            // Where the store is this computer's, read-only here, its broker adds to it, as the policy's `fetch` says
            // (design 2026-12-30 D322).
            const auto here = luban::subos::situation::measure(paths.systemLayer);
            if (!missing.empty() && here.who == luban::subos::situation::Who::Admin && here.store == luban::subos::situation::Store::Shared) {
                std::vector<std::string> asked{"__store-add"};
                asked.append_range(missing);
                if (const int rc = luban::subos::broker::forward(asked); rc != 0) return rc;
                missing.clear();
            }
            if (!missing.empty()) {
                std::string list;
                for (const auto& m : missing) list += (list.empty() ? "" : " ") + m;
                const auto command = "sudo xlings install " + list;
                luban::subos::HomeView view{paths.homeDir};
                // An agent is never elevated (it is told the command); nobody
                // at a terminal is, unless sudo needs no question.
                const char* agentMode = xlings::utils::env_cstr("XLINGS_AGENT_MODE");
                const bool agent = agentMode && std::string_view(agentMode) == "1";
                if (agent || (!luban::subos::door::can_ask() && !luban::subos::door::rights_without_question())) {
                    stream.emit(ErrorEvent{.code = ErrorCode::NeedsRoot,
                                           .message = list + " goes into the system's store, which needs the administrator",
                                           .recoverable = true,
                                           .hint = "run: " + command + "; then this again"});
                    return 1;
                }
                // One line saying what, one question (G16).
                if (!yes) {
                    log::println("{} goes into the system's store (needs the administrator)", list);
                    int rc = 0;
                    if (!confirmed_or_refused_(stream, "confirm_store_add", "continue with sudo?", "y",
                                               "add " + list + " to the system's store", WhenNobodyCanAnswer::Proceed, &rc))
                        return rc;
                }
                std::vector<std::string> argv{luban::platform::get_executable_path().string(), "__store-add"};
                argv.insert(argv.end(), missing.begin(), missing.end());
                const int rc = luban::subos::door::elevate(view, argv, "adding " + list + " to the system's store");
                if (rc != 0) {
                    stream.emit(ErrorEvent{.code = rc == luban::subos::door::kNobodyToAsk ? ErrorCode::NeedsRoot : ErrorCode::Permission,
                                           .message = std::format("adding {} to the system's store did not finish (exit {})", list, rc),
                                           .recoverable = true,
                                           .hint = "run: " + command});
                    return 1;
                }
            }
        }
    }

    // Resolve dependencies
    std::optional<luban::journal::Timed> planTimed(std::in_place, "plan");
    auto planResult = resolve(catalog, targetVec, platform, subos_version_of_, host_architecture(), reconfig);
    if (planResult && left_to_project_(*planResult)) {
        // The packages are the ones found above; their versions are asked of the project's scope.
        for (std::size_t i = 0; i < requestedMatches.size(); ++i) {
            const auto at = targets[i].find('@');
            const auto asked = requestedMatches[i].canonicalName + (at == std::string::npos ? std::string{} : targets[i].substr(at));
            if (const auto match = resolve_pinned_(asked, pin_to_subos_if_satisfies_(asked))) requestedMatches[i] = *match;
            targetVec[i] = requestedMatches[i].target();
            if (report && i < report->size()) (*report)[i].version = requestedMatches[i].version_key();
        }
        planResult = resolve(catalog, targetVec, platform, subos_version_of_, host_architecture(), reconfig);
    }
    planTimed.reset();
    if (!planResult) {
        // #374: structured error on the wire (was a swallowed log::error)
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "dependency resolution failed: " + planResult.error(),
            .recoverable = true,
        });
        return 1;
    }

    auto& plan = *planResult;
    if (plan.has_errors()) {
        // #374: structured errors on the wire (were swallowed log::error)
        for (auto& err : plan.errors) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::InvalidInput,
                .message = err,
                .recoverable = true,
            });
        }
        report_unsupported_(plan.unsupported, stream);
        return 1;
    }

    auto plan_key = [](const PackageMatch& match) {
        return match.canonicalName + "@" + match.version_key();
    };
    const auto plan_node_of = [&](const PackageMatch& match) -> const PlanNode* {
        const auto key = plan_key(match);
        for (const auto& node : plan.nodes) {
            if (detail_::plan_key_(node) == key) return &node;
        }
        return nullptr;
    };

    // The planner's verdict where it has one: it also knows a payload whose
    // packaging revision is stale (#620), which the match -- "a payload
    // directory exists" -- cannot.
    std::unordered_map<std::string, bool> requestedAlreadyInstalled;
    for (auto& match : requestedMatches) {
        const auto* node = plan_node_of(match);
        requestedAlreadyInstalled[plan_key(match)] = node
            ? node->alreadyInstalled
            : match.installed && !match.payloadForeign;
    }

    // ── What this run actually did, per node. One record, many readers. ──
    //
    // "Did this package get installed" used to have six answerers here: the
    // plan-level `expected<>`, two counters, the Failed events, the
    // already-installed table, a post-hoc `xvm::has_version` probe -- and, in
    // the branch that printed "installed, but ...", nothing at all. That last
    // one is why a download failure still told the user the package was
    // installed and handed them a `xlings use` that could not work (#606).
    //
    // So the installer's per-node result is recorded once, here, and every
    // statement this function makes afterwards reads it: the activation
    // notice, the structured error, the summary and the exit code.
    // Re-deriving any of them from state would just be a seventh answerer.
    // The outcomes of design 2026-11-27 C1, as this command records them:
    // Installed is Done, AlreadyPresent is Skipped (already installed),
    // Refused changed nothing, Failed did not finish.
    enum class NodeStatus { Installed, AlreadyPresent, Refused, Failed };
    struct NodeOutcome {
        NodeStatus  status { NodeStatus::Installed };
        std::string message;
        std::string errorCode;   // wire spelling; empty -> E_INTERNAL
        std::string hint;
    };
    std::unordered_map<std::string, NodeOutcome> outcomes;
    // Dependents not installed because a dependency failed, by that dependency.
    std::map<std::string, std::vector<std::string>> cascades;
    for (auto& [key, already] : requestedAlreadyInstalled) {
        if (already) outcomes[key] = { NodeStatus::AlreadyPresent, {}, {}, {} };
    }

    // The requested match succeeded, as far as THIS run is concerned.
    //
    // A key with no entry is a node the installer never reported on -- a
    // dependency that was already present, or a plan that stopped before
    // reaching it. Absence is not failure, and it is not success either: the
    // notice below asks for a positive record, so an unreported node stays
    // silent rather than being narrated either way.
    const auto succeeded = [&](const PackageMatch& match) {
        auto it = outcomes.find(plan_key(match));
        return it != outcomes.end() && it->second.status != NodeStatus::Failed
            && it->second.status != NodeStatus::Refused;
    };
    const auto count_status = [&](NodeStatus want) {
        return std::ranges::count_if(outcomes, [&](const auto& kv) {
            return kv.second.status == want;
        });
    };
    const auto failed_count = [&] { return count_status(NodeStatus::Failed); };
    const auto refused_count = [&] { return count_status(NodeStatus::Refused); };

    // The install_targets entries, read off the same record. A request with no
    // outcome was not satisfied by this run and reports `failed`.
    const auto record_report = [&] {
        if (!report) return;
        for (std::size_t i = 0;
             i < requestedMatches.size() && i < report->size(); ++i) {
            const auto& match = requestedMatches[i];
            auto& entry = (*report)[i];
            if (const auto* node = plan_node_of(match)) {
                entry.revision = node->revision;
                entry.floor = node->floor;
                const auto storeRoot = node->storeRoot.empty()
                    ? Config::paths().dataDir / "xpkgs" : node->storeRoot;
                entry.payloadDir = storeRoot
                    / package_store_name(node->namespaceName, node->name)
                    / node->version_key();
            }
            const auto it = outcomes.find(plan_key(match));
            entry.status = it == outcomes.end() ? "failed"
                : it->second.status == NodeStatus::Installed ? "installed"
                : it->second.status == NodeStatus::AlreadyPresent ? "already_present"
                : it->second.status == NodeStatus::Refused ? "refused"
                : "failed";
        }
    };
    record_report();

    int findings = 0;   // the checks' findings over every node (design 2026-11-27 §4)
    // What each node's hooks said to the user (§9.2), in the order the nodes
    // finished: shown after the summary, at most kNoticeLines per package.
    struct PackageNotices { std::string package; std::vector<HookNoticeLine> lines; std::vector<std::string> logs; };
    std::vector<PackageNotices> notices;
    const auto keep_notices = [&](const InstallStatus& status) {
        if (status.notices.empty()) return;
        notices.push_back({ status.planKey.empty() ? status.name : status.planKey, status.notices, status.hookLogs });
    };
    const auto show_notices = [&] {
        if (notices.empty()) return;
        nlohmann::json event = nlohmann::json::array();
        for (const auto& p : notices) {
            nlohmann::json lines = nlohmann::json::array();
            for (const auto& n : p.lines)
                lines.push_back({{"level", n.level}, {"text", n.text}, {"hook", n.hook}});
            event.push_back({{"package", p.package}, {"notices", std::move(lines)}, {"logs", p.logs}});
        }
        stream.emit(DataEvent{"install_notices", nlohmann::json{{"packages", std::move(event)}}.dump()});   // 1.20
        constexpr std::size_t kNoticeLines = 8;
        log::println("notes from the packages:");
        for (const auto& p : notices) {
            log::detail("{}", p.package);
            for (std::size_t i = 0; i < p.lines.size() && i < kNoticeLines; ++i)
                log::detail("{}: {}", p.lines[i].level, p.lines[i].text);
            if (p.lines.size() > kNoticeLines)
                log::detail("... {} more{}", p.lines.size() - kNoticeLines,
                             p.logs.empty() ? std::string{} : " in " + Config::display_path(p.logs.front()));
        }
    };
    bool aliasesChanged = false;
    auto activate_requested_targets = [&]() {
        auto db = Config::versions();
        const auto order = Config::platforms();
        // Of several packages asked for that have a command of one name, one serves it (D248): the last with --use, as
        // of several versions; else the default index's, or the first. The others are said to be installed beside it.
        std::map<std::string, const PackageMatch*> server;
        for (const auto& match : requestedMatches) {
            if (!succeeded(match)) continue;
            auto& at = server[match.name];
            const bool first = match.namespaceName == Config::DEFAULT_INDEX_REPO_NAME
                && at && at->namespaceName != Config::DEFAULT_INDEX_REPO_NAME;
            if (!at || useAfterInstall || first) at = &match;
        }
        const auto beside = [&](const PackageMatch* match) {
            const auto it = server.find(match->name);
            return it != server.end() && it->second->canonicalName != match->canonicalName;
        };
        std::vector<const PackageMatch*> inOrder;
        for (const auto& match : requestedMatches) inOrder.push_back(&match);
        std::ranges::stable_partition(inOrder, std::not_fn(beside));
        for (const auto* at : inOrder) {
            const auto& match = *at;
            // Nothing to say about a request that did not happen. The error
            // for it has already been emitted from the same record.
            if (!succeeded(match)) continue;
            const bool another = beside(at);
            // The alias it was asked by is what `update` follows (design
            // 2026-11-27 §7.3); a version asked for ends that, and a request
            // with no version leaves the record as it is.
            if (match.query.find('@') != std::string::npos
                && Config::alias_of(match.canonicalName) != match.alias) {
                Config::mark_alias(match.canonicalName, match.alias);
                aliasesChanged = true;
            }

            // What runs, not the effective view: that view already lays the declaration this
            // command writes over the selection, and read as "already this version" it left the
            // shim on the previous one (#776).
            auto active = xvm::get_active_version(Config::selected_workspace(), match.name);
            // A declaration's constraint (`^16`) is served by the highest installed version it admits.
            if (!active.empty() && !xvm::has_version(db, match.name, active)) active = xvm::match_version(db, match.name, active, order);
            const bool servedThen = servedBefore.contains(match.name);
            // Only switch when nothing is active yet for this program OR the
            // user passed --use to force activation. Otherwise preserve the
            // existing active version. Pairs with the symmetric guard in
            // installer.cppm process_xvm_operations_.
            // A version a declaration keeps out is not selected here: the postcondition says so,
            // once, with the declaration's way out (design 2026-12-11 §5.4, §5.6).
            // The key the version is registered under: another index's package keeps its namespace in it
            // (`fixture:2.0.0`), and its flavor (`fixture:2.0.0-x`); the default index's keeps neither but the flavor.
            auto key = xvm::key_of_package(db, match.name, match.canonicalName, match.version_key());
            if (key.empty()) key = xvm::make_ns_version(detail_::version_namespace_(match.namespaceName), match.version_key());
            const auto declared = Config::declared_version(match.name);
            const bool admitted = declared && xvm::declaration_selects(db, match.name, *declared, key, order);
            const bool keptOut = declared && !admitted;
            const bool already = !active.empty() && active == key;
            // The declaration selects this version, by its name or as the newest its constraint admits (`22`): what is
            // declared is what runs (design 2026-12-11 §5.4), so the selection follows it as a first install's does. Left
            // behind, the name declared ran the one version and the package's other programs the other.
            // Of two platforms of the version it declares, the one in use stays in use.
            const bool beside = !active.empty() && platforms::bare(active) == platforms::bare(key)
                && declared && xvm::declaration_selects(db, match.name, *declared, active, order);
            const bool declaredHere = admitted && !beside
                && (!xvm::names_a_version(*declared) || platforms::bare(xvm::strip_namespace(*declared)) == match.version);
            if (selection_kept()) {
                // Asked to select nothing (keepSelection): the payload is used by its path.
            } else if ((active.empty() || !servedThen || useAfterInstall || declaredHere) && !already && !keptOut && !another
                && xvm::has_version(db, match.name, key)) {
                auto useRet = xvm::cmd_use(match.name, key, stream);
                if (useRet != 0) {
                    // Installed, not activated (design 2026-11-27 §6.2): said
                    // as that outcome; asked for with --use, it fails the
                    // command.
                    stream.emit(ErrorEvent{
                        .code = ErrorCode::Unsupported,
                        .message = std::format("{}@{} is installed, not activated in this subos (see above)",
                                               match.canonicalName, match.version_key()),
                        .recoverable = true,
                    });
                }
            } else if (!active.empty() && !already && xvm::has_version(db, match.name, key)) {
                // Declining to switch is a decision, and it used to be a
                // silent one: `install llvm@20.1.7` printed nothing but
                // success while `clang++` stayed on 22.1.8, so the version
                // the user asked for was installed and unreachable.
                const auto& registered = db.at(match.name).versions;
                log::println("{}@{} installed, but '{}' still resolves to {}", match.canonicalName, match.version_key(), match.name,
                             xvm::shown_version(registered, active));
                log::next(std::format("xlings use {} {}", match.name, xvm::shown_version(registered, key)), "to switch");
            }
            log::debug("version: {}", match.version);
            if (requestedAlreadyInstalled[plan_key(match)]) {
                log::debug("{}@{} already installed", match.canonicalName, match.version);
            } else {
                log::debug("{}@{} installed", match.canonicalName, match.version);
            }
        }
        if (aliasesChanged) Config::save_workspace();
    };

    auto pending = plan.pending_count();
    auto allAlreadyInstalled = (pending == 0);
    // Where it is, when that tells the person something (design 2026-12-15 D119).
    const std::string scope_said = install_context().scope.empty() ? std::string() : " " + install_context().scope;
    if (allAlreadyInstalled) {
        // With `--use` (and from `update`) the payload being present is the
        // first half of what happens: activation follows. "is already
        // installed" followed by "upgraded" read as a contradiction although
        // both were true, so the store is named for what it is.
        for (auto& m : requestedMatches) {
            if (useAfterInstall)
                log::changed(std::format("{}@{} is in the store{}", m.canonicalName, m.version_key(), scope_said),
                             std::format("{}@{} installed{}", m.canonicalName, m.version_key(), scope_said), "nothing to download");
            else if (selection_kept())
                log::result("{}@{} is in the store", m.canonicalName, m.version_key());
            else {
                log::result("{}@{} is already installed{}", m.canonicalName, m.version_key(), scope_said);
                // Asked for by name alone, what is here answers; that a newer one exists is not left for the person to find out.
                if (install_context().by_name.contains(m.name))
                    if (const auto newest = catalog.resolve_target(m.canonicalName, m.platform); newest && !newest->version.empty()
                        && version_order::compare(m.version, newest->version) < 0)
                        log::next(std::format("xlings update {}", m.name), std::format("{} is available", newest->version));
            }
        }
    }

    // Shown and agreed to before the fetch, unless this plan asks for more than that one did.
    const bool shown = !agreed.empty() && std::ranges::includes(agreed, pending_keys_(plan));
    if (!allAlreadyInstalled && !shown) show_plan_(plan);

    // dry-run stops here — clients (plan_install) only want the plan.
    if (dryRun) {
        return 0;
    }

    // Whether a node will do anything in this run. A present, current payload
    // whose config already ran in this scope at its revision has nothing left
    // (#632) -- the planner's `configuredHere`, from the same function the
    // installer asks. A build-only dep never configures, so a present one is
    // done; a Config-type package has no stamp to prove it and always runs.
    const auto node_has_work = [reconfig](const PlanNode& node) {
        if (!node.alreadyInstalled) return true;
        if (node.kind == DepKind::Build) return false;
        return reconfig || node.pkgType == 3 || !node.configuredHere || node.migrateRecord;
    };

    // Nothing to do at all. Before #632 this still ran config() for every
    // node of the closure -- ~85 s of silence for an app already installed.
    // What remains is what `install` promises about the REQUESTED packages:
    // their report, their activation, and the routing table every global
    // install rebuilds (AGENTS.md: a damaged table is repaired by any install).
    if (allAlreadyInstalled && std::ranges::none_of(plan.nodes, node_has_work)) {
        // Said to the person who typed `install`, and only to them: not from
        // inside another install (a hook's pkgmanager.install, which passes no
        // report), and not when the point of the command is activation
        // (`--use`, `update`, `self update`), where "configure again" answers
        // a question nobody asked.
        if (report != nullptr && !useAfterInstall) {
            std::string coords;
            for (const auto& m : requestedMatches) {
                // Named with its platform where the version alone is another platform's release.
                auto coordinate = m.canonicalName + (m.version.empty() ? "" : "@" + m.version);
                const auto reached = catalog.resolve_target(coordinate, platform);
                if (!reached || platforms::named(reached->platform) != platforms::named(m.platform)) coordinate = m.target();
                coords += " " + coordinate;
            }
            // std::string, not the `const char*` a ternary of literals makes:
            // libc++ under `import std` deduces a wide format string for that
            // argument and the build fails (macOS / Windows).
            const std::string scopeFlag = forceGlobal ? " -g" : "";
            log::next(std::format("xlings install{}{} --reconfig", coords, scopeFlag), "run its configuration again");
        }
        record_report();
        activate_requested_targets();
        if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty()) return 1;
        // Whether what was asked is in effect is the postcondition's answer (cmd_install).
        return 0;
    }

    // One line per node that does something, numbered against the nodes that
    // will: a long closure used to install and configure in silence, which
    // reads as a hang. A frontend other than this one gets the same fact as a
    // `configure` progress event.
    const std::size_t nodesWithWork = static_cast<std::size_t>(
        std::ranges::count_if(plan.nodes, node_has_work));
    // Atomic: a hook's heartbeat reads it from its own thread.
    std::atomic<std::size_t> nodesDone = 0;
    // Confirm via EventStream prompt
    if (!allAlreadyInstalled && !yes && !shown) {
        if (int rc = 0; !proceeds_(rc)) return rc;
    }

    // Execute install
    Installer installer(catalog);
    DownloadProgressSink dlSink = progress_sink_();

    luban::journal::Timed executeTimed("install (download, hooks, registration)");
    // Steps its recipes declared only an administrator may take: settled
    // once, after the install, never by a recipe's own sudo (part 3 §8.2).
    std::vector<admin_steps::Step> adminSteps;
    // The scope's whole table of commands, and a root's generation, are one each for the command.
    xself::RoutesTogether together;
    const auto on_status = [&, cancel](const InstallStatus& status) {
        switch (status.phase) {
            case InstallPhase::Downloading:
                break;  // TUI progress bar handles this
            case InstallPhase::Extracting: {
                if (status.message.empty()) {  // the phase's start
                    extraction_begins(status.planKey.empty() ? status.name : status.planKey);
                    break;
                }
                const auto done = nodesDone.load();
                said_extracting(status.planKey.empty() ? status.name : status.planKey, status.message, done,
                                std::max(nodesWithWork, done));
                break;
            }
            case InstallPhase::Installing: {
                if (status.message.empty()) {
                    log::debug("[{}] installing...", status.name);
                    break;
                }
                // A hook still running (the installer's heartbeat: after
                // 10 s, then every 30 s). Its commands' own output is in
                // the hook's log, not on this terminal.
                const auto& what = status.planKey.empty()
                    ? status.name : status.planKey;
                const auto done = nodesDone.load();
                const auto total = std::max<std::size_t>(
                    std::max(nodesWithWork, done), 1);
                stream.emit(ProgressEvent{
                    .phase = "hook",
                    .percent = static_cast<float>(done)
                             / static_cast<float>(total),
                    .message = std::format("{} {}", what, status.message),
                });
                log::pulse("{} {}", what, status.message);
                break;
            }
            case InstallPhase::Registering: {
                const auto done = nodesDone.load();
                const auto& what = status.planKey.empty() ? status.name : status.planKey;
                stream.emit(ProgressEvent{ .phase = "register",
                    .percent = static_cast<float>(done) / static_cast<float>(std::max<std::size_t>(std::max(nodesWithWork, done), 1)),
                    .message = std::format("{} {}", what, status.message) });
                log::pulse("{} {}", what, status.message);
                break;
            }
            case InstallPhase::Configuring:
                log::debug("[{}] configuring...", status.name);
                break;
            case InstallPhase::Done:
                log::debug("[{}] done", status.name);
                if (!status.payloadReused || status.configured) {
                    const std::size_t doneNow = ++nodesDone;
                    const auto total = std::max(nodesWithWork, doneNow);
                    const auto& what = status.planKey.empty()
                        ? status.name : status.planKey;
                    const std::string verb =
                        status.payloadReused ? "configured" : "installed";
                    stream.emit(ProgressEvent{
                        .phase = "configure",
                        .percent = static_cast<float>(doneNow)
                                 / static_cast<float>(total),
                        .message = std::format("{} {}", verb, what),
                    });
                    if (!gNodeLinesQuiet)
                        log::step(doneNow, total, verb, what);
                }
                // A node whose payload was present and current also ends
                // in Done (its config hook runs again); it is recorded as
                // present, not as installed by this run.
                if (!status.planKey.empty()) {
                    outcomes[status.planKey] = {
                        status.payloadReused ? NodeStatus::AlreadyPresent
                                             : NodeStatus::Installed,
                        {}, {}, {} };
                }
                findings += status.findings;
                keep_notices(status);
                break;
            case InstallPhase::Failed:
                // #374: structured per-package failure on the wire so
                // interface consumers see WHICH package failed (was a
                // swallowed log::error).
                //
                // #376: the CODE is whatever the failure site knew, not a
                // blanket E_INTERNAL. An extraction failure carries
                // E_INVALID_INPUT or E_DISK_FULL plus a hint, so a client
                // can tell "retry" from "free some space".
                // A dependent of a failed package is one line at the
                // end, not one error each: the cause was said once.
                if (constexpr std::string_view because = "not installed: its dependency ";
                    status.message.starts_with(because)) {
                    auto cause = status.message.substr(because.size());
                    if (auto sp = cause.rfind(" failed"); sp != std::string::npos) cause.resize(sp);
                    cascades[cause].push_back(status.planKey.empty() ? status.name : status.planKey);
                    stream.emit(DataEvent{"install_skipped", nlohmann::json{
                        {"name", status.planKey.empty() ? status.name : status.planKey},
                        {"because", cause}}.dump()});
                } else {
                    stream.emit(ErrorEvent{
                        .code = error_code_from_wire(status.errorCode),
                        .message = "[" + status.name + "] failed: " + status.message,
                        .recoverable = true,
                        .hint = status.hint,
                        .summary = std::format("{} not installed: {}", status.name, status.message),
                    });
                }
                // The record, not a counter: the exit code, the summary and
                // the activation notice all read this one entry.
                if (!status.planKey.empty()) {
                    outcomes[status.planKey] = { NodeStatus::Failed,
                                                 status.message,
                                                 status.errorCode,
                                                 status.hint };
                }
                keep_notices(status);
                break;
            case InstallPhase::Refused:
                // Nothing was changed for it (C1): said as a refusal, with
                // what would let it through.
                stream.emit(ErrorEvent{
                    .code = error_code_from_wire(status.errorCode),
                    .message = "[" + status.name + "] refused: " + status.message,
                    .recoverable = true,
                    .hint = status.hint,
                    .summary = std::format("{} refused: {}", status.name, status.message),
                });
                if (!status.planKey.empty()) {
                    outcomes[status.planKey] = { NodeStatus::Refused,
                                                 status.message,
                                                 status.errorCode,
                                                 status.hint };
                }
                break;
            default:
                break;
        }
    };
    // The routes and the root's generation; what the root refuses is not installed, and what needs it is not either.
    const auto together_ended = [&] {
        const auto needs = [&](const std::string& name, const std::string& on) { return detail_::relies_on_(plan, name, on); };
        bool whole = true;
        for (auto& refused : together.finish(needs)) {
            if (!detail_::planned_(plan, refused.name)) { whole = false; continue; }   // the scope itself, said already
            InstallStatus status{ .name = refused.name, .phase = InstallPhase::Failed };
            status.planKey = refused.name;
            status.message = refused.because.empty() ? refused.why
                                                     : std::format("not installed: its dependency {} failed", refused.because);
            on_status(status);
        }
        record_report();
        return whole;
    };
    Fetched ofPlan;   // what else was fetched is another install's
    for (const auto& key : pending_keys_(plan))
        if (auto one = fetched.extract(key)) ofPlan.insert(std::move(one));
    auto result = installer.execute(plan, dlConfig, on_status,
        // Process deferred pkgmanager.install()/remove() requests synchronously
        // between install and config hooks so config can access sub-dependencies
        [forceGlobal, useAfterInstall, reconfig, &stream, &adminSteps](const std::vector<mcpplibs::xpkg::InstallRequest>& reqs) {
            for (auto& req : reqs) {
                if (req.op == "admin") {
                    if (auto step = admin_steps::parse(req.target)) adminSteps.push_back(std::move(*step));
                    // warn-ok: a recipe's malformed declaration (a spec 3 recipe is refused at the call); nothing to run
                    else log::warn("a recipe declared an administrator step without a command: ignored");
                } else if (req.op == "install") {
                    log::debug("installing sub-dependency: {}", req.target);
                    std::vector<std::string> subTargets = { req.target };
                    // Nested: no install_targets report of its own (see
                    // cmd_install).
                    install_(subTargets, /*yes=*/true, /*noDeps=*/false, stream,
                             forceGlobal, /*cancel=*/nullptr, /*dryRun=*/false,
                             useAfterInstall, reconfig, /*report=*/nullptr);
                } else if (req.op == "remove") {
                    log::debug("removing sub-dependency: {}", req.target);
                    // force: an xpkg hook asking for a removal has already
                    // reasoned about what it is replacing. Letting the
                    // reverse-dep guard veto it would break recipes that
                    // legitimately swap one provider for another mid-install.
                    cmd_remove(req.target, /*yes=*/true, stream, /*force=*/true);
                }
            }
        },
        dlSink, cancel, useAfterInstall, reconfig, std::move(ofPlan));
    if (!adminSteps.empty()) (void)admin_steps::settle(Config::paths().homeDir, std::move(adminSteps), yes, stream);
    for (const auto& [cause, names] : cascades) {
        std::string list;
        for (std::size_t i = 0; i < names.size() && i < 6; ++i) list += (i ? ", " : "") + names[i];
        if (names.size() > 6) list += std::format(", and {} more", names.size() - 6);
        stream.emit(ErrorEvent{
            .code = ErrorCode::Internal,
            .message = std::format("{} package(s) not installed because {} failed (see above): {}",
                                   names.size(), cause, list),
            .recoverable = true,
        });
    }

    if (!result) {
        // #374: structured error on the wire (was a swallowed log::error)
        const bool cancelled = result.error() == "cancelled";
        (void)together_ended();   // what was installed so far is kept, and presented
        stream.emit(ErrorEvent{
            .code = cancelled ? ErrorCode::Cancelled : ErrorCode::Internal,
            .message = cancelled ? std::string("cancelled; the packages installed so far are kept") : "install failed: " + result.error(),
            .recoverable = cancelled,
        });
        show_notices();
        return 1;
    }

    activate_requested_targets();
    if (!together_ended()) return 1;
    if (!allAlreadyInstalled) {
        nlohmann::json summaryPayload;
        // `Installed` only -- deliberately NOT `outcomes.size() - failed`.
        //
        // The record also holds the requested matches that were ALREADY
        // present, and counting those as installed would quietly change a wire
        // value mcpp renders: `xlings install A B` with A present would report
        // two installs where the previous counter reported one. "N package(s)
        // installed" has to keep meaning what it said.
        summaryPayload["success"] =
            static_cast<int>(count_status(NodeStatus::Installed));
        summaryPayload["failed"] = static_cast<int>(failed_count());
        summaryPayload["refused"] = static_cast<int>(refused_count());   // 1.20
        summaryPayload["findings"] = findings;                           // 1.20
        if (!install_context().scope.empty()) summaryPayload["scope_phrase"] = install_context().scope;
        if (install_context().declaration_follows) summaryPayload["declaration_follows"] = true;
        if (Nesting_::nested()) summaryPayload["nested"] = true;
        else {
            const auto spent = stages::take();
            summaryPayload["timing"] = { {"fetch_ms", spent.fetch.count()}, {"unpack_ms", spent.unpack.count()},
                                         {"hooks_ms", spent.hooks.count()}, {"register_ms", spent.registration.count()} };   // 1.26
        }
        stream.emit(DataEvent{"install_summary", summaryPayload.dump()});
        // One line, after the summary: the details are -v and the log.
        if (findings > 0)
            log::detail("{} finding(s) about the installed payloads: `-v`, or {}", findings,
                         Config::display_path(Config::paths().homeDir / "logs" / "findings.ndjson"));
    }
    // What the packages said, after the summary (design 2026-11-27 §9.2).
    show_notices();
    if (!allAlreadyInstalled) {
        // If this install ran via `sudo`, the downloaded payloads, version DB
        // and shims were written root-owned into the user's home. Hand the
        // home back to the invoking user so a later non-sudo `xlings install`
        // isn't locked out by EACCES. No-op for pure root / non-root installs
        // (lchown is metadata-only, so even large payload trees are cheap).
        if (Config::home_context().user_owned())
            luban::subos::door::give_to_invoker(Config::paths().homeDir);
    }
    // Per-package failures (download / extract / hook) are surfaced via
    // InstallPhase::Failed callbacks and recorded in `outcomes`;
    // installer.execute itself only returns unexpected on cancel or
    // plan-level errors. Without consulting the record here, `xlings
    // install` and `interface install_packages` would report exitCode=0
    // even when individual packages failed to install — see
    // .agents/docs/2026-05-22-cmd-install-silent-failure-analysis.md
    //
    // A refused node is a failed command too (C1): a script that installs a
    // recipe this client cannot run learns it from the exit code.
    // Whether what was asked is in effect is the postcondition's answer (cmd_install).
    return failed_count() > 0 || refused_count() > 0 ? 1 : 0;
}

}  // namespace xlings::xim
