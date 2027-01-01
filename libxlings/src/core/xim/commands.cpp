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
import mcpplibs.os;
import xlings.core.view.transaction;
import mcpplibs.mwrap.libc.macros;
import luban.journal;
import xlings.core.owner_commands;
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
import xlings.core.platforms;
import mcpplibs.xpkg.platform;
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

// Returns true to proceed. On refusal it has already emitted the diagnostic;
// `*rc` carries the exit code the command should return. `again` is the command
// that answers it (the one asked, with `-y`): what a refusal offers.
bool confirmed_or_refused_(EventStream& stream, std::string id,
                           std::string question, std::string defaultValue,
                           std::string_view what,
                           WhenNobodyCanAnswer policy, int* rc,
                           std::string_view again) {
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
            stream.decline();
            log::println("cancelled");
            *rc = 0;
            return false;
        },
        [&](EventStream::Cancelled&&) {
            stream.decline();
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
    auto match = catalog.resolve_target(std::string(package), {});
    if (!match) return std::nullopt;
    return match->repoName;
}

std::optional<std::string> index_version_of(std::string_view package,
                                            CatalogAccess access, std::string* passedOver) {
    auto& catalog = get_catalog(access);
    if (!catalog.is_loaded()) return std::nullopt;
    auto match = catalog.resolve_target(std::string(package), {});
    if (!match || match->version.empty()) return std::nullopt;
    if (passedOver) *passedOver = match->passedOver;
    return match->version;
}

std::optional<std::string> index_runtime_abi_of(std::string_view package,
                                                CatalogAccess access) {
    auto& catalog = get_catalog(access);
    if (!catalog.is_loaded()) return std::nullopt;
    auto match = catalog.resolve_target(std::string(package), {});
    if (!match) return std::nullopt;
    // A second round trip, and cheap: the catalog is a process-wide singleton
    // that the version query above already built.
    auto pkg = catalog.load_package(*match);
    if (!pkg) return std::nullopt;
    auto it = pkg->xpm.exports.find(match->platform);
    if (it == pkg->xpm.exports.end()) return std::nullopt;
    if (it->second.runtime.abi.empty()) return std::nullopt;
    return it->second.runtime.abi;
}

namespace {
// What a catalog is built from beside the home: the project in force, its data and its indexes.
std::string catalog_scope_() {
    if (!Config::has_project_config()) return {};
    std::string out = Config::project_data_dir().generic_string();
    for (const auto& repo : Config::project_index_repos())
        out += std::format("\n{}\t{}\t{}\t{}", repo.name, repo.url, repo.dir.generic_string(), repo.store.generic_string());
    return out;
}
}  // namespace

PackageCatalog& get_catalog(CatalogAccess access) {
    static PackageCatalog mgr;
    static bool initialized = false;
    static bool installReadyChecked = false;
    // The scope the catalog was built in. The command line has one for its whole run; a program that
    // holds the home as a library asks in a project's scope and in the home's by turns, and a catalog
    // kept across them answered a home's call from the project's indexes -- with no project's store
    // to place the payload in, it went to `xpkgs` in the working directory -- and a project's call
    // without its own indexes.
    static std::string builtIn;
    // No rebuild yet on this call. A default-constructed expected<void,...> is
    // a SUCCESS value, so leaving it as "the result" would make "never probed"
    // and "probed and fine" the same thing -- and the self-heal below only ever
    // fires on a failure it can see.
    std::optional<std::expected<void, std::string>> result;
    if (auto scope = catalog_scope_(); !initialized || scope != builtIn) {
        if (access != CatalogAccess::CallerBuilds) result = mgr.rebuild();
        // Another scope's indexes may need the repair below, which ran for the first.
        if (result && !*result) installReadyChecked = false;
        initialized = true;
        builtIn = std::move(scope);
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
                // No index here (a new home, a wiped cache, a fetch an older xlings was interrupted
                // in): the first fetch, made before surfacing an error the user would have to fix by
                // running `xlings update` themselves. One that is here and unreadable was told above.
                log::info("fetching the package index (first run)...");
            } else {
                log::info("initializing package sub-indexes (first run)...");
            }
            if (sync_all_repos(true)) {
                result = mgr.rebuild(true);
            }
            // Without a network the caller says it once, with where to look.
            const char* down = xlings::utils::env_cstr("XLINGS_NET_UNREACHABLE");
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
    const char* down = xlings::utils::env_cstr("XLINGS_NET_UNREACHABLE");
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
        const char* system = xlings::utils::env_cstr("XLINGS_ROOT_INSTANCE");
        stream.emit(ErrorEvent{
            .code = ErrorCode::NotFound,
            .message = std::format("the package index could not be fetched: no network ({})", down),
            .recoverable = true,
            .hint = system && *system
                ? std::format("on the host: {} (its network and proxy)", owner::command("status", system, " --check"))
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
    return Config::system().os;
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
            log::detail("{}", d.value("spec", std::string{}));
            log::detail("resolved  {}   (source: {})", d.value("version", std::string{}),
                         d.value("source", std::string{}));
            log::detail("payload   {}", Config::display_path(d.value("install_dir", std::string{})));
            for (const auto& l : d.value("libdirs", nlohmann::json::array()))
                log::detail("libdir    {}", Config::display_path(l.get<std::string>()));
        }
    }
    return 0;
}

std::expected<void, std::string> take_platform(std::span<std::string> targets, std::string_view word, bool starts) {
    if (word.empty()) return {};
    if (word != mcpplibs::xpkg::platform::kHost && !mcpplibs::xpkg::platform::known(word))
        return std::unexpected(std::format("'{}' is not a platform: host, openkal, linux, macosx or windows", word));
    if (starts && !Config::starts(word))
        return std::unexpected(std::format("nothing starts the programs of {} here: [runners] in xlings.toml names the package that does", word));
    for (auto& target : targets) {
        const auto at = target.find('@');
        const auto said = at == std::string::npos ? std::string{} : platforms::split(target.substr(at + 1)).platform;
        if (!said.empty() && said != platforms::named(word))
            return std::unexpected(std::format("{} is of {}, and {} is asked for", target, said, word));
        target = platforms::stated(target, word);
    }
    return {};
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
            {"version",     platforms::bare(t.version)},
            {"platform",    t.version.empty() ? std::string{} : platforms::named(platforms::split(t.version).platform)},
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
                log::detail("{}: has {}", n->chain, supported.empty() ? "no artifact" : supported);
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

ErrorEvent not_found_event(const PackageCatalog& catalog, const std::string& target,
                           const std::string& platform, std::string message) {
    const auto facts = catalog.index_facts();
    std::string names;   // which indexes were searched is part of the answer (#374)
    for (const auto& name : facts.names) names += (names.empty() ? "" : ", ") + name;
    const bool missing = message.contains("not found");
    ErrorEvent e{.code = ErrorCode::NotFound, .message = std::move(message), .recoverable = true,
                 .hint = "searched repos: [" + names + "]; run `xlings update` if the package was just published"};
    const auto at = target.find('@');
    const auto name = target.substr(0, at);
    // The platform asked for has none of it: another one of the order that has it is a command away.
    if (const auto stated = platforms::named(at == target.npos ? std::string{} : platforms::split(target.substr(at + 1)).platform); stated != platforms::named({}) || !missing)
        for (const auto& other : Config::platforms())
            if (const auto same = platforms::unstated(target); other != stated && catalog.resolve_target(same, other))
                e.next.emplace_back(std::format("xlings install {}", platforms::stated(same, other)), std::format("it is there for {}", other));
    if (!e.next.empty()) e.hint = std::format("{}: {}", e.next.front().second, e.next.front().first);
    if (!missing) return e;

    const auto known = at == std::string::npos ? std::nullopt : std::optional(catalog.resolve_target(name, platform));
    if (known && *known) {
        const auto asked = platforms::split(target.substr(at + 1));
        e.summary = asked.version.empty() ? std::format("{} has nothing for {}", name, asked.platform)
                  : platforms::foreign(asked.platform) ? std::format("{} has no version {} for {}", name, asked.version, asked.platform)
                                                       : std::format("{} has no version {}", name, asked.version);
        e.facts.emplace_back("newest", (*known)->version);
        e.next.emplace_back(std::format("xlings info {} --all-versions", name), "every version of it");
    } else {
        e.summary = "no package is named " + name;
        e.facts.emplace_back("searched", names);
    }
    std::string index;
    const auto say = [&](std::string what) { index += (index.empty() ? "" : ", ") + std::move(what); };
    if (facts.fetchedAgo >= 0) say(std::format("fetched {} ago", humanize_age(facts.fetchedAgo)));
    if (facts.snapshot && facts.snapshot->publishedAgeSeconds >= 0)
        say(std::format("published {} ago", humanize_age(facts.snapshot->publishedAgeSeconds)));
    if (facts.regional()) say("from the mirror " + facts.snapshot->mirror);
    if (facts.regional() && !facts.snapshot->frozenSince.empty()) say("which has held it since " + facts.snapshot->frozenSince);
    if (!index.empty()) e.facts.emplace_back("index", index);
    // What a newer index could not be asked of is part of the answer.
    if (auto silent = mirror::adaptive::silent_hosts(); !silent.empty()) {
        e.message += "; " + silent;
        e.facts.emplace_back("network", std::move(silent));
    }
    // Each only where it can help: an index just fetched is not fetched again, and a mirror that holds an
    // older one back is left for the publisher's own.
    if (facts.fresh() && facts.regional()) e.next.emplace_back("xlings config --mirror GLOBAL", "take the index from its publisher");
    if (!facts.fresh() || facts.regional()) e.next.emplace_back("xlings update", "fetch the newest index");
    return e;
}

int cmd_install_step(std::span<const std::string> targets, std::string_view subos,
                     EventStream& stream, bool plumbing, bool use) {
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
        xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", std::string(subos));
        prevOverride = Config::set_active_subos_override(std::string(subos));
    }
    const int rc = cmd_install(targets, /*yes=*/true, /*noDeps=*/false, step, /*forceGlobal=*/false, /*cancel=*/nullptr,
                               /*dryRun=*/false, /*useAfterInstall=*/use);
    if (scoped) {
        (void)Config::set_active_subos_override(prevOverride);
        xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", prevEnv);
    }
    return rc;
}

std::vector<std::pair<std::string, std::string>> drifted_host_facts(std::string_view subos) {
    // The current scope's records as Config holds them; a named SubOS's as its
    // file has them (the scope is not switched for a read).
    std::map<std::string, std::map<std::string, std::string>> records;
    xvm::WorkspaceInstalled installed;
    if (subos.empty()) {
        records = Config::host_facts_records();
        installed = Config::workspace_installed();
    } else {
        for (auto& snapshot : profile::load_subos_snapshots(Config::paths().homeDir)) {
            if (snapshot.name != subos) continue;
            records = std::move(snapshot.workspace.hostFacts);
            installed = std::move(snapshot.workspace.installed);
        }
    }
    std::map<std::string, std::string> drifted;
    for (const auto& [identity, facts] : records) {
        if (auto why = host_facts::drifted(facts)) drifted.emplace(identity, std::move(*why));
    }
    // What was taken over from the system's records is a fact of the host as well (design 2026-12-29, D279).
    const auto& versions = subos.empty() ? Config::scope_versions() : Config::global_versions();
    std::set<std::string> asked;
    for (const auto& [target, keys] : installed) {
        for (const auto& key : keys) {
            const auto* data = xvm::get_vdata(versions, target, key);
            if (!data || data->sourceHome.empty()) continue;
            const auto of = xvm::coordinate_from_payload_path(data->path);
            if (!of || !asked.insert(of->canonical() + ' ' + data->sourceRecord).second) continue;
            if (auto why = home::layers::outdated(*data)) drifted.emplace(of->canonical(), std::move(*why));
        }
    }
    return {drifted.begin(), drifted.end()};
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
        log::warn("{}: its configuration depends on what changed ({}), and configuring "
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
                {"sourceAttempt", p.sourceAttempt},
                {"cached", p.cached}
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

namespace {

// The shell's scope for as long as this lives, where it is asked for; then the scope there was.
class GlobalScope_ {
public:
    explicit GlobalScope_(bool asked) : asked_(asked), before_(asked && Config::set_force_global_scope(true)) {}
    ~GlobalScope_() { if (asked_) (void)Config::set_force_global_scope(before_); }
    GlobalScope_(const GlobalScope_&) = delete;
    GlobalScope_& operator=(const GlobalScope_&) = delete;

private:
    bool asked_;
    bool before_;
};

}  // namespace

int cmd_install(std::span<const std::string> targets, bool yes, bool noDeps, EventStream& stream, bool forceGlobal, luban::runtime::CancellationToken* cancel, bool dryRun, bool useAfterInstall, bool* allInStore, bool reconfig, std::vector<InstallTargetReport_>* reportOut) {
    // -g is the shell's scope for the whole of the command (design 2026-12-27 D232): the names and versions asked
    // for, what is downloaded, the plan, and the answer at the end are read in one scope.
    const GlobalScope_ scope(forceGlobal);
    if (FetchAhead::fetching())
        return install_(targets, yes, noDeps, stream, forceGlobal, cancel, dryRun, useAfterInstall, reconfig, nullptr);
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
        // served is not asked for. The members are recorded on the group's root; a member names only
        // its root (measured: mingw-gcc 16.2.0's pccritic.exe, which 16.1.0 does not ship, was asked
        // for while 16.1.0 served the group, and the install of 16.2.0 failed).
        std::map<std::string, std::vector<std::pair<std::size_t, std::string>>> askedFor;
        const auto db = Config::versions();
        const auto group_was_served = [&](const std::string& program, const std::string& version) {
            if (before.contains(program)) return true;
            const auto* vd = xvm::get_vdata(db, program, version);
            if (vd && vd->bindingGroup) {
                if (before.contains(vd->bindingGroup->rootTarget)) return true;
                vd = xvm::get_vdata(db, vd->bindingGroup->rootTarget, vd->bindingGroup->rootVersion);
            }
            return vd && std::ranges::any_of(vd->bindingMembers, [&](const auto& m) { return before.contains(m.first); });
        };
        for (const auto& t : report) {
            if (t.status == "failed" || t.payloadDir.empty()) continue;
            for (const auto& [program, version] : view::transaction::programs_of(t.payloadDir))
                if (useAfterInstall || !group_was_served(program, version)) askedFor[program].emplace_back(wants.size(), version);
            wants.push_back({.package = t.namespaceName.empty() ? t.name : t.namespaceName + ":" + t.name,
                             .version = t.version, .payload = t.payloadDir});
        }
        // Asked to select nothing (keepSelection): in the store and registered is what holds; no program
        // is to serve from it.
        if (selection_kept()) askedFor.clear();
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
    if (reportOut) *reportOut = report;
    return rc;
}

namespace {
InstallContext gInstallContext;
}

void set_install_context(InstallContext context) { gInstallContext = std::move(context); }

const InstallContext& install_context() { return gInstallContext; }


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
    auto localRepoDir = Config::index_data_dir() / "xim-pkgindex-local";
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
        if (auto copied = mcpplibs::os::fs::copy_file(src, luaFile); !copied) {
            log::error("cannot copy {}: {}", Config::display_path(src), copied.error().message());
            return 1;
        }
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
        auto primaryLibs = Config::index_data_dir() / "xim-pkgindex" / "libs";
        auto localLibs = localRepoDir / "libs";
        std::error_code lec;
        if (fs::is_directory(primaryLibs, lec) && !fs::exists(localLibs, lec)) {
            std::string failure;
            fs::create_directory_symlink(primaryLibs, localLibs, lec);
            if (lec) {
                if (auto copied = mcpplibs::os::fs::copy_tree(primaryLibs, localLibs, {.follow_links = true}); !copied)
                    failure = copied.error().message();
            }
            if (!failure.empty()) {
                // warn-ok: said about a local recipe's environment; the install's own outcome follows
                log::warn("could not provide libs/ to the local index: {} -- "
                          "`xim.pkgindex.*` calls in this recipe will be silent "
                          "no-ops", failure);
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
    log::result("add xpkg - {}", luaFile.string());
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
        log::println("no local recipes");
        log::next("xlings config --add-xpkg <file>", "add one");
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
        log::caution("{} is refused: {} -- `xlings config --clear-xpkg refused` removes it", name, why);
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

    log::result("removed local recipe '{}'", name);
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
    log::result("removed {} local recipe(s): {}", removed.size(), joined);
    get_catalog().rebuild();
    return 0;
}

namespace {

std::string humanize_seconds_(long long seconds) {
    if (seconds < 90) return std::format("{} s", seconds);
    if (seconds < 90 * 60) return std::format("{} min", (seconds + 30) / 60);
    return std::format("{} h", (seconds + 1800) / 3600);
}

// The index line of an `update`, from what each index did: updated ones first, then the ones that were
// current, then what could not be refreshed (design 2026-12-14 D101).
std::string index_summary_(const SyncReport& report) {
    std::vector<std::string> updated, current;
    for (const auto& r : report.repos) {
        switch (r.state) {
        case RepoOutcome::State::Updated:
            // A directory of one's own has no version to name.
            updated.push_back(r.to.empty()     ? r.name
                              : r.from.empty() ? std::format("{} {}", r.name, r.to)
                                               : std::format("{} {} -> {}", r.name, r.from, r.to));
            if (r.bytes > 0)
                updated.back() += r.bytes >= 1048576.0 ? std::format(" ({:.1f} MB)", r.bytes / 1048576.0)
                                                        : std::format(" ({:.0f} KB)", r.bytes / 1024.0);
            break;
        case RepoOutcome::State::Unchanged:
            current.push_back(r.to.empty() ? r.name : std::format("{} {}", r.name, r.to));
            break;
        case RepoOutcome::State::Skipped:
        case RepoOutcome::State::Failed:
            break;   // trouble(), below
        }
    }
    const auto trouble = report.trouble();
    const auto join = [](const std::vector<std::string>& v, std::string_view sep) {
        std::string out;
        for (const auto& item : v) out += (out.empty() ? "" : std::string(sep)) + item;
        return out;
    };
    std::string line;
    if (!updated.empty()) line += "updated " + join(updated, ", ");
    if (!current.empty()) line += std::string(line.empty() ? "up to date: " : "; current: ") + join(current, ", ");
    if (!trouble.empty()) line += std::string(line.empty() ? "" : "; ") + join(trouble, "; ");
    return line.empty() ? "no index is configured" : line;
}

nlohmann::json index_report_json_(const SyncReport& report, bool fresh, long long ageSeconds) {
    nlohmann::json repos = nlohmann::json::array();
    for (const auto& r : report.repos) {
        const char* state = r.state == RepoOutcome::State::Updated ? "updated"
                          : r.state == RepoOutcome::State::Unchanged ? "unchanged"
                          : r.state == RepoOutcome::State::Skipped ? "skipped" : "failed";
        nlohmann::json row = {{"name", r.name}, {"state", state}, {"from", r.from}, {"to", r.to}};
        if (r.bytes > 0) row["bytes"] = r.bytes;
        if (!r.reason.empty()) row["reason"] = r.reason;
        repos.push_back(std::move(row));
    }
    return {{"repos", std::move(repos)}, {"fresh", fresh}, {"checked_seconds_ago", ageSeconds}};
}

// `report`: what each index did, which the callers below judge.
int update_(const std::string& named, bool yes, EventStream& stream, bool indexOnly, SyncReport& report) {
    // The package the name means among those installed here, else what the indexes say (D245).
    const auto meant = installed_target(named);
    if (!meant) return several_here(named, meant.error(), "update");
    const auto& target = *meant;
    // A package named and not installed needs no index: it is said before the network is asked, from
    // what the index here knows of it (design 2026-12-14 D101).
    if (!target.empty() && !indexOnly) {
        auto& local = get_catalog();
        if (local.is_loaded()) {
            if (auto match = local.resolve_target(target, {})) {
                if (version_in_use(match->canonicalName).version.empty()) {
                    nlohmann::json plan;
                    plan["name"] = match->canonicalName;
                    plan["current"] = "";
                    plan["latest"] = match->version;
                    stream.emit(DataEvent{"update_plan", plan.dump()});
                    log::warn("{} is not installed — run: xlings install {}", match->canonicalName, match->canonicalName);
                    return 0;
                }
            }
        }
    }

    // Whether the publisher was asked a moment ago. A package's update takes that answer for
    // `index.refresh_ttl` seconds; `update` alone always asks, and asking is a pointer unless an index
    // moved.
    const auto ttl = Config::index_refresh_ttl();
    const auto checkedAge = index_checked_age_seconds();
    const bool fresh = !target.empty() && ttl > 0 && checkedAge >= 0 && checkedAge < ttl && get_catalog().is_loaded();

    if (!fresh) {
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
        // (a git clone, a local-source link or an index already current never calls this). Shaped
        // exactly like install_packages' own `download_progress` (see DownloadProgressSink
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
        if (!sync_all_repos(true, onRepoSync, onIndexBytes, &report)) {
            std::string why;
            for (const auto& line : report.trouble()) why += (why.empty() ? ": " : "; ") + line;
            log::error("failed to sync repositories{}", why);
            return 1;
        }
    }

    // The catalog is built again when an index changed; one that did not leaves the cache that is
    // keyed by the index's own revision. The catalog is taken without its implicit first build.
    auto& catalog = get_catalog(CatalogAccess::CallerBuilds);
    if (!fresh) {
        auto rebuildResult = catalog.rebuild(report.needs_rebuild());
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
    }

    // What the indexes did, once: the conclusion of the step, and the data an interface client reads.
    stream.emit(DataEvent{"index_synced", index_report_json_(report, fresh, fresh ? checkedAge : 0).dump()});
    if (fresh)
        log::done("index   up to date (checked {} ago)", humanize_seconds_(checkedAge));
    else
        log::status(report.trouble().empty() ? log::Form::Done : log::Form::Caution, "index   " + index_summary_(report));
    // A newer xlings, as an event for whoever reads them (1.20); a person's
    // terminal gets the line at the end of the command (#425).
    if (const auto newer = update_notice::pending())
        stream.emit(DataEvent{"update_available",
                              nlohmann::json{{"version", *newer}, {"current", std::string(Info::VERSION)}}.dump()});

    if (target.empty() || indexOnly) return 0;

    // What is used is of a platform, and is updated on it (xpkg §4.10); only where the package has none of it any more is
    // it taken by the scope's order again, which is then said.
    const auto used = [&] {
        const auto version = version_in_use(catalog.full_name(target.substr(0, target.find('@')))).version;
        return version.empty() ? std::string{} : platforms::named(platforms::split(version).platform);
    }();
    auto match = catalog.resolve_target(target, used);
    if (!match && !used.empty())
        if (auto other = catalog.resolve_target(target, {})) {
            log::warn("{} has nothing for {} any more; it is taken from {}", other->canonicalName, used, other->platform);
            match = std::move(other);
        }
    if (!match) {
        log::error("{}", match.error());
        return 1;
    }
    // A package asked for by an alias moves along it (design 2026-11-27
    // §7.3); one asked for by a version, or by none, along `latest`.
    std::string following;
    if (target.find('@') == std::string::npos) {
        if (const auto alias = Config::alias_of(match->canonicalName); !alias.empty()) {
            if (auto along = catalog.resolve_target(match->canonicalName + "@" + alias, match->platform)) {
                match = std::move(along);
                following = alias;
            } else {
                // warn-ok: the alias is gone from the index; update follows latest
                log::warn("{} was installed as {}@{}, which the index no longer has; following latest",
                          match->canonicalName, match->canonicalName, alias);
            }
        }
    }

    // As it is typed: the default index's package by its bare name.
    const auto spelled = xvm::normalized_package(match->canonicalName);
    auto latest = match->version_key();
    const auto [currentActive, serves] = version_in_use(match->canonicalName);
    // The platform in use stays; one that is further is the person's to choose.
    const auto say_what_is_beside = [&] {
        if (platforms::split(target.substr(std::min(target.find('@'), target.size()))).platform.empty())
            if (const auto other = newer_beside(catalog, *match))
                log::next(std::format("xlings update {}", platforms::stated(spelled, other->platform)), std::format("{} is there for {}", other->version, other->platform));
    };

    nlohmann::json planPayload;
    planPayload["name"]    = match->canonicalName;
    planPayload["current"] = currentActive;
    planPayload["latest"]  = latest;
    if (!following.empty()) planPayload["alias"] = following;   // 1.20
    stream.emit(DataEvent{"update_plan", planPayload.dump()});

    if (currentActive.empty()) {
        log::warn("{} is not installed — run: xlings install {}",
                  match->canonicalName, match->canonicalName);
        return 0;
    }

    // The version in use may have been packaged again since: asked for by its name, it is brought as an install brings it.
    const auto packaged = currentActive == latest ? repackaged(catalog, *match) : std::nullopt;
    if (currentActive == latest && !packaged) {
        log::result("{}@{} is already the latest{}", match->canonicalName, currentActive,
                     following.empty() ? std::string{} : " " + following);
        say_what_is_beside();
        return 0;
    }
    const auto what = packaged ? std::format("{}@{} from revision {} to {}", match->canonicalName, latest, packaged->installed, packaged->available)
                               : std::format("{} from {} to {}", match->canonicalName, currentActive, latest);

    if (!yes) {
        int rc = 0;
        if (!confirmed_or_refused_(
                stream, "confirm_update",
                std::format("Upgrade {} ?", what),
                "y",
                std::format("upgrade {}", what),
                WhenNobodyCanAnswer::Proceed, &rc)) {
            return rc;
        }
    }

    // Install the new version. cmd_install handles dependency resolution,
    // download, and hooks. We pass yes=true because the user already
    // confirmed the upgrade above (and hook-driven sub-installs should
    // never re-prompt regardless). useAfterInstall because update by
    // definition moves the active pointer forward to the new version -- the
    // package's own: a command another package provides stays with it (D248).
    std::vector<std::string> installTargets = { spelled + "@" + platforms::exact(latest) };
    bool inStore = false;
    auto rc = cmd_install(installTargets, /*yes=*/true, /*noDeps=*/false, stream,
                          /*forceGlobal=*/false, /*cancel=*/nullptr,
                          /*dryRun=*/false, /*useAfterInstall=*/serves, &inStore);
    if (rc != 0 || FetchAhead::fetching()) return rc;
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
    if (packaged) summaryPayload["revision"] = {{"from", packaged->installed}, {"to", packaged->available}};   // 1.26
    stream.emit(DataEvent{"update_summary", summaryPayload.dump()});

    if (packaged) {
        log::changed(std::format("upgraded {}@{}: revision {} -> {}", match->canonicalName, latest, packaged->installed, packaged->available),
                     std::format("{}@{} in use", match->canonicalName, latest), {});
        return 0;
    }
    // A payload that was already in the store was not upgraded by this
    // command; only the active version moved, and the line says exactly that
    // after "is in the store".
    const auto now = std::format("{}@{} in use", match->canonicalName, latest), was = "was " + currentActive;
    if (inStore)
        log::changed(std::format("active: {} -> {}", currentActive, latest), now, was);
    else
        log::changed(std::format("upgraded {}: {} -> {}", match->canonicalName, currentActive, latest), now, was);
    log::next(std::format("xlings remove {}@{}", spelled, currentActive), "the old version is still here");
    say_what_is_beside();
    return 0;
}

}  // namespace

InUse version_in_use(const std::string& package) {
    const auto id = xvm::normalized_package(package);
    const auto name = id.substr(id.rfind(':') + 1);
    const auto db = Config::versions();
    const auto& active = Config::effective_workspace();
    const auto here = xvm::packages_named(db, Config::workspace_installed(), active, Config::configured_identities(), name);
    const auto it = std::ranges::find(here, id, &xvm::NamedPackage::id);
    if (it == here.end()) return {};
    if (!it->active.empty()) return {it->active, true};
    const auto serves = [&](const std::string& version) {
        const auto at = xvm::registration_of_package(db, id, version);
        return at && xvm::get_active_version(active, at->first) == at->second;
    };
    if (const auto v = std::ranges::find_if(it->versions, serves); v != it->versions.end()) return {*v, true};
    const auto declared = xvm::strip_namespace(xvm::get_active_version(active, name));
    const auto named = [&](const std::string& version) { return !declared.empty() && semver::satisfies_expr(version, declared); };
    const auto v = std::ranges::find_if(it->versions, named);
    return {v != it->versions.end() ? *v : it->versions.front(), false};
}

std::vector<xvm::NamedPackage> packages_here(const std::string& package, const std::string& subos) {
    const ScopedSubosOverride scope(subos);
    const auto name = package.substr(0, package.find('@'));
    return xvm::packages_named(Config::versions(), Config::workspace_installed(), Config::workspace(),
                               Config::configured_identities(), name.substr(name.rfind(':') + 1));
}

std::expected<std::string, std::vector<std::string>> installed_target(const std::string& target, const std::string& subos) {
    const auto parsed = parse_package_target(target);
    const auto& name = parsed.name;
    const auto version = platforms::with(parsed.version, parsed.platform);
    const bool named = parsed.explicitNamespace;
    if (named || name.empty()) return target;
    auto here = packages_here(name, subos);
    const auto has = [&](const xvm::NamedPackage& p) {
        return std::ranges::any_of(p.versions, [&](const auto& v) { return semver::satisfies_expr(v, version); });
    };
    if (!version.empty() && std::ranges::any_of(here, has)) std::erase_if(here, std::not_fn(has));
    if (here.empty()) return target;
    if (const auto* chosen = xvm::bare_choice(here)) return chosen->id + (version.empty() ? "" : "@" + version);
    std::vector<std::string> several;
    for (const auto& p : here) several.push_back(p.id);
    return std::unexpected(std::move(several));
}

std::expected<std::string, std::vector<std::string>> removal_target(const std::string& target, const std::string& subos) {
    auto meant = installed_target(target, subos);
    const auto parsed = parse_package_target(target);
    const auto& command = parsed.name;
    const auto& version = parsed.version;
    const auto& ns = parsed.namespaceName;
    const bool named = parsed.explicitNamespace;
    if (!meant || !version.empty() || !packages_here(target, subos).empty()) return meant;
    const ScopedSubosOverride scope(subos);
    const auto db = Config::versions();
    // Its own copy: reading the packages of a named SubOS below loads that one's state again.
    const auto installed = Config::workspace_installed();
    const auto at = installed.find(command);
    if (at == installed.end()) return meant;
    const auto serving = xvm::get_active_version(Config::workspace(), command);
    std::set<std::string> owners;
    for (const auto& key : at->second) {
        if (!xvm::has_version(db, command, key)) continue;
        const auto of = xvm::package_of(db, command, key);
        if (named && of.ns != ns) continue;
        const auto package = xvm::normalized_package(of.ns + ":" + of.package);
        std::size_t versions = 0;
        for (const auto& here : packages_here(package, subos))
            if (here.id == package) versions = here.versions.size();
        const auto owner = versions < 2 ? package : package + "@" + of.version;
        if (key == serving) return owner;
        owners.insert(owner);
    }
    if (owners.empty()) return meant;
    if (owners.size() == 1) return *owners.begin();
    return std::unexpected(std::vector<std::string>(owners.begin(), owners.end()));
}

bool installed_within(const std::string& package, const std::string& constraint, const std::string& subos) {
    const auto id = xvm::normalized_package(package);
    return std::ranges::any_of(packages_here(package, subos), [&](const xvm::NamedPackage& p) {
        return p.id == id && std::ranges::any_of(p.versions, [&](const auto& v) { return semver::satisfies_expr(v, constraint); });
    });
}

std::string full_name(const std::string& name) {
    const auto& catalog = get_catalog();
    return catalog.is_loaded() ? catalog.full_name(name) : name;
}

int several_here(const std::string& target, std::span<const std::string> packages, std::string_view command) {
    const auto at = target.find('@');
    std::vector<diag::Action> ways;
    for (const auto& package : packages)
        ways.push_back({ways.empty() ? "name one" : "or", std::format("xlings {} {}{}", command, package,
                                                                       at == std::string::npos ? "" : target.substr(at))});
    diag::emit({
        .code    = "xim.ambiguous_target",
        .summary = std::format("'{}' names {} installed packages", target.substr(0, at), packages.size()),
        .actions = std::move(ways),
        .nothingChanged = true,
    });
    return 2;
}

int cmd_update(const std::string& target, bool yes, EventStream& stream, bool indexOnly) {
    SyncReport report;
    if (const int rc = update_(target, yes, stream, indexOnly, report); rc != 0) return rc;
    // Bringing the indexes up to date is what `update` alone was asked for, and its exit code is whether it did
    // (the contract of results, C1; D238). A package's update goes on with the index there is.
    return target.empty() && report.asked_failed() ? 1 : 0;
}

int cmd_update_for_client(EventStream& stream) {
    SyncReport report;
    if (const int rc = update_({}, /*yes=*/true, stream, /*indexOnly=*/true, report); rc != 0) return rc;
    return report.failed(Config::DEFAULT_INDEX_REPO_NAME) ? 1 : 0;
}

}
