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
import mcpplibs.xpkg.compat;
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
import luban.subos.rootfs;
import luban.subos.service.generation;
import xlings.core.state.selection;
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
import xlings.core.platforms;
import mcpplibs.xpkg.platform;
import xlings.core.abi;

using mcpplibs::mwrap::libc::macros::stdout;

namespace xlings::xim {

namespace subosmf = luban::subos::manifest;

int cmd_search(const std::string& keyword, EventStream& stream, const std::string& category) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    auto results = catalog.search(keyword, {});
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
                            {"version", match.version}, {"platform", platforms::named(match.platform)}, {"index", match.repoName}, {"description", desc},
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
    if (const auto n = packages.size(); n > 1) log::total("{} packages", n);
    return 0;
}

namespace {

// THE STORE IS EVERY SCOPE'S, A LISTING IS ONE'S (#819). The inventory adds what the store holds and the
// scope does not record, for a package with nothing to run, which no scope records. A package another SubOS
// or a project records is that one's: it is taken out of `rows' here, and counted. A project stands on a
// SubOS (its `base'), whose packages are its own too. What a generation of a system has that is not in effect -- an
// earlier one, or one that is prepared -- is there for a return to it and is no package of the scope: it is taken out
// too, but where the scope declares it, which the row then says (`idle').
struct OtherScopes {
    std::size_t rows { 0 };
    std::set<std::string> idle;   // package@version
};
// The packages (`package@version') of the generations of the system `dir': the one in effect into `current', the rest.
void note_generations(const std::filesystem::path& dir, std::set<std::string>& current, std::set<std::string>& rest) {
    namespace sv = luban::subos::service;
    for (const auto& one : sv::generations_of(dir).all) {
        const auto file = sv::selection_of(dir, one.number);
        if (!file) continue;
        const auto selection = nlohmann::json::parse(luban::platform::read_file_to_string(file->string()), nullptr, false);
        auto& into = one.state == sv::Generation::State::Current ? current : rest;
        for (const auto& id : state::releases_in(selection)) into.insert(id.package + "@" + id.version);
    }
}

OtherScopes leave_out_other_scopes(std::vector<InstalledPackageRecord>& rows) {
    OtherScopes out;
    if (std::ranges::none_of(rows, [](const auto& row) { return row.suboses.empty(); })) return out;
    const auto base = scope_record_().value("base", std::string());
    const auto db = Config::versions();
    std::set<std::string> here, elsewhere;   // package@version
    const auto note = [&](std::set<std::string>& into, const InventoryWorkspace& scope, const xvm::VersionDB& own) {
        const std::array one{scope};
        for (const auto& [target, version] : detail::requested_pairs(one)) {
            auto owner = xvm::recorded_owner(own, target, version);
            if (!owner) owner = xvm::recorded_owner(db, target, version);
            if (owner) into.insert(owner->canonical());
        }
    };
    for (const auto& scope : detail::load_inventory_workspaces(/*allSubos=*/true))
        note(scope.current || scope.name == base ? here : elsewhere, scope, db);
    const auto places = Config::project_places();
    for (const auto& project : profile::load_project_snapshots(Config::paths().homeDir, places).readable)
        note(elsewhere, {.name = {}, .active = project.workspace.active, .installed = project.workspace.installed}, project.versions);
    std::set<std::string> generations;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(luban::subos::HomeView{Config::paths().homeDir}.subos_root(), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code none;
        if (std::filesystem::is_symlink(it->symlink_status(none))) continue;
        const auto name = it->path().filename().string();
        note_generations(it->path(), name == base || name == Config::paths().activeSubos ? here : generations, generations);
    }
    std::erase_if(rows, [&](const auto& row) {
        const auto id = row.canonicalName + "@" + row.version;
        if (!row.suboses.empty() || here.contains(id)) return false;
        const bool generation = generations.contains(id);
        if (generation && Config::declares(row.canonicalName) == row.version) return out.idle.insert(id), false;
        if (elsewhere.contains(id)) return ++out.rows, true;
        return generation;   // counted nowhere: `--all' would show it as nobody's
    });
    return out;
}

}  // namespace

int cmd_list(const std::string& filter, EventStream& stream, bool all, bool starts) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    const auto inventoryFilter = filter.empty()
        ? std::optional<std::string_view>{}
        : std::optional<std::string_view>{filter};
    auto installed = collect_inventory(catalog, all, inventoryFilter);
    const auto others = all ? OtherScopes{} : leave_out_other_scopes(installed);
    const auto elsewhere = others.rows;
    const auto name_the_others = [&] {
        if (elsewhere > 0) log::next("xlings list --all", std::format("{} more in other SubOSes and projects", elsewhere));
    };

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
            if (auto system = home::layers::read_source_snapshot(*physical, Config::system_scope())) {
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
            if (filter.empty()) log::println("no packages installed in current subos");
            else log::println("no package installed in current subos has '{}' in its name", filter);
            if (elsewhere > 0) name_the_others();
            else log::next("xlings list --all", "every SubOS's packages");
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
    const auto& db = Config::versions_view();

    // A recipe that declares no `programs` (ninja, node, cmake) still registers what it installs, and
    // the registration names its package: those are its programs here. Without them the row could not
    // say whether it is active, and "the active packages" left them out (#766). A library registers a
    // name of its own for its files to belong to, with nothing behind it to run: that is no program.
    std::map<std::string, std::vector<std::string>> registered;
    const auto homeDir = Config::paths().homeDir.string();
    const auto runs = [&](const std::string& target, const xvm::VData& data) {
        return !data.alias.empty() || !data.file.empty() || !xvm::resolve_executable(target, data.path, homeDir).empty();
    };
    std::set<std::string> undeclared;
    for (const auto& match : installed)
        if (match.programs.empty()) undeclared.insert(match.canonicalName + "@" + match.version);
    for (const auto& [target, info] : db) {
        if (info.type != "program") continue;
        for (const auto& [release, data] : info.versions) {
            const auto owner = xvm::recorded_owner(db, target, release);
            if (owner && undeclared.contains(owner->canonical()) && runs(target, data)) registered[owner->canonical()].push_back(target);
        }
    }
    for (auto& match : installed)
        if (const auto it = registered.find(match.canonicalName + "@" + match.version); it != registered.end())
            match.programs = it->second;

    // Does this ROW's version serve the name, or does some other version?
    //
    // A row is a (package, version) pair, so "is the name active" is the wrong
    // question whenever more than one version is installed: llvm 20.1.7 and
    // 22.1.8 both register `llvm`, and asking only whether `llvm` is active
    // leaves the 22.1.8 row looking exactly like the 20.1.7 one that is
    // actually serving. Compare against the release the active version belongs
    // to, not against the member version, because a member of a release
    // carries its own version string (node's `npm` is at `node-24.15.0`).
    // And to the package: another index's package of the same version is
    // another row (design 2026-12-27 §9.2, D244).
    const auto served_by_this_row = [&](std::string_view program, const auto& row) {
        const auto it = ws.find(std::string(program));
        if (it == ws.end() || it->second.empty()) return false;
        std::string release = it->second;
        if (const auto* vd = xvm::get_vdata(db, std::string(program), release);
            vd && vd->bindingGroup) {
            if (xvm::normalized_package(vd->bindingGroup->provider) != xvm::normalized_package(row.canonicalName)) return false;
            if (vd->bindingGroup->providerVersion == row.version) return true;
            release = vd->bindingGroup->rootVersion;
        }
        return release == row.version
            || xvm::strip_namespace(release) == row.version;
    };

    const auto runners = Config::runners();
    const auto order = Config::platforms();
    // Whether a program is here of more than the system's own platform.
    const auto several = [&](const std::string& program) {
        const auto at = db.find(program);
        return at != db.end() && std::ranges::any_of(at->second.versions, [](const auto& one) { return !platforms::word(one.first).empty(); });
    };
    nlohmann::json listItems = nlohmann::json::array();
    std::size_t inactive = 0;
    for (auto& match : installed) {
        std::string desc = match.description;
        // Asked of the programs the recipe declares, not of the package name:
        // the package is `mcpp-short-cmd`, the xvm targets are `madd`,
        // `mbuild`, … and the package name is never one of them. A package
        // that declares nothing runnable (a library, a release anchor) has no
        // active version to lack, so it is never flagged — the same
        // `package.programs` promise installer.cppm:1847 verifies.
        std::string status;
        const auto bareName = match.canonicalName.substr(match.canonicalName.find(':') + 1);
        // A declared version is the release in use where the declaration admits it, and else the one it would select.
        const auto is_this = [&](const std::optional<std::string>& declared) {
            if (!declared) return false;
            if (*declared == match.version && platforms::word(match.version) == platforms::word(*declared) && !several(bareName)) return true;
            // No program has the package's name: its programs in effect say which release the declaration is.
            if (const auto said = platforms::split(*declared); !db.contains(bareName))
                return said.version == platforms::bare(match.version)
                    && (said.platform.empty() || said.platform == platforms::split(match.version).platform)
                    && std::ranges::any_of(match.programs, [&](std::string_view program) { return served_by_this_row(program, match); });
            const auto active = ws.find(bareName);
            const auto chosen = active != ws.end() && xvm::declaration_selects(db, bareName, *declared, active->second, order)
                ? active->second : xvm::match_version(db, bareName, *declared, order);
            return !chosen.empty() && xvm::strip_namespace(chosen) == match.version
                && xvm::key_of_package(db, bareName, match.canonicalName, match.version) == chosen;
        };
        const bool declaredHere = is_this(Config::declares(match.canonicalName)) || is_this(Config::declared_version(bareName));
        if (!match.payloadPresent && xvm::key_of_package(db, bareName, match.canonicalName, match.version).empty()
            && !xvm::has_version(db, bareName, match.version) && declaredHere) {
            status = "not installed";   // it is here by its declaration alone
        } else if (others.idle.contains(match.canonicalName + "@" + match.version)) {
            status = "not in effect";   // the system went back to a generation without it
        } else if (!match.degradedReason.empty()) {
            status = "degraded: " + match.degradedReason;
        } else if (!match.active && !match.programs.empty()
            && std::ranges::none_of(match.programs,
                [&](std::string_view program) {
                    return served_by_this_row(program, match);
                })) {
            status = "inactive";
            ++inactive;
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
        if (declaredHere
            || std::ranges::any_of(match.programs, [&](std::string_view program) {
                   return Config::declared_version(program) && served_by_this_row(program, match);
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
        const auto release = platforms::split(match.version);
        nlohmann::json row{{"package", match.canonicalName}, {"namespace", match.namespaceName},
                           {"name", match.name}, {"version", release.version}, {"platform", platforms::named(release.platform)},
                           {"programs", match.programs}, {"subos", match.suboses}};
        if (match.payloadPresent) row["payload_dir"] = match.payloadPath.string();
        // What starts each program here, for a client that starts them itself and no process to ask for it.
        for (const auto& program : starts ? match.programs : std::vector<std::string>{}) {
            const auto key = xvm::key_of_package(db, program, match.canonicalName, match.version);
            const auto* data = key.empty() ? nullptr : xvm::get_vdata(db, program, key);
            if (!data) continue;
            const auto words = xvm::start_words(program, key, *data, [&]() -> const xvm::VersionDB& { return db; }, ws, runners, homeDir);
            if (words && !words->empty()) row["start"][program] = *words;
        }
        if (!match.programs.empty())
            row["active"] = std::ranges::any_of(match.programs, [&](std::string_view program) {
                return served_by_this_row(program, match);
            });
        if (!match.degradedReason.empty()) row["degraded"] = match.degradedReason;
        if (status.find("declared") != std::string::npos) row["declared"] = true;
        if (status.starts_with("not in effect")) row["in_effect"] = false;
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
    const auto count = installed.size() + systemRows.size();
    std::string total = std::format("{} package{}", count, count == 1 ? "" : "s");
    if (inactive > 0) total += std::format(" · {} inactive", inactive);
    if (!systemRows.empty()) total += std::format(" · {} the system's", systemRows.size());
    if (!all) {
        const auto scope = Config::scope_label();
        total += scope.starts_with("project ") ? " · " + scope : " · SubOS " + scope;
    }
    log::total("{}", total);
    if (const auto& idle = others.idle; !idle.empty()) {
        std::string names;
        for (const auto& id : idle) names += " " + id;
        log::next("xlings install" + names, "bring what is declared and not in effect into it");
        log::next("xlings remove" + names, "declare it no longer");
    }
    name_the_others();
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
    const auto verdict = payload_revision_verdict(dir, recipeRevision, floor);
    const bool current = complete && !verdict.stale;
    const int bound = std::clamp(floor, 0, std::max(recipeRevision, 0));
    const bool usable = complete && verdict.usable;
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
    nlohmann::json list = nlohmann::json::array();
    int rc = 0;
    for (const auto& target : targets) {
        auto match = catalog.resolve_target(target, {});
        if (!match) {
            list.push_back({{"request", target}, {"error", match.error()}});
            rc = 1;
            continue;
        }
        int revision = 0;
        int floor = 0;
        if (auto pkg = catalog.load_package(*match))
            if (const auto* entry = find_entry(*pkg, match->platform, match->version)) {
                revision = entry->revision;
                floor = entry->floor;
            }
        const auto dir = match->storeRoot / package_store_name(match->namespaceName, match->name) / match->version_key();
        auto row = payload_state_(dir, revision, floor);
        row["request"] = target;
        row["namespace"] = match->namespaceName;
        row["name"] = match->name;
        row["version"] = match->version;
        row["platform"] = match->platform;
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
    if (const auto* e = xlings::utils::env_cstr("XLINGS_INDEX_SOURCE"); e && *e) source = e;
    std::error_code ec;
    std::filesystem::create_directories(dir.parent_path(), ec);
    if (const auto synced = sync_one_repo(*repo, dir, source, Config::mirror(), projectScope, /*force=*/true, /*linkLocalSource=*/true);
        synced.state == RepoOutcome::State::Failed) {
        stream.emit(ErrorEvent{.code = ErrorCode::Network, .message = std::format("cannot sync the index '{}': {}", name, synced.reason),
                               .recoverable = true, .hint = "check the network or proxy, then try again"});
        return 1;
    }
    stream.emit(DataEvent{"index_synced", nlohmann::json{{"name", name}, {"dir", dir.lexically_normal().string()}}.dump()});
    return 0;
}

int cmd_info(const std::string& target, EventStream& stream, bool allVersions, const std::string& forPlatform, bool everything) {
    auto* loaded = ensure_catalog(stream, CatalogNeed::Local);
    if (!loaded) return 1;
    auto& catalog = *loaded;

    const auto& infoPlatform = forPlatform;   // empty: by the scope's order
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
                names.push_back(f.canonicalName + "@" + f.version_key());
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
                if (chosen) return cmd_info(*chosen, stream, allVersions, forPlatform, everything);
            }
            diag::emit({
                .code    = "xim.ambiguous_target",
                .summary = std::format("'{}' matches more than one package",
                                       target),
                .facts   = { diag::listed("candidates", names, names.size()) },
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
        stream.emit(not_found_event(catalog, target, infoPlatform, match.error()));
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

    const auto joined = [](const std::vector<std::string>& names) {
        std::string out;
        for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
        return out;
    };

    nlohmann::json fieldsJson = nlohmann::json::array();
    // The same facts without a layout, for a frontend that chooses which to show and where they stand.
    nlohmann::json facts{{"coordinate", match->canonicalName}, {"description", pkg->description}, {"homepage", pkg->homepage}, {"repo", pkg->repo},
                         {"licenses", pkg->licenses}, {"all", everything}, {"all_versions", allVersions || everything}};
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

    const auto& platform = match->platform;
    auto platformIt = pkg->xpm.entries.find(platform);
    // The platform's concrete versions, newest first: rows here, and the
    // `package` object's `versions` for a program (feature `package_versions`).
    std::vector<std::string> versions;
    // Every platform it has versions for, and those of them whose programs start here.
    std::vector<std::string> has, starting;
    for (const auto& [name, entries] : pkg->xpm.entries)
        if (!entries.empty() && mcpplibs::xpkg::platform::known(name)) has.push_back(name);
    std::ranges::sort(has);
    std::ranges::copy_if(has, std::back_inserter(starting), [](const std::string& name) { return Config::starts(name); });
    const bool stated = !infoPlatform.empty() || (target.contains('@') && !platforms::split(target.substr(target.find('@') + 1)).platform.empty());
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
        // Where programs of several platforms start here and none was asked for, the versions of each of them are shown,
        // and of one that not all of them have, which do.
        auto shown = versions;
        std::map<std::string, std::vector<std::string>> of;
        if (starting.size() > 1 && !stated) {
            for (const auto& name : starting)
                for (const auto& [ver, res] : pkg->xpm.entries.at(name))
                    if (res.ref.empty() && !version_order::is_internal_key(ver)) of[ver].push_back(name);
            shown.assign_range(of | std::views::keys);
            version_order::sort_desc(shown);
            std::erase_if(of, [&](const auto& one) { return one.second.size() == starting.size(); });
            facts["available_on"] = of;
        }
        facts["available"] = shown;
        for (auto& ver : shown)
            if (const auto on = of.find(ver); on != of.end()) ver += std::format(" ({})", joined(on->second));
        auto verStr = join_wrapped(shown,
            allVersions || everything ? shown.size() : std::size_t{8});
        auto aliasStr = join_wrapped(aliases, aliases.size());
        // `available` rather than `versions`: the panel's second half also
        // had a row called `versions`, meaning the locally installed ones.
        if (!verStr.empty())   addField(fieldsJson, "available", verStr);
        if (!aliasStr.empty()) addField(fieldsJson, "aliases", aliasStr);
        facts["aliases"] = aliases;
    }

    // The dependencies of the version asked about: its own `deps` where its entry states them,
    // else its platform's. A runtime dependency that follows the active version says so.
    const auto declared = mcpplibs::xpkg::resolve_deps(pkg->xpm, platform, match->version);
    auto join_deps = [&](const std::vector<std::string>& v, bool runtime) {
        std::string s;
        for (auto& d : v) {
            if (!s.empty()) s += " ";
            s += d;
            if (runtime) {
                const auto bind = declared.binds.find(d);
                if (bind != declared.binds.end() && bind->second == "follow") s += " (follow)";
            }
        }
        return s;
    };
    bool hasRuntime = !declared.runtime.empty();
    bool hasBuild   = !declared.build.empty();
    // A recipe that writes `deps = { ... }` (the array form) declares no
    // split: the loader copies the one list into both kinds. Printing both
    // rows then shows the same list twice and reads as a package that needs
    // every runtime dependency again to build. Only a recipe that wrote
    // `runtime = {...}` / `build = {...}` gets two rows.
    const bool sameLists = hasRuntime && hasBuild && declared.runtime == declared.build;
    if (sameLists) {
        addField(fieldsJson, "deps", join_deps(declared.runtime, true));
    } else {
        if (hasRuntime) addField(fieldsJson, "runtime deps", join_deps(declared.runtime, true));
        if (hasBuild)   addField(fieldsJson, "build deps",   join_deps(declared.build, false));
    }

    facts["runtime_deps"] = declared.runtime;
    facts["build_deps"] = sameLists ? std::vector<std::string>{} : declared.build;

    const auto storeName = package_store_name(match->namespaceName, match->name);
    const auto storePath = match->storeRoot / storeName;
    // This package's rows only. Building the whole inventory to answer two
    // booleans about one package made `info` proportional to the index.
    const auto rows = collect_package_inventory(
        catalog, match->canonicalName, /*allSubos=*/true);
    const auto packageInstalled = !rows.empty();
    const auto selectedInstalled = std::ranges::any_of(rows,
        [&](const auto& record) {
            return record.version == match->version_key();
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
            return record.version == match->version_key()
                && record.incomplete;
        });
    addField(fieldsJson, "selected version", match->version);
    // Every platform it has versions for, and the one it is taken from here (xpkg §4.10): said where there is a choice,
    // and where what is taken is not the machine's own.
    {
        facts["platform"] = platform;
        facts["platforms"] = has;
        if (starting.size() > 1 || platforms::foreign(platform)) {
            const auto why = stated ? std::string("as asked for")
                           : Config::declared_platforms().empty() ? std::format("the first of {}", joined(Config::platforms()))
                                                                  : std::format("the first of {}, as declared here", joined(Config::platforms()));
            facts["platform_why"] = why;
            addField(fieldsJson, "platforms", joined(has));
            addField(fieldsJson, "selected platform", std::format("{} ({})", platform, why));
        }
    }
    addField(fieldsJson, "selected installed",
             !packageInstalled ? "no (package not installed)"
             : selectedIncomplete ? "incomplete (payload present, not registered)"
             : selectedInstalled ? "yes"
             : "no (other versions are)");
    if (selectedIncomplete) {
        addField(fieldsJson, "repair",
                 std::format("xlings install {}@{}",
                             match->canonicalName, match->version_key()));
        facts["incomplete"] = match->version_key();
    }

    nlohmann::json extraJson = nlohmann::json::array();
    if (packageInstalled) {
        auto db = Config::versions();
        auto ws = Config::effective_workspace();
        auto target = match->name;

        auto activeVer = xvm::get_active_version(ws, target);
        // Another package's version of the command is said with its package.
        const auto serving = activeVer.empty() ? std::nullopt : xvm::recorded_owner(db, target, activeVer);
        const auto servingPackage = serving ? (serving->ns.empty() ? "" : serving->ns + ":") + serving->package : match->canonicalName;
        if (xvm::normalized_package(servingPackage) != xvm::normalized_package(match->canonicalName)) {
            addField(extraJson, "active", std::format("{} ({})", serving->version, servingPackage), true);
        } else if (!activeVer.empty()) {
            addField(extraJson, "active", activeVer, true);
            facts["active"] = activeVer;
            // Which SubOS or project it comes from; the layer's file and key are for a program, as `from`.
            if (const auto origin = Config::version_origin(target); !origin.source.empty()) {
                const auto place = origin.ambient ? origin.place + " (ambient)" : origin.place;
                addField(extraJson, "from", place);
                facts["from"] = origin.source;
                facts["place"] = place;
            }
            // Packaged again since: a dependency stays at the revision it has while the recipe's floor allows it.
            const auto version = serving ? serving->version : std::string(xvm::strip_namespace(activeVer));
            if (const auto at = platforms::split(version); const auto* entry = find_entry(*pkg, platforms::named(at.platform), at.version))
                if (const auto verdict = payload_revision_verdict(storePath / version, entry->revision, entry->floor); verdict.stale) {
                    addField(extraJson, "revision", std::format("{} (the index has {})", verdict.recorded, verdict.recipe));
                    facts["packaged"] = {{"version", version}, {"installed", verdict.recorded}, {"available", verdict.recipe}, {"usable", verdict.usable}};
                }
        }

        // Newest first, like every list of versions. This package's: another
        // one's versions of the command are its own (D244).
        auto allVers = xvm::get_all_versions(db, target);
        std::erase_if(allVers, [&](const std::string& key) {
            const auto of = xvm::recorded_owner(db, target, key);
            return of && xvm::normalized_package((of->ns.empty() ? "" : of->ns + ":") + of->package)
                != xvm::normalized_package(match->canonicalName);
        });
        version_order::sort_desc(allVers);
        const auto shown = platforms::told_apart(allVers);
        facts["installed"] = shown;
        if (!allVers.empty()) {
            std::string verList;
            for (std::size_t i = 0; i < allVers.size(); ++i) {
                if (!verList.empty()) verList += ", ";
                verList += shown[i];
                // Spelled out rather than a bare `*`, which needed a legend
                // the panel never printed.
                if (allVers[i] == activeVer) verList += " (active)";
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
                // The entry starts an ok program itself where the scope and the program admit the loader it
                // carries, as the start does; a runner that is a package is asked for otherwise.
                if (const auto okrun = xself::entry_okrun(); active->format == "ok" && !okrun.empty() && xvm::runner::entry_runs_ok(table, active->runner, okrun)) {
                    addField(extraJson, "runner", std::format("xlings' own loader (okrun {})", okrun));
                } else if (const auto chosen = xvm::runner::resolve(db, Config::effective_workspace(), table, active->format, active->runner)) {
                    addField(extraJson, "runner", std::format("{}@{} ({})", (*chosen)->package, (*chosen)->version, (*chosen)->why));
                } else {
                    addField(extraJson, "runner", chosen.error().message + (chosen.error().install.empty() ? "" : ": " + chosen.error().install));
                    facts["no_runner"] = {{"message", chosen.error().message}, {"install", chosen.error().install}};
                }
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
            // For a person: the shell's SubOS first, and the version each of them uses.
            const auto current = Config::global_subos_dir().filename().string();
            std::ranges::stable_partition(subosRefs, [&](const auto& s) { return s == current; });
            facts["used_by"] = subosRefs;
            nlohmann::json uses = nlohmann::json::object();
            for (const auto& snapshot : profile::load_subos_snapshots(Config::paths().homeDir))
                if (const auto it = snapshot.workspace.active.find(target); it != snapshot.workspace.active.end())
                    uses[snapshot.name] = it->second;
            facts["used_versions"] = std::move(uses);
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
            {"version", match->version}, {"platform", match->platform}, {"index", match->repoName}, {"description", pkg->description},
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
    infoPayload["facts"] = std::move(facts);
    // The record first (interface-ndjson-v1 §7): the panel is rendered from the same facts.
    stream.emit(DataEvent{"package_info", infoPayload["package"].dump()});
    stream.emit(DataEvent{"info_panel", infoPayload.dump()});
    return 0;
}

}  // namespace xlings::xim
