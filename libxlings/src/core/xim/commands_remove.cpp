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
import xlings.core.xvm.graph;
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

    // The edges the installs recorded, with this scope's `[bindings]` over the recipes' kinds (design
    // 2026-12-14 D103): a dependent bound to exactly this version runs on it whatever else is active.
    auto graph = xvm::graph::read(Config::stores());
    xvm::graph::apply_bindings(graph, Config::bindings());
    const auto bound_to_target = [&](const std::string& dependent, const std::string& dependentVersion) {
        const auto from = bare_of(dependent) + "@" + dependentVersion;
        for (const auto* edge : graph.into(targetBare))
            if (edge->from == from && edge->kind == xvm::graph::Kind::bound && edge->resolved == version) return true;
        return false;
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
        bool unreadableRecord = false;
        if (fs::is_regular_file(record, rec_ec)) {
            auto doc = nlohmann::json::parse(
                luban::platform::read_file_to_string(record.string()), nullptr, false);
            unreadableRecord = doc.is_discarded() || !doc.is_object();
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
                if (d.reason == "runner") {
                    log::println("    {}@{}  is a program of format {} it runs, and no other installed runner does",
                                 d.name, d.version, d.detail);
                } else if (d.reason == "unsatisfied") {
                    log::println("    {}@{}  runs it, and no other installed version meets {}",
                                 d.name, d.version, d.detail);
                } else if (d.reason == "bound") {
                    log::println("    {}@{}  is bound to it: it runs on exactly this version",
                                 d.name, d.version);
                } else if (d.reason == "unreadable") {
                    log::println("    {}@{}  has a record that cannot be read ({}), so what it runs on is unknown",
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

    // The candidates: every registered version (strictly older than the bound, when there is one).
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
                if (bounded) {
                    if (!semver::parse(v)) { keep.push_back({v, "not a version"}); continue; }
                    if (semver::compare(v, threshold) >= 0) continue;
                }
                candidates.push_back(v);
                if (auto colon = key.find(':'); colon != std::string::npos) {
                    coordinate[v] = std::format("{}:{}@{}", key.substr(0, colon), bareName, v);
                }
            }
        }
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
            return std::unexpected(1);
        }
        if (!state.contains("workspace")) continue;
        auto active = xvm::strip_namespace(xvm::get_active_version(
            xvm::subos_workspace_from_json(state["workspace"]).active, bareName));
        if (!active.empty()) inUse.try_emplace(active, std::format("used by project {}", root.string()));
    }
    result.forgotten = gone;
    result.forgot = !dryRun;
    if (xvm::is_xlings_binary(bareName)) {
        inUse.try_emplace(std::string(Info::VERSION), "the running xlings");
    }

    std::vector<RemovalPlan::Going> going;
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
            auto check = removal_check(catalog, bareName, {}, g.version, g.dir, goingVersions);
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
    for (const auto& g : plan.remove) {
        auto where = g.where;
        if (where.empty()) where.push_back(std::string{});
        int one = 0;
        for (const auto& subosName : where) {
            one = cmd_remove(g.target, /*yes=*/true, stream,
                             /*force=*/false, /*all=*/false, subosName);
            if (one != 0) break;
        }
        if (one != 0) { rc = one; continue; }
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
        log::println("  remove  {:<20} {}", g.version, destructive_log::human_bytes(g.bytes));
    }
    for (const auto& [v, why] : plan.keep) log::println("  keep    {:<20} {}", v, why);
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
    if (abi::is_runtime(bare))
        if (auto moved = abi::refresh(Config::paths().homeDir, std::format("remove {}", target)); moved)
            for (const auto& w : moved->what) log::info("runtime {}", w);
    // The runtime loader's cache (design 2026-12-18, D167) follows what the
    // home still declares; nothing declared before or after writes nothing.
    // Inside a root the runtime is its generation's, never changed from here.
    const char* rootInstance = std::getenv("XLINGS_ROOT_INSTANCE");
    if (rc == 0 && !(rootInstance && *rootInstance)) {
        const auto cache = abi::host_cache(Config::paths().homeDir, std::format("remove {}", target));
        for (const auto& w : cache.what) log::info("loader cache {}", w);
        for (const auto& f : cache.findings)
            // warn-ok: the removal is done; what the cache lacks is `self doctor`'s finding
            log::warn("loader cache: {}", f);
    }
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

}  // namespace xlings::xim
