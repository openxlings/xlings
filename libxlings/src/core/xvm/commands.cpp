module xlings.core.xvm.commands;

import std;
import xlings.core.platforms;
import xlings.core.view.transaction;
import xlings.core.config;
import xlings.core.system;
import xlings.core.home;
import xlings.home.format;
import xlings.core.home.layers;
import xlings.core.home.domain_producer_source;
import xlings.core.log;
import xlings.core.diag;
import xlings.core.version_order;
import xlings.core.abi;
import luban.subos.manifest;
import luban.platform;
import xlings.runtime;
import nlohmann.json;
import xlings.core.semver;
import xlings.core.entry_binary;
import xlings.core.xself;
import xlings.core.xself.scope_change;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.lock;
import xlings.core.xvm.bindings;
import xlings.core.xvm.inspect;
import xlings.core.xvm.errors;
import xlings.core.xvm.owner;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.runner;
import xlings.core.xvm.graph;
import xlings.core.xvm.shim;
import xlings.core.xvm.materialize;
import xlings.core.xim.logical_home;
import xlings.i18n;

namespace xlings::xvm {

fs::path header_destination_(const HeaderAsset& asset,
                             const fs::path& sysroot_include) {
    return asset.destinationPrefix.empty()
        ? sysroot_include
        : sysroot_include / fs::path(asset.destinationPrefix);
}

bool sysroot_source_is_local_(const fs::path& src) {
    std::error_code ec;
    const auto canon = fs::weakly_canonical(src, ec);
    const auto& probe = ec ? src : canon;
    const auto under = [&](const fs::path& root) {
        if (root.empty()) return false;
        std::error_code rec;
        auto canonRoot = fs::weakly_canonical(root, rec);
        const auto& r = rec ? root : canonRoot;
        auto a = probe.string(), b = r.string();
        return a == b || a.starts_with(b + static_cast<char>(fs::path::preferred_separator))
            || a.starts_with(b + "/");
    };
    const auto& p = Config::paths();
    if (under(p.dataDir) || under(p.homeDir)) return true;
    const auto versions = Config::versions();
    for (const auto& [target, info] : versions)
        for (const auto& [version, data] : info.versions)
            if (!data.sourceHome.empty() && home::layers::owns_source_payload(data.sourceHome, src)) return true;
    return false;
}

namespace {
// The key a request names among a target's versions: the newest (`latest`), the version in use on another platform
// (`+openkal`: a platform and no version), or a version, a prefix or a constraint. Without a platform it is answered by
// the scope's order.
std::string key_asked_for_(const VersionDB& db, const std::string& target, const std::string& request) {
    const auto info = db.find(target);
    if (info == db.end()) return {};
    const auto [ns, rest] = parse_ns_version(request);
    const auto asked = platforms::split(rest);
    const auto order = asked.platform.empty() ? Config::platforms() : std::vector{platforms::named(asked.platform)};
    const auto newest = [&] {
        auto key = pick_highest_version(info->second.versions, order);
        const bool other = !asked.platform.empty() && platforms::named(platforms::split(strip_namespace(key)).platform) != order.front();
        return other ? std::string{} : key;
    };
    if (asked.version == "latest") return newest();
    if (!asked.version.empty() || asked.platform.empty()) {
        // A key is a key: what a command of xlings itself asks for names its platform by naming none.
        if (const auto exact = match_version(db, target, request); exact == request) return exact;
        return match_version(db, target, request, order);
    }
    const auto now = std::string(platforms::bare(strip_namespace(get_active_version(Config::effective_workspace(), target))));
    if (!now.empty())
        if (auto same = match_version(db, target, make_ns_version(ns, platforms::exact(platforms::key(asked.platform, now)))); !same.empty()) return same;
    return newest();
}

fs::path materialization_root_(const fs::path& destination, std::span<const materialize::AssetClaim> claims = {}) {
    const auto scope = fs::absolute(Config::paths().subosDir).lexically_normal();
    const auto path = fs::absolute(destination).lexically_normal();
    const auto relative = path.lexically_relative(scope);
    if (!relative.empty() && *relative.begin() != "..") return scope;
    // Standalone callers supply an isolated sysroot and explicit old claims.
    auto root = path.parent_path();
    for (const auto& claim : claims) {
        const auto asset = fs::absolute(claim.destination).lexically_normal();
        while (root != root.parent_path()) {
            const auto from = asset.lexically_relative(root);
            if (!from.empty() && *from.begin() != "..") break;
            root = root.parent_path();
        }
        if (root == asset) root = root.parent_path();
    }
    return root;
}
MaterializationResult apply_assets_(std::vector<materialize::AssetChange> changes,
    const fs::path& root, std::span<const materialize::AssetClaim> supplied) {
    std::vector<materialize::AssetClaim> claims(supplied.begin(), supplied.end());
    if (supplied.empty()) {
        auto recorded = materialize::collect_claims(Config::versions(), Config::workspace_installed(),
            Config::paths().subosDir, Config::paths().libDir, Config::paths().homeDir.string());
        if (!recorded) return std::unexpected(recorded.error());
        claims = std::move(*recorded);
        if (auto registered = materialize::registered_claims(Config::versions(),
                Config::paths().subosDir, Config::paths().libDir, Config::paths().homeDir.string()))
            claims.insert(claims.end(), registered->begin(), registered->end());
    }
    auto prepared = materialize::preflight_materialization(changes, claims, root);
    if (!prepared) return std::unexpected(prepared.error());
    auto applied = prepared->execute();
    if (!applied) return std::unexpected(applied.error());
    auto proofs = applied->proofs();
    auto committed = applied->commit();
    if (!committed) return std::unexpected(committed.error());
    return proofs;
}
}

MaterializationResult install_headers(const HeaderAsset& asset, const fs::path& includeRoot,
    std::span<const materialize::AssetClaim> claims) {
    if (!asset.sourceDir.empty() && !sysroot_source_is_local_(asset.sourceDir)) {
        // warn-ok: headers linked as asked; their origin is said
        log::warn("[xvm] linking headers from outside this home: {}", Config::display_path(asset.sourceDir));
    }
    std::vector<materialize::AssetChange> changes;
    auto expanded = materialize::append_headers(changes, asset, includeRoot);
    if (!expanded) return std::unexpected(expanded.error());
    return apply_assets_(std::move(changes), materialization_root_(includeRoot, claims), claims);
}
MaterializationResult install_headers(const std::string& source, const fs::path& includeRoot,
    std::span<const materialize::AssetClaim> claims) {
    return install_headers(HeaderAsset{source, ""}, includeRoot, claims);
}
std::expected<void, std::string> remove_headers(const HeaderAsset& asset, const fs::path& includeRoot,
    std::span<const materialize::AssetClaim> claims) {
    std::vector<materialize::AssetChange> changes;
    auto expanded = materialize::append_headers(changes, asset, includeRoot, true);
    if (!expanded) return std::unexpected(expanded.error());
    auto applied = apply_assets_(std::move(changes), materialization_root_(includeRoot, claims), claims);
    if (!applied) return std::unexpected(applied.error());
    return {};
}
std::expected<void, std::string> remove_headers(const std::string& source, const fs::path& includeRoot,
    std::span<const materialize::AssetClaim> claims) {
    return remove_headers(HeaderAsset{source, ""}, includeRoot, claims);
}
MaterializationResult place_asset(const std::string& source, const fs::path& destination,
    std::span<const materialize::AssetClaim> claims) {
    if (source.empty() || destination.empty()) return std::vector<materialize::Proof>{};
    return apply_assets_({{source, destination, false}}, materialization_root_(destination, claims), claims);
}
std::expected<void, std::string> remove_asset(const fs::path& destination,
    std::span<const materialize::AssetClaim> claims) {
    if (destination.empty()) return {};
    auto removed = apply_assets_({{{}, destination, true}}, materialization_root_(destination, claims), claims);
    if (!removed) return std::unexpected(removed.error());
    return {};
}

void prune_empty_asset_dirs(const fs::path& absolute,
                            const fs::path& subosRoot) {
    std::error_code ec;
    const auto relativeToRoot = fs::relative(absolute, subosRoot, ec);
    if (ec || relativeToRoot.empty()) return;
    // Outside the subos entirely -- `fs::relative` climbs out with "..", and a
    // path that has to climb out is not one whose parents we own.
    const auto relativeString = relativeToRoot.generic_string();
    if (relativeString == ".." || relativeString.starts_with("../")) return;

    // Component count by walking parents rather than by iterating the path:
    // libc++ gives the path iterators only what C++20 requires, and both the
    // range-for and `std::distance` spellings fail to compile there.
    const auto components = [](fs::path path) {
        std::size_t count = 0;
        while (!path.empty() && path != path.parent_path()) {
            ++count;
            path = path.parent_path();
        }
        return count;
    };

    auto relative = relativeToRoot.parent_path();
    while (components(relative) >= 3) {
        std::error_code rmEc;
        const auto directory = subosRoot / relative;
        if (!fs::is_directory(fs::symlink_status(directory, rmEc)) || rmEc ||
            !luban::platform::remove_empty_directory(directory)) break;
        relative = relative.parent_path();
    }
}

std::expected<void, std::string> reclaim_declared_assets(const fs::path& subosDir,
    const fs::path&, const std::set<std::string>& destinations,
    const VersionDB& db, const Workspace& activeAfter,
    std::span<const materialize::AssetClaim> claims) {
    std::vector<materialize::AssetChange> changes;
    for (const auto& destination : destinations) {
        bool put = false;
        for (const auto& [target, version] : activeAfter) {
            const auto placement = file_placement(db, target, version, Config::paths().homeDir.string());
            if (placement.destination == destination && !placement.empty()) {
                changes.push_back({placement.source, subosDir / destination, false});
                put = true;
            }
        }
        if (!put) changes.push_back({{}, subosDir / destination, true});
    }
    auto result = apply_assets_(std::move(changes), subosDir, claims);
    if (!result) return std::unexpected(result.error());
    return {};
}
MaterializationResult place_library(const std::string& source, const std::string& name,
    const fs::path& sysroot_lib) {
    if (name.empty()) return std::vector<materialize::Proof>{};
    return place_asset(source, sysroot_lib / name);
}
std::expected<void, std::string> remove_library(const std::string& name, const fs::path& sysroot_lib) {
    if (name.empty()) return {};
    return remove_asset(sysroot_lib / name);
}

bool runtime_activation_refused_(const VersionDB& db,
                                 const std::string& target,
                                 const std::string& requestedVersion) {
    namespace mf = luban::subos::manifest;

    const auto doc = mf::read_document(Config::subos_scope().root);
    if (!doc) return false;
    const auto info = mf::parse(*doc);
    if (!mf::is_binding(info.runtime)
        || target != mf::binding_name(info.runtime)) {
        return false;
    }

    const auto it = db.find(target);
    if (it == db.end() || it->second.versions.empty()) return false;
    const auto resolved = key_asked_for_(db, target, requestedVersion);
    if (resolved.empty()) return false;

    bool payloadExists = false;
    if (const auto* data = get_vdata(db, target, resolved);
        data && !data->path.empty()) {
        std::error_code ec;
        const auto expanded = expand_path(
            data->path, Config::paths().homeDir.string());
        payloadExists = fs::exists(expanded, ec) && !ec;
    }

    const auto mismatch = mf::check_runtime_activation(
        info, resolved, payloadExists);
    if (!mismatch) return false;

    const auto prospective = mismatch->active.empty()
        ? std::format("{}@{}", target, resolved) : mismatch->active;
    if (mismatch->payloadMissing
        && prospective == mismatch->declared) {
        log::error("[xlings:use] runtime activation refused: {} has no "
                   "payload", mismatch->declared);
        log::error("  nothing was changed");
        // `install` has no `--force`; the parser rejects it. A registered
        // version whose payload is gone is exactly the state the installer
        // re-runs the install hook for, so the plain install IS the reinstall.
        log::error("  hint: put the payload back with `xlings install {}`",
                   mismatch->declared);
        return true;
    }

    log::error("[xlings:use] runtime activation refused: this SubOS "
               "declares {}, but the requested runtime is {}",
               mismatch->declared, prospective);
    log::error("  nothing was changed");
    // Two ways out, and both stay inside this SubOS. Sending the user to
    // `subos new` implies neither exists, which was never true: activating the
    // DECLARED version is exactly what this guard permits.
    log::error("  hint: adopt what this SubOS runs -- `xlings self doctor --fix`");
    log::error("        or migrate to it -- `xlings install {}` then "
               "`xlings use {} {}`",
               mismatch->declared, target, mf::binding_version(mismatch->declared));
    return true;
}

int cmd_use_in_scope(const std::string& target, const std::string& version, EventStream& stream, bool strict, bool force) {
    const int rc = cmd_use(target, version, stream, strict, force);
    if (rc != 0 || version.empty()) return rc;
    // The version asked for as the key it is registered under; a request that names no key exactly
    // (`latest`, a prefix, an alias) is whichever key the use resolved it to.
    Config::reload_state();
    const auto db = Config::versions();
    auto key = resolve_exact_version_key(db, target, version).value_or(std::string{});
    const auto workspace = Config::effective_workspace();
    if (key.empty())
        if (const auto active = workspace.find(target); active != workspace.end()) key = active->second;
    const std::array wants{view::transaction::Want{.package = target, .version = key.empty() ? version : key,
                                                   .serves = {target}}};
    return view::transaction::settle(view::transaction::check(wants), stream);
}

namespace {

// The packages a switch moves, with the versions installed of each.
std::vector<graph::Move> moves_of_(const VersionDB& db, const UseSwitchPlan& plan) {
    std::vector<graph::Move> moves;
    for (const auto& member : plan.switches) {
        const auto info = db.find(member.target);
        if (info == db.end()) continue;
        const auto data = info->second.versions.find(member.version);
        if (data == info->second.versions.end()) continue;
        const auto package = graph::package_of(data->second);
        if (package.empty() || std::ranges::any_of(moves, [&](const auto& m) { return m.package == package; })) continue;
        graph::Move move{package, strip_namespace(member.version), {}};
        for (const auto& [name, target] : db)
            for (const auto& [key, registered] : target.versions)
                if (graph::package_of(registered) == package) {
                    const auto version = strip_namespace(key);
                    if (std::ranges::find(move.installed, version) == move.installed.end()) move.installed.push_back(version);
                }
        moves.push_back(std::move(move));
    }
    return moves;
}

// The package a switch named by its own name selects; a member's name (`java` of `xim:jdk-zulu`) is not one.
bool names_package_(const std::string& target, const UseSwitchPlan& plan) {
    return plan.toProvider.substr(plan.toProvider.find(':') + 1) == target;
}

// What is in use now, and quietly the package a member's version is of and what was in use before.
std::string in_use_(const std::string& target, const std::string& version, const UseSwitchPlan& plan) {
    return names_package_(target, plan) ? std::format("{}@{} in use", plan.toProvider, version) : std::format("{} {} in use", target, version);
}
std::string before_(const std::string& target, const UseSwitchPlan& plan, const std::string& left) {
    const bool same = plan.fromProvider.empty() || plan.fromProvider == plan.toProvider;
    const auto was = same ? left : std::format("{}@{}", plan.fromProvider, plan.fromProviderVersion);
    auto of = names_package_(target, plan) || plan.toProvider.empty() ? std::string() : std::format("{}@{}", plan.toProvider, plan.toProviderVersion);
    if (!was.empty()) of += (of.empty() ? "was " : ", was ") + was;
    return of;
}

// Whether the switch leaves every version that follows what it moves inside the range it
// requires. A refusal is said whole -- the dependent, its range, the installed versions every
// dependent allows, and three ways on -- and changes nothing. What a bound version is left with
// is said once, and the switch goes on.
bool use_keeps_dependents_(const VersionDB& db, const Workspace& workspace, const UseSwitchPlan& plan,
                           EventStream&) {
    const auto moves = moves_of_(db, plan);
    if (moves.empty()) return true;
    auto graph = graph::read(Config::stores());
    graph::apply_bindings(graph, Config::bindings());
    if (graph.edges.empty()) return true;
    const auto plane = graph::plane_of(db, workspace);
    const auto verdict = graph::check_use(graph, plane, moves);
    for (const auto& notice : verdict.notices)
        log::info("{} is now {}; {} {} still runs on {}, which it requires as `{}`", notice.package, notice.now,
                  notice.dependent.package, notice.dependent.version, notice.boundTo, notice.range);
    if (verdict.refusals.empty()) return true;
    const auto& first = verdict.refusals.front();
    const auto& move = *std::ranges::find(moves, first.package, &graph::Move::package);
    std::vector<diag::Fact> facts;
    for (const auto& b : verdict.refusals)
        facts.push_back({ std::format("{} {} follows {}", b.dependent.package, b.dependent.version, b.package),
                          std::format("requires `{}`", b.range) });
    std::vector<diag::Action> ways;
    if (!first.allowed.empty())
        ways.push_back({ "use a version every dependent allows", std::format("xlings use {} {}", first.package, first.allowed.front()) });
    ways.push_back({ "or switch anyway", std::format("xlings use {} {} --force", first.package, move.to) });
    // The environment is named for the switch it is for: a name is made of letters, digits and dashes.
    auto environment = std::format("{}-{}", first.package, move.to);
    std::ranges::replace(environment, '.', '-');
    ways.push_back({ "or switch in a new SubOS made from this one",
                     std::format("xlings subos new {} --from {}", environment, Config::subos_scope().name) });
    diag::emit({
        .code    = "xvm.use_breaks_dependent",
        .summary = std::format("{} {} would leave {} {} outside the range it requires", first.package, move.to,
                               first.dependent.package, first.dependent.version),
        .facts   = std::move(facts),
        .actions = std::move(ways),
        .nothingChanged = true,
    });
    return false;
}

}  // namespace

namespace {
int cmd_use_(const std::string& target, const std::string& version, EventStream& stream, bool strict, bool force);

// The version of `provider` (`xim:libokrt`) this home's programs run on; empty where it provides no run-time family.
std::string home_runtime_(std::string_view provider) {
    const auto& home = Config::paths().homeDir;
    for (const auto& family : abi::select(home, abi::pins(home)))
        if (family.libc.identity.empty() ? provider == "xim:" + family.libc.package : provider == family.libc.identity)
            return family.libc.version;
    return {};
}
}  // namespace

int cmd_use(const std::string& target, const std::string& version, EventStream& stream, bool strict, bool force) {
    const int rc = cmd_use_(target, version, stream, strict, force);
    // A home made for another place states that place in what the switch wrote (design 2026-12-25 §12.2).
    if (const auto restated = xim::relocate_home(Config::paths().homeDir, Config::logical_home()); !restated) {
        log::error("{}", restated.error());
        return 1;
    }
    return rc;
}

namespace {
int cmd_use_(const std::string& target, const std::string& version, EventStream& stream, bool strict, bool force) {
    auto stateLock = Config::begin_change();
    if (!stateLock) {
        log::error("{}", stateLock.error());
        return 1;
    }
    xself::finish_pending();

    if (runtime_activation_refused_(Config::versions(), target, version)) {
        return 1;
    }

    // A declaration comes before the selections of its layer (design 2026-12-11 §5.4, XT-7): a
    // version the project's declaration does not pin would be selected and never run.
    // A prefix is read as `use` reads it (`1.2` is the 1.2.0 installed), so `use clice 1.2` under a
    // declared `1.2.0` selects it, as a declared `1.0` admits `use clice 1.0.0` (#776).
    const auto asked = [&] {
        const auto resolved = version.empty() ? std::string{} : key_asked_for_(Config::versions(), target, version);
        return resolved.empty() ? version : resolved;
    }();
    if (const auto declared = Config::declared_version(target);
        declared && !version.empty() && !declaration_selects(Config::versions(), target, *declared, asked, Config::platforms())) {
        const auto origin = Config::version_origin(target);
        // A platform that is asked for alone is asked of the version in use.
        const auto wanted = platforms::bare(version).empty() && !platforms::bare(asked).empty() ? platforms::exact(strip_namespace(asked)) : version;
        std::vector<diag::Action> ways{ { "change the declaration and install it", std::format("xlings install {}@{}", target, wanted) } };
        // In a project the shell's SubOS is another layer; an environment's own declaration has
        // no layer above it to switch in (XT-3).
        if (Config::has_project_config() && origin.declarer == "this project")
            ways.push_back({ "or in the shell's SubOS instead", std::format("xlings use {} {} -g", target, wanted) });
        diag::emit({
            .code    = "xvm.pinned_by_declaration",
            .summary = std::format("{} is {} in {}'s declaration, so {} would not run here",
                                   target, *declared, origin.declarer.empty() ? "this scope" : origin.declarer, wanted),
            .source  = origin.source,
            .facts   = { { "to switch", "xlings install writes the new version into the declaration" } },
            .actions = std::move(ways),
            .nothingChanged = true,
        });
        return 1;
    }

    // Self-heal a dangling legacy edge before planning anything.
    //
    // State written by <= 0.4.69 can carry a pairwise edge pointing at a
    // version that is not registered. Such an edge describes no member
    // anyone could switch to -- it can only make the release unresolvable --
    // so dropping it needs no guessing, which is exactly why it does not
    // need the user's permission either.
    //
    // Until now it was reported by doctor and only repaired by
    // `doctor --fix`, which meant an upgraded user hit a refusal from `use`
    // with no idea that a second command existed. Repairing it here makes
    // the upgrade what it was supposed to be: silent. doctor keeps the
    // report and the flag for anyone inspecting rather than switching.
    if (auto pruning = plan_dangling_edge_pruning(Config::versions());
        !pruning.empty()) {
        auto& mutableDb = Config::versions_mut();
        const auto dropped =
            apply_dangling_edge_pruning(mutableDb, pruning);
        if (dropped > 0) {
            Config::save_versions();
            log::debug("[xvm] pruned {} dangling binding edge(s) written by "
                       "an older xlings", dropped);
        }
    }

    auto db = Config::versions();
    auto& p  = Config::paths();
    const auto versionStatePath = &Config::versions_mut() == &Config::global_versions()
        ? p.homeDir / ".xlings.json" : Config::project_state_path();
    const auto workspaceStatePath = Config::workspace_config_path(false);

    std::optional<home::layers::BorrowPlan> borrowed;
    std::string resolved;
    if (has_target(db, target)) {
        auto owned = db.at(target);
        std::erase_if(owned.versions, [](const auto& entry) { return !entry.second.sourceHome.empty(); });
        const VersionDB preferred{{target, std::move(owned)}};
        resolved = key_asked_for_(preferred, target, version);
        if (resolved.empty()) resolved = key_asked_for_(db, target, version);
    }
    const auto* existing = resolved.empty() ? nullptr : get_vdata(db, target, resolved);
    if (resolved.empty() || (existing && !existing->sourceHome.empty())) {
        auto declared = home::read_system_layer();
        if (!declared) { log::error("{}", declared.error()); return 1; }
        if (*declared) {
            auto layer = home::layers::read_source_snapshot(**declared);
            if (!layer) { log::error("{}", layer.error()); return 1; }
            if (existing && existing->sourceHome != layer->sourceHome.string()) {
                log::error("{}: borrowed registration belongs to a different system layer", target);
                return 1;
            }
            const auto chosen = key_asked_for_(layer->versions, target, version);
            if (!chosen.empty()) {
                auto closure = home::layers::plan_borrow(*layer, db, target, chosen);
                if (!closure) { log::error("{}", closure.error()); return 1; }
                borrowed = std::move(*closure);
                resolved = chosen;
                for (const auto& [name, imported] : borrowed->registrations) {
                    auto& info = db[name];
                    info.type = imported.type;
                    info.filename = imported.filename;
                    // What a recipe registered here is this home's; the system's stands for the rest.
                    std::set<std::string> kept;
                    for (const auto& [key, data] : imported.versions)
                        if (const auto it = info.versions.find(key); it != info.versions.end() && it->second.sourceConfigured) kept.insert(key);
                        else info.versions[key] = data;
                    for (const auto& [peer, edges] : imported.bindings)
                        for (const auto& [key, linked] : edges)
                            if (!kept.contains(key)) info.bindings[peer][key] = linked;
                }
            } else if (existing) {
                log::error("{}: borrowed release is no longer registered by its source layer", target);
                return 1;
            }
        } else if (existing) {
            log::error("{}: the declared system layer for this borrowed release is missing", target);
            return 1;
        }
    }
    if (resolved.empty()) {
        if (!has_target(db, target)) {
            log::error("[xlings:use] '{}' not found in version database", target);
            log::error("  hint: install it first with `xlings install {}`", target);
        } else if (const auto several = versions_matching(db, target, version, Config::platforms()); !several.empty()) {
            // Several distributions, or several indexes' packages, answer the request and none is the unflavored
            // line of the default index (xpkg §7.2, D247): which one is the user's to say.
            const auto& registered = db.at(target).versions;
            std::string names;
            for (const auto& key : several) names += (names.empty() ? "" : ", ") + shown_version(registered, key);
            log::error("'{}' {} is registered by several {}: {}", target, version,
                       registered.at(several.front()).flavor.empty() ? "packages" : "flavors", names);
            log::error("  name one: xlings use {} {}", target, shown_version(registered, several.front()));
        } else {
            auto versions = get_all_versions(db, target);
            version_order::sort_desc(versions);
            diag::emit({
                .code    = "xvm.version_not_installed",
                .summary = std::format("{} {} is not installed", target, version),
                .facts   = { diag::candidates("installed", versions, 8) },
                .actions = { { "install it", std::format("xlings install {}@{}", target, version) },
                             { "every version there is", std::format("xlings info {} --all", target) } },
                .nothingChanged = true,
            });
        }
        return 1;
    }
    if (runtime_activation_refused_(db, target, resolved)) return 1;

    log::debug("fuzzy version match: {} -> {}", version, resolved);

    // A version registered somewhere in this home is not a version this subos
    // can use.
    //
    // `use` used to opt the current subos in silently whenever the payload
    // existed anywhere (auto-add, 0.4.19+), on the reasoning that the payload
    // is shared so activation is free. That is true of a self-contained
    // package and false of everything with a dependency: gcc's glibc is not a
    // member of gcc's release, and the versions DB records no dependency
    // information at all, so activating gcc here activated exactly gcc. The
    // result reported success, put a working `g++` on PATH, printed the right
    // `-print-sysroot` -- and could not compile, because `usr/include` was
    // empty. Nothing said so.
    //
    // Owned payloads still require install's scope opt-in. The system-layer
    // branch above is a separate proof: it validated every recorded runtime
    // dependency and plans their views together, so it can opt that complete
    // borrowed closure in without running or inheriting another scope's config.
    if (!borrowed && filter_to_subos_installed_(db, target, {resolved}).empty()) {
        const auto origin = Config::version_origin(target);
        // The package that records `target@resolved`, if a record proves one;
        // `target` itself is a program name and may not be installable. Its platform is said where the version alone
        // would be read as another one's here.
        const auto order = Config::platforms();
        const auto ns = get_namespace(resolved);
        const auto version_alone = make_ns_version(ns, std::string(platforms::bare(strip_namespace(resolved))));
        const auto suggested = match_version(db, target, version_alone, order) == resolved ? resolved : make_ns_version(ns, platforms::exact(strip_namespace(resolved)));
        std::string installCoordinate;
        if (auto owner = recorded_owner(db, target, resolved)) {
            installCoordinate = owner->canonical();
            if (suggested != resolved) installCoordinate = platforms::stated(installCoordinate, platforms::word(suggested));
        }
        // What the declaration asks for is this release, and not another that is asked for beside it.
        const auto wanted = Config::declared_version(target);
        const bool declares = origin.fromDeclaration && wanted && match_version(db, target, *wanted, order) == resolved;
        diag::emit(not_in_subos({
            .target            = target,
            .subos             = Config::subos_scope().name,
            .suggestedVersion  = suggested,
            .source            = declares ? origin.source : std::string{},
            .fromProject       = declares,
            .declarer          = origin.declarer,
            .nothingChanged    = true,
            .installCoordinate = std::move(installCoordinate),
        }));
        return 1;
    }

    // Resolve the whole release before touching anything.
    //
    // This used to walk the binding edges by hand, keyed by target rather
    // than by (target, version), and without checking that what it reached
    // actually existed. A stale edge would take it to a version with no
    // VData, which it then wrote into the active workspace -- the shim
    // failed later, far from the command that caused it. Header and library
    // switching ran *before* that walk and only for the entry target, so a
    // failure part-way through left the sysroot holding one release and the
    // workspace claiming another.
    //
    // resolve_binding_selection validates the whole group and fails closed.
    // Running it first means a bad group costs the user an error message
    // instead of a half-switched toolchain.
    auto workspace = Config::effective_workspace();
    auto plan = plan_use_switch(db, workspace, target, resolved,
                                Config::paths().homeDir.string());
    if (!plan) {
        log::error("{}", render(plan.error(), true));
        return 1;
    }
    if (borrowed) {
        // Each package release is planned against the SAME outgoing workspace.
        // Dependencies are materialized as well as the requested release.
        for (const auto& [name, key] : borrowed->members) {
            if (plan->members.contains(name)) continue;
            auto dependency = plan_use_switch(db, workspace, name, key, p.homeDir.string());
            if (!dependency) { log::error("{}", render(dependency.error(), true)); return 1; }
            for (const auto& [member, memberVersion] : dependency->members) {
                const auto found = plan->members.find(member);
                if (found != plan->members.end() && found->second != memberVersion) {
                    log::error("{}: contradictory layer closure switch", member);
                    return 1;
                }
                plan->members[member] = memberVersion;
            }
            plan->switches.insert(plan->switches.end(), dependency->switches.begin(), dependency->switches.end());
            plan->removeHeaders.insert(plan->removeHeaders.end(), dependency->removeHeaders.begin(), dependency->removeHeaders.end());
            plan->installHeaders.insert(plan->installHeaders.end(), dependency->installHeaders.begin(), dependency->installHeaders.end());
            plan->stranded.insert(plan->stranded.end(), dependency->stranded.begin(), dependency->stranded.end());
            plan->reclaimFiles.insert(dependency->reclaimFiles.begin(), dependency->reclaimFiles.end());
        }
        // Refuse unreadable local authorities before persisting imported metadata.
        auto versionDocument = home::read_json_for_update(versionStatePath);
        auto scopeDocument = home::read_json_for_update(workspaceStatePath);
        if (!versionDocument || !scopeDocument) {
            log::error("{}", !versionDocument ? versionDocument.error() : scopeDocument.error());
            return 1;
        }
    }
    const auto& to_switch = plan->members;

    // A program the outgoing release had and this one does not keeps
    // resolving to the release being left -- see StrandedMember. `--strict`
    // is for callers that would rather not switch at all than end up holding
    // two releases, and it has to refuse HERE, while nothing has moved yet.
    //
    // `stranded` only ever holds members of the SAME package (the planner
    // sorts a package switch into retainedByOldPackage instead), so this can
    // no longer refuse a move between two distributions of one tool -- a
    // refusal the user could not have satisfied, since the two packages have
    // no name in common to move first.
    //
    // Always lists every entry, verbose or not: this is the error path, and
    // the reason for a refusal is not a detail.
    if (strict && !plan->stranded.empty()) {
        log::error("[xlings:use] --strict: not switching {} to {}",
                   target, resolved);
        log::error("  {} name(s) would stay on the old release:",
                   plan->stranded.size());
        for (const auto& member : plan->stranded) {
            if (member.kind == "program") {
                log::error("    {} (still {})", member.target, member.version);
            } else {
                log::error("    {} (still {}, {})", member.target,
                           member.version, member.kind);
            }
        }
        log::error("  hint: drop --strict, or move each one first");
        return 1;
    }

    // Who depends on what this switch moves (design 2026-12-14, E5): a version that follows the
    // program is refused when the move leaves it outside the range it requires; one bound to
    // another version is told once.
    if (!force && !use_keeps_dependents_(db, workspace, *plan, stream)) return 1;

    const auto previousActive = Config::workspace();
    auto candidateActive = previousActive;
    auto candidateInstalled = Config::workspace_installed();
    for (const auto& [name, key] : to_switch) {
        candidateActive[name] = key;
        auto& installed = candidateInstalled[name];
        if (std::ranges::find(installed, key) == installed.end()) installed.push_back(key);
    }
    for (auto& [name, keys] : candidateInstalled) {
        std::ranges::sort(keys);
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    }
    for (const auto& [name, key] : plan->reclaimFiles) {
        const auto found = candidateActive.find(name);
        if (found != candidateActive.end() && found->second == key) candidateActive.erase(found);
    }
    reclaim_conflicting_file_bindings(db, candidateActive, to_switch, p.homeDir.string());
    if (const auto next = candidateActive.find("xlings"); next != candidateActive.end())
        if (const auto* vd = get_vdata(db, "xlings", next->second))
            if (auto ready = xself::ready_to_activate(p.homeDir, *vd, strip_namespace(next->second)); !ready) {
                log::error("{}", ready.error());
                return 1;
            }
    // Only what this switch moves: the release being used (its own links are
    // placed again, so `use` repairs them) and every name whose activation
    // changes (members, a reclaimed file binding) -- materialize's one rule.
    std::set<std::string> used, moved;
    for (const auto& [name, key] : to_switch) used.insert(name);
    moved = used;
    for (const auto& [name, key] : previousActive)
        if (const auto next = candidateActive.find(name); next == candidateActive.end() || next->second != key) moved.insert(name);
    if (borrowed)
        for (const auto& [name, imported] : borrowed->registrations) moved.insert(name);
    auto transaction = xself::ScopeTransaction::prepare({
        .targets = Config::versions_around({ .targets = std::move(moved) }), .versions = db, .active = std::move(candidateActive),
        .installed = std::move(candidateInstalled), .placed = std::move(used) });
    if (!transaction) { log::error("{}", transaction.error()); return 1; }
    const auto restore = [&](std::string reason) { log::error("{}", transaction->undo(std::move(reason))); };

    // The routing table follows the workspace that was just written.
    //
    // This used to be a loop that created one shim per switched target and
    // then mirrored each into the global bin. Two things were wrong with it.
    //
    // The mirror wrote a PROJECT-scope decision into the GLOBAL bin, where
    // nothing recorded why the file was there and nothing could take it back
    // (measured: 23 such files on a real home, none reachable, none reported).
    //
    // And it named the file `vinfo->filename` when that was set, while the
    // installer named the same file after the TARGET -- so one package could
    // get two spellings depending on which path created it, and only one of
    // them dispatches: `shim_dispatch` looks the name up in the workspace,
    // which is keyed by target. `sync_shim_tables` has one spelling.
    const std::string_view shim_ext = program_suffix();
    auto xlings_bin = p.homeDir / "bin" / ("xlings" + std::string(shim_ext));
    if (!fs::exists(xlings_bin)) {
        xlings_bin = p.homeDir / "xlings";
    }

    if (const auto published = transaction->publish(); !published) {
        restore(published.error());
        return 1;
    }

    // Self-replace: when the user switches to a different version of xlings
    // (or its multicall aliases xim/xvm), physically replace the bootstrap
    // binary with that version. Symmetric with the install-time replace in
    // installer.cppm — they share the same condition: "we just made this
    // version active for the running binary's identity".
    //
    // main.cpp's multiplexer short-circuits xlings/xim/xvm names to the
    // local cli::run() without consulting the workspace at runtime, so
    // updating workspace[xlings] alone has no observable effect; the
    // bootstrap file itself must change for `xlings --version` etc. to
    // reflect the switch.
    if (is_xlings_binary(target) && fs::exists(xlings_bin)) {
        auto* vd = get_vdata(db, target, resolved);
        // A new architecture entry (the contentless door) stays in place and dispatches the
        // active version by shim record, so native/ok switches keep it; an older entry is still
        // replaced by the active payload as before.
        if (vd && vd->format == "ok" && !vd->path.empty() && xself::entry_supports_loader(xlings_bin)) {
            // The door stays in place and moves only forward, to a later release's (D150).
            if (auto moved = xself::advance_entry(p.homeDir, fs::path(expand_path(vd->path, p.homeDir.string())),
                                                  strip_namespace(resolved));
                !moved)
                // warn-ok: the switch succeeded; the entry stays at a release that loads this version
                log::warn("{}; `xlings self doctor --fix` moves it forward", moved.error());
        } else if (vd && !vd->path.empty() && !xself::entry_supports_loader(xlings_bin)) {
            auto active_bin = fs::path(vd->path)
                            / ("xlings" + std::string(shim_ext));
            if (fs::exists(active_bin)) {
                const auto owner = recorded_owner(db, target, resolved);
                if (!owner) {
                    restore(std::format("{}@{}: entry activation has no proven package owner", target, resolved));
                    return 1;
                }
                const auto provider = owner->ns.empty() ? owner->package
                                                       : owner->ns + ":" + owner->package;
                if (!xself::replace_entry_binary(
                    active_bin, xlings_bin, std::format("{}@{}", target, resolved), resolved,
                    xself::PackageEntryActivation{provider, vd->sourceHome})) {
                    restore("entry activation failed");
                    return 1;
                }
            }
        }
        // COMPAT(0.4.8 → drop in 0.6.0): opportunistically drop legacy
        // alias symlinks (xim/xvm/...) left over from xlings ≤ 0.4.7.
        // Lands on this path during `xlings self update`, which ends with
        // `xlings use xlings latest` — so first-upgrade self-heals.
        compat::xself::v0_4_8::cleanup_legacy_alias_shims(p.binDir, xlings_bin);
    }

    if (const auto committed = transaction->commit(); !committed) { log::error("{}", committed.error()); return 1; }

    // Switching the client to an older one: say what it will not see of this
    // home's format, and the way back (design §4.3). Said after the switch:
    // every layout change so far only ADDS what an older client ignores.
    if (is_xlings_binary(target)) {
        const auto layout = home::describe(p.homeDir, home::Source::Default).layout;
        if (auto note = home::format::switch_note(layout, strip_namespace(resolved)))
            // warn-ok: the switch is done; this is how to go back
            log::warn("{}; back: xlings use xlings {}", note->text, Info::VERSION);
    }

    // Which release did this actually move?
    //
    // `xlings use java 25.0.4-zulu` names a MEMBER, not a package, so the
    // bare line leaves the user unable to tell which package -- and which
    // version of it -- they just selected, or that they changed packages at
    // all. The clause carries the provider name (what they typed at install
    // time) and the provider version, which is not the same string as the
    // target's version: `xim:jdk-temurin 25.0.4+7` vs `java 25.0.4+7-temurin`.
    //
    // The `{target} -> {version}` half is unchanged, deliberately: it is what
    // scripts and tests grep for.
    //
    // Only a switch that moved something says so. `self update` runs `use`
    // twice (the install's `--use`, then `use xlings latest`), and on a home
    // that was already current both printed `xlings -> <v>` -- two claims of
    // a switch that did not happen.
    //
    // The release being left. `workspace` is the copy read before anything
    // moved -- the writes above went through Config::workspace_mut() -- so it
    // still answers for the state the user is coming from.
    const auto leftIt = workspace.find(target);
    const std::string leftRelease =
        leftIt == workspace.end() ? std::string{} : leftIt->second;
    std::string line;
    if (plan->toProvider.empty()) {
        line = std::format("{} -> {}", target, resolved);   // no group metadata
    } else if (plan->fromProvider.empty()) {
        line = std::format("{} -> {}  ({} {})", target, resolved,
                           plan->toProvider, plan->toProviderVersion);
    } else if (plan->fromProvider == plan->toProvider) {
        line = std::format("{} -> {}  ({} {} -> {})", target, resolved,
                           plan->toProvider, plan->fromProviderVersion,
                           plan->toProviderVersion);
    } else {
        line = std::format("{} -> {}  ({} {} -> {} {})", target, resolved,
                           plan->fromProvider, plan->fromProviderVersion,
                           plan->toProvider, plan->toProviderVersion);
    }
    if (plan->alreadyActive) log::debug("{}", line);
    else log::changed(line, in_use_(target, resolved, *plan), before_(target, *plan, leftRelease), log::Form::Log);

    // A run-time is the home's, one for all its programs, and is not chosen by a SubOS's selection of its package.
    if (const auto bound = home_runtime_(plan->toProvider); !bound.empty() && bound != plan->toProviderVersion) {
        const auto name = plan->toProvider.substr(plan->toProvider.find(':') + 1);
        // warn-ok: the switch is done; what it leaves as it was, and the command for that
        log::warn("programs still run on {} {} — xlings config --runtime {}@{}", name, bound, name, plan->toProviderVersion);
    }

    // `-v` is the global flag; nothing here needs an option of its own.
    const bool verbose = log::get_level() <= log::Level::Debug;

    // Say what the switch did NOT cover.
    //
    // The single `llvm -> 20.1.7` line above was the entire output of a
    // command that left `clang` answering 22.1.8, and the user found out from
    // their compiler, not from xlings. Naming each one and what it still
    // resolves to is the difference between a mixed toolchain the user chose
    // and one they were handed.
    //
    // Collapsed to one line unless asked: a real case runs to dozens of
    // entries, and a report nobody finishes reading protects nobody. The line
    // has to carry all three facts on its own -- how many, why they did not
    // come along, and what they are now -- or it just puzzles the reader.
    if (!plan->stranded.empty()) {
        // Kept to short lines on purpose: core cannot wrap (it does not
        // depend on ui, which owns the width contract), so the only way these
        // stay inside a narrow terminal is to be written that way.
        if (!verbose) {
            // warn-ok: the switch is done; what still runs from the old release is listed
            log::warn("{} name(s) not in {}@{} still run from {} — -v to list",
                      plan->stranded.size(), target, resolved, leftRelease);
        } else {
            log::warn("{} name(s) not in {}@{}, still on the old release:",
                      plan->stranded.size(), target, resolved);
            for (const auto& member : plan->stranded) {
                if (member.kind == "program") {
                    // warn-ok: the switch is done; what still runs from the old release is listed
                    log::warn("    {} (still {})", member.target,
                              member.version);
                } else {
                    // warn-ok: the switch is done; what still runs from the old release is listed
                    log::warn("    {} (still {}, {})", member.target,
                              member.version, member.kind);
                }
            }
            log::warn("  move: xlings use {} <version>",
                      plan->stranded.front().target);
            // warn-ok: the switch is done; the next steps for what it left
            log::warn("  drop: xlings remove {}@{}",
                      plan->stranded.front().target,
                      plan->stranded.front().version);
        }
    }

    // Switching packages: what the old one still owns.
    //
    // Silent by default, and that is the point. These names did not fall
    // behind -- the package they belong to is untouched and still active, and
    // the incoming package has no version of them to offer. There is no
    // action to recommend, so a warning would be pure noise on a command that
    // did exactly what it was asked. The `(A -> B)` clause above already says
    // the package changed; `-v` is where the list belongs.
    if (verbose && !plan->retainedByOldPackage.empty()) {
        log::warn("{} name(s) still come from {}:",
                  plan->retainedByOldPackage.size(), plan->fromProvider);
        for (const auto& member : plan->retainedByOldPackage) {
            if (member.kind == "program") {
                // warn-ok: the switch is done; what the old package keeps is listed
                log::warn("    {} ({})", member.target, member.version);
            } else {
                // warn-ok: the switch is done; what the old package keeps is listed
                log::warn("    {} ({}, {})", member.target, member.version,
                          member.kind);
            }
        }
        // warn-ok: the switch is done; what the old package keeps is listed
        log::warn("  {} has no version of them to switch to.",
                  plan->toProvider);
    }

    return 0;
}
}  // namespace

std::expected<VersionCandidates, int>
collect_version_candidates_(const std::string& target, bool all) {
    auto db = Config::versions();

    // A user's view sees the system's store too (design 2026-10-20 §4.3,
    // G15): its versions are candidates, marked; the system's choice is what
    // the view has until it chooses.
    std::optional<home::layers::Snapshot> system;
    if (const auto& p = Config::paths(); !p.systemLayer.empty())
        if (auto physical = home::domain_producer_source::persisted_home(p.systemLayer))
            if (auto snap = home::layers::read_source_snapshot(*physical, Config::system_scope()); snap && has_target(snap->versions, target))
                system = std::move(*snap);
    if (system && !has_target(db, target)) {
        VersionCandidates out;
        for (const auto& v : get_all_versions(system->versions, target)) {
            out.versions.push_back(v);
            out.system.insert(v);
        }
        version_order::sort_desc(out.versions);
        if (const auto it = system->workspace.active.find(target); it != system->workspace.active.end()) out.systemActive = it->second;
        out.active = out.systemActive;
        out.title = target + " " + std::string(i18n::tr("versions (the system's)"));
        return out;
    }

    if (!has_target(db, target)) {
        diag::emit({
            .code    = "xvm.unknown_target",
            .summary = std::format("'{}' is not a name this home knows", target),
            .actions = {
                { "install it", std::format("xlings install {}", target) },
                { "search",     std::format("xlings search {}", target) },
            },
        });
        return std::unexpected(1);
    }

    auto workspace = Config::effective_workspace();
    VersionCandidates out;
    out.active = get_active_version(workspace, target);
    auto global_all = get_all_versions(db, target);

    if (all) {
        out.versions = global_all;
        out.title = target + " " + std::string(i18n::tr("versions (all subos)"));
        return out;
    }

    out.versions = filter_to_subos_installed_(db, target, global_all);
    if (system) {
        for (const auto& v : get_all_versions(system->versions, target))
            if (std::ranges::find(out.versions, v) == out.versions.end()) {
                out.versions.push_back(v);
                out.system.insert(v);
            }
        if (const auto it = system->workspace.active.find(target); it != system->workspace.active.end()) out.systemActive = it->second;
        if (out.active.empty()) out.active = out.systemActive;
    }
    // Newest first, like every other candidate list. `get_all_versions` walks
    // a std::map, so without this the picker offers 0.0.100 above 0.0.24 and
    // the panel does too.
    version_order::sort_desc(out.versions);
    if (out.versions.empty()) {
        // Installed somewhere, just not opted into here. This used to print
        // three separate `log::error` lines -- the negation, the evidence and
        // the hint all in red bold -- for a state where two of the three lines
        // were not errors at all. One block, one marker, and the actions lead
        // with the thing the user almost certainly wants.
        const auto origin = Config::version_origin(target);
        std::string installCoordinate;
        if (!global_all.empty()) {
            auto newest = global_all;
            version_order::sort_desc(newest);
            if (auto owner = recorded_owner(db, target, newest.front())) {
                installCoordinate = owner->canonical();
            }
        }
        auto d = not_in_subos({
            .target            = target,
            .subos             = Config::subos_scope().name,
            .versionsElsewhere = global_all,
            .source            = origin.source,
            .fromProject       = origin.fromDeclaration,
            .declarer          = origin.declarer,
            .installCoordinate = std::move(installCoordinate),
        });
        if (!global_all.empty()) {
            d.actions.push_back({ "see every subos",
                std::format("xlings use {} --all", target) });
        }
        diag::emit(d);
        return std::unexpected(1);
    }
    out.title = target + " " + std::string(i18n::tr("versions (current subos)"));
    return out;
}

namespace {
std::string shown_of_(const VersionDB& db, const std::string& target, const std::string& key) {
    const auto* info = get_vinfo(db, target);
    return info ? shown_version(info->versions, key) : key;
}
}  // namespace

void emit_version_panel_(const std::string& target,
                         const VersionCandidates& candidates,
                         EventStream& stream) {
    auto db = Config::versions();
    nlohmann::json fieldsJson = nlohmann::json::array();
    std::vector<std::string> labels;
    for (const auto& ver : candidates.versions) labels.push_back(shown_of_(db, target, ver));
    labels = platforms::told_apart(std::move(labels));
    auto label = labels.begin();
    for (auto& ver : candidates.versions) {
        auto vdata = get_vdata(db, target, ver);
        std::string path_info;
        // `@xlings/...` rather than the absolute path. `self config` and
        // `self doctor` already abbreviate; this panel did not, and it is the
        // one whose rows are payload paths — the ~20 columns the prefix costs
        // are exactly what pushed it past the terminal.
        if (vdata && !vdata->path.empty()) path_info = Config::display_path(vdata->path);
        // Where it comes from in a view: the system's store, the system's choice.
        if (candidates.system.contains(ver)) path_info = ver == candidates.systemActive ? "(system, in use)" : "(system)";
        bool highlight = (ver == candidates.active);
        fieldsJson.push_back({{"label", *label++}, {"value", path_info}, {"highlight", highlight}});
    }
    // The record (interface-ndjson-v1 §7), then the panel rendered from the same rows.
    nlohmann::json versions = nlohmann::json::array();
    for (const auto& ver : candidates.versions) {
        nlohmann::json row{{"version", platforms::bare(ver)}, {"platform", platforms::named(platforms::split(strip_namespace(ver)).platform)},
                           {"active", ver == candidates.active}};
        if (const auto* vdata = get_vdata(db, target, ver); vdata && !vdata->path.empty()) row["path"] = vdata->path;
        if (candidates.system.contains(ver)) row["system"] = true;
        versions.push_back(std::move(row));
    }
    stream.emit(DataEvent{"installed_versions", nlohmann::json{{"target", target}, {"subos", Config::subos_scope().name},
                                                               {"versions", std::move(versions)}}.dump()});
    nlohmann::json payload;
    payload["title"] = candidates.title;
    payload["program"] = target;
    payload["fields"] = std::move(fieldsJson);
    stream.emit(DataEvent{"info_panel", payload.dump()});
}

int cmd_list_versions(const std::string& target, EventStream& stream, bool all) {
    auto candidates = collect_version_candidates_(target, all);
    if (!candidates) return candidates.error();
    emit_version_panel_(target, *candidates, stream);
    if (candidates->versions.size() > 1) {
        nlohmann::json tip;
        const bool several = std::ranges::any_of(candidates->versions, [](const std::string& key) { return !platforms::word(key).empty(); });
        tip["message"] = std::format("xlings use {} <version>{}", target, several ? " --platform <platform>" : "");
        stream.emit(DataEvent{"tip", tip.dump()});
    }
    return 0;
}

int cmd_use_by_name(const std::string& target, EventStream& stream, bool all, bool strict, bool force) {
    auto candidates = collect_version_candidates_(target, all);
    if (!candidates) return candidates.error();

    // NO single-candidate auto-switch.
    //
    // `--help` has always said "omit to list installed versions", and from
    // 2026.7.30.2 until now the code switched instead whenever the candidate
    // count happened to be 1. The same typed command was therefore a QUERY or
    // a MUTATION depending on a number the user cannot see: the candidate set
    // is "versions opted into THIS subos", not "versions I have installed".
    // Measured on a real home -- `xlings use gcc --all` listed five while
    // `xlings use gcc` wrote state, because only one of the five was opted in
    // here.
    //
    // The argument that introduced it (2026.7.30.2: "whether the command has
    // a single correct outcome IS detectable") is sound on its own terms, but
    // it buys determinism of the OUTCOME at the cost of determinism of the
    // MEANING -- and the meaning was already documented.
    //
    // The sysroot repair that rode along on this branch -- re-running `use` on
    // the active version to re-materialize headers and libraries -- keeps
    // working as `xlings use <name> <version>`. That spelling is explicit and
    // holds at any candidate count, rather than only at exactly one.

    // Somebody to ask, and something to ask about: ask.
    //
    // `ui/selector.cpp` has had a working inline version picker since 2026-07
    // with ZERO callers -- the 2026-07-29 survey recorded it as dead code and
    // it was still dead a year later. The command that most obviously wants it
    // is this one: `xlings use gcc` knows the answer is one of five and made
    // the user read a panel and retype.
    //
    // Core does not (and must not) know what draws, so the question goes out
    // as a Request and the frontend decides how to render it. Non-interactive
    // frontends never see it -- EventStream refuses rather than guessing --
    // and the panel below stays the answer for them.
    if (!all && stream.interactive()) {
        PromptEvent pick;
        pick.id = "select_version";
        pick.question = std::format("Which {} ?", target);
        const auto db = Config::versions();
        for (const auto& key : candidates->versions) pick.options.push_back(shown_of_(db, target, key));
        pick.defaultValue = shown_of_(db, target, candidates->active);
        // Stated, not inherited.  defaults to Select and this IS a
        // selection, so the behaviour was already right -- but relying on the
        // default is how the wrong tier goes unnoticed when a prompt is later
        // copied into a confirmation. The asker declares what it built.
        pick.kind = PromptEvent::Kind::Select;

        std::optional<int> done;
        std::visit(EventStream::on{
            [&](EventStream::Chosen&& c) {
                done = cmd_use(target, c.value, stream, strict, force);
            },
            [&](EventStream::Cancelled&&) {
                log::println("cancelled");
                done = 0;
            },
            // Nobody there: fall through to the panel below, which is a
            // complete answer rather than an error.
            [&](EventStream::NobodyToAsk&&) {},
        }, stream.prompt(std::move(pick)));
        if (done) return *done;
    }

    return cmd_list_versions(target, stream, all);
}

void register_version(const std::string& target,
                      const std::string& version,
                      const std::string& path,
                      const std::string& type,
                      const std::string& filename) {
    add_version(Config::versions_mut(), target, version, path, type, filename);
    Config::save_versions();
}

}
