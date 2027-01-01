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
import xlings.core.xim.logical_home;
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
import xlings.core.xself.scope_change;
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
import xlings.core.xvm.graph;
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


std::expected<bool, std::string>
selected_payloadless_config_has_uninstall_(
        PackageCatalog& catalog,
        const PackageMatch& match) {
    auto package = catalog.load_package(match);
    if (!package) return std::unexpected(package.error());
    if (package->type != xpkg::PackageType::Config) return false;

    const auto hasDeps = [&](const auto& deps) {
        auto it = deps.find(match.platform);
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
        / match.version_key();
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
    auto context = make_execution_context({ .platform = match.platform, .recipe = match.pkgFile });
    auto executor = lua_boundary::create_executor(recipe, context);
    if (!executor) return std::unexpected(executor.error());
    return executor->has_hook(xpkg::HookType::Uninstall);
}

namespace {

// Whether a package's id, or the name another package's recipe calls it by, is the target: by identity where the
// target's is known, by bare name otherwise (design 2026-12-27 §9.2, D244).
struct IsTarget_ {
    PackageCatalog& catalog;
    std::string bare;        // `duo`
    std::string canonical;   // `intel:duo`; empty: only the name is known

    static std::string name_of(const std::string& spec) { return spec.substr(0, spec.find('@')); }
    static std::string bare_of(const std::string& spec) {
        const auto name = name_of(spec);
        return name.substr(name.rfind(':') + 1);
    }
    bool operator()(const std::string& package) const {
        return canonical.empty() ? bare_of(package) == bare
                                 : xvm::normalized_package(name_of(package)) == xvm::normalized_package(canonical);
    }
    // A dependency as the recipe of `declarer` writes it: a bare name is its own index's package first.
    bool named_by(const std::string& dependency, const PackageMatch& declarer) const {
        if (bare_of(dependency) != bare) return false;
        if (canonical.empty()) return true;
        const DeclaringRepo index{.repoName = declarer.repoName, .scope = declarer.scope};
        const auto name = catalog.full_name(name_of(dependency), &index);
        return !name.contains(':') || (*this)(name);   // a name the indexes no longer answer may be it
    }
};

}  // namespace

std::vector<std::string> needed_by_none(PackageCatalog& catalog) {
    std::set<std::string> here, needed;
    for (const auto& rec : collect_inventory(catalog, /*allSubos=*/false)) {
        here.insert(rec.canonicalName);
        const auto match = catalog.resolve_target(rec.canonicalName + "@" + rec.version, platforms::own());
        if (!match) continue;
        const auto text = luban::platform::read_file(match->storeRoot / package_store_name(match->namespaceName, match->name) / match->version_key() / ".xlings-resolution.json");
        const auto record = nlohmann::json::parse(text.value_or(""), nullptr, false);
        for (const auto& one : record.is_object() ? record.value("deps", nlohmann::json::array()) : nlohmann::json::array())
            if (const auto name = one.is_object() ? one.value("name", std::string{}) : std::string{}; name != rec.canonicalName) needed.insert(name);
    }
    std::vector<std::string> out;
    std::ranges::set_difference(here, needed, std::back_inserter(out));
    return out;
}

std::vector<Dependent> direct_dependents_of(PackageCatalog& catalog,
                                            std::string_view targetBare,
                                            std::string_view targetCanonical) {
    std::vector<Dependent> dependents;
    const IsTarget_ is_target{catalog, std::string(targetBare), std::string(targetCanonical)};

    // Current subos only. A package installed in another subos resolves
    // through that subos's own payloads; removing THIS target here detaches
    // rather than deletes, which is exactly the case that must not be
    // reported as breaking anything.
    for (const auto& rec : collect_inventory(catalog, /*allSubos=*/false)) {
        if (is_target(rec.canonicalName)) continue;

        auto depMatch = catalog.resolve_target(
            rec.canonicalName + "@" + rec.version, platforms::own());
        if (!depMatch) continue;
        // What this consumer's install actually resolved, when it recorded it.
        // Read before the recipe: the recipe says what it ASKED for, the record
        // says which package it GOT, and only the second can tell two
        // same-named packages apart.
        if (!targetCanonical.empty()) {
            const auto record = depMatch->storeRoot
                / package_store_name(depMatch->namespaceName, depMatch->name)
                / depMatch->version_key() / ".xlings-resolution.json";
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
        if (auto it = depPkg->xpm.runtime_deps.find(depMatch->platform);
            it != depPkg->xpm.runtime_deps.end() && !it->second.empty()) {
            list = &it->second;
        } else if (auto it2 = depPkg->xpm.deps.find(depMatch->platform);
                   it2 != depPkg->xpm.deps.end() && !it2->second.empty()) {
            list = &it2->second;
        }
        if (!list) continue;

        for (const auto& dep : *list) {
            // "xim:zlib@1.3.1" -> "xim:zlib": a version range must not make a
            // real dependency invisible to this check.
            if (is_target.named_by(dep, *depMatch)) {
                dependents.push_back({rec.canonicalName, rec.version});
                break;
            }
        }
    }
    return dependents;
}

namespace {

// The scope in a sentence: a project's own SubOS has no name of its own.
std::string place_() {
    const auto label = Config::scope_label();
    return label.starts_with("project ") ? label : "SubOS " + label;
}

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
    const IsTarget_ is_target{catalog, std::string(targetBare), std::string(targetCanonical)};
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

    // The edges the installs recorded, with this scope's `[bindings]` over the recipes' kinds (design
    // 2026-12-14 D103): a dependent bound to exactly this version runs on it whatever else is active.
    auto graph = xvm::graph::read(Config::stores());
    xvm::graph::apply_bindings(graph, Config::bindings());
    const auto bound_to_target = [&](const std::string& dependent, const std::string& dependentVersion) {
        const auto from = IsTarget_::bare_of(dependent) + "@" + dependentVersion;
        for (const auto* edge : graph.into(targetBare))
            if (edge->from == from && edge->kind == xvm::graph::Kind::bound && edge->resolved == version) return true;
        return false;
    };

    for (const auto& rec : collect_inventory(catalog, /*allSubos=*/false)) {
        if (is_target(rec.canonicalName)) continue;
        auto depMatch = catalog.resolve_target(rec.canonicalName + "@" + rec.version, platforms::own());
        if (!depMatch) continue;
        const auto consumerDir = depMatch->storeRoot
            / package_store_name(depMatch->namespaceName, depMatch->name) / depMatch->version_key();

        // What its install resolved, when it recorded it.
        std::error_code rec_ec;
        const auto record = consumerDir / ".xlings-resolution.json";
        bool unreadableRecord = false;
        if (fs::is_regular_file(record, rec_ec)) {
            auto doc = nlohmann::json::parse(
                luban::platform::read_file_to_string(record.string()), nullptr, false);
            unreadableRecord = doc.is_discarded() || !doc.is_object();
            if (!doc.is_discarded() && doc.contains("deps") && doc["deps"].is_array()) {
                for (const auto& d : doc["deps"]) {
                    if (!d.is_object()) continue;
                    const auto name = d.value("name", std::string{});
                    if (!is_target(name)) continue;
                    // It resolved another version: this removal is not its
                    // business -- unless that version is gone already, and
                    // then it runs whichever one PATH finds.
                    if (d.value("version", std::string{}) != version) {
                        std::error_code gone_ec;
                        const auto recorded = as_logical(d.value("install_dir", std::string{}),
                                                         Config::logical_home(), Config::paths().homeDir);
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
                    } else if (bound_to_target(rec.canonicalName, rec.version)) {
                        out.blockers.push_back({rec.canonicalName, rec.version, "bound",
                                                constraint_of(d.value("spec", std::string{}))});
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
        if (auto it = depPkg->xpm.runtime_deps.find(depMatch->platform);
            it != depPkg->xpm.runtime_deps.end() && !it->second.empty()) {
            list = &it->second;
        } else if (auto it2 = depPkg->xpm.deps.find(depMatch->platform);
                   it2 != depPkg->xpm.deps.end() && !it2->second.empty()) {
            list = &it2->second;
        }
        if (!list) continue;
        for (const auto& dep : *list) {
            if (!is_target.named_by(dep, *depMatch)) continue;
            const auto constraint = constraint_of(dep);
            if (!constraint.empty() && !semver::satisfies_expr(version, constraint)) break;
            // A record that cannot be read does not say which version it resolved: "could not read"
            // is never "none", so it blocks, naming the file.
            if (unreadableRecord) {
                out.blockers.push_back({rec.canonicalName, rec.version, "unreadable", record.string()});
                break;
            }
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

    // A program it runs (design 2026-12-11 §7.5): a record of this scope whose format resolves to this
    // version, and to no installed runner once it is gone.
    const auto db = Config::versions();
    const auto table = Config::runners();
    const auto& active = Config::effective_workspace();
    const auto runnerPackage = targetCanonical.empty() ? targetBare : targetCanonical;
    auto after = xvm::runner::without(db, runnerPackage, version);
    for (const auto& going : alsoGoing) after = xvm::runner::without(after, runnerPackage, going);
    for (const auto& [program, info] : db) {
        for (const auto& [key, data] : info.versions) {
            if (data.format.empty() || xvm::runner::native(data.format, table)) continue;
            const auto now = xvm::runner::resolve(db, active, table, data.format, data.runner);
            if (!now || !*now) continue;
            const auto runner = after.find((*now)->target);
            if (runner != after.end() && runner->second.versions.contains((*now)->versionKey)) continue;
            if (xvm::runner::resolve(after, active, table, data.format, data.runner)) continue;
            out.blockers.push_back({program, xvm::strip_namespace(key), "runner", data.format});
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

    auto match = catalog.resolve_target(resolveTarget, platforms::own());
    // Where the store keeps it, for the postcondition below (said before the removal changes
    // anything the match refers to).
    std::filesystem::path removedPayload;
    if (match)
        removedPayload = (match->storeRoot.empty() ? Config::paths().dataDir / "xpkgs" : match->storeRoot)
                         / package_store_name(match->namespaceName, match->name) / match->version_key();
    if (match) {
        displayName = match->canonicalName;
        displayVersion = match->version_key();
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
            // By the package: the payload-already-gone case is what a repair's
            // `remove --force` cleans up, and another package's record of this
            // version is not it.
            const bool hasDbRecord = !xvm::key_of_package(Config::versions(), match->name, match->canonicalName,
                                                          match->version_key()).empty();
            if (!hasDbRecord) {
                log::warn("{}@{} is not installed", displayName, displayVersion);
                return 0;
            }
        }

        // THE VERSION THAT BACKS THE RUNNING IMAGE IS NOT REMOVED (xlings#780).
        //
        // That is this process's release, or the version the home's entry
        // resolves to. Removing it deletes the client's image, and every
        // command after it ends with "no xlings image found". The guard asked
        // whether ONE version was installed: a home a bundle installed has no
        // version record for the client at all, and in the index's install
        // tests `remove xim:xlings` of the runner's own client then broke the
        // rest of the job on every system. Several installed versions do not
        // make the running one removable either; another version is chosen
        // first, and `xlings self uninstall` removes xlings itself.
        if (xvm::is_xlings_binary(match->name)) {
            const auto active = xvm::get_active_version(Config::effective_workspace(), "xlings");
            // The same release may be here of two platforms: then the one in use is kept, and the other may go.
            const bool running = match->version == Info::VERSION && platforms::bare(xvm::strip_namespace(active)) != match->version;
            if (running || match->version_key() == active) {
                log::error("{}@{} {}; it is not removed", match->canonicalName, match->version,
                           running ? "is the running xlings" : "is the version the home's entry starts");
                log::next("xlings use xlings <version>", "choose another version first, then remove this one");
                log::next("xlings self uninstall", "or remove xlings itself");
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
        const auto targetBare =
            IsTarget_::bare_of(match ? match->canonicalName : target);

        // With a resolved payload the question is about THIS version
        // (removal_check); without one, by name, as before.
        luban::journal::Timed guardTimed("remove guard");
        RemovalCheck check;
        if (match && !match->version.empty()) {
            const auto storeRoot = match->storeRoot.empty()
                ? Config::paths().dataDir / "xpkgs" : match->storeRoot;
            check = removal_check(catalog, targetBare, match->canonicalName, match->version_key(),
                storeRoot / package_store_name(match->namespaceName, match->name) / match->version_key());
        } else {
            for (auto& d : direct_dependents_of(catalog, targetBare)) {
                check.blockers.push_back({d.name, d.version, "linked", {}});
            }
        }

        if (!check.blockers.empty()) {
            log::error("{}@{} is required by {} installed package(s) in subos '{}':",
                       displayName, displayVersion, check.blockers.size(), subos);
            for (const auto& d : check.blockers) {
                if (d.reason == "runner") {
                    log::detail("{}@{}  is a program of format {} it runs, and no other installed runner does",
                                 d.name, d.version, d.detail);
                } else if (d.reason == "unsatisfied") {
                    log::detail("{}@{}  runs it, and no other installed version meets {}",
                                 d.name, d.version, d.detail);
                } else if (d.reason == "bound") {
                    log::detail("{}@{}  is bound to it: it runs on exactly this version",
                                 d.name, d.version);
                } else if (d.reason == "unreadable") {
                    log::detail("{}@{}  has a record that cannot be read ({}), so what it runs on is unknown",
                                 d.name, d.version, d.detail);
                } else if (!d.detail.empty()) {
                    log::detail("{}@{}  links it ({})", d.name, d.version, d.detail);
                } else {
                    log::detail("{}@{}", d.name, d.version);
                }
            }
            log::detail("remove those first, or run it again with --force to break the link anyway");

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
            log::detail("{}@{} runs {} from PATH; {} remains", a.name, a.version,
                         targetBare, a.remaining);
        }
    }

    const auto place = place_();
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
                std::format("Remove {}{} from {}?", displayName, suffix, place),
                "n",
                std::format("remove {}{} from {}", displayName, suffix, place),
                WhenNobodyCanAnswer::Refuse, &rc,
                std::format("xlings remove {} --subos {}{} -y", target, subos, force ? " --force" : ""))) {
            return rc;
        }
    }

    Installer installer(catalog);
    std::optional<luban::journal::Timed> uninstallTimed(std::in_place, "uninstall");
    auto result = installer.uninstall(resolveTarget);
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
    summaryPayload["place"] = place;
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
int cmd_remove_in_scope_(const std::string& named, bool yes,
                         EventStream& stream, bool force, bool all,
                         PackageCatalog& catalog) {
    // Which package the name means, among those this scope has (design 2026-12-27 §9.2, D245).
    const auto meant = removal_target(named);
    if (!meant) return several_here(named, meant.error(), "remove");
    const auto& target = *meant;
    const auto id = xvm::normalized_package(target.substr(0, target.find('@')));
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
        const auto bareName = id.substr(id.rfind(':') + 1);

        // The name in the workspace may be another package's command: then this one is not here.
        const auto of_name = packages_here(id);
        const bool here = std::ranges::contains(of_name, id, &xvm::NamedPackage::id);
        const bool elsewhere = !of_name.empty() && !here;
        const auto& ws  = Config::workspace();
        const auto& wsi = Config::workspace_installed();
        bool in_active    = ws.contains(bareName) && !ws.at(bareName).empty();
        bool in_installed = wsi.contains(bareName) && !wsi.at(bareName).empty();

        if (elsewhere || (!in_active && !in_installed)) {
            // Which subos(es) DO have this package? Computed first, because it
            // is what separates the two cases below.
            auto referencing = xlings::profile::find_subos_referencing(
                Config::paths().homeDir, bareName);
            std::erase(referencing, subos);
            std::erase_if(referencing, [&](const std::string& other) {
                const auto there = packages_here(id, other);
                return !there.empty() && !std::ranges::contains(there, id, &xvm::NamedPackage::id);
            });

            if (!here && !referencing.empty()) {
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
                        "nothing to remove", id,
                        Config::scope_label()),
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
                                      id, referencing.front()) },
                        // Task 5: the scripted version of switching to each
                        // referencing subos and removing it there by hand.
                        { "remove it everywhere",
                          std::format("xlings remove {} --all-subos", id) },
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
            // A package the scope recorded needs no search: its registration,
            // or its payload in the store of its own index (a project's index
            // keeps its payloads in the project), says it is here. Searched in
            // the home's store alone, one of a project's index was "not
            // installed", and its declaration was taken out all the same.
            const auto recorded = [&](const std::string& version) {
                if (xvm::registration_of_package(Config::versions(), id, version)) return true;
                const auto at = catalog.resolve_target(
                    std::format("{}@{}", id.contains(':') ? id : std::format("{}:{}", xvm::kDefaultNamespace, id), version),
                    platforms::own());
                return at && at->installed;
            };
            bool payloadOnDisk = here
                && std::ranges::any_of(std::ranges::find(of_name, id, &xvm::NamedPackage::id)->versions, recorded);
            if (!payloadOnDisk) {
                namespace fs = std::filesystem;
                const auto wanted = catalog.full_name(id);
                const auto wantedNs = wanted.substr(0, wanted.contains(':') ? wanted.find(':') : 0);
                const auto store = Config::paths().dataDir / "xpkgs";
                std::error_code pec;
                if (fs::is_directory(store, pec)) {
                    for (const auto& pkgDir : luban::platform::dir_entries(store)) {
                        if (!pkgDir.is_directory()) continue;
                        const auto storeName = pkgDir.path().filename().string();
                        auto marker = storeName.find("-x-");
                        if (marker == std::string::npos) continue;
                        if (storeName.substr(marker + 3) != bareName) continue;
                        if (!wantedNs.empty() && storeName.substr(0, marker) != wantedNs) continue;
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
                    target, {});
                std::expected<bool, std::string> executable = false;
                if (selected) {
                    executable = selected_payloadless_config_has_uninstall_(
                        catalog, *selected);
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
                    // No version was named and nothing is registered: nothing would be removed either way.
                    // That no index has the name is said below, by the one line about it.
                    if (selected)   // warn-ok: see above
                        log::warn("the uninstall recipe of {} could not be read, so it counts as absent: {}", target, reason);
                    else
                        log::debug("no uninstall recipe for {}: {}", target, reason);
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
                            if (auto system = home::layers::read_source_snapshot(*physical, Config::system_scope());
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
                            "is nothing to remove", id,
                            Config::scope_label()),
                        .actions = { { "see what is here", "xlings list" } },
                    });
                    return 0;
                }
            }

            if (payloadOnDisk && !here) {
                // The fact, not the outcome: whether the payload goes is
                // decided by who else uses it, and the summary says which.
                // A package the scope recorded, with no command of its own
                // name, is simply installed: nothing to say.
                // warn-ok: says why a payload with no registration is removed
                log::warn("xlings: '{}' is not registered in {}, but a "
                          "payload is on disk; removing what is left of it here",
                          id, place_());
            }
        }
    }

    // DB-first resolution of which version(s) to act on. `resolve_target`
    // (inside cmd_remove_resolved_) is used only for the display name and
    // the payload-on-disk check from here on -- a recipe that has left every
    // index must not block a removal the version DB alone can already do
    // (openxlings/xlings#578).
    std::vector<std::string> resolveTargets;
    const auto bareName = id.substr(id.rfind(':') + 1);
    // The versions are the package's own numbers, not the keys its commands are registered under: a key carries
    // the namespace, and the flavor of one that has it (`intel:3.0.0-intel` for `intel:duo@3.0.0`).
    const auto of_package = [&](const std::vector<xvm::NamedPackage>& packages) -> const xvm::NamedPackage* {
        const auto it = std::ranges::find(packages, id, &xvm::NamedPackage::id);
        return it == packages.end() ? nullptr : &*it;
    };
    // Named so that the indexes answer with this package: its bare name, where they still read it as this one.
    const auto name = [&] {
        if (id.contains(':')) return id;
        const auto read = catalog.full_name(id);
        return xvm::normalized_package(read) == id ? id : std::format("{}:{}", xvm::kDefaultNamespace, id);
    }();
    const auto targetAt = [&](const std::string& version) { return name + "@" + version; };
    // Every version of it the home has registered, whichever scope took it in.
    const auto registered = [&] {
        const auto db = Config::versions();
        return xvm::packages_named(db, {{bareName, xvm::get_all_versions(db, bareName)}}, {}, {}, bareName);
    }();
    // Several and none active: which one is meant is a real question.
    const auto which_one = [&](const std::vector<std::string>& versions) {
        log::error("'{}' has {} versions installed in {} and "
                   "none is active; say which one",
                   id, versions.size(), place_());
        for (const auto& v : versions) log::next(std::format("xlings remove {}@{}", id, v));
        log::next(std::format("xlings remove {} --all", id), "or remove all of them");
        return 2;
    };
    if (const auto at = target.find('@'); at != std::string::npos) {
        // A version several platforms have here names no release by itself: which one goes is the person's to say
        // (design 2027-01-01 §4).
        auto asked = target.substr(at + 1);
        if (platforms::split(asked).platform.empty()) {
            const auto here = packages_here(id);
            const auto* mine = of_package(here);
            std::vector<std::string> same;
            for (const auto& v : mine ? mine->versions : std::vector<std::string>{})
                if (platforms::bare(v) == asked) same.push_back(v);
            if (same.size() > 1) {
                log::error("{} {} is installed for {} platforms in {}; say which one", id, asked, same.size(), place_());
                for (const auto& v : same)
                    log::next(std::format("xlings remove {}@{} --platform {}", id, asked, platforms::named(platforms::split(v).platform)));
                return 2;
            }
            if (same.size() == 1) asked = same.front();
        }
        resolveTargets = { targetAt(asked) };
    } else if (all) {
        // `--all`: every version this target has in the DB, highest
        // first, each going through the full pipeline below. Nothing
        // registered under this name falls through to the ordinary
        // single-shot path so the payloadless-config / absent handling
        // above still decides the outcome.
        if (const auto* mine = of_package(registered))
            for (const auto& v : mine->versions) resolveTargets.push_back(targetAt(v));
        else
            resolveTargets = { target };
    } else {
        const auto of_name = packages_here(id);
        const auto* mine = of_package(of_name);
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
        if (!force && mine && mine->versions.size() > 1 && !mine->active.empty()) {
            log::warn("'{}' has {} versions installed in {}; this "
                      "removes the ACTIVE one only",
                      id, mine->versions.size(), place_());
            for (const auto& v : mine->versions) {
                // warn-ok: the list of what the user may name next
                log::warn("  xlings remove {}@{}", id, v);
            }
        }
        // Fall back to the versions registered when no version of it serves
        // its command (#578: a record with no active binding at all, or
        // another package's command of that name). The catalog's default
        // version pick is the recipe's highest *declared* version, which may
        // not match what's on disk; the records anchor the resolution to
        // reality. Only silently, though, when there is exactly one candidate
        // -- with several and none active, which one the user means is a real
        // question, not a default to guess.
        //
        // A package without a command of its name: the version in use is what
        // `update` reads too. The index's own pick, taken before, could be
        // one that is not here.
        std::string version = mine ? mine->active : std::string{};
        const auto* commands = of_package(registered);
        const auto* candidates = mine ? mine : commands;
        if (version.empty() && candidates) {
            if (commands && candidates->versions.size() > 1) return which_one(candidates->versions);
            version = version_in_use(id).version;
            if (version.empty()) version = candidates->versions.front();
        }
        resolveTargets = { version.empty() ? target : targetAt(version) };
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

std::expected<RemovalPlan, int> plan_removal(const std::string& name, const std::string& threshold,
                                             bool dryRun, EventStream& stream) {
    namespace fs = std::filesystem;
    // An empty threshold is `--unused`: every installed version that nothing uses. With one it is
    // `--older-than`: those among them older than it.
    const bool bounded = !threshold.empty();
    if (name.find('@') != std::string::npos) {
        log::error("{} takes a package name, not a version: {}", bounded ? "--older-than" : "--unused", name);
        return std::unexpected(1);
    }
    if (bounded && !semver::parse(threshold)) {
        log::error("--older-than needs a version, got '{}'", threshold);
        return std::unexpected(1);
    }
    // Held while deciding only; a removal takes it again (cmd_remove), and a lock is not re-entrant.
    std::optional<xvm::StateLock> stateLock;
    if (auto lock = xvm::acquire_state_lock(Config::paths().homeDir); lock) {
        stateLock.emplace(std::move(*lock));
    } else {
        log::error("{}", lock.error());
        return std::unexpected(1);
    }
    Config::reload_state();
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return std::unexpected(1);
    auto& catalog = *loaded;
    RemovalPlan result;
    result.threshold = threshold;
    const auto bareName = name.substr(name.rfind(':') + 1);

    // Which package the name means, among those the home has registered (D245).
    std::string id = xvm::normalized_package(name);
    const auto db = Config::versions();
    if (!name.contains(':')) {
        const auto registered = xvm::packages_named(db, {{bareName, xvm::get_all_versions(db, bareName)}}, {}, {}, bareName);
        if (const auto* chosen = xvm::bare_choice(registered)) {
            id = chosen->id;
        } else if (!registered.empty()) {
            std::vector<std::string> several;
            for (const auto& package : registered) several.push_back(package.id);
            return std::unexpected(several_here(name, several, "remove"));
        }
    }
    // The version of it a key stands for; empty for another package's.
    const auto version_of = [&](const std::string& key) {
        if (key.empty() || !xvm::has_version(db, bareName, key)) return std::string{};
        const auto of = xvm::package_of(db, bareName, key);
        return xvm::normalized_package(of.ns + ":" + of.package) == id ? of.version : std::string{};
    };

    // The candidates: every registered version (strictly older than the bound, when there is one).
    std::vector<std::string> candidates;
    std::vector<std::pair<std::string, std::string>> keep;  // version, why
    const auto target_of = [&](const std::string& v) { return std::format("{}@{}", id, v); };
    for (const auto& key : xvm::get_all_versions(db, bareName)) {
        const auto v = version_of(key);
        if (v.empty() || std::ranges::contains(candidates, v)) continue;
        if (bounded) {
            if (!semver::parse(v)) { keep.push_back({v, "not a version"}); continue; }
            if (semver::compare(v, threshold) >= 0) continue;
        }
        candidates.push_back(v);
    }
    result.name = bareName;
    if (candidates.empty()) {
        result.nothing_installed = true;
        return result;
    }
    version_order::sort_desc(candidates);

    // What is still in use, and where each candidate is installed.
    std::vector<std::string> unreadable;
    const auto snapshots = profile::load_subos_snapshots(Config::paths().homeDir, &unreadable);
    std::map<std::string, std::string> inUse;                    // version -> why
    std::map<std::string, std::vector<std::string>> installedIn; // version -> subos
    for (const auto& snap : snapshots) {
        const auto active = version_of(xvm::get_active_version(snap.workspace.active, bareName));
        if (!active.empty()) inUse.try_emplace(active, std::format("active in subos '{}'", snap.name));
        if (auto it = snap.workspace.installed.find(bareName); it != snap.workspace.installed.end()) {
            for (const auto& key : it->second)
                if (const auto v = version_of(key); !v.empty()) installedIn[v].push_back(snap.name);
        }
    }
    // The projects this home knows (#708). One that is gone -- its directory
    // or its state file -- uses nothing: its entry is derived state, dropped
    // and said so. One whose state cannot be read is not "uses nothing"
    // ("could not read" is never "empty"): what it uses is unknown, so the
    // command stops before removing anything.
    const auto places = Config::project_places();
    const auto projects = profile::load_project_snapshots(Config::paths().homeDir, places);
    if (!projects.unreadable.empty()) {
        const auto& place = projects.unreadable.front();
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = std::format("the state of project {} cannot be read ({}): what it uses is unknown, "
                                   "so nothing was removed", place.root.string(), place.state_file().string()),
            .recoverable = true,
            .hint = std::format("repair {} (or delete the project's .xlings directory), then run this again",
                                place.state_file().string()),
        });
        return std::unexpected(1);
    }
    std::vector<std::string> gone;
    for (const auto& place : projects.gone) {
        gone.push_back(place.root.string());
        if (!dryRun) Config::forget_known_project(place.root);
    }
    for (const auto& project : projects.readable) {
        const auto why = std::format("used by project {}", project.place.root.string());
        if (const auto active = version_of(xvm::get_active_version(project.workspace.active, bareName)); !active.empty())
            inUse.try_emplace(active, why);
        const auto installed = project.workspace.installed.find(bareName);
        if (installed == project.workspace.installed.end()) continue;
        for (const auto& key : installed->second)
            if (const auto version = version_of(key); !version.empty()) inUse.try_emplace(version, why);
    }
    result.forgotten = gone;
    result.forgot = !dryRun;
    if (xvm::is_xlings_binary(bareName)) {
        for (const auto& v : candidates)
            if (platforms::bare(v) == Info::VERSION) inUse.try_emplace(v, "the running xlings");
    }

    std::vector<RemovalPlan::Going> going;
    for (const auto& v : candidates) {
        if (!unreadable.empty()) {
            keep.push_back({v, std::format("subos '{}' is unreadable", unreadable.front())});
        } else if (auto it = inUse.find(v); it != inUse.end()) {
            keep.push_back({v, it->second});
        } else {
            auto match = catalog.resolve_target(target_of(v), platforms::own());
            fs::path dir;
            if (match) {
                const auto store = match->storeRoot.empty()
                    ? Config::paths().dataDir / "xpkgs" : match->storeRoot;
                dir = store / package_store_name(match->namespaceName, match->name) / match->version_key();
            }
            const auto size = dir.empty() ? destructive_log::Size{} : destructive_log::measure(dir);
            going.push_back({.version = v, .dir = dir, .bytes = size.bytes, .files = size.files,
                             .target = target_of(v), .where = installedIn[v]});
        }
    }
    // A dependent that links one of them keeps it -- asked in every subos it is
    // installed in, with the whole batch counted as gone.
    std::vector<std::string> goingVersions;
    for (const auto& g : going) goingVersions.push_back(g.version);
    std::erase_if(going, [&](const RemovalPlan::Going& g) {
        if (g.dir.empty()) return false;
        auto where = installedIn[g.version];
        if (where.empty()) where.push_back(std::string{});
        for (const auto& subosName : where) {
            ScopedSubosOverride scope(subosName);
            const auto canonical = id.contains(':') ? id : std::format("{}:{}", xvm::kDefaultNamespace, id);
            auto check = removal_check(catalog, bareName, canonical, g.version, g.dir, goingVersions);
            if (!check.blockers.empty()) {
                const auto& b = check.blockers.front();
                keep.push_back({g.version, b.reason == "linked"
                    ? std::format("linked by {}@{}", b.name, b.version)
                    : b.reason == "bound"
                    ? std::format("bound by {}@{}", b.name, b.version)
                    : b.reason == "unreadable"
                    ? std::format("the record of {}@{} cannot be read ({})", b.name, b.version, b.detail)
                    : std::format("{}@{} needs {}", b.name, b.version, b.detail)});
                std::erase(goingVersions, g.version);
                return true;
            }
        }
        return false;
    });

    std::uintmax_t total = 0;
    for (const auto& g : going) total += g.bytes;
    result.remove = std::move(going);
    result.keep = std::move(keep);
    result.bytes = total;
    return result;
}

int apply_removal(const RemovalPlan& plan, bool yes, EventStream& stream) {
    const std::string flag = plan.threshold.empty() ? "--unused" : "--older-than " + plan.threshold;
    int rc = 0;
    auto lock = Config::begin_change();
    if (!lock) {
        log::error("{}", lock.error());
        return 1;
    }
    // Scope by scope, so that each is one change of it, however many versions leave it.
    std::set<std::string> scopes;
    std::map<std::string, int> failed;
    for (const auto& g : plan.remove) {
        if (g.where.empty()) scopes.insert(std::string{});
        scopes.insert(g.where.begin(), g.where.end());
    }
    for (const auto& name : scopes) {
        ScopedSubosOverride scope(name);
        xself::RoutesTogether together;
        for (const auto& g : plan.remove) {
            if (failed.contains(g.target) || (g.where.empty() ? !name.empty() : !std::ranges::contains(g.where, name))) continue;
            if (const int one = cmd_remove(g.target, /*yes=*/true, stream, /*force=*/false, /*all=*/false, name); one != 0)
                failed[g.target] = one;
        }
        for (const auto& refused : together.finish()) {
            log::error("not removed{}: {}", refused.name.empty() ? "" : " (" + refused.name + ")", refused.why);
            rc = 1;
        }
    }
    for (const auto& g : plan.remove) {
        if (const auto it = failed.find(g.target); it != failed.end()) { rc = it->second; continue; }
        destructive_log::record({.op = "package-remove", .path = g.dir,
                                 .bytes = g.bytes, .files = g.files,
                                 .confirmedBy = yes ? "-y" : "terminal",
                                 .detail = flag});
    }
    return rc;
}

int cmd_remove_unused(const std::string& name, const std::string& threshold,
                      bool yes, bool dryRun, EventStream& stream) {
    const bool bounded = !threshold.empty();
    const std::string flag = bounded ? "--older-than " + threshold : "--unused";
    auto planned = plan_removal(name, threshold, dryRun, stream);
    if (!planned) return planned.error();
    const auto& plan = *planned;
    if (plan.nothing_installed) {
        if (bounded) log::println("{}: nothing installed is older than {}", plan.name, threshold);
        else log::println("{}: no version is installed", plan.name);
        return 0;
    }
    if (!plan.forgotten.empty()) {
        const auto& gone = plan.forgotten;
        log::println("{} known project(s) no longer exist{}: {}", gone.size(),
                     plan.forgot ? " and were forgotten" : " (they would be forgotten)",
                     gone.size() <= 3 ? [&] { std::string l; for (const auto& g : gone) l += (l.empty() ? "" : ", ") + g; return l; }()
                                      : std::format("{}, and {} more", gone.front(), gone.size() - 1));
    }

    nlohmann::json json;
    json["name"] = plan.name;
    if (bounded) json["older_than"] = threshold;
    else json["unused"] = true;
    json["dry_run"] = dryRun;
    json["bytes"] = plan.bytes;
    json["remove"] = nlohmann::json::array();
    for (const auto& g : plan.remove) json["remove"].push_back({{"version", g.version}, {"bytes", g.bytes}});
    json["keep"] = nlohmann::json::array();
    for (const auto& [v, why] : plan.keep) json["keep"].push_back({{"version", v}, {"reason", why}});
    stream.emit(DataEvent{"remove_plan", json.dump()});

    if (bounded) {
        log::println("{}: {} version(s) older than {} ({})", plan.name, plan.remove.size(), threshold,
                     destructive_log::human_bytes(plan.bytes));
    } else {
        log::println("{}: {} version(s) nothing uses ({})", plan.name, plan.remove.size(),
                     destructive_log::human_bytes(plan.bytes));
    }
    for (const auto& g : plan.remove) {
        log::detail("remove  {:<20} {}", g.version, destructive_log::human_bytes(g.bytes));
    }
    for (const auto& [v, why] : plan.keep) log::detail("keep    {:<20} {}", v, why);
    if (plan.remove.empty() || dryRun) return 0;

    if (!yes) {
        int rc = 0;
        if (!confirmed_or_refused_(stream, "confirm_remove",
                std::format("Remove {} version(s) of {} ({})?", plan.remove.size(), plan.name,
                            destructive_log::human_bytes(plan.bytes)),
                "n",
                bounded ? std::format("remove {} version(s) of {} older than {}", plan.remove.size(), plan.name, threshold)
                        : std::format("remove {} unused version(s) of {}", plan.remove.size(), plan.name),
                WhenNobodyCanAnswer::Refuse, &rc,
                std::format("xlings remove {} {} -y", plan.name, flag))) {
            return rc;
        }
    }
    return apply_removal(plan, yes, stream);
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
    if (abi::is_runtime(bare) || abi::provides_family(Config::paths().homeDir, bare))
        if (auto moved = abi::refresh(Config::paths().homeDir, std::format("remove {}", target)); moved)
            for (const auto& w : moved->what) log::info("runtime {}", w);
    // The runtime loader's cache (design 2026-12-18, D167) follows what the
    // home still declares; nothing declared before or after writes nothing.
    // Inside a root the runtime is its generation's, never changed from here.
    const char* rootInstance = xlings::utils::env_cstr("XLINGS_ROOT_INSTANCE");
    if (rc == 0 && !(rootInstance && *rootInstance)) {
        const auto cache = abi::host_cache(Config::paths().homeDir, std::format("remove {}", target));
        for (const auto& w : cache.what) log::info("loader cache {}", w);
        for (const auto& f : cache.findings)
            // warn-ok: the removal is done; what the cache lacks is `self doctor`'s finding
            log::warn("loader cache: {}", f);
    }
    // A home made for another place states that place in what the removal wrote (design 2026-12-25 §12.2).
    if (const auto restated = relocate_home(Config::paths().homeDir, Config::logical_home()); !restated) {
        log::error("{}", restated.error());
        return 1;
    }
    return rc;
}

int cmd_remove_impl_(const std::string& target, bool yes, EventStream& stream,
                     bool force, bool all, std::optional<std::string> subosScope) {
    auto stateLock = Config::begin_change();
    if (!stateLock) {
        log::error("{}", stateLock.error());
        return 1;
    }
    xself::finish_pending();

    // An emulated build installs emulated packages -- correctly, since they
    // have to match this process's ABI, and slowly, since every one of them
    // then runs under Rosetta / WOW64 / qemu. The user is the only one who can
    // decide to switch, and cannot decide if nobody says it. Said at install
    // time because that is when the cost is being incurred.
    if (luban::platform::is_emulated() && !Config::foreign_system()) {
        // warn-ok: a fact about this machine, said once; nothing is decided by it
        log::warn("this xlings is a {} build running on {} hardware; packages "
                  "will match the build, not the machine. A native {} release "
                  "avoids the emulation.",
                  luban::platform::build().arch, luban::platform::host().arch,
                  luban::platform::host().str());
    }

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
        if (!inActive && !inInstalled && packages_here(target).empty() && yes) {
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
        xself::RoutesTogether together;
        int one = cmd_remove_in_scope_(target, yes, stream, force, all, catalog);
        for (const auto& refused : together.finish()) {
            log::error("not removed{}: {}", refused.name.empty() ? "" : " (" + refused.name + ")", refused.why);
            one = 1;
        }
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
    xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", name);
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
        xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", prevEnv_);
        (void)Config::set_active_subos_override(prevOverride_);
    } catch (const std::exception& e) {
        log::debug("ScopedSubosOverride: restore failed: {}", std::string(e.what()));
    } catch (...) {
        log::debug("ScopedSubosOverride: restore failed (unknown exception)");
    }
}

}  // namespace xlings::xim
