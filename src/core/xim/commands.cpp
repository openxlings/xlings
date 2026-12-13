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
import xlings.core.xim.installer;
import xlings.core.xself.init;
import xlings.core.xim.overlay;
// A leaf module -- it imports only std and the json wrapper -- so reading the
// subos's own declaration here closes no cycle. The alternative was a second
// manifest reader living in xim, and this repo has paid for "the same decision
// derived in two places" often enough to not add another.
import luban.subos.manifest;
import luban.subos.door;
import luban.subos.home_view;
import xlings.core.log;
import xlings.core.update_notice;
import xlings.core.diag;
import xlings.core.xvm.errors;
import xlings.core.config;
import xlings.core.view.scope;
import xlings.core.home;
import xlings.core.home.layers;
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

// A confirmation, and what to do when nobody can answer it.
//
// THE BUG, PRECISELY
//
// `--agent` used to answer every prompt with its `defaultValue`. The two
// confirmations default in OPPOSITE directions, so one fallback meant two
// different things:
//
//   confirm_install  default "y"  -> proceeds. Observable, and the documented
//                                    behaviour (E2E-48 asserts `install <pkg>`
//                                    completes with stdin closed).
//   confirm_remove   default "n"  -> prints "cancelled", exits 0, and the
//                                    package is still installed. A caller
//                                    reading the exit code is told the
//                                    removal succeeded.
//
// So the defect is not "guessing" in general -- it is guessing NO and calling
// it success. An affirmative default performs the action and says so; a
// negative one performs nothing and must not claim otherwise.
//
// Hence the policy is the caller's to state, because only the caller knows
// which of the two its default is.
enum class WhenNobodyCanAnswer {
    Proceed,   // the default is affirmative: do it, as this has always done
    Refuse,    // the default declines: stopping silently would read as success
};

// Returns true to proceed. On refusal it has already emitted the diagnostic;
// `*rc` carries the exit code the command should return. `again` is the command
// that answers it (the one asked, with `-y`): what a refusal offers.
bool confirmed_or_refused_(EventStream& stream, std::string id,
                           std::string question, std::string defaultValue,
                           std::string_view what,
                           WhenNobodyCanAnswer policy, int* rc,
                           std::string_view again = {}) {
    PromptEvent req;
    req.id = std::move(id);
    req.question = std::move(question);
    req.options = {"y", "n"};
    req.defaultValue = defaultValue;
    req.kind = PromptEvent::Kind::Confirm;
    // Every outcome is spelled out. Adding a fourth would not compile here
    // until it was, which is the whole point of the variant.
    return std::visit(EventStream::on{
        [&](EventStream::Chosen&& c) {
            if (c.value == "y") return true;
            log::println("cancelled");
            *rc = 0;
            return false;
        },
        [&](EventStream::Cancelled&&) {
            log::println("cancelled");
            *rc = 0;
            return false;
        },
        [&](EventStream::NobodyToAsk&&) {
            if (policy == WhenNobodyCanAnswer::Proceed) return true;
            diag::emit({
                .code    = "cli.needs_confirmation",
                .summary = "this needs confirmation, and there is nobody to ask",
                .facts   = { { "what it would do", std::string(what) } },
                .actions = { { "to proceed", std::string(again) } },
                .nothingChanged = true,
            });
            *rc = 2;
            return false;
        },
    }, stream.prompt(std::move(req)));
}

std::optional<std::string> index_repo_of(std::string_view package, CatalogAccess access) {
    auto& catalog = get_catalog(access);
    if (!catalog.is_loaded()) return std::nullopt;
    auto match = catalog.resolve_target(std::string(package), detect_platform());
    if (!match) return std::nullopt;
    return match->repoName;
}

std::optional<std::string> index_version_of(std::string_view package,
                                            CatalogAccess access, std::string* passedOver) {
    auto& catalog = get_catalog(access);
    if (!catalog.is_loaded()) return std::nullopt;
    auto match = catalog.resolve_target(std::string(package), detect_platform());
    if (!match || match->version.empty()) return std::nullopt;
    if (passedOver) *passedOver = match->passedOver;
    return match->version;
}

std::optional<std::string> index_runtime_abi_of(std::string_view package,
                                                CatalogAccess access) {
    auto& catalog = get_catalog(access);
    if (!catalog.is_loaded()) return std::nullopt;
    const auto platform = detect_platform();
    auto match = catalog.resolve_target(std::string(package), platform);
    if (!match) return std::nullopt;
    // A second round trip, and cheap: the catalog is a process-wide singleton
    // that the version query above already built.
    auto pkg = catalog.load_package(*match);
    if (!pkg) return std::nullopt;
    auto it = pkg->xpm.exports.find(platform);
    if (it == pkg->xpm.exports.end()) return std::nullopt;
    if (it->second.runtime.abi.empty()) return std::nullopt;
    return it->second.runtime.abi;
}

PackageCatalog& get_catalog(CatalogAccess access) {
    static PackageCatalog mgr;
    static bool initialized = false;
    static bool installReadyChecked = false;
    // No rebuild yet on this call. A default-constructed expected<void,...> is
    // a SUCCESS value, so leaving it as "the result" would make "never probed"
    // and "probed and fine" the same thing -- and the self-heal below only ever
    // fires on a failure it can see.
    std::optional<std::expected<void, std::string>> result;
    if (!initialized) {
        if (access != CatalogAccess::CallerBuilds) result = mgr.rebuild();
        initialized = true;
    }

    if (access == CatalogAccess::InstallReady && !installReadyChecked) {
        // A LocalOnly caller may have initialized the singleton before an
        // install reaches it. Rebuild once here so this access request has a
        // current error to report before attempting the repair sync.
        if (!result && !mgr.is_loaded()) result = mgr.rebuild();

        // #366: on a fresh machine the main index rebuilds fine, but the
        // default sub-indexes were never synced — their pkgs/ dirs don't
        // exist, so repo_specs_() skips them and rebuild() still SUCCEEDS.
        // The old code only synced in the failure branch, so scode/awesome/d2x
        // stayed absent and `install scode:...` failed with "not found" until
        // the user ran `xlings update`. Force a one-time sync when the
        // sub-index marker JSON is missing (cheap: skipped on every later run).
        // A user's view in a system reads the system's index and never
        // fetches one (design 2026-10-20 §4.13 V1): root keeps it.
        const bool view = !Config::paths().systemLayer.empty();
        bool subIndexesNeverSynced = !view && !sub_indexes_initialized();
        const bool buildFailed = result.has_value() && !result->has_value();
        // Here and unreadable is a local failure: said once, with its
        // reason; fetching again cannot help (§4.9, G13).
        const bool local = buildFailed && (view || PackageCatalog::index_trees_present());
        if (local) {
            log::error("the package index is here but could not be read: {}", result->error());
            log::info("{}", view ? "it is the system's: `sudo xlings self doctor` checks it"
                                 : "`xlings self doctor` checks it; `xlings update` fetches it again");
        } else if (buildFailed || subIndexesNeverSynced) {
            if (buildFailed) {
                // Self-heal: a broken/absent index tree (interrupted fetch on
                // an older xlings, wiped cache) is repairable — resync and
                // rebuild once before surfacing an error the user would have
                // to fix by running `xlings update` themselves.
                // warn-ok: a resync and rebuild follow; their result is the outcome
                log::warn("catalog build failed ({}); resyncing indexes...",
                          result->error());
            } else {
                log::info("initializing package sub-indexes (first run)...");
            }
            if (sync_all_repos(true)) {
                result = mgr.rebuild(true);
            }
            // Without a network the caller says it once, with where to look.
            const char* down = std::getenv("XLINGS_NET_UNREACHABLE");
            if (result.has_value() && !result->has_value() && !(down && *down)) {
                log::error("failed to build catalog: {}", result->error());
                log::info("try running: xlings update");
            }
        }
        installReadyChecked = true;
    }
    return mgr;
}

// THE ONE ANSWER TO "IS THE INDEX HERE" (design 2026-10-16 L §7). Every
// command that reads the index asks here. An install synchronises a catalog
// that is not loaded; a query answers from what is here and never fetches
// (E2E-69: a cold home's list stays local and fast). One that cannot be read
// is a structured error with what to do -- never a bare log line, which
// interface mode suppresses (#374). A Luban system carries its owner's index
// from its creation (domain_producer::prepare), so its first query has one.
PackageCatalog* ensure_catalog(EventStream& stream, CatalogNeed need) {
    auto& catalog = need == CatalogNeed::Synced ? get_catalog(CatalogAccess::InstallReady) : get_catalog();
    if (catalog.is_loaded()) return &catalog;
    std::string why;
    const char* down = std::getenv("XLINGS_NET_UNREACHABLE");
    const bool offline = down && *down;
    // A view's index is the system's: root fetches it (design 2026-10-20 §4.13 V1).
    if (!Config::paths().systemLayer.empty()) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::NotFound,
            .message = std::format("the system's package index is not available ({})",
                                   Config::paths().systemLayer.string()),
            .recoverable = true,
            .hint = "the system's administrator fetches it: sudo xlings update",
        });
        return nullptr;
    }
    if (need == CatalogNeed::Synced && !offline && !PackageCatalog::index_trees_present()) {
        log::info("package index not available, updating...");
        sync_all_repos(true);
        auto rebuilt = catalog.rebuild();
        if (rebuilt && catalog.is_loaded()) return &catalog;
        if (!rebuilt) why = ": " + rebuilt.error();
    }
    // No network, said once, with where to look (design 2026-10-19 §27.4): in
    // a Luban machine its network is the host's to check.
    if (offline) {
        const char* system = std::getenv("XLINGS_ROOT_INSTANCE");
        stream.emit(ErrorEvent{
            .code = ErrorCode::NotFound,
            .message = std::format("the package index could not be fetched: no network ({})", down),
            .recoverable = true,
            .hint = system && *system
                ? std::format("on the host: luban status {} --check (its network and proxy)", system)
                : "check the network or the proxy (HTTPS_PROXY), or another mirror: xlings config --mirror CN",
        });
        return nullptr;
    }
    // Here and unreadable is local: the network is not mentioned (G13).
    if (PackageCatalog::index_trees_present()) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::NotFound,
            .message = "the package index is here but could not be read" + why,
            .recoverable = true,
            .hint = "`xlings self doctor` checks it; `xlings update` fetches it again",
        });
        return nullptr;
    }
    stream.emit(ErrorEvent{
        .code = ErrorCode::NotFound,
        .message = "package index not available" + why,
        .recoverable = true,
        .hint = need == CatalogNeed::Synced
            ? "run `xlings update`, or check index_repos in .xlings.json and the network or proxy"
            : "fetch it: xlings update",
    });
    return nullptr;
}

std::string detect_platform() {
    return std::string(luban::platform::build().os);
}

bool index_refresh_cooldown_elapsed() {
    using namespace std::chrono;
    static steady_clock::time_point last{};
    static bool primed = false;
    auto now = steady_clock::now();
    if (primed && now - last < seconds(60)) return false;
    last = now;
    primed = true;
    return true;
}

int cmd_why(const std::string& target, const std::string& dep,
            EventStream& stream) {
    namespace fs = std::filesystem;
    const auto store = Config::paths().dataDir / "xpkgs";
    std::error_code ec;
    if (!fs::is_directory(store, ec)) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = "no packages are installed",
                               .recoverable = false});
        return 1;
    }

    auto bare = target;
    if (auto at = bare.find('@'); at != std::string::npos) bare.resize(at);
    if (auto colon = bare.find(':'); colon != std::string::npos)
        bare = bare.substr(colon + 1);

    // Every installed version of the named package: a home can hold more
    // than one, and "which one did you mean" is better answered by showing
    // both than by picking.
    std::vector<fs::path> records;
    for (const auto& pkgDir : luban::platform::dir_entries(store)) {
        if (!pkgDir.is_directory()) continue;
        const auto storeName = pkgDir.path().filename().string();
        // `<ns>-x-<name>`; match the name half.
        auto marker = storeName.find("-x-");
        if (marker == std::string::npos) continue;
        if (storeName.substr(marker + 3) != bare) continue;
        for (const auto& verDir : luban::platform::dir_entries(pkgDir.path())) {
            auto rec = verDir.path() / ".xlings-resolution.json";
            if (fs::is_regular_file(rec, ec)) records.push_back(rec);
        }
    }
    if (records.empty()) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = std::format("no resolution record for '{}'", bare),
            .recoverable = false,
            .hint = "records are written at install time; reinstall the "
                    "package to produce one"});
        return 1;
    }

    // The record (interface-ndjson-v1 §7): each installed version's resolution, its dependencies
    // narrowed to `dep`; the lines below are rendered from it.
    nlohmann::json resolutions = nlohmann::json::array();
    for (const auto& recPath : records) {
        auto content = luban::platform::read_file_to_string(recPath.string());
        auto json = nlohmann::json::parse(content, nullptr, false);
        if (!json.is_object()) continue;
        nlohmann::json deps = nlohmann::json::array();
        for (const auto& d : json.value("deps", nlohmann::json::array()))
            if (dep.empty() || d.value("spec", std::string{}).find(dep) != std::string::npos) deps.push_back(d);
        resolutions.push_back({{"package", json.value("package", std::string{})}, {"deps", std::move(deps)}});
    }
    stream.emit(DataEvent{"resolutions", nlohmann::json{{"target", bare}, {"resolutions", resolutions}}.dump()});
    for (const auto& r : resolutions) {
        log::println("{}", r.value("package", std::string{}));
        for (const auto& d : r["deps"]) {
            log::println("  {}", d.value("spec", std::string{}));
            log::println("    resolved  {}   (source: {})", d.value("version", std::string{}),
                         d.value("source", std::string{}));
            log::println("    payload   {}", Config::display_path(d.value("install_dir", std::string{})));
            for (const auto& l : d.value("libdirs", nlohmann::json::array()))
                log::println("    libdir    {}", Config::display_path(l.get<std::string>()));
        }
    }
    return 0;
}

// ── install_targets: what each request of one install resolved to ──────
//
// A client that asks for `libglvnd@1.7` has, without this, no way to learn
// which version that selected or where its payload is, except by running the
// version grammar a second time on its own side -- a second answerer, which
// disagrees with this one the first time either grammar changes. And when
// everything was already installed, nothing at all reached the wire.
//
// So the top-level invocation reports one entry per request, in request
// order, on every path: success, "everything was already installed", and
// every failure, including those before resolution (the entry then carries
// the request and nothing else). Nested installs -- the ones a recipe asks
// for through pkgmanager.install() -- write into the same event stream and
// do not report: their requests are not the caller's. A dry run does not
// report either: it installs nothing, and a status would be a prediction.
//
// Protocol 1.1 (additive). Clients detect it by the event's presence.
struct InstallTargetReport_ {
    std::string request;
    std::string namespaceName;
    std::string name;
    std::string version;
    int revision { 0 };
    int floor { 0 };
    std::string status { "failed" };   // installed | already_present | failed
    std::filesystem::path payloadDir;  // published unless failed
};

nlohmann::json payload_state_(const std::filesystem::path& dir, int recipeRevision, int floor);

std::string install_targets_payload_(std::span<const InstallTargetReport_> targets) {
    nlohmann::json list = nlohmann::json::array();
    for (const auto& t : targets) {
        std::string payloadDir;
        if (t.status != "failed" && !t.payloadDir.empty()) {
            std::error_code ec;
            const auto absolute = std::filesystem::absolute(t.payloadDir, ec);
            payloadDir = (ec ? t.payloadDir : absolute).lexically_normal().string();
        }
        nlohmann::json row{
            {"request",     t.request},
            {"namespace",   t.namespaceName},
            {"name",        t.name},
            {"version",     t.version},
            {"revision",    t.revision},
            {"status",      t.status},
            {"payload_dir", payloadDir},
        };
        // X4: whether what was reported is really there (an install that
        // said success and left nothing -- mcpp#533 -- is not complete), and
        // whether it is this home's or an upstream's. 1.11: the payload's
        // currency beside it, the same fields `payload_status` reports.
        const auto state = payload_state_(payloadDir, t.revision, t.floor);
        for (const char* key : {"complete", "origin", "installed_revision", "floor", "usable", "current"})
            row[key] = state[key];
        list.push_back(std::move(row));
    }
    nlohmann::json payload;
    payload["targets"] = std::move(list);
    return payload.dump();
}

int install_(std::span<const std::string> targets, bool yes, bool noDeps,
             EventStream& stream, bool forceGlobal, luban::runtime::CancellationToken* cancel,
             bool dryRun, bool useAfterInstall, bool reconfig,
             std::vector<InstallTargetReport_>* report);

// The dangling scope references this command's metadata transactions dropped
// (X2), as one `scope_repaired` event (protocol 1.11): a client shows what
// changed in the home it manages, not only the package it asked for.
void emit_scope_repairs_(EventStream& stream) {
    auto repairs = take_scope_repairs();
    if (repairs.empty()) return;
    nlohmann::json list = nlohmann::json::array();
    for (const auto& r : repairs)
        list.push_back({{"target", r.target}, {"version", r.version},
                        {"action", r.wasActive ? "deactivated" : "dropped"}});
    stream.emit(DataEvent{"scope_repaired", nlohmann::json{{"repairs", std::move(list)}}.dump()});
}

namespace {

// The scope a record is about (F1 in the machine interface).
nlohmann::json scope_record_() { return view::transaction::scope_record(); }

// A recipe's status as the spec spells it.
std::string_view status_name_(mcpplibs::xpkg::PackageStatus s) {
    return s == mcpplibs::xpkg::PackageStatus::Stable       ? "stable"
         : s == mcpplibs::xpkg::PackageStatus::Deprecated ? "deprecated" : "dev";
}

// A recipe's `extensions` as JSON (the loader keeps it as text), or null when
// it has none or the text is not an object.
nlohmann::json extensions_json_(const mcpplibs::xpkg::Package& pkg) {
    if (pkg.extensions.empty()) return {};
    auto j = nlohmann::json::parse(pkg.extensions, nullptr, false);
    return j.is_object() ? j : nlohmann::json{};
}
// A plumbing step (a template of a `subos new --from`) says nothing per node:
// the edition is named once by the command that asked for it.
// The nodes of the requests' closures that have no artifact for this machine
// (design 2026-11-27 §5.5), refused at plan time and said once per request:
// the conclusion and the names, `-v` for each one's chain and what its entry
// gives, the whole list as data (`install_unsupported`).
void report_unsupported_(const std::vector<UnsupportedNode>& nodes, EventStream& stream) {
    if (nodes.empty()) return;
    std::vector<std::string> order;
    std::map<std::string, std::vector<const UnsupportedNode*>> byRequest;
    for (const auto& n : nodes) {
        if (!byRequest.contains(n.requested)) order.push_back(n.requested);
        byRequest[n.requested].push_back(&n);
    }
    const bool verbose = log::get_level() <= log::Level::Debug;
    nlohmann::json data = nlohmann::json::array();
    for (const auto& requested : order) {
        const auto& list = byRequest.at(requested);
        const auto& target = list.front()->target;
        std::string message;
        if (list.size() == 1 && list.front()->chain == requested) {
            const auto& n = *list.front();
            std::string supported;
            for (const auto& t : n.supported) supported += (supported.empty() ? "" : ", ") + t;
            message = std::format("E_UNSUPPORTED_TARGET: {} has no {} artifact; supported targets: {}",
                                  n.package, target, supported.empty() ? "none" : supported);
        } else {
            std::string names;
            for (std::size_t i = 0; i < list.size() && i < 6; ++i)
                names += (names.empty() ? "" : ", ") + list[i]->package;
            if (list.size() > 6) names += std::format(", and {} more", list.size() - 6);
            message = std::format("E_UNSUPPORTED_TARGET: {} cannot be installed on {}: {} package(s) of its "
                                  "closure have no {} artifact: {}{}", requested, target, list.size(), target, names,
                                  verbose ? "" : " (-v lists each with its dependency chain)");
        }
        nlohmann::json packages = nlohmann::json::array();
        for (const auto* n : list) {
            packages.push_back({{"package", n->package}, {"chain", n->chain}, {"supported", n->supported}});
            if (verbose) {
                std::string supported;
                for (const auto& t : n->supported) supported += (supported.empty() ? "" : ", ") + t;
                log::println("  {}: has {}", n->chain, supported.empty() ? "no artifact" : supported);
            }
        }
        data.push_back({{"requested", requested}, {"target", target}, {"packages", std::move(packages)}});
        stream.emit(ErrorEvent{
            .code = ErrorCode::Unsupported,
            .message = std::move(message),
            .recoverable = true,
            .hint = "nothing was installed; a package is given an architecture by its index entry: "
                    "https://github.com/openxlings/xim-pkgindex/issues",
        });
    }
    stream.emit(DataEvent{"install_unsupported", nlohmann::json{{"requests", std::move(data)}}.dump()});   // 1.20
}

bool gNodeLinesQuiet = false;

// Candidates for a name, nearest first and stably (design 2026-10-20 WuXian
// §13.2): the name itself, names it begins, names holding it, the rest --
// the order the index happened to list them in was no order at all.
void sort_by_closeness(std::vector<PackageMatch>& candidates, std::string_view target) {
    const auto rank = [&](const PackageMatch& m) {
        const std::string_view n = m.name;
        if (n == target) return 0;
        if (n.starts_with(target)) return 1;
        if (n.find(target) != std::string_view::npos) return 2;
        return 3;
    };
    std::ranges::stable_sort(candidates, {}, rank);
}
}  // namespace

int cmd_install_step(std::span<const std::string> targets, std::string_view subos,
                     EventStream& stream, bool plumbing) {
    struct Quiet {
        bool saved = gNodeLinesQuiet;
        explicit Quiet(bool on) { gNodeLinesQuiet = gNodeLinesQuiet || on; }
        ~Quiet() { gNodeLinesQuiet = saved; }
    } quiet{plumbing};
    EventStream step;
    step.set_can_confirm(stream.can_confirm());
    step.set_can_select(stream.interactive());
    step.on_event([&](const Event& e) {
        if (const auto* d = std::get_if<DataEvent>(&e); plumbing && d
            && (d->kind == "install_plan" || d->kind == "install_targets"
                || d->kind == "install_summary" || d->kind == "info_panel"))
            return;
        stream.emit(e);
    });
    // The scope, set the way `install --subos` sets it: the override
    // recomputes the cached paths, the variable is what activation re-reads.
    const bool scoped = !subos.empty() && !Config::names_project_subos(subos);
    const auto prevEnv = utils::get_env_or_default("XLINGS_ACTIVE_SUBOS");
    std::string prevOverride;
    if (scoped) {
        luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", std::string(subos));
        prevOverride = Config::set_active_subos_override(std::string(subos));
    }
    const int rc = cmd_install(targets, /*yes=*/true, /*noDeps=*/false, step);
    if (scoped) {
        (void)Config::set_active_subos_override(prevOverride);
        luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", prevEnv);
    }
    return rc;
}

std::vector<std::pair<std::string, std::string>> drifted_host_facts(std::string_view subos) {
    // The current scope's records as Config holds them; a named SubOS's as its
    // file has them (the scope is not switched for a read).
    std::map<std::string, std::map<std::string, std::string>> records;
    if (subos.empty()) {
        records = Config::host_facts_records();
    } else {
        for (auto& snapshot : profile::load_subos_snapshots(Config::paths().homeDir)) {
            if (snapshot.name == subos) records = std::move(snapshot.workspace.hostFacts);
        }
    }
    std::vector<std::pair<std::string, std::string>> drifted;
    for (const auto& [identity, facts] : records) {
        if (auto why = host_facts::drifted(facts)) drifted.emplace_back(identity, std::move(*why));
    }
    return drifted;
}

int reconcile_host_facts(std::string_view subos, std::string_view target, EventStream& stream) {
    // "<ns>:<name>@<version>" -> "<name>".
    const auto name_of = [](std::string_view identity) {
        identity = identity.substr(0, identity.rfind('@'));
        if (const auto colon = identity.find(':'); colon != std::string_view::npos)
            identity.remove_prefix(colon + 1);
        return identity;
    };
    std::vector<std::string> identities;
    for (auto& [identity, why] : drifted_host_facts(subos)) {
        if (!target.empty() && name_of(identity) != target) continue;
        log::info("{}: {}; configuring it again", identity, why);
        identities.push_back(identity);
    }
    if (identities.empty()) return 0;
    const int rc = cmd_install_step(identities, subos, stream, /*plumbing=*/true);
    // Checked again rather than read off the exit code: what matters is
    // whether the configuration now matches the host, and a config() that
    // succeeded without reading what it declared would still not.
    int stale = 0;
    for (auto& [identity, why] : drifted_host_facts(subos)) {
        if (std::ranges::find(identities, identity) == identities.end()) continue;
        ++stale;
        // warn-ok: counted in the return value, which the caller's outcome is
        log::warn("{}: its configuration depends on host files that changed ({}), and configuring "
                  "it again {}; run `{}xlings install {} --reconfig`",
                  identity, why, rc == 0 ? "did not bring it current" : "failed",
                  subos.empty() ? std::string{} : std::format("XLINGS_ACTIVE_SUBOS={} ", subos), identity);
    }
    return stale;
}

DownloadProgressSink download_progress_sink(EventStream& stream, std::string streamId) {
    return [&stream, streamId = std::move(streamId)](std::span<const TaskProgress> state,
                  std::size_t nameWidth, double elapsedSec, bool sizesReady) {
        nlohmann::json files = nlohmann::json::array();
        for (auto& p : state) {
            files.push_back({
                {"name", p.name},
                {"totalBytes", p.totalBytes},
                {"downloadedBytes", p.downloadedBytes},
                {"started", p.started},
                {"finished", p.finished},
                {"success", p.success},
                {"sourceHost", p.sourceHost},
                {"sourceAttempt", p.sourceAttempt}
            });
        }
        nlohmann::json payload;
        payload["stream"] = streamId;
        payload["files"] = std::move(files);
        payload["nameWidth"] = nameWidth;
        payload["elapsedSec"] = elapsedSec;
        payload["sizesReady"] = sizesReady;
        // Deprecated in 1.3 and always 0: a minor version only adds, so the
        // field stays until 2.0, and it carries no renderer state any more.
        payload["prevLines"] = 0;
        stream.emit(DataEvent{"download_progress", payload.dump()});
    };
}

int cmd_install(std::span<const std::string> targets, bool yes, bool noDeps, EventStream& stream, bool forceGlobal, luban::runtime::CancellationToken* cancel, bool dryRun, bool useAfterInstall, bool* allInStore, bool reconfig) {
    // What served each program before: an install makes its version serve a program nothing served,
    // and with --use every program it registered (design 2026-11-27 §6.2).
    const auto before = Config::effective_workspace();
    std::vector<InstallTargetReport_> report;
    report.reserve(targets.size());
    for (const auto& target : targets) {
        report.push_back(InstallTargetReport_{ .request = target });
    }
    const auto emit_report = [&] {
        if (dryRun) return;
        emit_scope_repairs_(stream);
        stream.emit(DataEvent{"install_targets", install_targets_payload_(report)});
    };
    int rc = 0;
    try {
        rc = install_(targets, yes, noDeps, stream, forceGlobal, cancel,
                      dryRun, useAfterInstall, reconfig, &report);
    } catch (...) {
        // A cancellation arrives as an exception; the report still goes out,
        // with whatever this run had established before it.
        emit_report();
        throw;
    }
    emit_report();
    // The postcondition (design 2026-12-11 §5.6, F3, F5): what was asked is in the store, registered
    // in this scope and serving here; the exit code is that answer.
    if (!dryRun && rc == 0) {
        std::vector<view::transaction::Want> wants;
        // A program the command is to make serve: with --use by its last request, else -- nothing
        // served it before -- by one of the versions this command asked for, whichever the install
        // made active.
        // A binding group is activated as one: a program of a group another of whose members already
        // served is not asked for.
        std::map<std::string, std::vector<std::pair<std::size_t, std::string>>> askedFor;
        const auto db = Config::versions();
        const auto group_was_served = [&](const std::string& program, const std::string& version) {
            if (before.contains(program)) return true;
            const auto* vd = xvm::get_vdata(db, program, version);
            return vd && std::ranges::any_of(vd->bindingMembers, [&](const auto& m) { return before.contains(m.first); });
        };
        for (const auto& t : report) {
            if (t.status == "failed" || t.payloadDir.empty()) continue;
            for (const auto& [program, version] : view::transaction::programs_of(t.payloadDir))
                if (useAfterInstall || !group_was_served(program, version)) askedFor[program].emplace_back(wants.size(), version);
            wants.push_back({.package = t.namespaceName.empty() ? t.name : t.namespaceName + ":" + t.name,
                             .version = t.version, .payload = t.payloadDir});
        }
        for (const auto& [program, candidates] : askedFor) {
            auto chosen = useAfterInstall ? candidates.back() : candidates.front();
            if (!useAfterInstall)
                for (const auto& c : candidates)
                    if (view::transaction::in_effect(program, c.second)) { chosen = c; break; }
            wants[chosen.first].serves.push_back(program);
        }
        if (!wants.empty()) rc = view::transaction::settle(view::transaction::check(wants), stream);
    }
    // Read from the same record `install_targets` publishes, so the caller's
    // wording and the machine-readable status cannot disagree.
    if (allInStore)
        *allInStore = !report.empty() && std::ranges::all_of(report,
            [](const InstallTargetReport_& t) { return t.status == "already_present"; });
    return rc;
}

int install_(std::span<const std::string> targets, bool yes, bool noDeps,
             EventStream& stream, bool forceGlobal, luban::runtime::CancellationToken* cancel,
             bool dryRun, bool useAfterInstall, bool reconfig,
             std::vector<InstallTargetReport_>* report) {
    // An emulated build installs emulated packages -- correctly, since they
    // have to match this process's ABI, and slowly, since every one of them
    // then runs under Rosetta / WOW64 / qemu. The user is the only one who can
    // decide to switch, and cannot decide if nobody says it. Said at install
    // time because that is when the cost is being incurred.
    // What served each program when the command started: a version asked for takes a program nothing
    // served then, also when a dependency of this same command took it first.
    const auto servedBefore = Config::effective_workspace();
    if (luban::platform::is_emulated()) {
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

    // Serialize against any other xlings mutating this home, then re-read
    // state under the lock: Config loaded it at process start, outside the
    // lock, so acting on that snapshot is how two commands lose each other's
    // work. See xvm/lock.cppm.
    //
    // Everything that reads or writes THIS HOME is below this line. The
    // catalog work above reads the index only.
    auto stateLock = xvm::acquire_state_lock(Config::paths().homeDir);
    if (!stateLock) {
        log::error("{}", stateLock.error());
        return 1;
    }
    Config::reload_state();

    auto platform = detect_platform();
    std::vector<std::string> targetVec(targets.begin(), targets.end());
    std::optional<std::size_t> relocationTool;
    bool injectedRelocationTool = false;
    // A payload linked against the xlings glibc is relocated with patchelf at
    // install (elfpatch). A host without one -- a fresh root, a minimal
    // container -- used to get every such payload installed UNPATCHED and
    // reported as installed (design part 2 §2.4 G1b). The static upstream
    // build comes first instead.
    if (luban::platform::on_linux()) {
        const auto asked = std::ranges::find_if(targetVec, [](const std::string& t) {
            return t == "patchelf" || t.ends_with(":patchelf") || t.starts_with("patchelf@")
                || t.find(":patchelf@") != std::string::npos;
        });
        // A view installs nothing itself (the store's payloads are relocated
        // already; root's store-add brings what it needs).
        if (!dryRun && !targetVec.empty() && Config::paths().systemLayer.empty() && !patchelf_reachable()) {
            if (asked == targetVec.end()) {
                log::info("payloads are relocated with patchelf and this host has none: "
                          "installing xim:patchelf first");
                targetVec.insert(targetVec.begin(), "xim:patchelf");
                relocationTool = 0;
                injectedRelocationTool = true;
            } else {
                relocationTool = static_cast<std::size_t>(asked - targetVec.begin());
            }
        }
    }
    std::vector<PackageMatch> requestedMatches;
    // C2 (#366 UX): allow at most one on-demand index refresh per install call.
    bool refreshedForMissing = false;

    // #374: for structured not-found errors, name the repos we searched so
    // interface consumers can see the resolution scope (the issue asks to
    // identify "which repositories were searched").
    auto searched_repos_ = [&]() {
        std::string s;
        auto add = [&](const std::string& n) { if (!s.empty()) s += ", "; s += n; };
        for (auto& r : Config::project_index_repos()) add(r.name);
        for (auto& r : Config::global_index_repos()) add(r.name);
        return s;
    };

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
    // files and none of them is under src/core/xim/.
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
    const std::string declaredRuntime_ = [] -> std::string {
        auto doc = subosmf::read_document(Config::paths().subosDir);
        if (!doc) return {};
        auto runtime = subosmf::parse(*doc).runtime;
        // Absent is legal and means "we looked and could not tell" -- not a
        // reason to invent one here. Malformed is likewise not this function's
        // problem to report; doctor owns that.
        return subosmf::is_binding(runtime) ? runtime : std::string{};
    }();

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
    auto subos_version_of_ = [&](const std::string& name) -> std::string {
        const auto active =
            xvm::get_active_version(Config::effective_workspace(), name);

        // Scoped by construction rather than by consulting a list of runtime
        // package names: the only name this tier answers for is the one this
        // subos declares, and a subos can only declare a runtime.
        if (!declaredRuntime_.empty()
            && subosmf::binding_name(declaredRuntime_) == name) {
            const std::string declared{subosmf::binding_version(declaredRuntime_)};
            if (!active.empty() && active != declared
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
                          declaredRuntime_, name, active);
            }
            return declared;
        }
        return active;
    };
    auto pin_to_subos_if_satisfies_ = [&](const std::string& t) -> std::string {
        return pin_target_to_subos(t, subos_version_of_, [&](const std::string& target) {
            const auto at = target.find('@');
            if (at == std::string::npos) return false;
            const auto exact = catalog.resolve_target(target, platform);
            return exact && xvm::strip_namespace(exact->version)
                == xvm::strip_namespace(target.substr(at + 1));
        });
    };

    for (auto& target : targetVec) {
        auto pinned = pin_to_subos_if_satisfies_(target);
        auto match = catalog.resolve_target(pinned, platform);
        if (!match && pinned != target) {
            // Active version no longer in the catalog (xpm declaration changed
            // since install) — fall back to the original target so the user
            // still gets a useful resolve / error / fuzzy-match path.
            match = catalog.resolve_target(target, platform);
        }
        // C2 (#366 UX): a target absent from the current catalog may simply be
        // newer than the local index (package/version just published). Refresh
        // the index once and retry before giving up, so `install <fresh-pkg>`
        // — including explicit-namespace targets like `scode:linux-headers` —
        // works without a manual `xlings update`. Debounced by a per-call guard
        // + a process-wide cooldown; ambiguous errors are not "missing".
        if (!match && !refreshedForMissing && Config::paths().systemLayer.empty()
                && !Config::index_snapshots_in_use()
                && !match.error().contains("ambiguous") && !match.error().contains("could not be read")
                && index_refresh_cooldown_elapsed()) {
            refreshedForMissing = true;
            log::info("'{}' not in current index; refreshing index...", target);
            if (sync_all_repos(true)) {
                catalog.rebuild(true);
                match = catalog.resolve_target(pinned, platform);
                if (!match && pinned != target) {
                    match = catalog.resolve_target(target, platform);
                }
            }
        }
        if (!match) {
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
                    .hint = "install a specific candidate with its full namespace:name@version",
                });
                return 1;
            }
            // Explicit namespace (e.g. scode:linux-headers) -- don't fuzzy-match
            // across other namespaces, which can cause infinite recursion
            if (target.find(':') != std::string::npos) {
                // #374: structured error on the wire (was a swallowed log::error)
                stream.emit(ErrorEvent{
                    .code = ErrorCode::NotFound,
                    .message = match.error(),
                    .recoverable = true,
                    .hint = "searched repos: [" + searched_repos_()
                        + "]; run `xlings update` if the package was just published",
                });
                return 1;
            }
            // Try fuzzy search for suggestions
            auto fuzzy = catalog.search(target, platform);
            if (fuzzy.empty()) {
                // #374: structured error on the wire (was a swallowed log::error)
                stream.emit(ErrorEvent{
                    .code = ErrorCode::NotFound,
                    .message = match.error(),
                    .recoverable = true,
                    .hint = "searched repos: [" + searched_repos_()
                        + "]; run `xlings update` if the package was just published",
                });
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
                            .facts   = { diag::candidates("candidates", options,
                                                          options.size()) },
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
                        .facts   = { diag::candidates("candidates", options,
                                                      options.size()) },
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
        target = match->canonicalName;
        if (!match->version.empty()) {
            target += "@" + match->version;
        }
        // One match per request, in request order, so the count so far is
        // this request's index.
        if (report && (!injectedRelocationTool || !requestedMatches.empty()) &&
            requestedMatches.size() - static_cast<std::size_t>(injectedRelocationTool) < report->size()) {
            auto& entry = (*report)[requestedMatches.size() - static_cast<std::size_t>(injectedRelocationTool)];
            entry.namespaceName = match->namespaceName;
            entry.name = match->name;
            entry.version = match->version;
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
            auto system = physical ? home::layers::read_source_snapshot(*physical)
                                   : std::expected<home::layers::Snapshot, std::string>(std::unexpected(physical.error()));
            if (!system) {
                stream.emit(ErrorEvent{.code = ErrorCode::NotFound,
                                       .message = "the system's store could not be read: " + system.error(),
                                       .recoverable = true,
                                       .hint = "sudo xlings self doctor"});
                return 1;
            }
            const auto first = static_cast<std::size_t>(injectedRelocationTool);
            // What the system's scope took in, configuration included.
            const auto configured = [&] {
                auto doc = nlohmann::json::parse(luban::platform::read_file_to_string(
                    (luban::subos::HomeView{system->home}.instance(system->scope) / ".xlings.json").string()), nullptr, false);
                const auto c = doc.is_object() ? doc.value("configured", nlohmann::json::object()) : nlohmann::json::object();
                return c.is_object() ? c : nlohmann::json::object();
            }();
            std::vector<std::size_t> provided;
            std::vector<std::string> missing;
            for (std::size_t i = first; i < requestedMatches.size(); ++i) {
                auto& m = requestedMatches[i];
                const std::size_t asked_at = i - first;
                const bool versioned = asked_at < targets.size() && targets[asked_at].find('@') != std::string::npos;
                if (const auto it = system->workspace.active.find(m.name); it != system->workspace.active.end()
                    && (!versioned || xvm::version_key_matches(m.version, it->second))) {
                    // The system's own: a bare name takes the version it has.
                    if (!versioned) {
                        auto v = it->second;
                        if (const auto colon = v.rfind(':'); colon != std::string::npos) v = v.substr(colon + 1);
                        m.version = v;
                        targetVec[i] = m.canonicalName + "@" + v;
                    }
                    provided.push_back(i);
                    continue;
                }
                // In the store is the system's registering it, not a payload
                // being there: systems that share a store (one home's) each
                // take a payload in for themselves, and a view borrows only
                // what its system registers.
                const auto payload = system->sourceHome / "data" / "xpkgs" / package_store_name(m.namespaceName, m.name) / m.version;
                // Its programs in the system's workspace, or -- a package with
                // none (a library, data) -- its configuration recorded there.
                const auto installed = system->workspace.installed.find(m.name);
                const bool registered = (installed != system->workspace.installed.end()
                    && std::ranges::any_of(installed->second, [&](const std::string& v) { return xvm::version_key_matches(m.version, v); }))
                    || configured.contains(m.canonicalName + "@" + m.version);
                if (!(registered && std::filesystem::is_directory(payload, ec) && payload_has_content(payload)
                      && !stamped_incomplete(payload)))
                    missing.push_back(m.canonicalName + "@" + m.version);
            }
            if (provided.size() == requestedMatches.size() - first) {
                for (const auto i : provided)
                    log::println("{} {} is provided by the system -- another version: xlings install {}@<version>",
                                 requestedMatches[i].name, requestedMatches[i].version, requestedMatches[i].name);
                return 0;
            }
            if (!missing.empty()) {
                std::string list;
                for (const auto& m : missing) list += (list.empty() ? "" : " ") + m;
                const auto command = "sudo xlings install " + list;
                luban::subos::HomeView view{paths.homeDir};
                // An agent is never elevated (it is told the command); nobody
                // at a terminal is, unless sudo needs no question.
                const char* agentMode = std::getenv("XLINGS_AGENT_MODE");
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
    auto planResult = resolve(catalog, targetVec, platform, subos_version_of_);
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

    if (relocationTool) {
        const auto& tool = requestedMatches[*relocationTool];
        auto ordered = require_install_tool(plan, node_key_(tool));
        if (!ordered) {
            stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput,
                .message = "cannot bootstrap payload relocation: " + ordered.error(), .recoverable = false });
            return 1;
        }
    }
    if (injectedRelocationTool)
        requestedMatches.erase(requestedMatches.begin());

    // -g: register versions/workspace in global scope so tools work outside project dir
    if (forceGlobal) {
        bool hasProjectOnly = false;
        for (auto& node : plan.nodes) {
            if (node.scope == PackageScope::Project) {
                log::warn("-g ignored for '{}': only exists in project-local index", node.name);
                hasProjectOnly = true;
            }
        }
        if (hasProjectOnly) {
            // warn-ok: -g is dropped for the reason it names; the install goes on in its scope
            log::warn("-g disabled: cannot globally register project-only packages (uninstall would fail)");
        } else {
            Config::set_force_global_scope(true);
        }
    }

    auto plan_key = [](const PackageMatch& match) {
        return match.canonicalName + "@" + match.version;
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
                    / node->version;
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
        log::println("  notes from the packages:");
        for (const auto& p : notices) {
            log::println("    {}", p.package);
            for (std::size_t i = 0; i < p.lines.size() && i < kNoticeLines; ++i)
                log::println("      {}: {}", p.lines[i].level, p.lines[i].text);
            if (p.lines.size() > kNoticeLines)
                log::println("      ... {} more{}", p.lines.size() - kNoticeLines,
                             p.logs.empty() ? std::string{} : " in " + Config::display_path(p.logs.front()));
        }
    };
    bool aliasesChanged = false;
    auto activate_requested_targets = [&]() {
        auto db = Config::versions();
        for (auto& match : requestedMatches) {
            // Nothing to say about a request that did not happen. The error
            // for it has already been emitted from the same record.
            if (!succeeded(match)) continue;
            // The alias it was asked by is what `update` follows (design
            // 2026-11-27 §7.3); a version asked for ends that, and a request
            // with no version leaves the record as it is.
            if (match.query.find('@') != std::string::npos
                && Config::alias_of(match.canonicalName) != match.alias) {
                Config::mark_alias(match.canonicalName, match.alias);
                aliasesChanged = true;
            }

            auto active = xvm::get_active_version(Config::effective_workspace(), match.name);
            const bool servedThen = servedBefore.contains(match.name);
            // Only switch when nothing is active yet for this program OR the
            // user passed --use to force activation. Otherwise preserve the
            // existing active version. Pairs with the symmetric guard in
            // installer.cppm process_xvm_operations_.
            // A version a declaration keeps out is not selected here: the postcondition says so,
            // once, with the declaration's way out (design 2026-12-11 §5.4, §5.6).
            const auto declared = Config::declared_version(match.name);
            const bool keptOut = declared && !xvm::version_key_matches(match.version, *declared);
            // The key the version is registered under: another index's package keeps its
            // namespace in it (`fixture:2.0.0`), the primary index's does not.
            std::string key = match.version;
            if (!xvm::has_version(db, match.name, key) && !match.namespaceName.empty())
                key = match.namespaceName + ":" + match.version;
            const bool already = !active.empty() && (active == key || xvm::version_key_matches(key, active));
            if ((active.empty() || !servedThen || useAfterInstall) && !already && !keptOut
                && xvm::has_version(db, match.name, key)) {
                auto useRet = xvm::cmd_use(match.name, key, stream);
                if (useRet != 0) {
                    // Installed, not activated (design 2026-11-27 §6.2): said
                    // as that outcome; asked for with --use, it fails the
                    // command.
                    stream.emit(ErrorEvent{
                        .code = ErrorCode::Unsupported,
                        .message = std::format("{}@{} is installed, not activated in this subos (see above)",
                                               match.canonicalName, match.version),
                        .recoverable = true,
                    });
                }
            } else if (!active.empty() && !xvm::version_key_matches(match.version, active)) {
                // `active` is the stored key: another index's package keeps
                // its namespace in it (`subos:0.1.0`), and that is the same
                // version, not a reason to tell the user to switch to it.
                // Declining to switch is a decision, and it used to be a
                // silent one: `install llvm@20.1.7` printed nothing but
                // success while `clang++` stayed on 22.1.8, so the version
                // the user asked for was installed and unreachable.
                log::println(
                    "{}@{} installed, but '{}' still resolves to {} "
                    "— `xlings use {} {}` to switch",
                    match.canonicalName, match.version, match.name, active,
                    match.name, match.version);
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
    if (allAlreadyInstalled) {
        // With `--use` (and from `update`) the payload being present is the
        // first half of what happens: activation follows. "is already
        // installed" followed by "upgraded" read as a contradiction although
        // both were true, so the store is named for what it is.
        for (auto& m : requestedMatches) {
            if (useAfterInstall)
                log::println("{}@{} is in the store", m.canonicalName, m.version);
            else
                log::println("{}@{} is already installed", m.canonicalName, m.version);
        }
    }

    // Show install plan with themed UI
    //
    // Each entry is `[coordinate, note, revision]`. The note says why a
    // payload that is on disk is installed again (#620); the third element is
    // the recipe's packaging revision, appended so that readers of the first
    // two are unaffected.
    if (!allAlreadyInstalled) {
        nlohmann::json planPackages = nlohmann::json::array();
        for (auto& node : plan.nodes) {
            if (!node.alreadyInstalled) {
                std::string nameVer = node.canonicalName;
                if (!node.version.empty()) nameVer += "@" + node.version;
                std::string note;
                if (!node.staleReason.empty()) {
                    note = "reinstall: " + node.staleReason;
                } else if (!node.rebindReason.empty()) {
                    note = "reinstall: " + node.rebindReason;
                }
                planPackages.push_back({nameVer, note, node.revision});
            }
        }
        nlohmann::json planPayload;
        planPayload["packages"] = std::move(planPackages);
        stream.emit(DataEvent{"install_plan", planPayload.dump()});
    }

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
                coords += " " + m.canonicalName + (m.version.empty() ? "" : "@" + m.version);
            }
            // std::string, not the `const char*` a ternary of literals makes:
            // libc++ under `import std` deduces a wide format string for that
            // argument and the build fails (macOS / Windows).
            const std::string scopeFlag = forceGlobal ? " -g" : "";
            log::println("  its configuration is current here; to run it again: "
                         "xlings install{}{} --reconfig",
                         coords, scopeFlag);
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
    // An extraction's progress reaches the interface at every percent; the
    // terminal gets a line on the hook heartbeat's cadence (after 10 s, then
    // every 30 s), so a short extraction prints nothing.
    struct ExtractClock { std::chrono::steady_clock::time_point start, next; };
    std::map<std::string, ExtractClock> extractClocks;

    // Confirm via EventStream prompt
    if (!allAlreadyInstalled && !yes) {
        int rc = 0;
        if (!confirmed_or_refused_(stream, "confirm_install",
                                   std::string(i18n::tr("Proceed with installation?")), "y",
                                   "install the packages listed above",
                                   WhenNobodyCanAnswer::Proceed, &rc)) {
            return rc;
        }
    }

    // Execute install
    Installer installer(catalog);
    DownloaderConfig dlConfig;
    auto mirror = Config::mirror();
    if (!mirror.empty()) dlConfig.preferredMirror = mirror;

    // Download progress: the batch's state as data on the EventStream
    // (protocol 1.3). The CLI consumer draws it, the agent TUI summarises it,
    // and each keeps its own frame state under this batch's stream id. The id
    // is per batch rather than per command because a hook can start a nested
    // install, whose downloads are a second batch drawn as their own frame.
    static std::atomic<int> installBatches{0};
    DownloadProgressSink dlSink = download_progress_sink(stream, std::format("install:{}", ++installBatches));

    luban::journal::Timed executeTimed("install (download, hooks, registration)");
    // Steps its recipes declared only an administrator may take: settled
    // once, after the install, never by a recipe's own sudo (part 3 §8.2).
    std::vector<admin_steps::Step> adminSteps;
    auto result = installer.execute(plan, dlConfig,
        [&, cancel](const InstallStatus& status) {
            switch (status.phase) {
                case InstallPhase::Downloading:
                    break;  // TUI progress bar handles this
                case InstallPhase::Extracting: {
                    if (status.message.empty()) break;  // the phase's start
                    const auto& what = status.planKey.empty()
                        ? status.name : status.planKey;
                    const auto done = nodesDone.load();
                    const auto total = std::max<std::size_t>(
                        std::max(nodesWithWork, done), 1);
                    stream.emit(ProgressEvent{
                        .phase = "extract",
                        .percent = static_cast<float>(done)
                                 / static_cast<float>(total),
                        .message = std::format("{} {}", what, status.message),
                    });
                    const auto now = std::chrono::steady_clock::now();
                    auto it = extractClocks.try_emplace(
                        what, ExtractClock{ now, now + std::chrono::seconds(10) }).first;
                    if (now >= it->second.next) {
                        const auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                            now - it->second.start).count();
                        log::println("  … {} {} ({}s)", what, status.message, secs);
                        it->second.next = now + std::chrono::seconds(30);
                    }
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
                    log::println("  … {} {}", what, status.message);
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
                            log::println("  [{}/{}] {} {}", doneNow, total, verb, what);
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
        },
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
        dlSink, cancel, useAfterInstall, reconfig);
    record_report();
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
        stream.emit(ErrorEvent{
            .code = ErrorCode::Internal,
            .message = "install failed: " + result.error(),
            .recoverable = false,
        });
        show_notices();
        return 1;
    }

    activate_requested_targets();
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
        stream.emit(DataEvent{"install_summary", summaryPayload.dump()});
        // One line, after the summary: the details are -v and the log.
        if (findings > 0)
            log::println("  {} finding(s) about the installed payloads: `-v`, or {}", findings,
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

std::expected<bool, std::string>
selected_payloadless_config_has_uninstall_(
        PackageCatalog& catalog,
        const PackageMatch& match,
        std::string_view platform) {
    auto package = catalog.load_package(match);
    if (!package) return std::unexpected(package.error());
    if (package->type != xpkg::PackageType::Config) return false;

    const auto hasDeps = [&](const auto& deps) {
        auto it = deps.find(std::string(platform));
        return it != deps.end() && !it->second.empty();
    };
    if (hasDeps(package->xpm.deps)
        || hasDeps(package->xpm.runtime_deps)
        || hasDeps(package->xpm.build_deps)) {
        return false;
    }

    const auto storeRoot = match.storeRoot.empty()
        ? Config::paths().dataDir / "xpkgs"
        : match.storeRoot;
    const auto installDir = storeRoot
        / package_store_name(match.namespaceName, match.name)
        / match.version;
    // The recipe the payload kept (either layout), as the removal runs it.
    const auto kept = kept_recipe(installDir);
    if (!kept) return std::unexpected(kept.error());
    const auto recipe = kept->value_or(match.pkgFile);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(recipe, ec)) {
        return std::unexpected(std::format(
            "uninstall recipe is not a local file: {}", recipe.string()));
    }

    // The index is the recipe's, also when the snapshot is what runs (as the
    // removal itself does).
    auto context = make_execution_context({ .recipe = match.pkgFile });
    auto executor = lua_boundary::create_executor(recipe, context);
    if (!executor) return std::unexpected(executor.error());
    return executor->has_hook(xpkg::HookType::Uninstall);
}

std::vector<Dependent> direct_dependents_of(PackageCatalog& catalog,
                                            std::string_view targetBare,
                                            std::string_view targetCanonical) {
    std::vector<Dependent> dependents;
    const auto platform = detect_platform();
    const auto bare_of = [](const std::string& s) {
        auto noVer = s.substr(0, s.find('@'));
        return noVer.substr(noVer.rfind(':') + 1);
    };

    // Current subos only. A package installed in another subos resolves
    // through that subos's own payloads; removing THIS target here detaches
    // rather than deletes, which is exactly the case that must not be
    // reported as breaking anything.
    for (const auto& rec : collect_inventory(catalog, /*allSubos=*/false)) {
        // By bare name: the same package can be installed under two
        // namespaces, and neither of them is "not the target".
        if (bare_of(rec.canonicalName) == targetBare) continue;

        auto depMatch = catalog.resolve_target(
            rec.canonicalName + "@" + rec.version, platform);
        if (!depMatch) continue;
        // What this consumer's install actually resolved, when it recorded it.
        // Read before the recipe: the recipe says what it ASKED for, the record
        // says which package it GOT, and only the second can tell two
        // same-named packages apart.
        if (!targetCanonical.empty()) {
            const auto record = depMatch->storeRoot
                / package_store_name(depMatch->namespaceName, depMatch->name)
                / depMatch->version / ".xlings-resolution.json";
            std::error_code rec_ec;
            if (std::filesystem::is_regular_file(record, rec_ec)) {
                auto doc = nlohmann::json::parse(
                    luban::platform::read_file_to_string(record.string()), nullptr, false);
                if (!doc.is_discarded() && doc.contains("deps")
                    && doc["deps"].is_array()) {
                    for (const auto& d : doc["deps"]) {
                        if (d.is_object() && d.value("name", std::string{}) == targetCanonical) {
                            dependents.push_back({rec.canonicalName, rec.version});
                            break;
                        }
                    }
                    continue;
                }
            }
        }

        auto depPkg = catalog.load_package(*depMatch);
        if (!depPkg) continue;

        // runtime first, falling back to the legacy union `deps` — the same
        // precedence `info` uses. Build deps are irrelevant here: they are
        // not on the consumer's runtime search path.
        const std::vector<std::string>* list = nullptr;
        if (auto it = depPkg->xpm.runtime_deps.find(platform);
            it != depPkg->xpm.runtime_deps.end() && !it->second.empty()) {
            list = &it->second;
        } else if (auto it2 = depPkg->xpm.deps.find(platform);
                   it2 != depPkg->xpm.deps.end() && !it2->second.empty()) {
            list = &it2->second;
        }
        if (!list) continue;

        for (const auto& dep : *list) {
            // "xim:zlib@1.3.1" -> "zlib". Compare bare names: the namespace
            // a consumer writes is not always the one the target resolved
            // under, and a version range must not make a real dependency
            // invisible to this check.
            if (bare_of(dep) == targetBare) {
                dependents.push_back({rec.canonicalName, rec.version});
                break;
            }
        }
    }
    return dependents;
}

namespace {

// Does a script of `consumer` (a text file under bin/ or etc/) name
// `payload` by path? A wrapper that runs `<payload>/bin/tool` is a link
// the loader never sees. Bounded: two directories, small text files only.
std::string script_naming_(const std::filesystem::path& consumer,
                           const std::filesystem::path& payload) {
    namespace fs = std::filesystem;
    const auto needle = payload.lexically_normal().string();
    if (needle.empty()) return {};
    std::size_t budget = 2000;
    for (const auto* sub : {"bin", "etc"}) {
        std::error_code ec;
        fs::recursive_directory_iterator it(consumer / sub,
            fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end && budget > 0; it.increment(ec)) {
            std::error_code fec;
            if (!it->is_regular_file(fec) || it->is_symlink(fec)) continue;
            --budget;
            const auto size = it->file_size(fec);
            if (fec || size == 0 || size > (1u << 20)) continue;
            auto text = luban::platform::read_file_to_string(it->path().string());
            if (text.starts_with("\x7f" "ELF") || text.find('\0') != std::string::npos) continue;
            if (text.find(needle) != std::string::npos) return it->path().string();
        }
    }
    return {};
}

bool has_libraries_(const std::filesystem::path& payload) {
    for (const auto* sub : {"lib", "lib64"}) {
        std::error_code ec;
        if (std::filesystem::is_directory(payload / sub, ec)
            && !std::filesystem::is_empty(payload / sub, ec)) return true;
    }
    return false;
}

}  // namespace

RemovalCheck removal_check(PackageCatalog& catalog,
                           std::string_view targetBare,
                           std::string_view targetCanonical,
                           std::string_view version,
                           const std::filesystem::path& installDir,
                           std::span<const std::string> alsoGoing) {
    namespace fs = std::filesystem;
    RemovalCheck out;
    const auto platform = detect_platform();
    const auto bare_of = [](const std::string& s) {
        auto noVer = s.substr(0, s.find('@'));
        return noVer.substr(noVer.rfind(':') + 1);
    };
    const auto constraint_of = [](std::string_view spec) {
        auto at = spec.find('@');
        return at == std::string_view::npos ? std::string{} : std::string(spec.substr(at + 1));
    };
    // Every other installed version of the target: the payloads beside it.
    std::vector<std::string> others;
    {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(installDir.parent_path(), ec)) {
            auto v = e.path().filename().string();
            std::error_code dec;
            if (v != version && !v.starts_with(".") && e.is_directory(dec)
                && !fs::is_empty(e.path(), dec)
                && std::ranges::find(alsoGoing, v) == alsoGoing.end()) {
                others.push_back(std::move(v));
            }
        }
    }
    const auto remaining_for = [&](std::string_view constraint) {
        std::string best;
        for (const auto& v : others) {
            if (!semver::satisfies_expr(v, constraint)) continue;
            if (best.empty() || semver::compare(v, best) > 0) best = v;
        }
        return best;
    };
    // A dependent that only runs the target's programs.
    const auto program_only = [&](const std::string& name, const std::string& ver,
                                  std::string_view constraint) {
        auto stays = remaining_for(constraint);
        if (stays.empty()) {
            out.blockers.push_back({name, ver, "unsatisfied",
                constraint.empty() ? std::string("any version") : std::string(constraint)});
        } else {
            out.allowed.push_back({name, ver, stays});
        }
    };

    for (const auto& rec : collect_inventory(catalog, /*allSubos=*/false)) {
        if (bare_of(rec.canonicalName) == targetBare) continue;
        auto depMatch = catalog.resolve_target(rec.canonicalName + "@" + rec.version, platform);
        if (!depMatch) continue;
        const auto consumerDir = depMatch->storeRoot
            / package_store_name(depMatch->namespaceName, depMatch->name) / depMatch->version;

        // What its install resolved, when it recorded it.
        std::error_code rec_ec;
        const auto record = consumerDir / ".xlings-resolution.json";
        if (fs::is_regular_file(record, rec_ec)) {
            auto doc = nlohmann::json::parse(
                luban::platform::read_file_to_string(record.string()), nullptr, false);
            if (!doc.is_discarded() && doc.contains("deps") && doc["deps"].is_array()) {
                for (const auto& d : doc["deps"]) {
                    if (!d.is_object()) continue;
                    const auto name = d.value("name", std::string{});
                    if (targetCanonical.empty() ? bare_of(name) != targetBare
                                                : name != targetCanonical) continue;
                    // It resolved another version: this removal is not its
                    // business -- unless that version is gone already, and
                    // then it runs whichever one PATH finds.
                    if (d.value("version", std::string{}) != version) {
                        std::error_code gone_ec;
                        const auto recorded = d.value("install_dir", std::string{});
                        if (!recorded.empty() && !fs::exists(recorded, gone_ec)) {
                            program_only(rec.canonicalName, rec.version,
                                         constraint_of(d.value("spec", std::string{})));
                        }
                        break;
                    }
                    const auto libdirs = d.value("libdirs", nlohmann::json::array());
                    if (libdirs.is_array() && !libdirs.empty()) {
                        out.blockers.push_back({rec.canonicalName, rec.version, "linked",
                                                libdirs.front().get<std::string>()});
                    } else if (auto script = script_naming_(consumerDir, installDir); !script.empty()) {
                        out.blockers.push_back({rec.canonicalName, rec.version, "linked", script});
                    } else {
                        program_only(rec.canonicalName, rec.version,
                                     constraint_of(d.value("spec", std::string{})));
                    }
                    break;
                }
                continue;
            }
        }

        // No record (an older client installed it): what the recipe declares.
        auto depPkg = catalog.load_package(*depMatch);
        if (!depPkg) continue;
        const std::vector<std::string>* list = nullptr;
        if (auto it = depPkg->xpm.runtime_deps.find(platform);
            it != depPkg->xpm.runtime_deps.end() && !it->second.empty()) {
            list = &it->second;
        } else if (auto it2 = depPkg->xpm.deps.find(platform);
                   it2 != depPkg->xpm.deps.end() && !it2->second.empty()) {
            list = &it2->second;
        }
        if (!list) continue;
        for (const auto& dep : *list) {
            if (bare_of(dep) != targetBare) continue;
            const auto constraint = constraint_of(dep);
            if (!constraint.empty() && !semver::satisfies_expr(version, constraint)) break;
            // Which version it linked against is not on record: a payload with
            // libraries may be the one, so it blocks.
            if (has_libraries_(installDir)) {
                out.blockers.push_back({rec.canonicalName, rec.version, "linked",
                                        (installDir / "lib").string()});
            } else if (auto script = script_naming_(consumerDir, installDir); !script.empty()) {
                out.blockers.push_back({rec.canonicalName, rec.version, "linked", script});
            } else {
                program_only(rec.canonicalName, rec.version, constraint);
            }
            break;
        }
    }
    return out;
}

// One target string ("name", "name@version", "ns:name@version"), resolved
// and removed from whatever subos Config's active-subos override currently
// points at. Everything from the self-binary guard through the uninstall
// result diagnostics lives here so the `--all` (every version) loop in
// cmd_remove_in_scope_ can call it once per version without duplicating any
// of it.
//
// target: the ORIGINAL argument the user typed (unversioned in the common
// case) -- used only for display and for composed hint commands.
// resolveTarget: the concrete "name@version" this call actually acts on.
int cmd_remove_resolved_(const std::string& target,
                         const std::string& resolveTarget,
                         bool yes, EventStream& stream, bool force,
                         PackageCatalog& catalog,
                         const std::string& subos,
                         bool payloadlessUninstallProven) {
    // The name without its version: the version is said once, beside it
    // (`ripgrep@gh@gh` was the version twice, #754).
    std::string displayName = target.substr(0, target.find('@'));
    std::string displayVersion;
    if (auto at = resolveTarget.find('@'); at != std::string::npos) {
        displayVersion = resolveTarget.substr(at + 1);
    }

    auto match = catalog.resolve_target(resolveTarget, detect_platform());
    // Where the store keeps it, for the postcondition below (said before the removal changes
    // anything the match refers to).
    std::filesystem::path removedPayload;
    if (match)
        removedPayload = (match->storeRoot.empty() ? Config::paths().dataDir / "xpkgs" : match->storeRoot)
                         / package_store_name(match->namespaceName, match->name) / match->version;
    if (match) {
        displayName = match->canonicalName;
        displayVersion = match->version;
        // Refuse to "remove" a version whose payload isn't on disk. The
        // earlier version of this check only fired when the user pinned
        // a version — under the theory that installer.uninstall would
        // resolve the mismatch when the catalog had picked a non-installed
        // version on its own. It does not. uninstall runs through the
        // motions (xvm ops over an already-empty DB, fs::remove_all over
        // a non-existent dir) and reports success, which loops the user.
        // The xvm-DB fallback above already anchors resolution to a real
        // installed version when one exists, so reaching here with
        // `!installed` means nothing is installed for this target unless the
        // payloadless-config proof above deliberately admitted its recipe --
        // OR the version DB itself still has a record for this exact
        // target@version (a payload deleted out from under it by hand, for
        // instance). `match->installed` only answers "is there a payload on
        // disk"; a stale record with no payload is exactly the case removal
        // exists to clean up, not a reason to leave it alone.
        if (!match->installed && !payloadlessUninstallProven) {
            bool hasDbRecord = false;
            if (auto at = resolveTarget.find('@'); at != std::string::npos) {
                // Strip the VERSION first, from `resolveTarget` (the
                // concrete coordinate this call resolved to), then the
                // namespace -- the same order stripVer/bare_of use
                // elsewhere in this file. The old code stripped only the
                // namespace, and did it from `target` (the argument as
                // typed) rather than `resolveTarget`: for a bare `remove
                // <name>` that string never had a namespace to strip, so
                // the bug was invisible there, but the repair ladder (and
                // anyone else calling `remove ns:name@version` directly)
                // always passes the full coordinate. Looking up
                // "unfixable@1.0.0" as a TARGET NAME in a DB keyed by the
                // bare "unfixable" always misses -- `hasDbRecord` came
                // back false for a record that plainly existed, and a
                // BrokenPayload repair's `remove --force` silently no-op'd
                // on exactly the payload-already-gone case it exists to
                // clean up (2026.9.12, found while building F1's e2e).
                auto bareBeforeVersion = resolveTarget.substr(0, at);
                auto bareTargetName =
                    bareBeforeVersion.substr(bareBeforeVersion.rfind(':') + 1);
                auto version = resolveTarget.substr(at + 1);
                hasDbRecord = xvm::has_version(Config::versions(), bareTargetName, version);
            }
            if (!hasDbRecord) {
                log::warn("{}@{} is not installed", displayName, displayVersion);
                return 0;
            }
        }

        // Guard against `xlings remove xim:xlings` when xlings has only
        // one version installed.
        //
        // The remove path's "no surviving versions" branch tries to delete
        // the program's PATH shim — and that shim IS the running xlings.exe.
        // On Windows this fails with ERROR_SHARING_VIOLATION; on POSIX it
        // succeeds via unlink(2)'s allow-unlink-of-running-executable
        // semantics, but leaves a workspace pointer to a version that no
        // longer exists. Both outcomes are wrong for the same reason: this
        // command is the wrong tool for the job.
        //
        // Multi-version remove (auto-switch to highest remaining) keeps
        // working unchanged — the no-survivors branch never fires there.
        // Full uninstall has its own command (`xlings self uninstall`)
        // which uses the atomic_replace_executable + scheduled-delete
        // machinery designed precisely for "uninstall the running binary".
        if (xvm::is_xlings_binary(match->name)) {
            auto db = Config::versions();
            const auto* vinfo = xvm::get_vinfo(db, match->name);
            bool only_version = vinfo
                && vinfo->versions.size() == 1
                && vinfo->versions.contains(match->version);
            if (only_version) {
                log::error(
                    "xlings only has one version installed ({}@{}); "
                    "cannot remove the running binary itself.",
                    match->canonicalName, match->version);
                log::println(
                    "  use `xlings self uninstall` to fully uninstall xlings, or");
                log::println(
                    "  install another version first: `xlings install {}@<other>`",
                    match->canonicalName);
                return 2;
            }
        }
    }

    // Reverse-dependency guard.
    //
    // `xlings remove libxml2` succeeds while llvm depends on it, and the next
    // `ld.lld` does not start. The error names a soname, so it reads as a
    // broken llvm install rather than as the consequence of the removal two
    // commands earlier — and reinstalling llvm does not fix it, because llvm
    // was never the thing that changed.
    //
    // Refuse and name the dependents. `--force` is the escape hatch, because
    // there are legitimate reasons to break a link deliberately (replacing a
    // package with another provider, pruning a home you are about to rebuild).
    //
    // Only DIRECT dependents are consulted, and that is not a shortcut: a
    // dependency's libdirs enter a payload's RPATH closure only when it is
    // named as a direct dep (elfpatch's closure_lib_paths reads the direct
    // list). A package two hops away does not have this payload on any search
    // path, so removing it cannot break that package through the loader.
    // Deliberately NOT conditioned on `match`. The catalog fails to resolve a
    // target whenever two repos provide the name -- `local:glibc` alongside
    // `xim:glibc` is an ordinary state in a home that has ever registered a
    // recipe locally -- and removal proceeds anyway, by bare name, further
    // down. Gating the guard on a successful resolve made it skip in exactly
    // the homes most likely to need it, and skip silently: same output as a
    // clean pass. Take the bare name the way the subos-membership check above
    // already does, and check regardless.
    if (!force) {
        const auto bare_of = [](const std::string& s) {
            auto noVer = s.substr(0, s.find('@'));
            return noVer.substr(noVer.rfind(':') + 1);
        };
        const auto targetBare =
            match ? bare_of(match->canonicalName) : bare_of(target);

        // With a resolved payload the question is about THIS version
        // (removal_check); without one, by name, as before.
        luban::journal::Timed guardTimed("remove guard");
        RemovalCheck check;
        if (match && !match->version.empty()) {
            const auto storeRoot = match->storeRoot.empty()
                ? Config::paths().dataDir / "xpkgs" : match->storeRoot;
            check = removal_check(catalog, targetBare, match->canonicalName, match->version,
                storeRoot / package_store_name(match->namespaceName, match->name) / match->version);
        } else {
            for (auto& d : direct_dependents_of(catalog, targetBare)) {
                check.blockers.push_back({d.name, d.version, "linked", {}});
            }
        }

        if (!check.blockers.empty()) {
            log::error("{}@{} is required by {} installed package(s) in subos '{}':",
                       displayName, displayVersion, check.blockers.size(), subos);
            for (const auto& d : check.blockers) {
                if (d.reason == "unsatisfied") {
                    log::println("    {}@{}  runs it, and no other installed version meets {}",
                                 d.name, d.version, d.detail);
                } else if (!d.detail.empty()) {
                    log::println("    {}@{}  links it ({})", d.name, d.version, d.detail);
                } else {
                    log::println("    {}@{}", d.name, d.version);
                }
            }
            log::println("  remove those first, or re-run with --force to break the link "
                         "anyway.");

            nlohmann::json blockedPayload;
            blockedPayload["subos"] = subos;
            blockedPayload["name"] = displayName;
            blockedPayload["version"] = displayVersion;
            auto& arr = blockedPayload["required_by"] = nlohmann::json::array();
            for (const auto& d : check.blockers) {
                arr.push_back({{"name", d.name}, {"version", d.version},
                               {"reason", d.reason}});
            }
            stream.emit(DataEvent{"remove_blocked", blockedPayload.dump()});
            return 2;
        }
        for (const auto& a : check.allowed) {
            log::println("  {}@{} runs {} from PATH; {} remains", a.name, a.version,
                         targetBare, a.remaining);
        }
    }

    nlohmann::json planPayload;
    planPayload["subos"] = subos;
    planPayload["name"] = displayName;
    planPayload["version"] = displayVersion;
    stream.emit(DataEvent{"remove_plan", planPayload.dump()});

    if (!yes) {
        std::string suffix = displayVersion.empty()
            ? std::string{}
            : "@" + displayVersion;
        int rc = 0;
        if (!confirmed_or_refused_(
                stream, "confirm_remove",
                std::format("Remove {}{} from subos '{}' ?",
                            displayName, suffix, subos),
                "n",
                std::format("remove {}{} from subos '{}'",
                            displayName, suffix, subos),
                WhenNobodyCanAnswer::Refuse, &rc,
                std::format("xlings remove {} --subos {}{} -y", target, subos, force ? " --force" : ""))) {
            return rc;
        }
    }

    Installer installer(catalog);
    std::optional<luban::journal::Timed> uninstallTimed(std::in_place, "uninstall");
    auto result = installer.uninstall(resolveTarget, force);
    uninstallTimed.reset();
    if (!result) {
        log::error("uninstall failed: {}", result.error());
        return 1;
    }

    // Say what actually happened. Three shapes now, not two:
    //
    //   -- detachedOnly: another subos still pins this exact version.
    //      Deliberately keeps the registration and the payload — deleting
    //      them would break every other subos using them (#443, #422).
    //   -- hookFailure non-empty: the recipe's own uninstall() threw, but
    //      state (version DB, workspace binding, shim, payload) was
    //      withdrawn regardless. `--force` accepts that as done; without
    //      it, `remove` reports the failure and exits non-zero so a script
    //      does not treat a half-clean recipe as a quiet success.
    //   -- recipeUnavailable: no index could resolve this package's recipe
    //      at all, so nothing ran except the default removal op.
    int rc = 0;
    if (!result->hookFailure.empty()) {
        // First line only: the rest (a stack trace, a multi-line lua error)
        // belongs to the log the hook already wrote, not to a one-line fact.
        std::string firstLine = result->hookFailure;
        if (auto nl = firstLine.find('\n'); nl != std::string::npos) {
            firstLine = firstLine.substr(0, nl);
        }
        if (force) {
            diag::emit({
                .level   = diag::Level::Note,
                .code    = "xim.uninstall_hook_failed",
                .summary = std::format(
                    "{}@{}'s uninstall hook failed, but it is gone anyway "
                    "(--force)", displayName, displayVersion),
                .facts   = { { "hook error", firstLine } },
            });
        } else {
            diag::emit({
                .level   = diag::Level::Warn,
                .code    = "xim.uninstall_hook_failed",
                .summary = std::format(
                    "{}@{}'s uninstall hook failed", displayName, displayVersion),
                .facts   = {
                    { "hook error", firstLine },
                    { "state withdrawn", "yes" },
                },
                .actions = {
                    { "finish anyway",
                      std::format("xlings remove {} --force -y", target) },
                },
            });
            rc = 1;
        }
    }
    if (result->recipeUnavailable) {
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "xim.uninstall_recipe_unavailable",
            .summary = std::format(
                "no index provides {}'s recipe anymore; its registration "
                "and payload were removed directly", displayName),
        });
    }

    // Who keeps the payload: the uninstall's own answer, from the scan that
    // decided to keep it (one answerer; #749 reported "another subos still
    // uses it" while the deciding scan had found a project, which this one
    // could not name).
    std::vector<std::string> pinnedBy = result->detachedOnly ? result->keptFor : std::vector<std::string>{};
    std::erase(pinnedBy, subos);

    // The postcondition (design 2026-12-11 §5.6): the version is no longer registered in this
    // scope, whether or not its payload stays for another.
    {
        const std::array wants{view::transaction::Want{
            .package = displayName, .version = displayVersion, .payload = removedPayload, .registered = false}};
        if (const int settled = view::transaction::settle(view::transaction::check(wants), stream); settled != 0)
            rc = settled;
    }

    nlohmann::json summaryPayload;
    summaryPayload["subos"] = subos;
    summaryPayload["name"] = displayName;
    summaryPayload["version"] = displayVersion;
    summaryPayload["detached"] = result->detachedOnly;
    summaryPayload["pinned_by"] = pinnedBy;
    stream.emit(DataEvent{"remove_summary", summaryPayload.dump()});
    return rc;
}

// One target, one subos context (whatever Config's active-subos override
// currently points at). Handles the membership guard, DB-first version
// resolution (including `--all`), and dispatches to cmd_remove_resolved_
// once per version.
int cmd_remove_in_scope_(const std::string& target, bool yes,
                         EventStream& stream, bool force, bool all,
                         PackageCatalog& catalog) {
    // Resolve up-front so the prompt and summary can show the canonical
    // name + version + active subos. When the user did not pin a version,
    // prefer the active one — catalog.resolve_target's default is the
    // highest *declared* version, which may not be installed.
    std::string subos = Config::paths().activeSubos;
    bool payloadlessUninstallProven = false;

    // 0.4.19+: subos-membership guard.
    //
    // Pre-fix: in a fresh (or pruned) subos, `xlings remove gcc` would
    // reach the catalog, resolve to whatever version the recipe declared
    // as "default", attempt detach (no-op since gcc is not in this
    // subos's workspace), then succeed via the cross-subos refcount
    // path because gcc IS installed in some OTHER subos. Net effect:
    // confusing "✓ removed (subos: tmp)" output for a version the user
    // never had. Refuse early and tell them where the package actually
    // lives.
    {
        auto stripVer = [](const std::string& s) {
            auto at = s.find('@');
            return (at == std::string::npos) ? s : s.substr(0, at);
        };
        auto bareWithoutVer = stripVer(target);
        auto bareName = bareWithoutVer.substr(bareWithoutVer.rfind(':') + 1);

        const auto& ws  = Config::workspace();
        const auto& wsi = Config::workspace_installed();
        bool in_active    = ws.contains(bareName) && !ws.at(bareName).empty();
        bool in_installed = wsi.contains(bareName) && !wsi.at(bareName).empty();

        if (!in_active && !in_installed) {
            // Which subos(es) DO have this package? Computed first, because it
            // is what separates the two cases below.
            auto referencing = xlings::profile::find_subos_referencing(
                Config::paths().homeDir, bareName);
            std::erase(referencing, subos);

            if (!referencing.empty()) {
                // The case this guard was written for (0.4.19+): the package
                // lives in ANOTHER subos. Removing it here detaches rather
                // than removes, and the cross-subos refcount path would then
                // report "✓ removed (subos: tmp)" for a version the user never
                // had. Refuse, and say where it actually lives.
                //
                // NOT `xvm::not_in_subos`. That builder was written for "you
                // wanted to USE this", and 2026.8.22.1 reused it here for its
                // wording -- inheriting its ACTIONS, which end with
                //
                //     install it here   xlings install <name>
                //
                // offered to somebody who had just asked to remove it. The
                // last step out of a failed removal cannot be the inverse of
                // the request. The same condition is answered ~100 lines below
                // by `xim.remove_absent` with an action that fits, so the
                // reuse bought one wording at the price of two answerers.
                //
                // Same code as that one now, and the same shape: the fact says
                // where it lives, the actions stay on the verb the user typed.
                // Level Warn and exit 0 -- `remove` of something that is not
                // here is a no-op scripts re-run defensively, which is a
                // different contract from `use`.
                std::string where;
                for (const auto& n : referencing) {
                    if (!where.empty()) where += ", ";
                    where += n;
                }
                diag::emit({
                    .level   = diag::Level::Warn,
                    .code    = "xim.remove_absent",
                    .summary = std::format(
                        "{} is not installed in this subos ({}), so there is "
                        "nothing to remove", bareName,
                        subos.empty() ? "default" : subos),
                    .facts   = { { "installed in subos", where } },
                    .actions = {
                        { "see what is here", "xlings list" },
                        // The only next step the user plausibly wants, and it
                        // is a removal rather than an installation.
                        // The flag that names the subos, not `subos use`: the
                        // user asked to remove a package, not to change which
                        // subos their shell is in.
                        { "remove it there",
                          std::format("xlings remove {} --subos {}",
                                      bareName, referencing.front()) },
                        // Task 5: the scripted version of switching to each
                        // referencing subos and removing it there by hand.
                        { "remove it everywhere",
                          std::format("xlings remove {} --all-subos", bareName) },
                    },
                });
                return 0;
            }

            // No subos claims it. Ask the disk before concluding it is absent
            // -- the two workspace tables are bookkeeping, and a payload can
            // outlive them (openxlings/xlings#511).
            //
            // Answering "not installed" here while a payload sits in xpkgs/ is
            // not a harmless no-op: `install` treats a present payload
            // directory as already installed and skips the install AND its
            // config() hook. So `install -> remove (success) -> install` leaves
            // a package whose config() never runs again. That is the same
            // cascade that produced the aarch64 failure in #509, where an
            // unconfigured gcc payload emitted binaries carrying the packaging
            // machine's PT_INTERP and the error named the wrong file entirely.
            bool payloadOnDisk = false;
            {
                namespace fs = std::filesystem;
                const auto store = Config::paths().dataDir / "xpkgs";
                std::error_code pec;
                if (fs::is_directory(store, pec)) {
                    for (const auto& pkgDir : luban::platform::dir_entries(store)) {
                        if (!pkgDir.is_directory()) continue;
                        const auto storeName = pkgDir.path().filename().string();
                        auto marker = storeName.find("-x-");
                        if (marker == std::string::npos) continue;
                        if (storeName.substr(marker + 3) != bareName) continue;
                        for (const auto& verDir :
                             luban::platform::dir_entries(pkgDir.path())) {
                            if (!verDir.is_directory()) continue;
                            if (payload_has_content(verDir.path())) {
                                payloadOnDisk = true;
                                break;
                            }
                        }
                        if (payloadOnDisk) break;
                    }
                }
            }

            if (!payloadOnDisk) {
                // Nothing here is installed. The only question left is whether
                // this coordinate is a payloadless config whose uninstall hook
                // still has work to do -- and being unable to answer it is not
                // the same as answering "yes".
                //
                // What an unanswerable question MEANS depends on how the user
                // asked it, and these are two different questions:
                //
                //   `remove pkg`        -- "make sure pkg is gone". Scripts
                //       re-run this defensively, and a package whose recipe has
                //       left the index is as gone as it gets. Warn, exit 0.
                //       That is the convention the block below states.
                //   `remove pkg@9.9.9`  -- "remove THIS version". Nothing here
                //       has it and the index has never heard of it, so the
                //       coordinate itself is wrong. Say so and fail; reporting
                //       success would confirm a removal of something that
                //       cannot exist.
                const bool explicitVersion = target.contains('@');
                auto selected = catalog.resolve_target(
                    target, detect_platform());
                std::expected<bool, std::string> executable = false;
                if (selected) {
                    executable = selected_payloadless_config_has_uninstall_(
                        catalog, *selected, detect_platform());
                }
                if (!selected || !executable) {
                    const auto reason = selected ? executable.error()
                                                 : selected.error();
                    if (explicitVersion) {
                        stream.emit(ErrorEvent{
                            .code = reason.contains("ambiguous")
                                ? ErrorCode::InvalidInput
                                : ErrorCode::NotFound,
                            .message = reason,
                            .recoverable = true,
                            .hint = "verify the package coordinate, or drop "
                                    "the version to remove whatever is installed",
                        });
                        return 1;
                    }
                    // warn-ok: no version was named and nothing is registered: nothing would be removed either way
                    log::warn("xlings: cannot inspect an uninstall recipe for "
                              "'{}' ({}); treating it as absent",
                              target, reason);
                }
                if (executable && *executable) {
                    payloadlessUninstallProven = true;
                    log::info("{}@{} has an executable payloadless config "
                              "uninstall; running it",
                              selected->canonicalName, selected->version);
                } else {
                    // A user's view: what the system provides is root's to
                    // remove, for everyone (design 2026-10-20 §4.3).
                    if (const auto& paths = Config::paths(); !paths.systemLayer.empty())
                        if (auto physical = home::domain_producer_source::persisted_home(paths.systemLayer))
                            if (auto system = home::layers::read_source_snapshot(*physical);
                                system && system->workspace.active.contains(bareName)) {
                                diag::emit({
                                    .level   = diag::Level::Warn,
                                    .code    = "xim.remove_system",
                                    .summary = std::format("{} is the system's: you have no choice of your own to take back",
                                                           bareName),
                                    .actions = { { "remove it for every user", std::format("sudo xlings remove {}", bareName) } },
                                });
                                return 0;
                            }
                    // Genuinely absent. Here the "remove what isn't there is
                    // success" convention is right (S4 of
                    // remove_multi_version_test.sh asserts exit 0 and no
                    // `removed.*subos` summary), so keep it -- with a visible
                    // diagnostic, and without breaking scripts that re-run
                    // `remove` defensively.
                    diag::emit({
                        .level   = diag::Level::Warn,
                        .code    = "xim.remove_absent",
                        .summary = std::format(
                            "{} is not installed in this subos ({}), so there "
                            "is nothing to remove", bareName,
                            subos.empty() ? "default" : subos),
                        .actions = { { "see what is here", "xlings list" } },
                    });
                    return 0;
                }
            }

            if (payloadOnDisk) {
                // The fact, not the outcome: whether the payload goes is
                // decided by who else uses it, and the summary says which.
                // warn-ok: says why a payload with no registration is removed
                log::warn("xlings: '{}' is not registered in subos '{}', but a "
                          "payload is on disk; removing what is left of it here",
                          bareName, subos.empty() ? "default" : subos);
            }
        }
    }

    // DB-first resolution of which version(s) to act on. `resolve_target`
    // (inside cmd_remove_resolved_) is used only for the display name and
    // the payload-on-disk check from here on -- a recipe that has left every
    // index must not block a removal the version DB alone can already do
    // (openxlings/xlings#578).
    std::vector<std::string> resolveTargets;
    // A version as the database keys it ("luban:2026.10.18.1" for a package
    // of another namespace than the default) names the package's namespace,
    // not the version's: the target takes the namespace, the version the rest.
    auto targetAt = [&](const std::string& key) {
        auto [ns, ver] = xvm::parse_ns_version(key);
        if (ns.empty()) return target + "@" + key;
        const bool named = target.find(':') != std::string::npos;
        return (named ? target : ns + ":" + target) + "@" + ver;
    };
    if (target.find('@') != std::string::npos) {
        resolveTargets = { target };
    } else {
        auto bareName = target.substr(target.rfind(':') + 1);

        if (all) {
            // `--all`: every version this target has in the DB, highest
            // first, each going through the full pipeline below.
            const auto db = Config::versions();
            const auto* vinfo = xvm::get_vinfo(db, bareName);
            std::vector<std::string> versions;
            if (vinfo) {
                for (const auto& [v, _] : vinfo->versions) versions.push_back(v);
                version_order::sort_desc(versions);
            }
            if (versions.empty()) {
                // Nothing registered under this name -- fall through to the
                // ordinary single-shot path so the payloadless-config /
                // absent handling above still decides the outcome.
                resolveTargets = { target };
            } else {
                for (const auto& v : versions) {
                    resolveTargets.push_back(targetAt(v));
                }
            }
        } else {
            // `remove <name>` with several versions installed here: SAY SO.
            //
            // This started as a refusal -- list the candidates, exit 2, on the
            // reasoning that in every error `remove` raises about multi-version
            // state the active binding is not the version being complained about.
            // E2E-13 killed it, and was right to: `remove <pkg>` taking the active
            // version and re-pointing the binding at the highest survivor is a
            // documented, tested contract (docs/bugfixes/2026-04-25-...), and
            // "run it three times to clear three versions" is a loop people write.
            // The evidence behind the refusal came from the ERROR paths of #541 ②;
            // generalising it to the ordinary path was not supported by it.
            //
            // What survives is the half that was actually missing: the user cannot
            // see that this package has other versions here, or how to name them.
            // Same move as the entry binary in this release -- ANNOUNCE the
            // divergence, do not refuse it -- and consistency with that is most of
            // the argument.
            //
            // `--force` is exempt: the xpkg hook path (pkgmanager.remove) passes it
            // precisely because a recipe swapping a provider mid-install has
            // already reasoned about what it replaces, and an extra paragraph in
            // the middle of an install helps nobody.
            if (!force) {
                const auto& wsi = Config::workspace_installed();
                if (auto it = wsi.find(bareName);
                    it != wsi.end() && it->second.size() > 1) {
                    auto versions = it->second;
                    version_order::sort_desc(versions);
                    log::warn("'{}' has {} versions installed in subos '{}'; this "
                              "removes the ACTIVE one only",
                              bareName, versions.size(), subos);
                    for (const auto& v : versions) {
                        // warn-ok: the list of what the user may name next
                        log::warn("  xlings remove {}@{}", target, v);
                    }
                }
            }

            auto active = xvm::get_active_version(
                Config::effective_workspace(), bareName);
            // Fall back to the DB when the active binding has been cleared
            // (or never set -- #578: a record with no active binding at
            // all). The catalog's default version pick is the recipe's
            // highest *declared* version, which may not match what's on
            // disk; picking from the xvm DB instead anchors the resolution
            // to reality. Only silently, though, when there is exactly one
            // candidate -- with several and no active binding, which one
            // the user means is a real question, not a default to guess.
            if (active.empty()) {
                // The database has to outlive the pointer into it.
                // Config::versions() returns by VALUE, so passing the call
                // directly to get_vinfo() handed back a pointer into a
                // temporary that died at the end of that full expression --
                // and the next line read it. Use-after-free: `xlings remove
                // glibc` on a home where glibc is registered but not active
                // SIGSEGV'd on the released musl-static build and threw
                // bad_alloc on a glibc one, from pick_highest_version
                // walking a map that was gone.
                //
                // Reported 2026-07-28; reproduces identically on 2026.7.27.2,
                // .3 and .4, so it is as old as this fallback.
                const auto db = Config::versions();
                const auto* vinfo = xvm::get_vinfo(db, bareName);
                if (vinfo && !vinfo->versions.empty()) {
                    if (vinfo->versions.size() == 1) {
                        active = vinfo->versions.begin()->first;
                    } else {
                        std::vector<std::string> versions;
                        for (const auto& [v, _] : vinfo->versions) {
                            versions.push_back(v);
                        }
                        version_order::sort_desc(versions);
                        log::error(
                            "'{}' has {} versions installed in subos '{}' and "
                            "none is active; say which one",
                            bareName, versions.size(), subos);
                        for (const auto& v : versions) {
                            log::println("  xlings remove {}@{}", target, v);
                        }
                        log::println(
                            "  or remove all of them: xlings remove {} --all",
                            target);
                        return 2;
                    }
                }
            }
            resolveTargets = { active.empty() ? target : targetAt(active) };
        }
    }

    int rc = 0;
    for (const auto& resolveTarget : resolveTargets) {
        int one = cmd_remove_resolved_(target, resolveTarget, yes, stream,
                                       force, catalog, subos,
                                       payloadlessUninstallProven);
        if (one != 0) rc = one;
    }
    return rc;
}

int cmd_remove_older_than(const std::string& name, const std::string& threshold,
                          bool yes, bool dryRun, EventStream& stream) {
    namespace fs = std::filesystem;
    if (name.find('@') != std::string::npos) {
        log::error("--older-than takes a package name, not a version: {}", name);
        return 1;
    }
    if (!semver::parse(threshold)) {
        log::error("--older-than needs a version, got '{}'", threshold);
        return 1;
    }
    // Held while deciding; each removal below takes it again (cmd_remove),
    // and a lock is not re-entrant.
    std::optional<xvm::StateLock> stateLock;
    if (auto lock = xvm::acquire_state_lock(Config::paths().homeDir); lock) {
        stateLock.emplace(std::move(*lock));
    } else {
        log::error("{}", lock.error());
        return 1;
    }
    Config::reload_state();
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;
    const auto bareName = name.substr(name.rfind(':') + 1);

    // The candidates: every registered version strictly older than the bound.
    std::vector<std::string> candidates;
    std::vector<std::pair<std::string, std::string>> keep;  // version, why
    std::map<std::string, std::string> coordinate;          // version -> ns:name@version
    const auto target_of = [&](const std::string& v) {
        auto it = coordinate.find(v);
        return it != coordinate.end() ? it->second : std::format("{}@{}", name, v);
    };
    {
        const auto db = Config::versions();
        if (const auto* vinfo = xvm::get_vinfo(db, bareName)) {
            // Keys carry the namespace of a non-default index ("fixture:1.0.0").
            for (const auto& [key, _] : vinfo->versions) {
                const auto v = xvm::strip_namespace(key);
                if (!semver::parse(v)) { keep.push_back({v, "not a version"}); continue; }
                if (semver::compare(v, threshold) >= 0) continue;
                candidates.push_back(v);
                if (auto colon = key.find(':'); colon != std::string::npos) {
                    coordinate[v] = std::format("{}:{}@{}", key.substr(0, colon), bareName, v);
                }
            }
        }
    }
    if (candidates.empty()) {
        log::println("{}: nothing installed is older than {}", bareName, threshold);
        return 0;
    }
    version_order::sort_desc(candidates);

    // What is still in use, and where each candidate is installed.
    std::vector<std::string> unreadable;
    const auto snapshots = profile::load_subos_snapshots(Config::paths().homeDir, &unreadable);
    std::map<std::string, std::string> inUse;                    // version -> why
    std::map<std::string, std::vector<std::string>> installedIn; // version -> subos
    for (const auto& snap : snapshots) {
        auto active = xvm::strip_namespace(xvm::get_active_version(snap.workspace.active, bareName));
        if (!active.empty()) inUse.try_emplace(active, std::format("active in subos '{}'", snap.name));
        if (auto it = snap.workspace.installed.find(bareName); it != snap.workspace.installed.end()) {
            for (const auto& v : it->second) installedIn[xvm::strip_namespace(v)].push_back(snap.name);
        }
    }
    // The projects this home knows (#708). One that is gone -- its directory
    // or its state file -- uses nothing: its entry is derived state, dropped
    // and said so. One whose state cannot be read is not "uses nothing"
    // ("could not read" is never "empty"): what it uses is unknown, so the
    // command stops before removing anything.
    std::vector<std::string> gone;
    for (const auto& root : Config::known_projects()) {
        const auto statePath = view::ProjectPlace{root}.state_file();
        std::error_code ec;
        if (!fs::exists(statePath, ec) && !ec) {
            gone.push_back(root.string());
            if (!dryRun) Config::forget_known_project(root);
            continue;
        }
        nlohmann::json state(nlohmann::json::value_t::discarded);
        try {
            state = nlohmann::json::parse(luban::platform::read_file_to_string(statePath.string()), nullptr, false);
        } catch (const std::exception&) {}
        if (state.is_discarded() || !state.is_object()) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::InvalidInput,
                .message = std::format("the state of project {} cannot be read ({}): what it uses is unknown, "
                                       "so nothing was removed", root.string(), statePath.string()),
                .recoverable = true,
                .hint = std::format("repair {} (or delete the project's .xlings directory), then run this again",
                                    statePath.string()),
            });
            return 1;
        }
        if (!state.contains("workspace")) continue;
        auto active = xvm::strip_namespace(xvm::get_active_version(
            xvm::subos_workspace_from_json(state["workspace"]).active, bareName));
        if (!active.empty()) inUse.try_emplace(active, std::format("used by project {}", root.string()));
    }
    if (!gone.empty()) {
        log::println("{} known project(s) no longer exist{}: {}", gone.size(),
                     dryRun ? " (they would be forgotten)" : " and were forgotten",
                     gone.size() <= 3 ? [&] { std::string l; for (const auto& g : gone) l += (l.empty() ? "" : ", ") + g; return l; }()
                                      : std::format("{}, and {} more", gone.front(), gone.size() - 1));
    }
    if (xvm::is_xlings_binary(bareName)) {
        inUse.try_emplace(std::string(Info::VERSION), "the running xlings");
    }

    struct Going { std::string version; fs::path dir; destructive_log::Size size; };
    std::vector<Going> going;
    for (const auto& v : candidates) {
        if (!unreadable.empty()) {
            keep.push_back({v, std::format("subos '{}' is unreadable", unreadable.front())});
        } else if (auto it = inUse.find(v); it != inUse.end()) {
            keep.push_back({v, it->second});
        } else {
            auto match = catalog.resolve_target(target_of(v), detect_platform());
            fs::path dir;
            if (match) {
                const auto store = match->storeRoot.empty()
                    ? Config::paths().dataDir / "xpkgs" : match->storeRoot;
                dir = store / package_store_name(match->namespaceName, match->name) / v;
            }
            going.push_back({v, dir, dir.empty() ? destructive_log::Size{} : destructive_log::measure(dir)});
        }
    }
    // A dependent that links one of them keeps it -- asked in every subos it is
    // installed in, with the whole batch counted as gone.
    std::vector<std::string> goingVersions;
    for (const auto& g : going) goingVersions.push_back(g.version);
    std::erase_if(going, [&](const Going& g) {
        if (g.dir.empty()) return false;
        auto where = installedIn[g.version];
        if (where.empty()) where.push_back(std::string{});
        for (const auto& subosName : where) {
            ScopedSubosOverride scope(subosName);
            auto check = removal_check(catalog, bareName, {}, g.version, g.dir, goingVersions);
            if (!check.blockers.empty()) {
                const auto& b = check.blockers.front();
                keep.push_back({g.version, b.reason == "linked"
                    ? std::format("linked by {}@{}", b.name, b.version)
                    : std::format("{}@{} needs {}", b.name, b.version, b.detail)});
                std::erase(goingVersions, g.version);
                return true;
            }
        }
        return false;
    });

    std::uintmax_t total = 0;
    for (const auto& g : going) total += g.size.bytes;
    version_order::sort_desc(goingVersions);

    nlohmann::json plan;
    plan["name"] = bareName;
    plan["older_than"] = threshold;
    plan["dry_run"] = dryRun;
    plan["bytes"] = total;
    plan["remove"] = nlohmann::json::array();
    for (const auto& g : going) plan["remove"].push_back({{"version", g.version}, {"bytes", g.size.bytes}});
    plan["keep"] = nlohmann::json::array();
    for (const auto& [v, why] : keep) plan["keep"].push_back({{"version", v}, {"reason", why}});
    stream.emit(DataEvent{"remove_plan", plan.dump()});

    log::println("{}: {} version(s) older than {} ({})", bareName, going.size(), threshold,
                 destructive_log::human_bytes(total));
    for (const auto& g : going) {
        log::println("  remove  {:<20} {}", g.version, destructive_log::human_bytes(g.size.bytes));
    }
    for (const auto& [v, why] : keep) log::println("  keep    {:<20} {}", v, why);
    if (going.empty() || dryRun) return 0;

    if (!yes) {
        int rc = 0;
        if (!confirmed_or_refused_(stream, "confirm_remove",
                std::format("Remove {} version(s) of {} ({})?", going.size(), bareName,
                            destructive_log::human_bytes(total)),
                "n",
                std::format("remove {} version(s) of {} older than {}", going.size(),
                            bareName, threshold),
                WhenNobodyCanAnswer::Refuse, &rc,
                std::format("xlings remove {} --older-than {} -y", bareName, threshold))) {
            return rc;
        }
    }

    int rc = 0;
    stateLock.reset();
    for (const auto& g : going) {
        auto where = installedIn[g.version];
        if (where.empty()) where.push_back(std::string{});
        int one = 0;
        for (const auto& subosName : where) {
            one = cmd_remove(target_of(g.version), /*yes=*/true, stream,
                             /*force=*/false, /*all=*/false, subosName);
            if (one != 0) break;
        }
        if (one != 0) { rc = one; continue; }
        destructive_log::record({.op = "package-remove", .path = g.dir,
                                 .bytes = g.size.bytes, .files = g.size.files,
                                 .confirmedBy = yes ? "-y" : "terminal",
                                 .detail = "--older-than " + threshold});
    }
    return rc;
}

int cmd_remove_impl_(const std::string& target, bool yes, EventStream& stream,
                     bool force, bool all, std::optional<std::string> subosScope);

int cmd_remove(const std::string& target, bool yes, EventStream& stream,
               bool force, bool all, std::optional<std::string> subosScope) {
    const int rc = cmd_remove_impl_(target, yes, stream, force, all, std::move(subosScope));
    emit_scope_repairs_(stream);
    // A runtime removed: the home's runtime moves to what it still has
    // (part 3 §4), so nothing bound through <home>/abi names a payload gone.
    auto bare = target.substr(0, target.find('@'));
    if (const auto colon = bare.find(':'); colon != std::string::npos) bare = bare.substr(colon + 1);
    if (abi::is_runtime(bare))
        if (auto moved = abi::refresh(Config::paths().homeDir, std::format("remove {}", target)); moved)
            for (const auto& w : moved->what) log::info("runtime {}", w);
    return rc;
}

int cmd_remove_impl_(const std::string& target, bool yes, EventStream& stream,
                     bool force, bool all, std::optional<std::string> subosScope) {
    // Serialize against any other xlings mutating this home, then re-read
    // state under the lock: Config loaded it at process start, outside the
    // lock, so acting on that snapshot is how two commands lose each other's
    // work. See xvm/lock.cppm.
    auto stateLock = xvm::acquire_state_lock(Config::paths().homeDir);
    if (!stateLock) {
        log::error("{}", stateLock.error());
        return 1;
    }

    // An emulated build installs emulated packages -- correctly, since they
    // have to match this process's ABI, and slowly, since every one of them
    // then runs under Rosetta / WOW64 / qemu. The user is the only one who can
    // decide to switch, and cannot decide if nobody says it. Said at install
    // time because that is when the cost is being incurred.
    if (luban::platform::is_emulated()) {
        // warn-ok: a fact about this machine, said once; nothing is decided by it
        log::warn("this xlings is a {} build running on {} hardware; packages "
                  "will match the build, not the machine. A native {} release "
                  "avoids the emulation.",
                  luban::platform::build().arch, luban::platform::host().arch,
                  luban::platform::host().str());
    }
    Config::reload_state();

    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    auto stripVer = [](const std::string& s) {
        auto at = s.find('@');
        return (at == std::string::npos) ? s : s.substr(0, at);
    };
    auto bareWithoutVer = stripVer(target);
    auto bareName = bareWithoutVer.substr(bareWithoutVer.rfind(':') + 1);

    // Which subos(es) this removal acts on. "" is the sentinel for "current,
    // no override" -- the common case, and the one every pre-existing
    // contract (remove_multi_version_test.sh and friends) is written
    // against, so it takes the exact code path it always did.
    std::vector<std::string> subosNames;
    if (subosScope && *subosScope == "*") {
        // `--all-subos`: every subos that actually references the target.
        subosNames = xlings::profile::find_subos_referencing(
            Config::paths().homeDir, bareName);
        // Nothing references it anywhere -- stay on the ordinary path so
        // the usual "nothing to remove" diagnostic fires instead of this
        // flag silently doing nothing.
        if (subosNames.empty()) subosNames.push_back(std::string{});
    } else if (subosScope && !subosScope->empty()) {
        // `--subos NAME`: exactly that one, whether or not it currently has
        // the target -- the membership guard inside the scope decides that.
        subosNames = { *subosScope };
    } else if (!subosScope) {
        // Neither flag: stay on the current subos, UNLESS the target is
        // absent here, present elsewhere, and the caller already said `-y`
        // -- i.e. is not going to be asked a question about a subos it
        // never named. Interactively (no `-y`), the membership guard's
        // "remove it everywhere" action below is the manual equivalent.
        const auto& ws  = Config::workspace();
        const auto& wsi = Config::workspace_installed();
        bool inActive    = ws.contains(bareName) && !ws.at(bareName).empty();
        bool inInstalled = wsi.contains(bareName) && !wsi.at(bareName).empty();
        if (!inActive && !inInstalled && yes) {
            auto referencing = xlings::profile::find_subos_referencing(
                Config::paths().homeDir, bareName);
            std::erase(referencing, Config::paths().activeSubos);
            if (!referencing.empty()) subosNames = referencing;
        }
        if (subosNames.empty()) subosNames.push_back(std::string{});
    } else {
        // subosScope holds "" explicitly: current only.
        subosNames.push_back(std::string{});
    }

    int rc = 0;
    for (const auto& name : subosNames) {
        ScopedSubosOverride scope(name);
        int one = cmd_remove_in_scope_(target, yes, stream, force, all, catalog);
        if (one != 0) rc = one;
    }
    return rc;
}

ScopedSubosOverride::ScopedSubosOverride(std::string name)
        // The project's own subos (`--subos _` inside a project) is the scope
        // this command already acts on: no override, or the home's `subos/_`
        // would be read in its place.
        : active_(!name.empty() && !Config::names_project_subos(name)) {
    if (!active_) return;
    // Both, and that is not belt-and-braces: the override is what
    // recomputes Config's cached paths/workspace, and XLINGS_ACTIVE_SUBOS is
    // what the activation path re-reads for itself. Same pairing subos.cpp
    // uses for the same reason.
    prevEnv_ = utils::get_env_or_default("XLINGS_ACTIVE_SUBOS");
    luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", name);
    prevOverride_ = Config::set_active_subos_override(std::move(name));
    // No second reload here any more.
    //
    // This used to ask for one because `set_active_subos_override`'s own reload
    // read the OLD `paths_.activeSubos` -- it loaded the workspace before
    // recomputing which subos that even meant. That was the same defect as
    // #582/#604 wearing a different face, and the compensation was a second
    // answerer to "is the workspace fresh": it made two independent answers
    // more likely to agree instead of removing one of them.
    //
    // `load_global_workspace_` now resolves through `global_subos_name_()`,
    // which puts `activeSubosOverride_` first, so the reload inside
    // `set_active_subos_override` already reads the subos this guard just
    // selected.
}

ScopedSubosOverride::~ScopedSubosOverride() {
    if (!active_) return;
    // Mirror the ENTRY order, not its reverse: the env var goes back first.
    // `set_active_subos_override(prevOverride_)` falls through to reading
    // XLINGS_ACTIVE_SUBOS whenever prevOverride_ is empty (the common case --
    // there was no override before this guard), so that read has to already
    // see the restored value. Restoring the override first would resolve
    // against the env var THIS GUARD is still holding, landing back on the
    // subos being left instead of the one being returned to.
    //
    // This destructor is implicitly `noexcept` (no exception-specifier says
    // otherwise), but everything it calls can throw. A restore failure
    // during stack unwinding must not escalate to `std::terminate` -- the
    // caller is already handling (or propagating) some other failure, and
    // losing the whole process over "couldn't restore which subos is
    // active" would replace a recoverable state with an unrecoverable one.
    //
    // No explicit reload here either: `set_active_subos_override` reloads
    // internally whenever the override actually changes, and when it does not
    // change the restored env var cannot alter the answer -- both
    // `global_subos_name_()` and `resolve_subos_scope_()` consult the override
    // FIRST. The explicit call was a duplicate of the inner one.
    try {
        luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", prevEnv_);
        (void)Config::set_active_subos_override(prevOverride_);
    } catch (const std::exception& e) {
        log::debug("ScopedSubosOverride: restore failed: {}", std::string(e.what()));
    } catch (...) {
        log::debug("ScopedSubosOverride: restore failed (unknown exception)");
    }
}

int cmd_search(const std::string& keyword, EventStream& stream, const std::string& category) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    auto results = catalog.search(keyword, detect_platform());
    nlohmann::json itemsJson = nlohmann::json::array();
    // What a program reads (Luban's quick start: the desktops to offer): the
    // same matches with what each is, beside the list a person reads.
    nlohmann::json packages = nlohmann::json::array();
    for (auto& match : results) {
        auto pkg = catalog.load_package(match);
        if (!category.empty() && (!pkg || std::ranges::find(pkg->categories, category) == pkg->categories.end()))
            continue;
        std::string desc = pkg ? pkg->description : "";
        itemsJson.push_back({match.canonicalName, desc});
        nlohmann::json item{{"package", match.canonicalName}, {"namespace", match.namespaceName}, {"name", match.name},
                            {"version", match.version}, {"index", match.repoName}, {"description", desc},
                            {"categories", pkg ? nlohmann::json(pkg->categories) : nlohmann::json::array()}};
        if (pkg) {
            item["status"] = status_name_(pkg->status);
            item["archs"] = pkg->archs;
            item["keywords"] = pkg->keywords;
            if (auto ext = extensions_json_(*pkg); !ext.empty()) item["extensions"] = std::move(ext);
        }
        if (!match.passedOver.empty()) item["passed_over"] = match.passedOver;
        packages.push_back(std::move(item));
    }
    if (itemsJson.empty()) {
        if (category.empty()) log::println("no packages found matching '{}'", keyword);
        else log::println("no packages in category '{}'{}", category, keyword.empty() ? "" : " matching '" + keyword + "'");
        return 0;
    }
    stream.emit(DataEvent{"packages", packages.dump()});
    nlohmann::json searchPayload;
    searchPayload["title"] = std::string(i18n::tr("Search results:"));
    searchPayload["items"] = std::move(itemsJson);
    searchPayload["numbered"] = true;
    stream.emit(DataEvent{"styled_list", searchPayload.dump()});
    return 0;
}

int cmd_list(const std::string& filter, EventStream& stream, bool all) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    const auto inventoryFilter = filter.empty()
        ? std::optional<std::string_view>{}
        : std::optional<std::string_view>{filter};
    auto installed = collect_inventory(catalog, all, inventoryFilter);

    // `--all` walks every subos under the home; one that a hand-edit left
    // unreadable is silently skipped by load_subos_snapshots() (see
    // FindingKind::SubosUnreadable in `self doctor` for the same fact told in
    // more detail) -- but a listing that just leaves it out, with no line
    // saying so, reads as "that subos has nothing installed" instead of "we
    // could not read it".
    if (all) {
        std::vector<std::string> unreadableSubos;
        profile::load_subos_snapshots(Config::paths().homeDir, &unreadableSubos);
        if (!unreadableSubos.empty()) {
            std::string names;
            for (const auto& n : unreadableSubos) {
                if (!names.empty()) names += ", ";
                names += n;
            }
            diag::emit({
                .level   = diag::Level::Note,
                .code    = "xim.subos_unreadable",
                .summary = std::format(
                    "{} subos could not be read and are not shown here: {}",
                    unreadableSubos.size(), names),
                .actions = { { "see why", "xlings self doctor" } },
            });
        }
    }

    // A user's view lists what the system provides too, marked (design
    // 2026-10-20 §4.3): every package the system uses that the view has not
    // chosen otherwise -- the packages behind the system's active programs.
    std::vector<std::pair<std::string, std::string>> systemRows;   // package@version, its description
    std::set<std::string> systemProvided;                           // packages the system's programs come from
    if (const auto& paths = Config::paths(); !paths.systemLayer.empty())
        if (auto physical = home::domain_producer_source::persisted_home(paths.systemLayer))
            if (auto system = home::layers::read_source_snapshot(*physical)) {
                std::set<std::string> seen;
                for (const auto& m : installed) seen.insert(m.canonicalName);
                const auto& own = Config::effective_workspace();
                for (const auto& [target, key] : system->workspace.active) {
                    if (own.contains(target)) continue;
                    const auto owner = xvm::recorded_owner(system->versions, target, key);
                    if (!owner) continue;
                    const auto canonical = owner->canonical();
                    const auto name = canonical.substr(0, canonical.rfind('@'));
                    systemProvided.insert(name);
                    if (!filter.empty() && name.find(filter) == std::string::npos) continue;
                    if (!seen.insert(name).second) continue;
                    systemRows.emplace_back(canonical, std::string{});
                }
                std::ranges::sort(systemRows);
            }

    // The record (interface-ndjson-v1 §7, design 2026-12-11 §6.3): what the rows below are rendered
    // from, emitted first. `--json` prints it.
    nlohmann::json record{{"scope", scope_record_()}, {"packages", nlohmann::json::array()}};
    if (installed.empty() && systemRows.empty()) {
        stream.emit(DataEvent{"installed_packages", record.dump()});
        if (all) {
            log::println("no installed packages found");
        } else {
            log::println("no packages installed in current subos");
            log::println("  hint: `xlings list --all` to see globally-installed packages");
        }
        return 0;
    }

    // Installed is not the same question as usable.
    //
    // `installed[]` and the active selection are two different tables, and a
    // package can sit in the first without appearing in the second — a group
    // whose activation was withheld at install time, or a `remove` that took
    // out the active version and found no coherent replacement. Such a package
    // has no shim, so its commands are not on PATH, and until now this list
    // rendered it identically to a working one. The user then meets the
    // failure through whatever tried to run it, in an error message that names
    // the missing command and never names xlings.
    const auto& ws = Config::effective_workspace();
    const auto& db = Config::versions();

    // Does this ROW's version serve the name, or does some other version?
    //
    // A row is a (package, version) pair, so "is the name active" is the wrong
    // question whenever more than one version is installed: llvm 20.1.7 and
    // 22.1.8 both register `llvm`, and asking only whether `llvm` is active
    // leaves the 22.1.8 row looking exactly like the 20.1.7 one that is
    // actually serving. Compare against the release the active version belongs
    // to, not against the member version, because a member of a release
    // carries its own version string (node's `npm` is at `node-24.15.0`).
    const auto served_by_this_row = [&](std::string_view program,
                                        const std::string& rowVersion) {
        const auto it = ws.find(std::string(program));
        if (it == ws.end() || it->second.empty()) return false;
        std::string release = it->second;
        if (const auto* vd = xvm::get_vdata(db, std::string(program), release);
            vd && vd->bindingGroup) {
            release = vd->bindingGroup->rootVersion;
        }
        return release == rowVersion
            || xvm::strip_namespace(release) == rowVersion;
    };

    nlohmann::json listItems = nlohmann::json::array();
    for (auto& match : installed) {
        std::string desc = match.description;
        // Asked of the programs the recipe declares, not of the package name:
        // the package is `mcpp-short-cmd`, the xvm targets are `madd`,
        // `mbuild`, … and the package name is never one of them. A package
        // that declares nothing runnable (a library, a release anchor) has no
        // active version to lack, so it is never flagged — the same
        // `package.programs` promise installer.cppm:1847 verifies.
        //
        // LIMIT: a recipe that declares no `programs` is never marked, because
        // nothing records which xvm targets a package version registered —
        // that mapping exists only in the recipe. Measured: `binutils` and
        // `gcc` declare theirs and are marked; `llvm` declares none and is
        // not, though `self doctor` reports it by release. This is a floor,
        // not full coverage, and the fix is in the recipe.
        std::string status;
        if (!match.degradedReason.empty()) {
            status = "degraded: " + match.degradedReason;
        } else if (!match.active && !match.programs.empty()
            && std::ranges::none_of(match.programs,
                [&](std::string_view program) {
                    return served_by_this_row(program, match.version);
                })) {
            status = "inactive";
        }
        // Which subos a row belongs to is the whole reason `--all` exists, and
        // the inventory has always carried it. Without it the wider listing is
        // a flat set of names with no way to tell where any of them lives.
        if (all && !match.suboses.empty()) {
            std::string where;
            for (const auto& subos : match.suboses) {
                if (!where.empty()) where += ", ";
                where += subos;
            }
            status += status.empty() ? "" : " \u00b7 ";
            status += "in " + where;
        }
        // The version in effect because the scope's declaration says so (XT-8): `info` names the file.
        // A declaration names a package (its workspace key), or one of its programs.
        const auto bareName = match.canonicalName.substr(match.canonicalName.find(':') + 1);
        if (Config::declared_version(bareName) == match.version
            || std::ranges::any_of(match.programs, [&](std::string_view program) {
                   return Config::declared_version(program) && served_by_this_row(program, match.version);
               })) {
            status += status.empty() ? "" : " \u00b7 ";
            status += "declared";
        }
        // The view sees the system's store: a package it has not chosen
        // itself is the system's (its programs are not in the view's own scope).
        if (systemProvided.contains(match.canonicalName)
            && std::ranges::none_of(match.programs, [&](std::string_view program) { return ws.contains(std::string(program)); }))
            status = match.degradedReason.empty() ? std::string("system") : status + " \u00b7 system";
        listItems.push_back({match.canonicalName + "@" + match.version,
                             desc, status});
        nlohmann::json row{{"package", match.canonicalName}, {"namespace", match.namespaceName},
                           {"name", match.name}, {"version", match.version}, {"programs", match.programs},
                           {"subos", match.suboses}};
        if (!match.programs.empty())
            row["active"] = std::ranges::any_of(match.programs, [&](std::string_view program) {
                return served_by_this_row(program, match.version);
            });
        if (!match.degradedReason.empty()) row["degraded"] = match.degradedReason;
        if (status.find("declared") != std::string::npos) row["declared"] = true;
        if (status.starts_with("system") || status.ends_with("system")) row["system"] = true;
        record["packages"].push_back(std::move(row));
    }
    for (const auto& [coordinate, desc] : systemRows) {
        listItems.push_back({coordinate, desc, "system"});
        const auto at = coordinate.rfind('@');
        const auto package = coordinate.substr(0, at);
        const auto colon = package.find(':');
        record["packages"].push_back({{"package", package},
                                      {"namespace", colon == std::string::npos ? std::string() : package.substr(0, colon)},
                                      {"name", package.substr(colon == std::string::npos ? 0 : colon + 1)},
                                      {"version", coordinate.substr(at + 1)}, {"system", true}});
    }
    stream.emit(DataEvent{"installed_packages", record.dump()});
    nlohmann::json listPayload;
    listPayload["title"] = std::string(all
        ? i18n::tr("Installed packages (all subos):")
        : i18n::tr("Installed packages (current subos):"));
    listPayload["items"] = std::move(listItems);
    listPayload["numbered"] = true;
    stream.emit(DataEvent{"styled_list", listPayload.dump()});
    if (systemRows.empty()) log::println("total: {} installed", installed.size());
    else log::println("total: {} installed, {} of them the system's", installed.size() + systemRows.size(), systemRows.size());
    return 0;
}

// What a payload is, in two independent facts (protocol 1.11; mcpp design
// 2026-10-17 D1):
//
//   complete  it is there, holds something and records no failure -- its
//             integrity, nothing else;
//   current   its recorded revision is the recipe's (a payload installed
//             before revisions were stamped answers to any);
//
// and the verdict a client acts on: `usable` = complete, and recorded at or
// above the recipe's `floor` (unrecorded counts as usable). 1.10 folded
// `current` into `complete`, so a client could not tell an old payload from
// a broken one and replaced llvm, gcc and glibc on a user's next build for
// revisions that changed nothing they used.
nlohmann::json payload_state_(const std::filesystem::path& dir, int recipeRevision, int floor) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const bool there = !dir.empty() && fs::is_directory(dir, ec);
    const bool linked = there && luban::platform::dir_link_target(dir).has_value();
    const int installed = there ? stamped_revision(dir) : kRevisionUnrecorded;
    const bool complete = there && payload_has_content(dir) && !stamped_incomplete(dir);
    const bool current = complete && !payload_revision_verdict(dir, recipeRevision).stale;
    const int bound = std::clamp(floor, 0, std::max(recipeRevision, 0));
    const bool usable = complete && (installed == kRevisionUnrecorded || installed >= bound);
    return {{"payload_dir", dir.empty() ? std::string{} : dir.lexically_normal().string()},
            {"origin", !there ? "absent" : linked ? "upstream" : "local"},
            {"installed_revision", installed == kRevisionUnrecorded ? nlohmann::json() : nlohmann::json(installed)},
            {"floor", bound},
            {"complete", complete},
            {"usable", usable},
            {"current", current}};
}

int cmd_payload_status(std::span<const std::string> targets, EventStream& stream) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;
    const auto platform = detect_platform();
    nlohmann::json list = nlohmann::json::array();
    int rc = 0;
    for (const auto& target : targets) {
        auto match = catalog.resolve_target(target, platform);
        if (!match) {
            list.push_back({{"request", target}, {"error", match.error()}});
            rc = 1;
            continue;
        }
        int revision = 0;
        int floor = 0;
        if (auto pkg = catalog.load_package(*match))
            if (const auto* entry = find_entry(*pkg, platform, match->version)) {
                revision = entry->revision;
                floor = entry->floor;
            }
        const auto dir = match->storeRoot / package_store_name(match->namespaceName, match->name) / match->version;
        auto row = payload_state_(dir, revision, floor);
        row["request"] = target;
        row["namespace"] = match->namespaceName;
        row["name"] = match->name;
        row["version"] = match->version;
        row["revision"] = revision;
        list.push_back(std::move(row));
    }
    stream.emit(DataEvent{"payload_status", nlohmann::json{{"targets", std::move(list)}}.dump()});
    return rc;
}

int cmd_sync_index(const std::string& name, const std::filesystem::path& dest, EventStream& stream) {
    const IndexRepo* repo = nullptr;
    bool projectScope = false;
    if (Config::has_project_config())
        for (const auto& r : Config::project_index_repos())
            if (r.name == name) { repo = &r; projectScope = true; }
    if (!repo)
        for (const auto& r : Config::global_index_repos())
            if (r.name == name) repo = &r;
    if (!repo) {
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound, .message = "no index named '" + name + "' is configured",
                               .recoverable = false, .hint = "xlings index list"});
        return 1;
    }
    const auto dir = dest.empty() ? Config::repo_dir_for(*repo, projectScope) : dest;
    std::string source = "auto";
    if (const auto* e = std::getenv("XLINGS_INDEX_SOURCE"); e && *e) source = e;
    std::error_code ec;
    std::filesystem::create_directories(dir.parent_path(), ec);
    if (!sync_one_repo(*repo, dir, source, Config::mirror(), projectScope, /*force=*/true, /*linkLocalSource=*/true)) {
        stream.emit(ErrorEvent{.code = ErrorCode::Network, .message = "cannot sync the index '" + name + "'",
                               .recoverable = true, .hint = "check the network or proxy, then try again"});
        return 1;
    }
    stream.emit(DataEvent{"index_synced", nlohmann::json{{"name", name}, {"dir", dir.lexically_normal().string()}}.dump()});
    return 0;
}

int cmd_info(const std::string& target, EventStream& stream, bool allVersions, const std::string& forPlatform) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    const auto infoPlatform = forPlatform.empty() ? detect_platform() : forPlatform;
    auto match = catalog.resolve_target(target, infoPlatform);
    if (!match) {
        // The same name, two answers.
        //
        // `xlings install gc` matched five packages and offered them;
        // `xlings info gc` said "not found in the synced index" -- for a name
        // the index demonstrably knows about. One of those two was lying, and
        // the user has no way to tell which.
        //
        // `catalog.search` is what `install` uses. Same matcher, same result,
        // and the exit code stays non-zero because `info` still has nothing
        // to show.
        // ONLY when the index genuinely does not have the name.
        //
        // `resolve_target` reports two different failures, and they are not
        // interchangeable: "ambiguous across namespaces" is a precise answer
        // about a name the index HAS (alpha:demo and beta:demo both exist),
        // while "not found" is the one a fuzzy list can improve on. Running
        // the fuzzy path over both replaced an exact diagnostic with a guess
        // -- E2E-31 asserts that exact wording and went red.
        const auto notFound = match.error().find("not found") != std::string::npos;
        auto fuzzy = (notFound && target.find(':') == std::string::npos)
            ? catalog.search(target, infoPlatform)
            : decltype(catalog.search(target, infoPlatform)){};
        // A match with no version is not a usable suggestion: the command it
        // would print ends in a bare `@`. Drop those rather than offer a line
        // that fails when copied.
        std::erase_if(fuzzy, [](const auto& f) { return f.version.empty(); });
        if (!fuzzy.empty()) {
            sort_by_closeness(fuzzy, target);
            std::size_t more = 0;
            if (fuzzy.size() > 10) {
                more = fuzzy.size() - 10;
                fuzzy.resize(10);
            }
            std::vector<std::string> names;
            for (const auto& f : fuzzy) {
                names.push_back(f.canonicalName + "@" + f.version);
            }
            // Offered when somebody can answer -- `info` is a query, so
            // picking one shows it rather than installing anything.
            if (stream.interactive()) {
                PromptEvent pick;
                pick.id = "select_package";
                pick.question = std::string(
                    i18n::tr("Multiple matches found. Select a package:"));
                pick.options = names;
                pick.kind = PromptEvent::Kind::Select;

                std::optional<std::string> chosen;
                int early = -1;
                std::visit(EventStream::on{
                    [&](EventStream::Chosen&& c) { chosen = std::move(c.value); },
                    [&](EventStream::Cancelled&&) { log::println("cancelled"); early = 0; },
                    [&](EventStream::NobodyToAsk&&) {},
                }, stream.prompt(std::move(pick)));
                if (early >= 0) return early;
                if (chosen) return cmd_info(*chosen, stream, allVersions, forPlatform);
            }
            diag::emit({
                .code    = "xim.ambiguous_target",
                .summary = std::format("'{}' matches more than one package",
                                       target),
                .facts   = { diag::candidates("candidates", names, names.size()) },
                .actions = more > 0 ? std::vector<diag::Action>{ { "name one", std::format("xlings info {}", names.front()) },
                                                                { "the rest", std::format("xlings search {}", target) } }
                                    : std::vector<diag::Action>{ { "name one", std::format("xlings info {}", names.front()) } },
                .nothingChanged = true,
            });
            return 2;
        }
        // Its recipe could not be read: not "not found" (WuXian §13.2).
        if (match.error().contains("could not be read")) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = match.error(), .recoverable = true,
                                   .hint = "xlings self doctor"});
            return 1;
        }
        // Not in the index: a fact a program asking (package_info) can tell
        // from a failure.
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound, .message = match.error(), .recoverable = false});
        return 1;
    }

    auto pkg = catalog.load_package(*match);
    if (!pkg) {
        log::error("failed to load package: {}", pkg.error());
        return 1;
    }

    // Build info fields as JSON
    auto addField = [](nlohmann::json& arr, const std::string& label,
                       const std::string& value, bool hl = false) {
        arr.push_back({{"label", label}, {"value", value}, {"highlight", hl}});
    };

    nlohmann::json fieldsJson = nlohmann::json::array();
    addField(fieldsJson, "description", std::string(pkg->description));
    if (!pkg->homepage.empty())
        addField(fieldsJson, "homepage", std::string(pkg->homepage));
    if (!pkg->repo.empty())
        addField(fieldsJson, "repo", std::string(pkg->repo));
    if (!pkg->licenses.empty()) {
        std::string licStr;
        for (auto& l : pkg->licenses) {
            if (!licStr.empty()) licStr += " ";
            licStr += l;
        }
        addField(fieldsJson, "licenses", licStr);
    }
    if (!pkg->categories.empty()) {
        std::string catStr;
        for (auto& c : pkg->categories) {
            if (!catStr.empty()) catStr += " ";
            catStr += c;
        }
        addField(fieldsJson, "categories", catStr);
    }
    // What it is and where it is made for: a reader (Luban OS's quick start)
    // shows whether it can be had here.
    addField(fieldsJson, "status", pkg->status == mcpplibs::xpkg::PackageStatus::Stable       ? "stable"
                                   : pkg->status == mcpplibs::xpkg::PackageStatus::Deprecated ? "deprecated"
                                                                                              : "dev");
    if (!pkg->archs.empty()) {
        std::string archStr;
        for (auto& arch : pkg->archs) {
            if (!archStr.empty()) archStr += " ";
            archStr += arch;
        }
        addField(fieldsJson, "archs", archStr);
    }

    auto platform = infoPlatform;
    auto platformIt = pkg->xpm.entries.find(platform);
    // The platform's concrete versions, newest first: rows here, and the
    // `package` object's `versions` for a program (feature `package_versions`).
    std::vector<std::string> versions;
    if (platformIt != pkg->xpm.entries.end()) {
        // Concrete versions and aliases used to share one comma-joined
        // `versions` row, so `latest` and the version it points at appeared
        // side by side — `latest -> 16.1.0, 16.1.0` reads as the list
        // repeating itself. They are two different facts; they get two rows.
        std::vector<std::string> aliases;
        for (auto& [ver, res] : platformIt->second) {
            if (version_order::is_internal_key(ver)) continue;
            if (!res.ref.empty()) {
                aliases.push_back(ver + " -> " + res.ref);
                continue;
            }
            versions.push_back(ver);
        }
        version_order::sort_desc(versions);
        std::ranges::sort(aliases);
        auto join_wrapped = [](const std::vector<std::string>& values,
                               std::size_t limit) {
            std::string result;
            const auto count = std::min(values.size(), limit);
            for (std::size_t i = 0; i < count; ++i) {
                if (!result.empty()) result += (i % 4 == 0 ? "\n" : ", ");
                result += values[i];
            }
            if (values.size() > count) {
                result += std::format("\n… {} more (--all-versions)",
                                      values.size() - count);
            }
            return result;
        };
        auto verStr = join_wrapped(versions,
            allVersions ? versions.size() : std::size_t{8});
        auto aliasStr = join_wrapped(aliases, aliases.size());
        // `available` rather than `versions`: the panel's second half also
        // had a row called `versions`, meaning the locally installed ones.
        if (!verStr.empty())   addField(fieldsJson, "available", verStr);
        if (!aliasStr.empty()) addField(fieldsJson, "aliases", aliasStr);
    }

    auto join_deps = [](const std::vector<std::string>& v) {
        std::string s;
        for (auto& d : v) {
            if (!s.empty()) s += " ";
            s += d;
        }
        return s;
    };
    auto rtIt = pkg->xpm.runtime_deps.find(platform);
    auto bdIt = pkg->xpm.build_deps.find(platform);
    bool hasRuntime = (rtIt != pkg->xpm.runtime_deps.end() && !rtIt->second.empty());
    bool hasBuild   = (bdIt != pkg->xpm.build_deps.end()   && !bdIt->second.empty());
    // A recipe that writes `deps = { ... }` (the array form) declares no
    // split: the loader copies the one list into both kinds. Printing both
    // rows then shows the same list twice and reads as a package that needs
    // every runtime dependency again to build. Only a recipe that wrote
    // `runtime = {...}` / `build = {...}` gets two rows.
    const bool sameLists = hasRuntime && hasBuild && rtIt->second == bdIt->second;
    if (sameLists) {
        addField(fieldsJson, "deps", join_deps(rtIt->second));
    } else if (hasRuntime || hasBuild) {
        if (hasRuntime) addField(fieldsJson, "runtime deps", join_deps(rtIt->second));
        if (hasBuild)   addField(fieldsJson, "build deps",   join_deps(bdIt->second));
    } else {
        auto depsIt = pkg->xpm.deps.find(platform);
        if (depsIt != pkg->xpm.deps.end() && !depsIt->second.empty()) {
            addField(fieldsJson, "deps", join_deps(depsIt->second));
        }
    }

    const auto storeName = package_store_name(match->namespaceName, match->name);
    const auto storePath = match->storeRoot / storeName;
    // This package's rows only. Building the whole inventory to answer two
    // booleans about one package made `info` proportional to the index.
    const auto rows = collect_package_inventory(
        catalog, match->canonicalName, /*allSubos=*/true);
    const auto packageInstalled = !rows.empty();
    const auto selectedInstalled = std::ranges::any_of(rows,
        [&](const auto& record) {
            return record.version == xvm::strip_namespace(match->version);
        });
    // Two labels, not three, and neither of them is a bare `installed`: the
    // detail section below already has a row by that name listing the
    // versions on disk. `package installed yes` / `selected installed no` /
    // `installed 0.0.1 (active)` is three labels for overlapping facts, and
    // the middle one is the only question the summary can answer that the
    // list below cannot.
    // An incomplete selected version must not render as `yes`. The payload is
    // there and the records are not, so every command that reads one source
    // says installed and every command that reads the other says it is not --
    // which is how a graphics stack wired to nothing reported success on a
    // real home. Named here so the panel answers the question that brings
    // people to it.
    const auto selectedIncomplete = std::ranges::any_of(rows,
        [&](const auto& record) {
            return record.version == xvm::strip_namespace(match->version)
                && record.incomplete;
        });
    addField(fieldsJson, "selected version", match->version);
    addField(fieldsJson, "selected installed",
             !packageInstalled ? "no (package not installed)"
             : selectedIncomplete ? "incomplete (payload present, not registered)"
             : selectedInstalled ? "yes"
             : "no (other versions are)");
    if (selectedIncomplete) {
        addField(fieldsJson, "repair",
                 std::format("xlings install {}@{}",
                             match->canonicalName, match->version));
    }

    nlohmann::json extraJson = nlohmann::json::array();
    if (packageInstalled) {
        auto db = Config::versions();
        auto ws = Config::effective_workspace();
        auto target = match->name;

        auto activeVer = xvm::get_active_version(ws, target);
        if (!activeVer.empty()) {
            addField(extraJson, "active", activeVer, true);
            // Which layer's file and key it comes from: a declaration, or a selection (XT-8).
            if (const auto origin = Config::version_origin(target); !origin.source.empty())
                addField(extraJson, "from", origin.source);
        }

        auto allVers = xvm::get_all_versions(db, target);
        if (!allVers.empty()) {
            std::string verList;
            for (auto& v : allVers) {
                if (!verList.empty()) verList += ", ";
                verList += v;
                // Spelled out rather than a bare `*`, which needed a legend
                // the panel never printed.
                if (v == activeVer) verList += " (active)";
            }
            addField(extraJson, "installed", verList);
        }

        addField(extraJson, "xpkg path", Config::display_path(storePath));

        // How the active version starts (design 2026-12-11 §7.5): its format and the runner the
        // scope resolves for it, and why -- or what is missing.
        if (const auto* active = activeVer.empty() ? nullptr : xvm::get_vdata(db, target, activeVer);
            active && !active->format.empty()) {
            const auto table = Config::runners();
            if (xvm::runner::native(active->format, table)) {
                addField(extraJson, "format", active->format + " (native here)");
            } else {
                addField(extraJson, "format", active->format);
                const auto chosen = xvm::runner::resolve(db, Config::effective_workspace(), table, active->format, active->runner);
                addField(extraJson, "runner", chosen ? std::format("{}@{} ({})", (*chosen)->package, (*chosen)->version, (*chosen)->why)
                                                     : chosen.error().message + (chosen.error().install.empty() ? "" : ": " + chosen.error().install));
            }
        }

        auto binDir = Config::global_subos_bin_dir();
        auto shimPath = binDir / target;
        if (std::filesystem::exists(shimPath)) {
            addField(extraJson, "shim", Config::display_path(shimPath));
        }

        auto* vinfo = xvm::get_vinfo(db, target);
        if (vinfo && !vinfo->bindings.empty()) {
            std::string bindStr;
            for (auto& [bindName, verMap] : vinfo->bindings) {
                if (!bindStr.empty()) bindStr += ", ";
                bindStr += bindName;
                if (!activeVer.empty()) {
                    auto vit = verMap.find(activeVer);
                    if (vit != verMap.end()) {
                        bindStr += " -> " + vit->second;
                    }
                }
            }
            addField(extraJson, "bindings", bindStr);
        }

        auto subosRefs = profile::find_subos_referencing(
            Config::paths().homeDir, target);
        if (!subosRefs.empty()) {
            std::string refStr;
            for (auto& s : subosRefs) {
                if (!refStr.empty()) refStr += ", ";
                refStr += s;
            }
            addField(extraJson, "subos", refStr);
        }
    }

    nlohmann::json infoPayload;
    infoPayload["title"] = match->canonicalName;
    // What a program reads (luban: what a coordinate is before it is used),
    // the same facts as the rows, as data.
    {
        using Type = mcpplibs::xpkg::PackageType;
        const auto type = pkg->type == Type::Subos ? "subos" : pkg->type == Type::Script ? "script"
                        : pkg->type == Type::Template ? "template" : pkg->type == Type::Config ? "config" : "package";
        infoPayload["package"] = {
            {"package", match->canonicalName}, {"namespace", match->namespaceName}, {"name", match->name},
            {"version", match->version}, {"index", match->repoName}, {"description", pkg->description},
            {"type", type},
            {"categories", pkg->categories}, {"keywords", pkg->keywords}, {"archs", pkg->archs},
            {"status", pkg->status == mcpplibs::xpkg::PackageStatus::Stable       ? "stable"
                       : pkg->status == mcpplibs::xpkg::PackageStatus::Deprecated ? "deprecated" : "dev"}};
        if (!match->passedOver.empty()) infoPayload["package"]["passed_over"] = match->passedOver;
        if (!versions.empty()) infoPayload["package"]["versions"] = versions;
        // Namespaced data for other programs (xpkg spec, "extensions"):
        // handed on as the recipe wrote it, never read here.
        if (auto ext = extensions_json_(*pkg); !ext.empty()) infoPayload["package"]["extensions"] = std::move(ext);
    }
    // -v: which programs a recipe speaks to, and what its loader dropped.
    if (log::get_level() == log::Level::Debug) {
        if (auto ext = extensions_json_(*pkg); !ext.empty()) {
            std::string names;
            for (auto it = ext.begin(); it != ext.end(); ++it) names += (names.empty() ? "" : " ") + it.key();
            addField(fieldsJson, "extensions", names);
        }
        for (const auto& w : pkg->warnings) addField(fieldsJson, "loader", w);
    }
    infoPayload["fields"] = std::move(fieldsJson);
    infoPayload["extra_fields"] = std::move(extraJson);
    // The record first (interface-ndjson-v1 §7): the panel is rendered from the same facts.
    stream.emit(DataEvent{"package_info", infoPayload["package"].dump()});
    stream.emit(DataEvent{"info_panel", infoPayload.dump()});
    return 0;
}

namespace {

// Whether the catalog takes an overlay recipe: its own decision, made when it
// is built (a namespace another index reserves -- PackageCatalog::rebuild),
// read back for one file. `--add-xpkg`, `--list-xpkg` and `--clear-xpkg` ask
// this one answer (design 2026-11-27 §21.2 item 5, #750); they used to classify
// a recipe by comparing files only, and called a refused recipe `unique`.
std::optional<std::string> overlay_refusal_(PackageCatalog& catalog, const std::filesystem::path& recipe) {
    std::error_code ec;
    const auto wanted = std::filesystem::weakly_canonical(recipe, ec);
    for (const auto& r : catalog.refused()) {
        if (r.repo != "local") continue;
        if (std::filesystem::weakly_canonical(r.recipe, ec) != wanted) continue;
        const auto colon = r.package.find(':');
        const auto ns = colon == std::string::npos ? r.package : r.package.substr(0, colon);
        return std::format("the namespace '{}' is index '{}''s own", ns, r.owner);
    }
    return std::nullopt;
}

}  // namespace

int cmd_add_xpkg(const std::string& fileOrUrl, EventStream& stream) {
    namespace fs = std::filesystem;
    auto localRepoDir = Config::global_data_dir() / "xim-pkgindex-local";
    auto pkgsDir = localRepoDir / "pkgs";
    fs::path luaFile;

    if (fileOrUrl.starts_with("http://") || fileOrUrl.starts_with("https://")) {
        auto filename = fileOrUrl.substr(fileOrUrl.rfind('/') + 1);
        if (auto q = filename.find('?'); q != std::string::npos)
            filename = filename.substr(0, q);
        // Download to temp location first, then move to letter subdir
        auto tmpFile = pkgsDir / filename;
        fs::create_directories(pkgsDir);
        if (fs::exists(tmpFile)) fs::remove(tmpFile);
        if (!luban::http::fetch_to_file(fileOrUrl, tmpFile)) {
            log::error("download failed: {}", fileOrUrl);
            return 1;
        }
        luaFile = tmpFile;
    } else {
        fs::path src(fileOrUrl);
        if (!src.is_absolute()) src = fs::current_path() / src;
        if (!fs::exists(src)) {
            log::error("file not found: {}", Config::display_path(src));
            return 1;
        }
        luaFile = pkgsDir / src.filename();
        fs::create_directories(pkgsDir);
        fs::copy_file(src, luaFile, fs::copy_options::overwrite_existing);
    }

    // Validate xpkg file
    auto pkg = load_native_recipe(luaFile);
    if (!pkg) {
        log::error("invalid xpkg: {}", pkg.error());
        fs::remove(luaFile);
        return 1;
    }
    // A file that loads and declares no package (an empty file does) is not a
    // recipe: listed later as `unique`, version `-`, it was a recipe of nothing.
    if (pkg->name.empty()) {
        log::error("invalid xpkg: {} declares no package (`package = {{ name = ... }}`)",
                   Config::display_path(fs::path(fileOrUrl)));
        fs::remove(luaFile);
        return 2;
    }

    // Move to letter subdirectory (build_index expects pkgs/<letter>/<name>.lua)
    auto name = pkg->name;
    if (name.empty()) name = luaFile.stem().string();
    // <name>.lua, not the source's own filename: the overlay's provenance
    // and its `list`/`remove`/`clear`/GC verbs all locate a recipe by name
    // via `overlay::recipe_path`, which assumes this layout -- the same
    // layout this comment already promised. A source file named anything
    // else (a download whose URL basename differs from the package's
    // declared name) used to land under ITS OWN filename, silently
    // invisible to every one of those verbs.
    auto destFile = overlay::recipe_path(localRepoDir, name);
    fs::create_directories(destFile.parent_path());
    if (destFile != luaFile) {
        fs::rename(luaFile, destFile);
        luaFile = destFile;
    }

    // Refuse a recipe byte-identical to one the synced index (or a
    // sub-index) already ships under the same name.
    //
    // A real overlay measured 159 recipes accumulated this way, 157 of them
    // exactly this: the index had caught up since the day someone ran
    // `--add-xpkg`, and the copy survived as pure shadow -- every bare-name
    // resolution of it printed a namespace-priority warning for no reason at
    // all. Catching it here means the overlay only ever grows with recipes
    // that add something.
    auto sha = overlay::file_sha256(luaFile);
    for (auto& [repoName, upstreamPath] : overlay::upstream_candidates(name)) {
        if (sha.empty() || overlay::file_sha256(upstreamPath) != sha) continue;
        // Removes the file AND the letter directory `create_directories`
        // just made above, if this was the only recipe in it -- a refusal
        // should leave no trace, not an empty `pkgs/<letter>/`.
        overlay::remove_recipe_file(luaFile);
        // The name it installs by: the namespace the recipe declares
        // (`config:foo`), else the index's (#754).
        const auto qualified = std::format("{}:{}", pkg->namespace_.empty() ? repoName : pkg->namespace_, name);
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "xim.overlay_identical",
            .summary = std::format("{} is identical to {} in the index '{}'; nothing to add",
                                   name, qualified, repoName),
            .actions = {{"install it", std::format("xlings install {}", qualified)}},
        });
        return 0;
    }

    // Give the local index the shared `libs/` too.
    //
    // Without this, `--add-xpkg` produces an index holding ONLY `pkgs/`, and a
    // recipe's top-level `import("xim.pkgindex.sysroot")` resolves against
    // `<index>/libs/<name>.lua` -- which does not exist -- so libxpkg hands back a
    // permissive stub whose every call evaporates. Measured 2026-08-08 installing
    // libXtst this way: `xvm.add` registered the anchor while
    // `sysroot.declare_libs` produced no lib nodes at all, against a real-index
    // install of the sibling libXi which produces libXi.so / .so.6 / .so.6.1.0.
    //
    // So a local install could not exercise the part of a recipe most likely to be
    // wrong -- sysroot assets, driver directories, EGL/Vulkan manifests -- and it
    // reported success. That cost a bug report against `xlings use` (#507) for a
    // defect that did not exist.
    //
    // A symlink rather than a copy: the local index is an OVERLAY on the same
    // ecosystem, so it should track the primary index's modules rather than
    // snapshot them -- a stale copy would be its own silent-divergence bug. Falls
    // back to a directory copy where symlinks need privileges (Windows).
    {
        auto primaryLibs = Config::global_data_dir() / "xim-pkgindex" / "libs";
        auto localLibs = localRepoDir / "libs";
        std::error_code lec;
        if (fs::is_directory(primaryLibs, lec) && !fs::exists(localLibs, lec)) {
            fs::create_directory_symlink(primaryLibs, localLibs, lec);
            if (lec) {
                lec.clear();
                fs::copy(primaryLibs, localLibs,
                         fs::copy_options::recursive
                             | fs::copy_options::overwrite_existing, lec);
            }
            if (lec) {
                // warn-ok: said about a local recipe's environment; the install's own outcome follows
                log::warn("could not provide libs/ to the local index: {} -- "
                          "`xim.pkgindex.*` calls in this recipe will be silent "
                          "no-ops", lec.message());
            }
        } else if (!fs::is_directory(primaryLibs, lec)) {
            // warn-ok: said about a local recipe's environment; the install's own outcome follows
            log::warn("no primary index libs/ at {} -- `xim.pkgindex.*` calls in "
                      "this recipe will be silent no-ops (run `xlings update`)",
                      Config::display_path(primaryLibs));
        }
    }

    // Provenance: what was added, from where, when, and at what declared
    // version -- so `--list-xpkg` can say why a recipe is here instead of
    // just that it is, and `xlings update`'s GC can tell "caught up" (no
    // recorded version to fall behind) from "still ahead of the index".
    {
        auto entries = overlay::load(localRepoDir);
        overlay::Entry entry;
        entry.name    = name;
        entry.source  = fileOrUrl;
        entry.addedAt = overlay::now_utc_iso();
        entry.sha256  = sha;
        entry.version = overlay::declared_latest(luaFile).value_or("");
        entries[name] = std::move(entry);
        overlay::save(localRepoDir, entries);
    }

    // Rebuild index so the new package is immediately available
    auto& catalog = get_catalog();
    // get_catalog() already triggers a rebuild on first call,
    // but the local repo was just modified so we need a fresh rebuild
    catalog.rebuild();
    // The catalog's verdict on it, now: a recipe it refuses is not added
    // (it would be warned about on every rebuild and never resolve).
    if (auto refused = overlay_refusal_(catalog, luaFile)) {
        overlay::remove_recipe_file(luaFile);
        auto entries = overlay::load(localRepoDir);
        entries.erase(name);
        overlay::save(localRepoDir, entries);
        catalog.rebuild();
        diag::emit({
            .level   = diag::Level::Error,
            .code    = "xim.overlay_refused",
            .summary = std::format("{} is not added: {}", name, *refused),
            .actions = {{"install the index's", std::format("xlings install {}", name)}},
        });
        return 2;
    }
    log::println("add xpkg - {}", luaFile.string());
    return 0;
}

int cmd_list_xpkg() {
    auto dir = overlay::dir();
    // `load_with_files`, not `load`: a pre-2026.9.12 `--add-xpkg` never
    // wrote a provenance entry, and those recipes are most of a real
    // overlay (159 on the machine that motivated this feature, 157 with no
    // record at all). Listing only `.overlay.json` would say "empty" over
    // an overlay full of exactly what this command exists to show.
    auto discovered = overlay::load_with_files(dir);
    if (discovered.empty()) {
        log::println("no local recipes (add one with "
                     "`xlings config --add-xpkg <file>`)");
        return 0;
    }
    std::ranges::sort(discovered, {},
                      [](auto& d) -> const std::string& { return d.entry.name; });

    auto kind_label = [](overlay::Status::Kind k) -> std::string_view {
        switch (k) {
            case overlay::Status::Unique:    return "unique";
            case overlay::Status::Identical: return "identical";
            case overlay::Status::Modified:  return "modified";
            case overlay::Status::Behind:    return "behind";
            case overlay::Status::Missing:   return "missing";
        }
        return "unique";
    };

    // The catalog's verdict first: a recipe it refuses is `refused`, whatever
    // the comparison with the index's copy says (#750).
    auto& catalog = get_catalog();
    std::vector<std::pair<std::string, std::string>> refusals;
    log::println("{:<24} {:<12} {:<10} {}", "name", "version", "status", "source");
    for (auto& item : discovered) {
        auto status = overlay::status_of(item.entry, item.path);
        auto version = item.entry.version.empty() ? "-" : item.entry.version;
        if (auto refused = overlay_refusal_(catalog, item.path)) {
            refusals.emplace_back(item.entry.name, *refused);
            log::println("{:<24} {:<12} {:<10} {}", item.entry.name, version, "refused",
                         item.entry.source.empty() ? "untracked" : item.entry.source);
            continue;
        }
        // "untracked": no provenance record exists for this recipe at all
        // (added before this feature, or dropped into pkgs/ by hand) --
        // distinct from a recorded-but-blank source, which this codebase
        // never produces but which "unknown" would wrongly suggest.
        auto source = item.entry.source.empty() ? "untracked" : item.entry.source;
        log::println("{:<24} {:<12} {:<10} {}", item.entry.name, version,
                     kind_label(status.kind), source);
    }
    for (const auto& [name, why] : refusals)
        log::println("{} is refused: {} -- `xlings config --clear-xpkg refused` removes it", name, why);
    return 0;
}

int cmd_remove_xpkg(const std::string& name) {
    auto dir = overlay::dir();
    // `load_with_files`, not `recipe_path(dir, name)` directly: the same
    // reason `--list-xpkg` and `--clear-xpkg` already use it. An untracked
    // overlay recipe (no `.overlay.json` entry -- everything a
    // pre-2026.9.12 `--add-xpkg` ever added, or a file dropped into pkgs/
    // by hand) can live somewhere `recipe_path` would not reconstruct from
    // its declared name alone (see `DiscoveredEntry`'s comment), so
    // `--list-xpkg` could show it while `--remove-xpkg` on that same name
    // found nothing to delete.
    auto discovered = overlay::load_with_files(dir);
    auto found = overlay::find_entry(discovered, name);
    if (!found) {
        log::error("no local recipe named '{}'", name);
        return 1;
    }
    overlay::remove_recipe_file(found->path);
    // Only a TRACKED entry has a provenance record to drop -- adopting an
    // untracked one into `.overlay.json` here, just because it was looked
    // up, is exactly what `gc_identical`/`--clear-xpkg` are careful not to
    // do for a surviving untracked recipe.
    if (found->tracked) {
        auto entries = overlay::load(dir);
        entries.erase(name);
        overlay::save(dir, entries);
    }

    log::println("removed local recipe '{}'", name);
    get_catalog().rebuild();
    return 0;
}

int cmd_clear_xpkg(const std::string& what) {
    if (what != "all" && what != "stale" && what != "refused") {
        log::error("'{}' is not a --clear-xpkg category", what);
        log::error("  hint: use `all`, `stale` or `refused`");
        return 2;
    }
    auto* catalog = what == "refused" ? &get_catalog() : nullptr;

    auto dir = overlay::dir();
    // Same reasoning as `cmd_list_xpkg`: `--clear-xpkg all` (or a `stale`
    // recipe long since caught up by the index) must reach an untracked
    // recipe too, not just ones added since this feature shipped. Only
    // entries that were ALREADY tracked are erased from `.overlay.json`
    // below -- a surviving untracked recipe must not be adopted into
    // provenance merely because this command looked at it.
    auto tracked = overlay::load(dir);
    auto discovered = overlay::load_with_files(dir);
    std::vector<std::string> removed;
    for (auto& item : discovered) {
        bool shouldRemove = what == "all";
        if (catalog) {
            shouldRemove = overlay_refusal_(*catalog, item.path).has_value();
        } else if (!shouldRemove) {
            auto status = overlay::status_of(item.entry, item.path);
            // Missing joins Identical/Behind here: a tracked entry whose
            // file is already gone is provenance garbage too -- there is
            // nothing left to compare, only a `.overlay.json` record to
            // drop (`remove_recipe_file` on an already-gone file is a
            // documented no-op).
            shouldRemove = status.kind == overlay::Status::Identical
                        || status.kind == overlay::Status::Behind
                        || status.kind == overlay::Status::Missing;
        }
        if (!shouldRemove) continue;
        overlay::remove_recipe_file(item.path);
        removed.push_back(item.entry.name);
    }
    for (auto& name : removed) tracked.erase(name);
    overlay::save(dir, tracked);

    if (removed.empty()) {
        log::println("no local recipes matched '{}'", what);
        return 0;
    }
    std::string joined;
    for (auto& name : removed) {
        if (!joined.empty()) joined += ", ";
        joined += name;
    }
    log::println("removed {} local recipe(s): {}", removed.size(), joined);
    get_catalog().rebuild();
    return 0;
}

int cmd_update(const std::string& target, bool yes, EventStream& stream) {
    // Sync repos. Reported per repository so an interface client can show
    // progress for a step that otherwise runs silently until it either
    // finishes or times out (#599's XLINGS_UPDATE_TIMEOUT budget) -- there
    // used to be nothing on the wire for this at all, only the heartbeat.
    auto onRepoSync = [&stream](std::string_view repoName, int index, int total) {
        stream.emit(ProgressEvent{
            .phase = "index_sync",
            .percent = total > 0
                ? static_cast<float>(index) / static_cast<float>(total) : 0.0f,
            .message = std::format("syncing index repo {}/{}: {}",
                                   index, total, repoName),
        });
    };
    // Bytes-level progress for whichever repo is fetched as an artifact
    // (a git clone or a local-source link never calls this). Shaped exactly
    // like install_packages' own `download_progress` (see DownloadProgressSink
    // in the downloader) so a client renders an index download the same way
    // it already renders a package download, rather than needing a second
    // code path for one more `files[]` shape.
    //
    // One stream per index, `index:<name>`, and the same bound as a package
    // download (protocol 1.3): this callback runs for every received chunk,
    // and each call used to become an event -- and, in the CLI, a frame.
    const auto downloadStart = std::chrono::steady_clock::now();
    std::map<std::string, ProgressCoalescer, std::less<>> indexStreams;
    auto onIndexBytes = [&stream, &indexStreams, downloadStart](std::string_view label,
                                                 double total, double downloaded) {
        const bool sizesReady = total > 0.0;
        const bool finished = sizesReady && downloaded >= total;
        auto it = indexStreams.find(label);
        if (it == indexStreams.end())
            it = indexStreams.emplace(std::string(label), ProgressCoalescer{}).first;
        if (!it->second.admit(finished)) return;
        nlohmann::json files = nlohmann::json::array();
        files.push_back({
            {"name", std::string(label)},
            {"totalBytes", total},
            {"downloadedBytes", downloaded},
            {"started", true},
            {"finished", finished},
            {"success", finished}
        });
        nlohmann::json payload;
        payload["stream"] = std::format("index:{}", label);
        payload["files"] = std::move(files);
        payload["nameWidth"] = static_cast<int>(label.size());
        payload["elapsedSec"] = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - downloadStart).count();
        payload["sizesReady"] = sizesReady;
        payload["prevLines"] = 0;   // deprecated in 1.3, see the install sink
        stream.emit(DataEvent{"download_progress", payload.dump()});
    };
    if (!sync_all_repos(true, onRepoSync, onIndexBytes)) {
        log::error("failed to sync repositories");
        return 1;
    }

    // One forced rebuild, which writes the fresh cache. The catalog is taken
    // without its implicit first build: that build ran every index's
    // pkgindex-build.lua, and the forced one below ran them all again.
    auto& catalog = get_catalog(CatalogAccess::CallerBuilds);
    auto rebuildResult = catalog.rebuild(true);
    if (!rebuildResult) {
        log::error("failed to rebuild catalog: {}", rebuildResult.error());
        return 1;
    }

    // The synced index moves; the local overlay does not move with it. A
    // recipe added by hand can quietly become a byte-identical shadow of
    // what the index now ships -- see cmd_add_xpkg's refusal for the same
    // check at add time. `update` is the moment to notice it's happened
    // since, and clean it up rather than let it accumulate.
    auto gone = overlay::gc_identical(overlay::dir());
    if (!gone.empty()) {
        std::string joined;
        for (auto& name : gone) {
            if (!joined.empty()) joined += ", ";
            joined += name;
        }
        log::println("{} local recipe(s) identical to the synced index were "
                     "removed: {}", gone.size(), joined);
        catalog.rebuild(true);
    }

    log::println("index updated");
    // A newer xlings, as an event for whoever reads them (1.20); a person's
    // terminal gets the line at the end of the command (#425).
    if (const auto newer = update_notice::pending())
        stream.emit(DataEvent{"update_available",
                              nlohmann::json{{"version", *newer}, {"current", std::string(Info::VERSION)}}.dump()});

    if (target.empty()) return 0;

    auto match = catalog.resolve_target(target, detect_platform());
    if (!match) {
        log::error("{}", match.error());
        return 1;
    }
    // A package asked for by an alias moves along it (design 2026-11-27
    // §7.3); one asked for by a version, or by none, along `latest`.
    std::string following;
    if (target.find('@') == std::string::npos) {
        if (const auto alias = Config::alias_of(match->canonicalName); !alias.empty()) {
            if (auto along = catalog.resolve_target(match->canonicalName + "@" + alias, detect_platform())) {
                match = std::move(along);
                following = alias;
            } else {
                // warn-ok: the alias is gone from the index; update follows latest
                log::warn("{} was installed as {}@{}, which the index no longer has; following latest",
                          match->canonicalName, match->canonicalName, alias);
            }
        }
    }

    auto bareName = match->name;
    auto latest = match->version;
    auto currentActive = xvm::get_active_version(
        Config::effective_workspace(), bareName);

    nlohmann::json planPayload;
    planPayload["name"]    = match->canonicalName;
    planPayload["current"] = currentActive;
    planPayload["latest"]  = latest;
    if (!following.empty()) planPayload["alias"] = following;   // 1.20
    stream.emit(DataEvent{"update_plan", planPayload.dump()});

    if (currentActive.empty()) {
        // The PACKAGE name, which the catalog just resolved; `bareName` is
        // whatever the user typed, and a printed command has to run as printed.
        log::warn("{} is not installed — run: xlings install {}",
                  match->canonicalName, match->canonicalName);
        return 0;
    }

    if (currentActive == latest) {
        log::println("{}@{} is already the latest{}", match->canonicalName, currentActive,
                     following.empty() ? std::string{} : " " + following);
        return 0;
    }

    if (!yes) {
        int rc = 0;
        if (!confirmed_or_refused_(
                stream, "confirm_update",
                std::format("Upgrade {} from {} to {} ?",
                            match->canonicalName, currentActive, latest),
                "y",
                std::format("upgrade {} from {} to {}",
                            match->canonicalName, currentActive, latest),
                WhenNobodyCanAnswer::Proceed, &rc)) {
            return rc;
        }
    }

    // Install the new version. cmd_install handles dependency resolution,
    // download, and hooks. We pass yes=true because the user already
    // confirmed the upgrade above (and hook-driven sub-installs should
    // never re-prompt regardless). useAfterInstall=true because update by
    // definition moves the active pointer forward to the new version.
    std::vector<std::string> installTargets = { bareName + "@" + latest };
    bool inStore = false;
    auto rc = cmd_install(installTargets, /*yes=*/true, /*noDeps=*/false, stream,
                          /*forceGlobal=*/false, /*cancel=*/nullptr,
                          /*dryRun=*/false, /*useAfterInstall=*/true, &inStore);
    if (rc != 0) return rc;
    // The install asked for a version, which ends an alias; this one moved
    // along it, and goes on doing so.
    if (!following.empty()) {
        Config::mark_alias(match->canonicalName, following);
        Config::save_workspace();
    }

    nlohmann::json summaryPayload;
    summaryPayload["name"] = match->canonicalName;
    summaryPayload["from"] = currentActive;
    summaryPayload["to"]   = latest;
    stream.emit(DataEvent{"update_summary", summaryPayload.dump()});

    // A payload that was already in the store was not upgraded by this
    // command; only the active version moved, and the line says exactly that
    // after "is in the store".
    if (inStore)
        log::println("active: {} -> {}", currentActive, latest);
    else
        log::println("upgraded {}: {} -> {}", match->canonicalName, currentActive, latest);
    log::println("  old version retained — remove with: xlings remove {}@{}",
                 bareName, currentActive);
    return 0;
}

}
