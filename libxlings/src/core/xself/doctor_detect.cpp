// self doctor's detection: what the home's facts are against its records (split from doctor.cpp
// by responsibility).
module xlings.core.xself.doctor;

import xlings.home.format;
import xlings.store;
import xlings.core.xself.upgrade;
import std;
import xlings.core.xself.init;
import xlings.compat.xself;
import xlings.core.config;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import luban.subos.door;
import xlings.core.utils;
import xlings.runtime;
import xlings.core.elf_same_source;
import xlings.core.entry_binary;
import xlings.core.home;
import xlings.core.version_order;
import xlings.core.xvm.types;
import xlings.core.xvm.bindings;
import xlings.core.xvm.db;
import xlings.core.xvm.shim;
import xlings.core.xvm.shim_table;   // shim_filename
import xlings.core.xvm.inspect;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.lock;
import xlings.core.xvm.owner;
import xlings.core.xvm.relocation;
// prune_empty_asset_dirs: `--fix` deletes the same links the removal path
// deletes and must leave the same shape behind.
import xlings.core.xvm.commands;
import xlings.core.xvm.materialize;
import xlings.core.xself.repair;
import xlings.core.xim.catalog;
import xlings.core.xim.payload;
import xlings.core.xim.install_state;
import xlings.core.xim.commands;
import xlings.core.profile;
import luban.subos.manifest;
import xlings.core.xim.repo;
import xlings.core.destructive_log;
import xlings.core.home_config;
import xlings.core.home_health;
import luban.platform.target;
import xlings.core.home_identity;
import xlings.core.admin_steps;
import xlings.core.abi;
import xlings.core.semver;
import xlings.core.state.selection;
import luban.subos.home_view;

namespace xlings::xself {

// Whether the scope's configured records hold a version of the declared package `target` (`[<ns>:]<name>`)
// that the declaration `declared` asks for.
static bool declared_package_installed_(std::string_view target, const std::string& declared) {
    const auto colon = target.find(':');
    const auto wantNs = colon == std::string_view::npos ? std::string_view{} : target.substr(0, colon);
    const auto wantName = colon == std::string_view::npos ? target : target.substr(colon + 1);
    const std::string key(wantName);
    xvm::VersionDB records;
    for (const auto& identity : Config::configured_identities()) {
        const auto at = identity.rfind('@');
        if (at == std::string::npos) continue;
        const auto coordinate = std::string_view(identity).substr(0, at);
        const auto c = coordinate.find(':');
        const auto ns = c == std::string_view::npos ? std::string_view{} : coordinate.substr(0, c);
        const auto name = c == std::string_view::npos ? coordinate : coordinate.substr(c + 1);
        if (name != wantName || (!wantNs.empty() && ns != wantNs)) continue;
        records[key].versions[identity.substr(at + 1)] = {};
    }
    if (!records.contains(key)) return false;
    const auto asked = xvm::strip_namespace(declared);
    return asked == "latest" || !xvm::match_version(records, key, asked).empty();
}

Scan detect_(const DoctorState& st, const CoordinateProbe& probe,
             const AuditSelection& audit) {
    auto& p = Config::paths();
    Scan scan;
    scan.probeAvailable = audit.probeAvailable;
    const auto add = [&](Finding f) { scan.findings.push_back(std::move(f)); };

    // The home config itself, before anything read from it is trusted: a
    // broken one explains every finding of a registry or a record it lost.
    if (const auto config = home_health::read(p.homeDir); !config.found.empty()) {
        std::string what;
        for (const auto& problem : config.found)
            what += std::format("{}{}: {}", what.empty() ? "" : "; ", problem.what, problem.consequence);
        add({
            .kind    = FindingKind::HomeConfigUnreadable,
            .level   = FindingLevel::Error,
            .target  = ".xlings.json",
            .detail  = std::format("{} {}", Config::display_path(p.homeDir / ".xlings.json"), what),
            .remedy  = "xlings self doctor --fix",
            .remedyNote = "keeps the file as .xlings.json.corrupt-<time> and writes what was read of it, "
                          "as the next command that changes the home does",
        });
    }

    // FIRST, because it explains the rest.
    //
    // A moved home produces hundreds of findings that all say the same thing
    // in the wrong words -- "path missing", "points at ... which does not
    // exist" -- and every one of them names the old path without ever saying
    // that the home is no longer there. Measured on a real home before this
    // existed: 411 broken payloads, 1173 dangling links, and the words "moved"
    // and "relocated" appearing zero times in the report.
    if (st.relocation) {
        const auto& r = *st.relocation;
        add({
            .kind    = FindingKind::HomeRelocated,
            .level   = FindingLevel::Error,
            .detail  = std::format(
                "this home is at {}, but its records were written for {} — "
                "{} registration(s) still name the old path and {} of them "
                "have their payload present here",
                r.newRoot, r.oldRoot, r.entries, r.recoverable),
            .remedy  = "xlings self doctor --fix",
            // A remedy that would leave a false impression is worse than no
            // remedy. `--fix` re-points what xlings owns; it cannot repair a
            // PT_INTERP, and a user whose compilers then fail deserves to
            // have been told so by the same line that offered the fix.
            .remedyNote =
                "re-points the versions database and the sysroot links; "
                "binaries that baked the old path into PT_INTERP/RPATH are "
                "NOT repaired — re-provision the home if the toolchain fails",
        });
    }

    // The home's identity (home_identity). By the time doctor runs, startup
    // has already tried to write a missing marker; if it is still missing,
    // the home could not receive it.
    if (!home_identity::has_marker(p.homeDir)) {
        add({
            .kind    = FindingKind::HomeMarkerMissing,
            .level   = FindingLevel::Notice,
            .target  = "xlings",
            .detail  = std::format(
                "{} carries no {} marker and could not be given one (read-only "
                "storage?); it is recognised by its layout until it can",
                Config::display_path(p.homeDir), home_identity::kMarkerName),
        });
    }

    // The subos this run is actually in. Other subos are not inspected from
    // here for the same reason their payloads are not repaired: a second
    // shell may be inside one right now.
    // A user's view in a system that has no manifest of its own yet has
    // nothing wrong: it inherits the system's, and writes its own the first
    // time it needs one -- derived state (design 2026-10-20 WuXian §13.3, H25).
    std::error_code viewEc;
    const bool inheritingView = !p.systemLayer.empty()
        && !fs::exists(luban::subos::manifest::config_path(p.subosDir), viewEc);
    // A project's scope keeps its selections in the project's state (<root>/.xlings/.xlings.json),
    // not in a SubOS instance's manifest: the manifest check is a SubOS's (F1, the scope doctor checks).
    const bool projectScope = !Config::subos_scope().project.empty();
    if (!inheritingView && !projectScope)
        for (auto&& f : detect_subos_manifest_(st.db, st.ws, p.subosDir,
                                               p.activeSubos.empty() ? "default"
                                                                     : p.activeSubos)) {
            add(std::move(f));
        }

    for (auto&& f : detect_entry_binary_(st)) add(std::move(f));
    // An environment's declaration its selection does not follow (#776). In a project the
    // declaration is the selection.
    if (!projectScope) {
        const auto selected = Config::selected_workspace();
        for (const auto& [target, _] : st.ws) {
            const auto declared = Config::declared_version(target);
            if (!declared) continue;
            const auto want = xvm::match_version(st.db, target, *declared);
            const auto running = xvm::get_active_version(selected, target);
            // Not installed is install's to say; nothing selected is InactiveInstalled's.
            if (want.empty() || running.empty() || want == running
                || xvm::representative_version_key(st.db, target, running) == want
                || xvm::declaration_selects(st.db, target, *declared, running, Config::platforms()))
                continue;
            add({
                .kind    = FindingKind::DeclarationNotSelected,
                .level   = FindingLevel::Error,
                .target  = target,
                .version = running,
                .detail  = std::format("{} is declared at {}, and {} runs: the selection has not followed the "
                                       "declaration", target, xvm::strip_namespace(*declared),
                                       xvm::strip_namespace(running)),
                .remedy  = std::format("xlings use {} {}", target, xvm::strip_namespace(want)),
            });
        }
    }
    for (auto&& f : detect_policy_clients_(p.homeDir,
            entry_binary::version_of(entry_binary::path_of(p.homeDir)))) add(std::move(f));

    for (auto&& f : detect_versions_sources_()) add(std::move(f));
    // Rule M over what is installed: header reads of the registered files.
    for (auto&& f : detect_foreign_machine_(st)) add(std::move(f));
    for (auto&& f : detect_runners_(st)) add(std::move(f));
    for (auto&& f : detect_follows_(st)) add(std::move(f));

    // The PATH an aliased command would inherit. Read once, and read from
    // THIS process: doctor is normally started from the user's shell, so this
    // is the same PATH the shim would get. It is not guaranteed to be -- a
    // stripped environment sees fewer host commands than the user does -- so
    // it can only ever downgrade a finding from "satisfied by the host" to
    // "resolves to nothing", never the reverse. That direction is the safe
    // one to be wrong in: it over-reports in a sandbox instead of staying
    // silent on a real break.
    const std::string hostPath = utils::get_env_or_default("PATH");

    // Checks 1 and 2 were here: "does every active program have a shim" and
    // "does every shim have an active program". They were opposite halves of
    // one question and they disagreed about what a file in a bin directory
    // means -- one read it as state, the other filtered on a DB that a
    // project-scope install never writes to, so the files that most needed
    // reporting were the ones neither could see.
    //
    // Both are now one comparison against the table the workspace implies.
    // See Check 1' below.

    // Check 1': does the routing table match what the workspace implies?
    //
    // One comparison, not two audits. The desired set is "every name dispatch
    // would find something to exec for" -- active, kind program, and the
    // payload actually holds the executable -- plus what the known projects
    // contribute, because their own bin is never on PATH.
    //
    // The scan only claims files that ARE links to the entry binary, so a real
    // binary someone dropped in the bin directory is reported separately and
    // never removed.
    {
        auto projects = project_contributions();
        auto diff = plan_shim_table(p.subosDir, st.ws, st.db, projects);
        log::debug("[shim-table] scan {}: {} project(s), +{} -{} foreign {}",
                   p.activeSubos, projects.size(), diff.toAdd.size(),
                   diff.toRemove.size(), diff.foreign.size());

        // Stale is not one thing, and flattening it loses a distinction the
        // product already made.
        //
        //   orphan  the name IS registered here as a program and has no
        //           active version. Something took the selection away and
        //           left the file: broken state, and an error.
        //   anchor  the name only ever anchors releases -- nobody execs it.
        //           Installs before 2026.7.29.2 wrote these, so they are on
        //           existing homes through no act of the user's (#452).
        //   unknown the name is not in this scope's DB at all. That is the
        //           project-mirror residue this design removes: 23 measured
        //           on a real home, and equally not the user's doing.
        //
        // Only `orphan` reaches the exit code. The other two are cleaned by
        // `--fix` and reported, but must not make every upgraded home say
        // "broken" until someone runs it.
        const auto anchor_only_target_ = [&](const std::string& name,
                                             const xvm::VInfo& vi) {
            if (vi.versions.empty()) return false;
            return std::ranges::all_of(
                vi.versions, [&](const auto& entry) {
                    return xvm::is_binding_root(st.db, name, entry.first);
                });
        };

        std::vector<std::string> staleOrphan, staleAnchor, staleUnknown;
        for (const auto& fname : diff.toRemove) {
            const auto base = program_name_of(fname);
            const auto* vi = xvm::get_vinfo(st.db, base);
            if (vi == nullptr || !xvm::has_program_kind(st.db, base)) {
                staleUnknown.push_back(fname);
            } else if (anchor_only_target_(base, *vi)) {
                staleAnchor.push_back(fname);
            } else {
                staleOrphan.push_back(fname);
            }
        }

        // `toRepoint` is left to the finding below: a stale shim is not a
        // routing difference, and one fact must not be reported twice.
        if (!diff.toAdd.empty() || !diff.toRemove.empty()) {
            std::string detail;
            if (!diff.toAdd.empty()) {
                detail += std::format(
                    "{} missing ({})", diff.toAdd.size(),
                    join_names_(diff.toAdd, 6));
            }
            if (!staleOrphan.empty()) {
                if (!detail.empty()) detail += "; ";
                detail += std::format(
                    "{} orphan shim ({}) — registered here, no active version",
                    staleOrphan.size(), join_names_(staleOrphan, 6));
            }
            if (!staleAnchor.empty()) {
                if (!detail.empty()) detail += "; ";
                detail += std::format(
                    "{} anchor shim ({}) — anchors a release, nothing runs it",
                    staleAnchor.size(), join_names_(staleAnchor, 6));
            }
            if (!staleUnknown.empty()) {
                if (!detail.empty()) detail += "; ";
                detail += std::format(
                    "{} stale ({}) — not registered in this subos",
                    staleUnknown.size(), join_names_(staleUnknown, 6));
            }
            // Level by DIRECTION, not by "the table differs".
            //
            // A missing entry is a real breakage: a program is active and the
            // user cannot run it. A stale entry is a file that resolves to
            // nothing both before and after -- and on an existing home it is
            // there through no act of the user's (an install before
            // 2026.7.29.2 wrote one for every inactive binding root). Failing
            // the exit code on that would make every upgraded home report
            // broken until someone ran `--fix`, which is the judgement
            // `self_doctor_anchor_shim_test.sh` already pinned for the
            // finding this one replaced.
            add({
                .kind   = FindingKind::ShimTableDrift,
                .level  = (diff.toAdd.empty() && staleOrphan.empty())
                              ? FindingLevel::Notice
                              : FindingLevel::Error,
                .target = p.activeSubos,
                .detail = std::move(detail),
                .shimPath = p.binDir,
            });
        }

        for (const auto& name : diff.foreign) {
            add({
                .kind   = FindingKind::ForeignBinEntry,
                .level  = FindingLevel::Notice,
                .target = name,
                .detail = std::format(
                    "{} is not an xlings shim — left alone",
                    Config::display_path(p.binDir / name)),
            });
        }
        for (const auto& name : diff.unknown) {
            add({
                .kind   = FindingKind::ForeignBinEntry,
                .level  = FindingLevel::Notice,
                .target = name,
                .detail = std::format(
                    "{} could not be read — left alone",
                    Config::display_path(p.binDir / name)),
            });
        }
    }

    // Check 1'': do the shims run the entry binary's code? (#615)
    //
    // The question the user's PATH actually asks. Every check before this one
    // compared the entry binary with a record, and on Windows the entry is
    // exactly the file that was upgraded while the shims -- hard links to
    // its previous file object -- kept running the old client, with every
    // channel reporting health. Every bin directory of the home, because the
    // upgrade detached all of them at once.
    for (const auto& group : find_stale_shims(p.homeDir)) {
        const auto dir = Config::display_path(group.binDir);
        const auto remedy = entry_command(p.homeDir, "self doctor --fix");
        if (!group.legacy.empty()) {
            add({
                .kind   = FindingKind::ShimDispatcherStale,
                .level  = FindingLevel::Error,
                .target = dir,
                .detail = std::format(
                    "{} shim(s) in {} run an older xlings than bin/xlings "
                    "({})", group.legacy.size(), dir,
                    join_names_(group.legacy, 6)),
                .remedy = remedy,
                .shimPath = group.binDir,
            });
        }
        if (!group.handoff.empty()) {
            add({
                .kind   = FindingKind::ShimDispatcherStale,
                .level  = FindingLevel::Notice,
                .target = dir,
                .detail = std::format(
                    "{} shim(s) in {} are an older build that hands off to "
                    "bin/xlings at startup ({})", group.handoff.size(), dir,
                    join_names_(group.handoff, 6)),
                .remedy = remedy,
                .shimPath = group.binDir,
            });
        }
    }

    // COMPAT(0.4.8 → drop in 0.6.0): Check 2.5 — legacy alias shims
    // (xim/xvm/xself/xsubos/xinstall). Names + predicate are owned by
    // xself::compat. When the compat module is removed, delete this block.
    if (fs::exists(p.binDir)) {
        std::error_code bec;
        auto canonicalBootstrap = fs::weakly_canonical(st.xlingsBin, bec);
        for (auto alias : compat::xself::v0_4_8::LEGACY_ALIAS_NAMES) {
            auto path = p.binDir / xvm::shim_filename(alias);
            if (!compat::xself::v0_4_8::is_legacy_alias_symlink_to_bootstrap(
                    path, canonicalBootstrap)) continue;
            add({
                .kind   = FindingKind::LegacyAliasShim,
                .level  = FindingLevel::Error,
                .target = std::string(alias),
                .detail = std::format(
                    "{} is a leftover symlink from older xlings (alias `{}` "
                    "removed in 0.4.8)",
                    Config::display_path(path), alias),
                .shimPath = path,
            });
        }
    }

    // Check 2.7: installed here, and nothing active.
    //
    // The gap between Check 1 and Check 2. Check 1 asks "does every ACTIVE
    // program have a shim" and never sees a name with no active version;
    // Check 2 asks "does every shim have an active version" and never sees a
    // name with no shim. A package that is installed and inactive is missing
    // from both tables at once, so both loops skip it and the payload loop
    // below finds it perfectly healthy -- which it is. What is broken is the
    // selection, and until now nothing looked at the selection.
    //
    // Reported per RELEASE, not per program.
    //
    // Activation is a release-level act -- `use` moves a whole binding group
    // at once -- so one inactive release is one problem no matter how many
    // names it registers. On the measured home the per-program shape printed
    // fifty lines for three releases: `clang`, `clang++`, `clang-22`,
    // `llvm-ar` … each with its own identical remedy. That is the same burial
    // the broken-payload grouping exists to prevent (see Finding::groupKey),
    // and it would have hidden `node` in the middle of it.
    // Keyed by ROOT TARGET, not by (root, version).
    //
    // F3: a package can have several installed releases with none of them
    // active, and keying by version produced one finding per release, each
    // with a remedy contradicting the others -- `xim-gnu-gcc@15.1.0` and
    // `@16.1.0` side by side, both saying "run me". There is one problem here
    // ("nothing of this package is selected") and one decision to make, so
    // there is one finding, and it names the versions to choose from.
    struct InactiveRelease {
        std::string rootTarget;
        std::string rootVersion;   // the one the remedy proposes
        std::set<std::string> members;
    };
    std::map<std::string, InactiveRelease> inactiveReleases;

    for (const auto& [name, versions] : st.wsInstalled) {
        if (versions.empty()) continue;
        if (auto wit = st.ws.find(name);
            wit != st.ws.end() && !wit->second.empty()) continue;

        const auto* vi = xvm::get_vinfo(st.db, name);
        if (!vi || !xvm::has_program_kind(st.db, name)) continue;

        // Only versions this subos actually has, highest first: the same
        // ordering removal.cppm:390-393 uses to pick a replacement release,
        // so doctor's remedy and remove's automatic choice cannot disagree.
        std::vector<std::string> candidates;
        for (const auto& version : versions) {
            if (!vi->versions.contains(version)) continue;
            if (xvm::effective_kind_of(st.db, name, version) != "program")
                continue;
            candidates.push_back(version);
        }
        if (candidates.empty()) continue;
        std::ranges::sort(candidates, xvm::version_key_greater);

        // Would activating it actually produce a working command?
        //
        // This is the whole filter, and `is_binding_root` deliberately is not
        // part of it. A name that exists only to anchor a release has no
        // executable and drops out here -- activating one is issue #452 in the
        // other direction, where the shim can only ever print "no active
        // version". But asking `is_binding_root` first would have thrown out
        // the real cases too: a group's root is usually its main program.
        // `node` roots the release that owns `npm` and `npx`, so it answers
        // true to that question while being exactly the program the user is
        // missing. Only the payload can tell the two apart, so only the
        // payload is asked -- the same order Check 3 uses.
        //
        // A version whose payload is gone is skipped as well: Check 3 already
        // reports that as a broken payload with an install remedy, and
        // offering `xlings use` on top of it would name a command that cannot
        // succeed.
        const auto usable = std::ranges::find_if(
            candidates, [&](const std::string& version) {
                const auto* vd = xvm::get_vdata(st.db, name, version);
                if (!vd || vd->path.empty()) return false;
                if (!vd->alias.empty() && !vd->alias[0].empty()) return true;
                return !xvm::resolve_executable(name, vd->path, st.homeStr)
                            .empty();
            });
        if (usable == candidates.end()) continue;

        // The release this program belongs to, which is what `use` takes as
        // an argument. A legacy entry carries no group and is its own root --
        // that is not a fallback, it is what a single-program package is.
        const auto* vd = xvm::get_vdata(st.db, name, *usable);
        const std::string rootTarget =
            vd && vd->bindingGroup ? vd->bindingGroup->rootTarget : name;
        const std::string rootVersion =
            vd && vd->bindingGroup ? vd->bindingGroup->rootVersion : *usable;

        // Both guards run BEFORE the map is touched: `operator[]` would insert
        // a default-constructed release and the `continue` would leave it
        // there, which renders as a finding with an empty name and zero
        // programs.
        //
        // F1 — is this release the one you did not pick, rather than one you
        // cannot reach?
        //
        // `llvm` installed at 20.1.7 and 22.1.8, active at 22.1.8, is a normal
        // home. But 20.1.7 registers names 22.1.8 does not, and those names
        // have no active version, so the release came back as a finding whose
        // remedy -- `xlings use llvm@20.1.7` -- would DOWNGRADE the toolchain
        // the user is actually using. Two releases of one package were
        // reported as two mutually contradictory defects.
        //
        // The root target answers it. If some version of the root is active,
        // the user has chosen a release of this package and the others are
        // alternatives, not breakage. When no version of the root is active,
        // nothing of the package is reachable -- which is exactly the `node`
        // case this check was written for.
        if (const auto rootIt = st.ws.find(rootTarget);
            rootIt != st.ws.end() && !rootIt->second.empty()) {
            continue;
        }

        // F2 — a payload built for another platform has no programs to put on
        // PATH here, ever.
        //
        // The measured home carried a May-era WINDOWS llvm@20.1.7 in a Linux
        // store; it registered `clang.exe` … `libomp.dll` as programs (the
        // case payload.cppm's header documents), and this check dutifully
        // reported 29 of them as "not on PATH". They cannot be. The classifier
        // that answers this already exists and the installer already uses it
        // (installer.cppm) -- this check simply never asked.
        if (vd && !vd->path.empty()
            && xim::classify_payload_platform(
                   fs::path(xvm::expand_path(vd->path, st.homeStr)))
                   == xim::PayloadPlatform::Foreign) {
            continue;
        }

        auto& release = inactiveReleases[rootTarget];
        release.rootTarget = rootTarget;
        // Highest wins the remedy, by version rather than by iteration order.
        if (release.rootVersion.empty()
            || xvm::version_key_greater(rootVersion, release.rootVersion)) {
            release.rootVersion = rootVersion;
        }
        release.members.insert(name);
    }

    for (const auto& [key, release] : inactiveReleases) {
        // Names, not a count. "30 programs" tells the user nothing they can
        // check; `clang, clang++, ld.lld …` is how they recognise what they
        // have been missing. The list is capped because a release with thirty
        // members would otherwise take the terminal apart -- `--all` prints it
        // whole.
        constexpr std::size_t kShown = 6;
        std::string names;
        std::size_t shown = 0;
        for (const auto& member : release.members) {
            if (shown++ >= kShown) break;
            if (!names.empty()) names += ", ";
            names += member;
        }
        if (release.members.size() > kShown) {
            names += std::format(", … (+{})", release.members.size() - kShown);
        }

        // When several releases are installed and none chosen, the versions
        // ARE the decision. Naming only the one the remedy proposes would hide
        // that there was a choice.
        //
        // Read from installed[], not from the versions the members happened to
        // resolve to: every member picks the same highest release, so
        // accumulating those yields one version and the choice stays invisible
        // -- which is what it did until this was measured.
        std::string otherVersions;
        if (const auto rootInstalled = st.wsInstalled.find(release.rootTarget);
            rootInstalled != st.wsInstalled.end()) {
            std::vector<std::string> others;
            for (const auto& version : rootInstalled->second) {
                if (version == release.rootVersion) continue;
                others.push_back(version);
            }
            std::ranges::sort(others, xvm::version_key_greater);
            for (const auto& version : others) {
                if (!otherVersions.empty()) otherVersions += ", ";
                otherVersions += version;
            }
            if (!otherVersions.empty()) {
                otherVersions = std::format("  —  also installed: {}",
                                            otherVersions);
            }
        }

        // What the repair will ALSO do.
        //
        // The remedy is `use`, and `use` moves a whole release. A name that
        // another package currently owns -- node's release registers `npm`,
        // and a standalone npm package may hold it -- changes hands when the
        // release is activated. That is correct for `use` and it is what the
        // user gets whether they run the command themselves or let `--fix`
        // run it, but it must not be something they discover afterwards:
        // finding out later that a selection moved is the same silent-change
        // shape this whole check exists to end.
        std::string alsoMoves;
        if (const auto selection = xvm::resolve_binding_selection(
                st.db, release.rootTarget, release.rootVersion)) {
            for (const auto& [memberTarget, memberVersion]
                     : selection->members) {
                const auto activeIt = st.ws.find(memberTarget);
                if (activeIt == st.ws.end() || activeIt->second.empty()) continue;
                if (activeIt->second == memberVersion) continue;
                if (!alsoMoves.empty()) alsoMoves += ", ";
                alsoMoves += std::format("{} ({} → {})", memberTarget,
                                         activeIt->second, memberVersion);
            }
        }

        add({
            .kind    = FindingKind::InactiveInstalled,
            .level   = FindingLevel::Error,
            .target  = release.rootTarget,
            .version = release.rootVersion,
            .detail  = std::format(
                "{} is installed in this subos but no version is active, so no "
                "shim was written and {} program(s) are not on PATH: {}{}",
                xvm::display_coordinate(release.rootTarget,
                                        release.rootVersion),
                release.members.size(), names,
                otherVersions
                    + (alsoMoves.empty()
                           ? std::string{}
                           : std::format(
                                 "  —  activating it also moves {}",
                                 alsoMoves))),
            .remedy  = std::format("xlings use {}@{}", release.rootTarget,
                                   release.rootVersion),
            .conflict = activation_conflict_(st, release.rootTarget,
                                             release.rootVersion),
            .groupKey = key,
        });
    }

    // Check 2.6: shim ownership anchoring (0.4.48). Warning-only: the usual
    // cause is a hand-copied shim file or a damaged home layout, and the right
    // fix depends on which it is. Scoped to bin dirs physically inside the
    // home -- a project subos binDir lives in the project tree, where shims
    // intentionally anchor to the global home.
    // See .agents/docs/2026-06-04-shim-owner-anchoring-design.md.
    std::error_code relEc;
    auto binRel = fs::relative(p.binDir, p.homeDir, relEc);
    const bool binDirInsideHome = !relEc && !binRel.empty()
        && binRel.string().rfind("..", 0) != 0;
    if (binDirInsideHome && fs::exists(p.binDir)) {
        std::error_code hec;
        auto homeCanon = fs::weakly_canonical(p.homeDir, hec);
        for (auto& entry : luban::platform::dir_entries(p.binDir)) {
            std::error_code ec;
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            auto fname = entry.path().filename().string();
            const auto base = program_name_of(fname);
            if (xvm::is_xlings_binary(base)) continue;
            if (!xvm::has_program_kind(st.db, base)) continue;

            auto owner = xvm::resolve_owner_home(entry.path());
            std::error_code oec;
            if (owner && fs::weakly_canonical(*owner, oec) == homeCanon) {
                continue;
            }
            add({
                .kind   = FindingKind::ShimAnchor,
                .level  = FindingLevel::Warning,
                .target = base,
                .detail = std::format(
                    "{} anchors to {} (expected this home); it will dispatch "
                    "against that home's versions DB",
                    Config::display_path(entry.path()),
                    owner ? Config::display_path(*owner)
                          : std::string("no home (orphan)")),
            });
        }
    }

    // Check 3: payload existence + executability for every (name, version) in
    // the versions DB. Reuses the same `resolve_executable` helper that
    // shim_dispatch uses at runtime, so doctor's verdict matches what the user
    // will actually experience when they invoke the shim.
    //
    // Scope: ALL versions (active + inactive) — heads-up before users
    // `xlings use` an inactive version that's already broken.
    const auto reportBrokenPayload =
        [&](const std::string& name, const std::string& version,
            const fs::path& expanded, std::string detail) {
        // Whose entry is this? The finding is home-wide -- the loop walks the
        // shared DB -- but the repair is not: `xlings install` re-runs
        // config(), and config() registers into whichever subos is current.
        //
        // Unclaimed entries are still repaired here. On a home written before
        // installed[] existed, every inactive version is unclaimed, and that
        // cohort is exactly who the repair ladder was built for.
        const auto owner = xvm::subos_ownership(
            st.ws, st.wsInstalled, st.otherSubos, name, version);
        if (!owner.ownedHere && !owner.otherSubos.empty()) {
            add({
                .kind    = FindingKind::ForeignPayload,
                .level   = FindingLevel::Warning,
                .target  = name,
                .version = version,
                .detail  = std::move(detail),
                .remedy  = std::format(
                    "xlings subos use {} && xlings self doctor --fix",
                    owner.otherSubos.front()),
                .groupKey = std::format("{}|{}", expanded.string(), version),
                .subos   = owner.otherSubos,
            });
            return;
        }
        const auto wit = st.ws.find(name);
        const bool activeHere = wit != st.ws.end() && wit->second == version;
        // Computed unconditionally now, not only under `--deep`/`--fix`. A
        // plain `self doctor` used to print "no package in any index
        // provides this entry" for releases the index plainly does provide
        // -- measured on a real home: 100 entries (fd@10.4.2, go@1.26.2, …)
        // -- because this call was gated on the same flag that gates the
        // expensive payload walk. The catalog lookup itself is cheap; only
        // the walk was ever the cost. `probe` already answers `false`
        // uniformly when cmd_doctor built no catalog at all, which is why
        // this needs no gate of its own -- see Scan::probeAvailable for how
        // the render layer tells that case apart from a real "no".
        std::string remedy;
        if (auto coord = owning_coordinate_(st.db, name, version, probe)) {
            remedy = coord->install_command();
        }
        add({
            .kind      = FindingKind::BrokenPayload,
            .level     = FindingLevel::Error,
            .target    = name,
            .version   = version,
            .detail    = std::move(detail),
            .remedy    = std::move(remedy),
            .groupKey  = std::format("{}|{}", expanded.string(), version),
            .active    = activeHere,
            // `owner.ownedHere` is `subos_claims`'s OR of "active here" and
            // "in installed[] here" -- its first branch IS `activeHere`
            // verbatim, so `!owner.ownedHere` already implies `!activeHere`.
            // No separate term needed.
            //
            // `st.unreadableSubos` non-empty means the ownership walk above
            // could not see every subos that might reference this (target,
            // version) -- the same controller ruling installer.cpp's
            // `is_version_referenced_anywhere_` already applies to `remove`
            // and the installer refresh: a subos this scan could not open is
            // "might still reference it", never "does not". Calling this
            // finding `unclaimed` here would route it to D2's prune, which
            // drops the registration outright -- over-pruning something a
            // corrupted sibling subos still uses is the one mistake this
            // repair cannot walk back, unlike re-detecting and trying again.
            .unclaimed = !owner.ownedHere && owner.otherSubos.empty()
                       && st.unreadableSubos.empty(),
        });
    };

    for (const auto& [name, vinfo] : st.db) {
        for (const auto& [version, vdata] : vinfo.versions) {
            // Per version, not per target: one target can hold versions of
            // different kinds, and skipping the whole target on the
            // target-level fallback discards the ones that are programs.
            if (xvm::effective_kind(vinfo, vdata) != "program") continue;
            if (vdata.path.empty()) continue;  // type-only stub

            auto expanded = xvm::expand_path(vdata.path, st.homeStr);
            std::error_code ec;

            // L4: payload directory must exist.
            if (!fs::is_directory(expanded, ec)) {
                // ...unless the home was moved and it exists under the
                // current root. Then the payload is not broken, the RECORD
                // is, and saying "broken payload" here is what set the whole
                // destructive chain going: the ladder reinstalls what is
                // already on disk, and whatever the ladder cannot reinstall
                // gets pruned. One HomeRelocated finding covers all of them.
                if (!recoverable_here_(st, expanded).empty()) continue;
                reportBrokenPayload(name, version, expanded, std::format(
                    "{} path {} missing",
                    xvm::display_coordinate(name, version),
                    Config::display_path(expanded)));
                continue;
            }

            // An install-time subos path recorded in the alias or an env
            // value. Detected before the alias/no-alias split because envs
            // carry it too, and a package with no alias at all still can.
            if (const auto activeSubos =
                    Config::xvm_artifact_subos_dir().string();
                !activeSubos.empty()) {
                std::vector<std::string> baked;
                // A subos path stored in a database every subos shares.
                //
                // Alias and envs are asked the SAME question -- "does this
                // pin one subos?" -- because they have the same fix and the
                // same cause. The defect is a property of the VALUE, not of
                // any argument syntax, which is why an earlier shape that
                // looked for a `--sysroot` flag could do nothing for envs.
                //
                // Detection calls the function the repair calls, so the two
                // cannot drift, and after the repair there is nothing left to
                // rewrite: the finding goes away permanently instead of
                // moving to whichever subos runs doctor next.
                const auto note_if_baked = [&](std::string_view what,
                                               const std::string& value) {
                    if (xvm::pin_subos_paths(value, st.homeStr) != value) {
                        baked.push_back(std::format("{} '{}'", what, value));
                    }
                };
                if (!vdata.alias.empty()) {
                    note_if_baked("alias", vdata.alias[0]);
                }
                for (const auto& [key, value] : vdata.envs) {
                    note_if_baked(std::format("env {}", key), value);
                }
                if (!baked.empty()) {
                    std::string list;
                    for (const auto& b : baked) {
                        if (!list.empty()) list += ", ";
                        list += b;
                    }
                    add({
                        .kind    = FindingKind::SubosPathBaked,
                        .level   = FindingLevel::Warning,
                        .target  = name,
                        .version = version,
                        .detail  = std::format(
                            "{} records an install-time subos path: {} — "
                            "execution already follows the active subos; "
                            "`--fix` rewrites the record",
                            xvm::display_coordinate(name, version), list),
                    });
                }
            }

            const bool aliasMode =
                !vdata.alias.empty() && !vdata.alias[0].empty();
            if (!aliasMode) {
                // L5: the executable shim_dispatch would exec must resolve.
                if (!xvm::resolve_executable(name, vdata.path, st.homeStr)
                         .empty()) {
                    continue;
                }
                // A name that exists only to anchor a release is not a broken
                // payload. Library-only packages have no program of their own,
                // and with `type` unset that entry defaults to "program" and
                // then fails this check forever.
                if (xvm::is_binding_root(st.db, name, version)
                    || !payload_has_any_executable_(expanded)) {
                    add({
                        .kind    = FindingKind::ReleaseAnchor,
                        .level   = FindingLevel::Notice,
                        .target  = name,
                        .version = version,
                        .detail  = std::format(
                            "{} registers no program of its own; it names the "
                            "release its libraries belong to",
                            xvm::display_coordinate(name, version)),
                    });
                    continue;
                }
                // The recipe idiom `xvm.add(package.name)`: the package's own
                // name, registered at its payload's root, while its programs
                // (android-emulator -> `emulator`, qemu-riscv ->
                // `qemu-system-riscv64`) are registered under their own names.
                // Not a broken payload -- reinstalling changes nothing, which is
                // how `--fix` once reported the same finding on every pass.
                if (umbrella_registration_(name, expanded)) {
                    add({
                        .kind    = FindingKind::ReleaseAnchor,
                        .level   = FindingLevel::Notice,
                        .target  = name,
                        .version = version,
                        .detail  = std::format(
                            "{} is the package's own registration; its programs are "
                            "registered under their own names",
                            xvm::display_coordinate(name, version)),
                    });
                    continue;
                }
                reportBrokenPayload(name, version, expanded, std::format(
                    "{} executable '{}' not found in {}",
                    xvm::display_coordinate(name, version), name,
                    Config::display_path(expanded)));
                continue;
            }

            // Alias mode: ask the question the runtime answers.
            //
            // This used to call resolve_executable, which searches the
            // package's own payload and nothing else, and report every miss as
            // one warning. But the alias branch of shim_dispatch prepends the
            // payload, the payload's bin, AND the subos bin dir to PATH before
            // handing the command to a shell, so two whole tiers of the real
            // search were invisible here. A package whose only job is to give
            // thirty short names to a sibling package's `mcpp` resolves on
            // every invocation and was reported broken on every doctor run --
            // thirty-four such warnings on one measured home, all of them
            // false, and one warning level for "runs fine via a sibling",
            // "runs fine via the host" and "nothing to exec at all".
            //
            // resolve_alias_program lives next to the dispatcher so the two
            // cannot drift, the same reason the baked-path check calls the
            // function its repair calls.
            //
            // TODO(self-doctor): only alias[0] is inspected — matches the
            // runtime today; if multi-element fallback chains ever land they
            // should be covered too.
            const auto aliasProg = alias_program_(vdata.alias[0], st.homeStr);
            const auto resolution = xvm::resolve_alias_program(
                aliasProg, vdata.path, st.homeStr, p.binDir, hostPath);
            // Its own payload, a sibling shim in this subos, or a full path
            // that is there. Nothing to report.
            //
            // The absolute case used to be skipped BEFORE anything was
            // checked, so an absolute alias pointing at a path that no longer
            // existed was the one alias shape doctor could never report. It
            // is checked now, and only its absence is a finding.
            if (resolution.origin == xvm::AliasOrigin::Absolute
                || resolution.origin == xvm::AliasOrigin::Payload
                || resolution.origin == xvm::AliasOrigin::SubosBin) {
                continue;
            }
            if (resolution.origin == xvm::AliasOrigin::SystemPath) {
                // Works, and is allowed to: a recipe may deliberately wrap a
                // host tool. Worth saying once because it is the difference
                // between a home that is portable and one that is not, but it
                // is not a defect and must not touch the exit code.
                add({
                    .kind    = FindingKind::AliasUnresolved,
                    .level   = FindingLevel::Notice,
                    .target  = name,
                    .version = version,
                    .detail  = std::format(
                        "{} alias '{}' is satisfied by a host command ({}), "
                        "not by anything xlings installed",
                        xvm::display_coordinate(name, version), aliasProg,
                        resolution.path.string()),
                });
                continue;
            }

            // Nothing to exec, anywhere the runtime would look.
            //
            // Now an error, because it now means what it says. If the alias
            // names a target xlings knows about, the honest finding is that
            // the target has no active version -- Check 2.7 already reported
            // it against the release, with a remedy that fixes both -- and
            // repeating it here as an alias defect would send the user after
            // the wrong thing.
            if (const auto* aliasVi = xvm::get_vinfo(st.db, aliasProg);
                aliasVi && xvm::has_program_kind(st.db, aliasProg)) {
                continue;
            }
            add({
                .kind    = FindingKind::AliasUnresolved,
                .level   = FindingLevel::Error,
                .target  = name,
                .version = version,
                .detail  = std::format(
                    "{} alias '{}' resolves to nothing — not in {}, not a "
                    "sibling command in {}, not on PATH",
                    xvm::display_coordinate(name, version), aliasProg,
                    Config::display_path(expanded),
                    Config::display_path(p.binDir)),
            });
        }
    }

    // Check 4: the binding state itself.
    //
    // Everything above looks at shims and payloads. None of it can see a
    // release whose members disagree about which release they are, or an
    // active toolchain whose members drifted apart -- and those are exactly the
    // states that make `xlings use` refuse.
    auto bindingFindings = xvm::inspect_binding_state(st.db, st.ws);
    std::erase_if(bindingFindings, [&](const xvm::BindingFinding& f) {
        if (f.code != "xvm-active-version-missing" || !Config::version_origin(f.target).fromDeclaration) return false;
        // A package may register only programs of other names (`powershell`: `pwsh`), and the version database
        // then has nothing under the declared one. Its configured record says whether it is installed.
        if (declared_package_installed_(f.target, f.version)) return true;
        add({
            .kind    = FindingKind::DeclarationNotInstalled,
            .level   = FindingLevel::Error,
            .target  = f.target,
            .version = f.version,
            .detail  = std::format("{} {} is declared and not installed", f.target, xvm::strip_namespace(f.version)),
            .remedy  = "xlings install",
        });
        return true;
    });

    // Links this run will re-point rather than report. Counted so the one
    // finding that explains them can say how many there are -- suppressing
    // them silently would be the same defect one level up.
    std::size_t relocatedLinks = 0;

    // Sysroot ownership. Reported only for destinations a package declares,
    // not for the whole tree: the subos carries the host image, so listing
    // every unmanaged entry would bury the two or three that matter.
    {
        // A destination the active selection declares and that is NOT there.
        //
        // The mirror image of SysrootDangling, and the half nothing asked
        // until 2026.9.5.1: this loop used to `continue` on a missing
        // destination, so every link `--fix` deleted became invisible to
        // every later run. 1173 of them on a measured home, and the only way
        // back was to reinstall each package by hand. Quiet where nothing is
        // wrong -- 405 declared destinations on that home, 0 missing.
        const auto reportMissing = [&](const std::string& target,
                                       const std::string& version,
                                       const fs::path& destination,
                                       const std::string& source) {
            std::error_code sec;
            if (source.empty() || !fs::exists(source, sec)) return;
            add({
                .kind    = FindingKind::SysrootMissing,
                .level   = FindingLevel::Warning,
                .target  = target,
                .version = version,
                .detail  = std::format(
                    "{} declares {}, which is not there — its source {} is",
                    xvm::display_coordinate(target, version),
                    Config::display_path(destination),
                    Config::display_path(source)),
                .remedy  = "xlings self doctor --fix",
                .groupKey = std::format("missing|{}", target),
                .shimPath = destination,
            });
        };

        std::vector<xvm::SysrootEntry> entries;
        for (const auto& [target, version] : st.ws) {
            auto infoIt = st.db.find(target);
            if (infoIt == st.db.end()) continue;
            auto dataIt = infoIt->second.versions.find(version);
            if (dataIt == infoIt->second.versions.end()) continue;

            // Libraries live in the farm, not under a declared fileDst, and
            // are the half the measured deletion actually took.
            if (const auto lib = xvm::library_placement(st.db, target, version,
                                                        st.homeStr);
                !lib.empty()) {
                const auto libDst = p.subosDir / "lib" / lib.name;
                std::error_code lec;
                if (!fs::exists(libDst, lec) && !fs::is_symlink(libDst, lec)) {
                    reportMissing(target, version, libDst, lib.source);
                }
            }

            const auto& dst = dataIt->second.fileDst;
            if (dst.empty()) continue;
            const auto abs = p.subosDir / dst;
            std::error_code ec;
            if (!fs::exists(abs, ec) && !fs::is_symlink(abs, ec)) {
                const auto file = xvm::file_placement(st.db, target, version,
                                                      st.homeStr);
                reportMissing(target, version, abs, file.source);
                continue;
            }
            xvm::SysrootEntry entry{.path = dst};
            if (fs::is_symlink(abs, ec)) {
                entry.linkTarget = xvm::materialize::placed_target(abs).string();
            } else if (const auto file = xvm::file_placement(st.db, target, version, st.homeStr);
                       xvm::materialize::placed_from(p.subosDir, abs, file.source)) {
                // Not a symbolic link, and still what xlings placed: a hard
                // link (Windows) or a recorded copy (another volume, #755).
                // It stands for its source, as a link's target does.
                entry.linkTarget = xvm::materialize::placed_target(abs, file.source).string();
            }
            entries.push_back(std::move(entry));
        }
        // Dangling links, scanned rather than derived from the workspace.
        //
        // The loop above only visits destinations the ACTIVE selection
        // declares, and the links that matter here are precisely the ones
        // nothing declares any more: the package was removed, or was
        // installed by a run whose payload store is gone. Scanning is cheap
        // (the header farm is one link per top-level entry) and it is the
        // only way to see them at all.
        //
        // Every subos, not just the active one. The damage that produces
        // these links is not something the user does from inside the subos it
        // lands in -- the measured case was an isolated run that materialized
        // headers into the real home's `dev-hello` while the user was working
        // in `default` -- so "only look where you happen to be standing"
        // guarantees the report misses it. Repair still only touches the
        // active subos (the multi-subos boundary: another subos may be live
        // in another shell); the others get named, with the command that
        // fixes them.
        struct SysrootScanRoot {
            std::string name;      // empty => the active selection
            fs::path    root;
        };
        std::vector<SysrootScanRoot> sysrootRoots{{{}, p.subosDir}};
        {
            std::error_code sec;
            const auto activeRoot = fs::weakly_canonical(p.subosDir, sec);
            for (const auto& name : Config::list_subos_names()) {
                auto root = luban::subos::HomeView{p.homeDir}.instance(name);
                std::error_code rec;
                if (fs::weakly_canonical(root, rec) == activeRoot) continue;
                sysrootRoots.push_back({name, std::move(root)});
            }
        }

        // One version registered twice, under two spellings of its key.
        //
        // A record's key spelling is decided when it is written and never
        // re-derived (xvm::registered_namespace_for). Homes from before that
        // rule can hold both spellings of one version, each naming the same
        // payload: an owner-less record from before providers were recorded,
        // and the owned one a later install wrote beside it. Readers collapse
        // the pair now, but `use` used to land on the owner-less half and
        // quietly leave the release's binding group behind. Measured on a
        // real home: 240 pairs, every one of them exactly that shape.
        //
        // Same predicate the repair uses (xvm::plan_twin_merges), so what is
        // reported is what `--fix` merges -- no more, no fewer. Grouped by
        // the owning release: one elfutils install registers thirteen
        // targets, and thirteen identical lines bury everything else.
        for (const auto& merge : xvm::plan_twin_merges(st.db)) {
            std::string release = merge.target;
            if (const auto* winner =
                    xvm::get_vdata(st.db, merge.target, merge.winner);
                winner && winner->bindingGroup) {
                release = winner->bindingGroup->provider + "@"
                    + winner->bindingGroup->providerVersion;
            }
            add({
                .kind     = FindingKind::DuplicateVersionKey,
                .level    = FindingLevel::Error,
                .target   = merge.target,
                .version  = merge.loser,
                .detail   = std::format(
                    "{} is also registered as {}; both name the same payload",
                    xvm::display_coordinate(merge.target, merge.loser),
                    xvm::display_coordinate(merge.target, merge.winner)),
                .remedy   = "xlings self doctor --fix",
                .groupKey = std::move(release),
            });
        }

        // Payloads whose files and whose records disagree.
        //
        // Walks the STORE, not the version database -- which is the whole
        // point. Every other check here starts from a DB entry and asks
        // whether the files behind it are sound; this one starts from files
        // that no DB entry mentions. A package that registered nothing is
        // invisible to a DB walk by construction, and invisible is exactly how
        // it presented: `xlings info` said `installed`, `xlings list` agreed,
        // and no subos held one of its libraries.
        //
        // Runs WITHOUT `--deep`. It reads one small file per version directory
        // and opens no payload, so it costs a few hundred stats on a large
        // home -- the deep audit's price is readelf per binary, and this is
        // nothing like it. Putting it behind `--deep` would hide the finding
        // from the default command, which is the command people run.
        {
            const auto ledgerIndex = xim::home_ledger(st.db);
            // The packages each SubOS says it configured: the name of the SubOS, nothing for the one in use.
            std::map<std::string, std::string> had;
            for (const auto& identity : Config::configured_identities()) had.emplace(identity, "");
            for (const auto& other : st.otherSnapshots)
                for (const auto& [identity, _] : other.workspace.configured) had.emplace(identity, other.name);
            std::error_code sec;
            for (const auto& storeRoot : {Config::global_data_dir() / "xpkgs",
                                          Config::project_data_dir() / "xpkgs"}) {
                if (!fs::is_directory(storeRoot, sec)) continue;
                for (const auto& pkgDir : luban::platform::dir_entries(storeRoot)) {
                    if (!pkgDir.is_directory()) continue;
                    const auto storeName = pkgDir.path().filename().string();
                    const auto sep = storeName.find("-x-");
                    const auto ns = sep == std::string::npos
                        ? std::string{} : storeName.substr(0, sep);
                    const auto name = sep == std::string::npos
                        ? storeName : storeName.substr(sep + 3);
                    for (const auto& verDir :
                            luban::platform::dir_entries(pkgDir.path())) {
                        if (!verDir.is_directory()) continue;
                        const auto version =
                            verDir.path().filename().string();
                        const auto coordinate = ns.empty()
                            ? std::format("{}@{}", name, version)
                            : std::format("{}:{}@{}", ns, name, version);
                        const auto remedy =
                            std::format("xlings install {}", coordinate);

                        if (xim::stamped_incomplete(verDir.path())) {
                            add({
                                .kind    = FindingKind::IncompletePayload,
                                .level   = FindingLevel::Error,
                                .target  = name,
                                .version = version,
                                .detail  = std::format(
                                    "{} did not finish installing; its payload "
                                    "is on disk and nothing registered it",
                                    coordinate),
                                .remedy  = remedy,
                            });
                            continue;
                        }
                        if (const auto culprit =
                                xim::swept_payload_marker(verDir.path());
                                !culprit.empty()) {
                            add({
                                .kind    = FindingKind::SweptPayload,
                                .level   = FindingLevel::Error,
                                .target  = name,
                                .version = version,
                                .detail  = std::format(
                                    "{} carries '{}' at its top level -- a "
                                    "hookless install used to sweep the "
                                    "whole download directory into the "
                                    "package instead of staging its own "
                                    "archive privately (mcpp-community/mcpp#636)",
                                    coordinate, culprit),
                                .remedy  = remedy,
                                .payloadDir = verDir.path(),
                            });
                            continue;
                        }
                        // A SubOS has it and nothing it registered is recorded: a client from 2026.12.29.2 to
                        // 2027.1.1.1 wrote another package's program over its record. `install` asks the same.
                        if (const auto in = had.find(coordinate); in != had.end()) {
                            const auto state = xim::installation_state(ledgerIndex, ns, name, version, verDir.path());
                            if (state.is_incomplete()) {
                                add({
                                    .kind    = FindingKind::IncompletePayload,
                                    .level   = FindingLevel::Error,
                                    .target  = name,
                                    .version = version,
                                    .detail  = std::format("{}{}: {}", in->second.empty() ? std::string{}
                                                               : std::format("[{}] ", in->second), coordinate, state.reason),
                                    .remedy  = in->second.empty() ? remedy
                                        : std::format("xlings install --subos {} {}", in->second, coordinate),
                                    .subos   = in->second.empty() ? std::vector<std::string>{}
                                                                  : std::vector<std::string>{in->second},
                                });
                                continue;
                            }
                        }
                        if (xim::unverifiable_stamped_payload(
                                ledgerIndex, ns, name, version,
                                verDir.path())) {
                            add({
                                .kind    = FindingKind::UnverifiedPayload,
                                .level   = FindingLevel::Notice,
                                .target  = name,
                                .version = version,
                                .detail  = std::format(
                                    "{} is installed but the version database "
                                    "references none of it -- it may register "
                                    "nothing by design, or its install may "
                                    "have registered nothing",
                                    coordinate),
                                .remedy  = remedy,
                            });
                        }
                    }
                }
            }
        }

        struct PayloadAuditRoot {
            fs::path path;
            std::string target;
            std::string storeName;
            std::string version;
        };
        std::vector<PayloadAuditRoot> payloadAuditRoots;
        if (audit.deep) {
            if (audit.scope) {
                const auto& match = *audit.scope;
                const auto storeName = xim::package_store_name(
                    match.namespaceName, match.name);
                const auto path = audit_payload_dir_(match);
                std::error_code sec;
                if (fs::is_directory(path, sec)) {
                    payloadAuditRoots.push_back({
                        .path = path,
                        .target = match.canonicalName,
                        .storeName = storeName,
                        .version = match.version,
                    });
                }
            } else {
                std::error_code sec;
                const auto store = Config::paths().dataDir / "xpkgs";
                if (fs::is_directory(store, sec)) {
                    for (const auto& pkgDir : luban::platform::dir_entries(store)) {
                        if (!pkgDir.is_directory()) continue;
                        const auto storeName = pkgDir.path().filename().string();
                        for (const auto& verDir :
                                luban::platform::dir_entries(pkgDir.path())) {
                            if (!verDir.is_directory()) continue;
                            payloadAuditRoots.push_back({
                                .path = verDir.path(),
                                .target = storeName,
                                .storeName = storeName,
                                .version = verDir.path().filename().string(),
                            });
                        }
                    }
                }
            }
        }

        // Loader and libc from one payload, over what is already on disk.
        //
        // The install path refuses to create a split, so anything found here
        // predates that check or was written by hand. Scanned per payload
        // rather than per subos because the fault lives in the payload: one
        // bad binary is bad in every subos that uses it.
        //
        // Same implementation the installer asserts with -- deliberately.
        // Report and repair have drifted three times in this repo, and it
        // always looks the same from outside: doctor keeps reporting what
        // `--fix` claims to have fixed.
        // Progress, because this loop is the reason `--fix` looks dead.
        //
        // Measured on a 124-payload / 71 GB home: 145 seconds between the line
        // announcing the audit and the first result, with nothing in between.
        // A user cannot tell scanning from hung from dead, and this repo's
        // usual failure is the reverse -- failure that looks like success --
        // so the reflex to distrust silence is not there.
        //
        // RATE-LIMITED BY TIME, NOT BY COUNT, and silent for the first
        // seconds. A home small enough to finish quickly prints nothing extra;
        // only a run long enough to be mistaken for a hang starts reporting.
        // Tying it to the payload count instead would put a line per payload on
        // a home that finished in two seconds, and none on the one that needed
        // them.
        //
        // GRANULARITY LIMIT, measured and not hidden: the tick fires between
        // payloads, so a single large payload still produces one silent
        // stretch as long as its own scan. On the home this was written
        // against that was 26 seconds for one payload, down from 145 for the
        // whole run. Going finer means a progress callback inside
        // `elfcheck::scan_payload`, which is a shared module and a wider
        // change; the name of the payload being scanned is emitted BEFORE the
        // wait, so the remaining silence is at least attributed.
        //
        // Both event kinds: the plain CLI renders LogEvent and ignores
        // ProgressEvent, while the TUI and the agent protocol consume
        // ProgressEvent. Emitting only one leaves the other silent.
        {
        using audit_clock_ = std::chrono::steady_clock;
        const auto auditStarted = audit_clock_::now();
        auto auditLastSpoke = auditStarted;
        std::size_t auditDone = 0;
        const auto auditTotal = payloadAuditRoots.size();
        auto auditTick = [&](const auto& root) {
            if (!audit.onProgress) return;
            const auto now = audit_clock_::now();
            using namespace std::chrono;
            if (duration_cast<seconds>(now - auditStarted).count() < 1) return;
            if (duration_cast<seconds>(now - auditLastSpoke).count() < 2) return;
            auditLastSpoke = now;
            audit.onProgress(auditDone, auditTotal, root.target, root.version);
        };
        const auto cacheHitsBefore =
            audit.payloadCache ? audit.payloadCache->hits() : 0;

        // Which runtime payload the executables registered in THIS subos start
        // on (PT_INTERP), per payload. The scan already reads the field for
        // every ELF; this keeps it. See InterpRuntimeDrift.
        struct InterpUse {
            std::size_t executables { 0 };
            std::set<std::string> packages;
        };
        std::map<std::string, InterpUse> interpUse;
        std::vector<std::string> registeredHere;
        for (const auto& [target, versions] : Config::workspace_installed()) {
            for (const auto& v : versions) {
                const auto* data = xvm::get_vdata(st.db, target, v);
                if (!data || data->path.empty()) continue;
                registeredHere.push_back(
                    fs::path(xvm::expand_path(
                        data->path, Config::paths().homeDir.string()))
                        .lexically_normal().string());
            }
        }
        const auto registeredInThisSubos = [&](const fs::path& payloadRoot) {
            const auto root = payloadRoot.lexically_normal().string();
            const auto prefix = root + "/";
            return std::ranges::any_of(registeredHere,
                [&](const std::string& p) {
                    return p == root || p.starts_with(prefix);
                });
        };

        for (const auto& root : payloadAuditRoots) {
            auditTick(root);
            ++auditDone;
            const auto report = audit.payloadCache
                ? audit.payloadCache->report(root.path)
                : elfcheck::scan_payload_report(root.path);
            const auto& scanned = report.findings;
            if (registeredInThisSubos(root.path)) {
                const auto coord =
                    xvm::coordinate_from_payload_path(root.path.string());
                const auto name = coord
                    ? coord->canonical()
                    : std::format("{}@{}", root.storeName, root.version);
                for (const auto& [payload, count] : report.interpPayloads) {
                    auto& use = interpUse[payload];
                    use.executables += count;
                    use.packages.insert(name);
                }
            }
            // The remedy, spelled so it can actually be run.
            //
            // It could not be, in two independent ways. `root.target` is the
            // STORE DIRECTORY name for a whole-store scan (`xim-x-bun`), and
            // `xlings install xim-x-bun@1.3.11` fails with "not found in the
            // synced index" -- no package is called that. And `--force` is not
            // an option `install` has at all (`remove` has one, meaning
            // something else); the parser rejects it with "unknown option".
            //
            // Both answers were already in the repo. `coordinate_from_payload_path`
            // exists precisely to turn a store path back into the coordinate
            // that installs it, and `install` on an already-installed package
            // prints "already installed" and does nothing -- so a reinstall is
            // remove-then-install, not a flag.
            //
            // When the path does not parse as a store coordinate the remedy
            // stays EMPTY. See Finding::remedy: a command that cannot succeed
            // is worse than none, because users run them.
            std::string remedy;
            if (auto coord = xvm::coordinate_from_payload_path(
                    root.path.string())) {
                remedy = std::format("xlings remove {} -y && xlings install {} -y",
                                     coord->canonical(), coord->canonical());
            }
            for (const auto& f : scanned) {
                add({
                    .kind   = FindingKind::LoaderLibcSplit,
                    .level  = FindingLevel::Error,
                    .target = root.target,
                    .version = root.version,
                    .detail = elfcheck::describe(f),
                    .remedy = remedy,
                });
            }
        }
        // What this subos's executables START on, against what it declares.
        //
        // The same-source rule used to report these as splits, 152 of them on
        // a measured home, none real. The real fact underneath was this one,
        // and nothing said it: the subos declared 2.44, and 151 executables in
        // 18 packages carried PT_INTERP into 2.39 and ran on it. Only the
        // declared runtime's own package is compared -- a musl-interpreted
        // tool in a glibc subos is a different runtime, not a drifted one.
        if (audit.deep && !interpUse.empty()) {
            namespace mf = luban::subos::manifest;
            const auto scope = Config::subos_scope();
            if (const auto doc = mf::read_document(scope.root)) {
                const auto info = mf::parse(*doc);
                if (mf::is_binding(info.runtime)) {
                    const std::string runtimeName(
                        mf::binding_name(info.runtime));
                    const std::string declared(
                        mf::binding_version(info.runtime));
                    for (const auto& [payload, use] : interpUse) {
                        const auto coord =
                            xvm::coordinate_from_payload_path(payload);
                        if (!coord || coord->package != runtimeName) continue;
                        if (coord->version == declared) continue;
                        constexpr std::size_t kNamed = 8;
                        std::string list;
                        std::size_t named = 0;
                        for (const auto& pkg : use.packages) {
                            if (named++ == kNamed) break;
                            if (!list.empty()) list += ", ";
                            list += pkg;
                        }
                        if (use.packages.size() > kNamed) {
                            list += std::format(", +{} more",
                                                use.packages.size() - kNamed);
                        }
                        add({
                            .kind    = FindingKind::InterpRuntimeDrift,
                            .level   = FindingLevel::Notice,
                            .target  = scope.name,
                            .version = info.runtime,
                            .detail  = std::format(
                                "subos '{}' declares {}, but {} executable(s) "
                                "in {} package(s) start on {}@{}: their "
                                "PT_INTERP points there and their own RUNPATH "
                                "lists it ahead of this subos, so they run -- "
                                "on a runtime this subos does not hold. If "
                                "{}@{} leaves the store they will fail to "
                                "start, with an error that names the binary",
                                scope.name, info.runtime, use.executables,
                                use.packages.size(), coord->package,
                                coord->version, coord->package,
                                coord->version),
                            .remedyNote = "packages: " + list,
                        });
                    }
                }
            }
        }

        // Gated on `deep`, not merely on having found roots.
        //
        // A quick run has an empty root list, so without this it reported
        // "0 payload(s) examined" -- announcing an audit it was never asked to
        // perform, on every plain `xlings self doctor`. Caught by
        // tui_output_contract, which noticed the line at all before it noticed
        // it was too wide.
        if (audit.deep && audit.onAuditDone) {
            const auto hitsNow =
                audit.payloadCache ? audit.payloadCache->hits() : 0;
            audit.onAuditDone(auditDone, hitsNow - cacheHitsBefore);
        }
        }

        // Name resolution under our own glibc.
        //
        // Run for real rather than inferred, and this is the one place where
        // that distinction is cheap: the glibc payload ships `bin/getent`, so
        // executing it under its own loader exercises the exact dlopen path a
        // switched payload will take. Reading the module list off disk would
        // only tell us which files exist.
        //
        // Doing it in-process was the obvious shortcut and it is wrong: this
        // binary has its own libc (a static musl build has no NSS at all), so
        // an in-process getpwuid answers a question about xlings rather than
        // about the payload every other package is about to depend on.
        //
        // Notice, not Error, when it works: this is the cell that is supposed
        // to be boring. When it fails it is an Error, because a home whose
        // packages resolve no users is broken in a way nothing else reports.
        if (luban::platform::on_linux()) {
            for (const auto& root : payloadAuditRoots) {
                const auto& storeName = root.storeName;
                // `<ns>-x-glibc`, any namespace.
                if (!storeName.ends_with("-x-glibc")) continue;
                std::error_code sec;
                const auto lib64  = root.path / "lib64";
                const auto loader = lib64 / "ld-linux-x86-64.so.2";
                const auto getent = root.path / "bin" / "getent";
                if (!fs::is_regular_file(loader, sec)) continue;
                if (!fs::is_regular_file(getent, sec)) continue;

                const auto& version = root.version;
                const auto cmd = std::format(
                    "\"{}\" --library-path \"{}\" \"{}\" passwd {} 2>/dev/null",
                    loader.string(), lib64.string(), getent.string(),
                    luban::subos::door::user_ids().euid);
                auto [rc, out] = luban::platform::run_command_capture(cmd);

                if (rc == 0 && !out.empty()) {
                    add({
                        .kind    = FindingKind::NssResolution,
                        .level   = FindingLevel::Notice,
                        .target  = storeName,
                        .version = version,
                        .detail  = std::format(
                            "glibc {}: resolves the current user "
                            "(getent passwd {} under our loader)",
                            version, luban::subos::door::user_ids().euid),
                    });
                    continue;
                }

                // Which backends this host asks for that we do not ship. Part of
                // the finding, not a separate check: it is the only actionable
                // thing about the failure.
                std::string missing;
                {
                    std::ifstream nss("/etc/nsswitch.conf");
                    std::set<std::string> seen;
                    for (std::string line; std::getline(nss, line);) {
                        if (auto h = line.find('#'); h != std::string::npos)
                            line.resize(h);
                        auto colon = line.find(':');
                        if (colon == std::string::npos) continue;
                        auto rest = line.substr(colon + 1);
                        // `[NOTFOUND=return]` is control flow, not a module.
                        while (true) {
                            auto ob = rest.find('[');
                            if (ob == std::string::npos) break;
                            auto cb = rest.find(']', ob);
                            if (cb == std::string::npos) {
                                rest.resize(ob);
                                break;
                            }
                            rest.erase(ob, cb - ob + 1);
                        }
                        std::istringstream toks(rest);
                        for (std::string mod; toks >> mod;) {
                            if (!seen.insert(mod).second) continue;
                            if (!fs::is_regular_file(
                                    lib64 / ("libnss_" + mod + ".so.2"), sec)) {
                                if (!missing.empty()) missing += ", ";
                                missing += mod;
                            }
                        }
                    }
                }

                add({
                    .kind    = FindingKind::NssResolution,
                    .level   = FindingLevel::Error,
                    .target  = storeName,
                    .version = version,
                    .detail  = std::format(
                        "glibc {}: does NOT resolve the current user under our "
                        "loader{}. Any package switched to this interpreter will "
                        "see no user, silently.",
                        version,
                        missing.empty()
                            ? std::string{}
                            : std::format(
                                " -- /etc/nsswitch.conf names backend(s) this "
                                "payload does not ship: {}", missing)),
                });
            }
        }

        // Configurations derived from host facts that changed (xpkg
        // `host_facts`, xlings#727): the scope's record names each host file
        // its config() read and the digest it had; one that reads differently
        // now is a configuration made for a host that is no longer there.
        // Every SubOS's records are read, the way a use site there would.
        {
            std::error_code aec;
            const auto activeRoot = fs::weakly_canonical(p.subosDir, aec);
            const auto report = [&](const std::string& scopeName) {
                for (auto& [identity, why] : xim::drifted_host_facts(scopeName)) {
                    add({
                        .kind    = FindingKind::HostFactsChanged,
                        .level   = FindingLevel::Error,
                        .target  = identity,
                        .detail  = std::format("{}{}: {}", scopeName.empty() ? std::string{}
                                                   : std::format("[{}] ", scopeName), identity, why),
                        .remedy  = scopeName.empty()
                            ? std::format("xlings install {} --reconfig -y", identity)
                            : std::format("xlings install --subos {} {} --reconfig -y", scopeName, identity),
                        .subos   = scopeName.empty() ? std::vector<std::string>{}
                                                     : std::vector<std::string>{scopeName},
                    });
                }
            };
            report({});
            for (const auto& name : Config::list_subos_names()) {
                std::error_code rec;
                if (fs::weakly_canonical(luban::subos::HomeView{p.homeDir}.instance(name), rec) == activeRoot) continue;
                report(name);
            }
        }

        // The runtime loader's cache (design 2026-12-18, D167): what the home
        // declares through `host_libdirs`, against the caches its glibc
        // payloads have and the runtime it is bound to.
        if (luban::platform::on_linux()) {
            const auto libs = abi::host_libs(p.homeDir);
            const auto cache = abi::host_cache(p.homeDir, {}, /*write=*/false);
            for (const auto& stale : cache.stale)
                add({
                    .kind   = FindingKind::HostLibCache,
                    .level  = FindingLevel::Error,
                    .target = stale.string(),
                    .detail = libs.dirs.empty()
                        ? std::format("{}: nothing declares host libraries any more", stale.string())
                        : std::format("{}: missing or older than what {}", stale.string(),
                                      libs.declarers.size() == 1 ? libs.declarers.front() + " declares"
                                          : std::format("{} packages declare", libs.declarers.size())),
                    .remedy = "xlings self doctor --fix",
                });
            if (!libs.dirs.empty()) {
                const auto bound = abi::select(p.homeDir, abi::pins(p.homeDir));
                const auto glibc = std::ranges::find_if(bound, [](const abi::Family& f) {
                    return f.libc.package == "glibc";
                });
                if (glibc != bound.end()) {
                    std::error_code ec;
                    const auto own = fs::weakly_canonical(p.homeDir / "data" / "xpkgs", ec);
                    const auto payload = fs::weakly_canonical(glibc->libc.payload, ec);
                    if (!payload.string().starts_with(own.string()))
                        add({
                            .kind   = FindingKind::HostLibCache,
                            .level  = FindingLevel::Warning,
                            .target = glibc->libc.payload.string(),
                            .detail = std::format("this home declares host libraries, and its runtime is the "
                                                  "system layer's glibc {}, whose cache that layer's home writes",
                                                  glibc->libc.version),
                            .remedy = std::format("sudo xlings install {}", libs.declarers.front()),
                        });
                    for (const auto& r : libs.requirements) {
                        if (r.package != "glibc" || r.range.empty()) continue;
                        if (semver::satisfies_expr(glibc->libc.version, r.range)) continue;
                        add({
                            .kind   = FindingKind::HostLibCache,
                            .level  = FindingLevel::Warning,
                            .target = r.declarer,
                            .detail = std::format("{} needs glibc {}; this home runs glibc {}, whose loader "
                                                  "reads no cache", r.declarer, r.range, glibc->libc.version),
                            .remedy = std::format("xlings install 'xim:glibc@{}'", r.range),
                        });
                    }
                }
            }
        }

        // The whole subos tree, not four directories one level deep.
        //
        // This loop used to iterate `directory_iterator` over `usr/include`,
        // `usr/lib`, `usr/lib64` and `usr/bin`, and the note above explains
        // why that was enough: "the header farm is one link per top-level
        // entry". It was, while `declare_headers` declared whole directories.
        // `declare_headers_tree` -- introduced for the X11 stack, used by 29
        // recipes -- declares one link per FILE, two to four levels down, and
        // nothing here was updated to match. Measured on the reporter's home:
        // 110 dangling links across four subos, of which this scan reported
        // zero, because every one of them was below the first level. `etc/`
        // and `share/` are legal destinations too (see
        // is_permitted_file_destination) and were never scanned at all.
        //
        // Cost, measured on the same home: 14,510 entries across 40 subos.
        // The 195-second `self doctor` this codebase already fixed once was
        // ELF reads and subprocesses, not directory walks -- do not add a
        // cache here for a walk that costs tens of milliseconds.
        //
        // Symlinked directories are not descended into: `follow_directory_
        // symlink` is off, so a `declare_headers` asset pointing at a payload
        // directory is one entry, not a tour of the package. The depth cap is
        // a stop for a payload that links a directory back to an ancestor.
        for (const auto& scanRoot : sysrootRoots) {
            const bool isActive = scanRoot.name.empty();
            // `lib` and `lib64` were missing here until 2026.9.4.1, and
            // that was not a narrow gap: the LIBRARY farm lives in
            // `<subos>/lib` (installer.cpp's `sysroot_lib`,
            // `Config::libDir`), so every library link a package places was
            // outside detection entirely. Measured on a home that had never
            // been moved: 3042 links under `subos/*/lib*`, six of them
            // dangling, and `self doctor` reported zero. One of the six is
            // instructive -- freetype's link named a `lib/x86_64-linux-musl/`
            // directory the payload does not have, while the versions DB
            // recorded the correct source all along, so the link was not
            // stale garbage but a repairable pointer nobody was looking at.
            for (const auto& sub : {"usr", "etc", "share", "lib", "lib64"}) {
                // The store's walk (xlings.store): the collection reads the
                // same trees for the payloads they hold. A directory it could
                // not read holds nothing this check can report.
                for (const auto& link : store::walk_links(scanRoot.root / sub).links) {
                    const auto& path = link.at;
                    std::error_code lec;
                    // A dangling link IS a link and is NOT `exists()`;
                    // testing only existence reads it as "already gone" --
                    // the mistake that let #423's test pass while the links
                    // were still on disk.
                    if (fs::exists(path, lec)) continue;
                    lec.clear();
                    const auto& target = link.target;
                    // A symptom of the move, not a finding of its own. It
                    // dangles because the home's address changed, its target
                    // is present here, and `--fix` re-points it -- so listing
                    // it would bury the one line that explains all of them.
                    // Measured on a moved real home: 1173 of these.
                    if (!lec
                        && !recoverable_here_(st, target.string()).empty()) {
                        ++relocatedLinks;
                        continue;
                    }
                    add({
                        .kind    = FindingKind::SysrootDangling,
                        .level   = FindingLevel::Warning,
                        .detail  = std::format(
                            "{}{} points at {}, which does not exist",
                            isActive ? std::string{}
                                     : std::format("[{}] ", scanRoot.name),
                            Config::display_path(path),
                            lec ? std::string("(unreadable)")
                                : Config::display_path(target)),
                        .remedy  = isActive
                            ? "xlings self doctor --fix"
                            : std::format("XLINGS_ACTIVE_SUBOS={} xlings "
                                          "self doctor --fix", scanRoot.name),
                        // One line per (subos, payload) at render time. A
                        // release that leaked leaked all of it -- 274 links
                        // for one glib -- and printing each is not a report,
                        // it is a wall.
                        .groupKey = std::format(
                            "{}|{}", scanRoot.name,
                            lec ? std::string("?")
                                : dangling_payload_key_(target,
                                                        p.dataDir / "xpkgs")),
                        // Empty for the active subos -- that is what `--fix`
                        // keys on, so a finding from elsewhere cannot be
                        // repaired by accident.
                        .subos = isActive
                            ? std::vector<std::string>{}
                            : std::vector<std::string>{scanRoot.name},
                        .shimPath = path,
                    });
                }
            }
        }

        // Not asked at all while the home's address has changed.
        //
        // The question is "is this link one xlings placed", answered by a
        // prefix test against this home's payload root. Every link in a moved
        // home fails it for one reason, and the answer would be 302 findings
        // (601 after a `--fix` that reinstalled some) telling the user to run
        // `xlings use` on packages that are perfectly fine. The relocation
        // repair re-points them; after that this check is meaningful again.
        if (!st.relocation) {
            // Both sides resolved. See SysrootEntry::linkTarget.
            std::error_code rootEc;
            auto payloadRoot = fs::weakly_canonical(p.dataDir / "xpkgs", rootEc);
            auto ownership = xvm::inspect_sysroot_ownership(
                st.db, st.ws, entries,
                (rootEc ? (p.dataDir / "xpkgs") : payloadRoot).string());
            bindingFindings.insert(bindingFindings.end(),
                                   std::make_move_iterator(ownership.begin()),
                                   std::make_move_iterator(ownership.end()));
        }
    }

    // One line per (code, entry), not per field.
    //
    // A single legacy anchor carries one dangling edge per program it bound --
    // five for each of the two gcc flavours on the measured home -- and they
    // are one problem with one cure. Fourteen lines saying the same thing
    // about five entries is the noise this collapse exists for; the fields are
    // still named, on the one line.
    std::map<std::tuple<std::string, std::string, std::string>,
             std::vector<const xvm::BindingFinding*>> bindingGroups;
    std::vector<std::tuple<std::string, std::string, std::string>> bindingOrder;
    for (const auto& f : bindingFindings) {
        const auto key = std::tuple{f.code, f.target, f.version};
        auto [it, inserted] = bindingGroups.try_emplace(key);
        if (inserted) bindingOrder.push_back(key);
        it->second.push_back(&f);
    }
    for (const auto& key : bindingOrder) {
        const auto& group = bindingGroups.at(key);
        const auto& f = *group.front();
        std::string detail = f.summary;
        if (!f.target.empty()) {
            detail += std::format(
                " [{}]", xvm::display_coordinate(f.target, f.version));
        }
        std::string fields;
        for (const auto* member : group) {
            if (member->field.empty()) continue;
            if (!fields.empty()) fields += ", ";
            fields += member->field;
        }
        if (!fields.empty()) {
            detail += std::format(" at {}", fields);
        }
        // The code stays in the line. It is the only greppable handle a user
        // or a bug report has on which invariant broke, and the hint alone is
        // prose.
        detail += std::format(" — {} — {}", f.code, f.hint);
        add({
            .kind    = FindingKind::BindingState,
            // A notice describes state the upgrade inherited rather than
            // created, so it does not colour the run red.
            .level   = f.severity == xvm::BindingSeverity::Notice
                           ? FindingLevel::Notice : FindingLevel::Error,
            .target  = f.target,
            .version = f.version,
            .detail  = std::move(detail),
        });
    }

    // Check 5: what the OTHER subos of this home point at.
    //
    // Never counted toward the exit code. The exit code answers "is the subos
    // I am in healthy", and it has to stay answerable. Printing it is the
    // point: before this, a subos whose active version was taken out from
    // under it had no command that mentioned it.
    // A remedy that cannot work is not a remedy.
    //
    // A dangling binding edge does not merely make `xlings use` refuse -- it
    // makes registration validation refuse, so `xlings install <pkg>` fails on
    // it too. Measured on a real home: of the three install commands the
    // report printed, two exited 1 with `xvm-binding-validation-failed`, and
    // only `self doctor --fix` cleared them (it prunes the edges before it
    // runs the ladder). Printing the install anyway is how the user ends up
    // back at the loop this whole change exists to break: run the command,
    // watch it fail, be told to run doctor.
    //
    // Deliberately coarse -- ANY dangling edge redirects EVERY payload remedy.
    // Which edge blocks which package is not decidable from here (the
    // legacy-component walk can reach arbitrary edges), and the coarse answer
    // is the true one: `--fix` is what repairs this home, whatever the entry.
    const bool danglingEdges = std::ranges::any_of(
        bindingFindings, [](const xvm::BindingFinding& f) {
            return f.code == "xvm-legacy-edge-dangling";
        });
    if (danglingEdges) {
        for (auto& f : scan.findings) {
            if (f.kind != FindingKind::BrokenPayload || f.remedy.empty()) {
                continue;
            }
            f.remedy = "xlings self doctor --fix";
        }
    }

    // Per OTHER subos, not one call over all of them: `inspect_subos_references`
    // reports which entry is wrong but not whose workspace it read it from,
    // and the cross-subos `--fix` walk (below, in cmd_doctor) needs a real
    // subos name per finding to know which subprocess to run. Calling it once
    // per `other` costs nothing extra -- each call already only looks at that
    // one SubosRef -- and gives every resulting Finding a `.subos` that
    // matches the one already embedded in `f.summary`/`f.hint`'s prose.
    for (const auto& other : st.otherSubos) {
        for (const auto& f : xvm::inspect_subos_references(st.db, {other})) {
            add({
                .kind    = FindingKind::OtherSubos,
                .level   = f.severity == xvm::BindingSeverity::Notice
                               ? FindingLevel::Notice : FindingLevel::Warning,
                .target  = f.target,
                .version = f.version,
                .detail  = std::format("{} — {} — {}", f.summary, f.code, f.hint),
                .subos   = {other.subos},
            });
        }
    }

    // One broken package must not break the others: an unparsable
    // subos/<name>/.xlings.json used to be a silent `catch (...) {}` in
    // load_subos_snapshots(). Reported here instead, one Warning per name, so
    // a hand-edit mistake shows up instead of quietly dropping that subos out
    // of every cross-subos question.
    for (const auto& name : st.unreadableSubos) {
        // The remedy used to offer `xlings subos remove <name>` -- which
        // deletes the subos's home to cure one bad file. What --fix does
        // instead keeps both: the bad file under another name, the home as is.
        const auto subos = luban::subos::HomeView{p.homeDir}.instance(name);
        const auto file = state::unreadable_file(subos).value_or(subos / ".xlings.json");
        const bool own = file == state::selection_file(subos);
        add({
            .kind       = FindingKind::SubosUnreadable,
            .level      = FindingLevel::Warning,
            .target     = name,
            .detail     = std::format("subos '{}' has an unreadable {}", name, Config::display_path(file)),
            .remedy     = "xlings self doctor --fix",
            .remedyNote = own ? "--fix keeps the unreadable file as packages.json.corrupt-<time> and makes "
                                "the selection again of the subos's .xlings.json"
                              : "--fix keeps the unreadable file as "
                                ".xlings.json.corrupt-<time> and writes a fresh one; "
                                "the subos's home is not touched, and its packages "
                                "need `xlings use` again",
        });
    }

    // Subos directories nothing registers. Somebody's files, reported with
    // their size; never a --fix target.
    {
        std::set<std::string> registered{"default"};
        const auto cfg = read_home_config(p.homeDir);
        if (cfg.contains("subos") && cfg["subos"].is_object()) {
            for (auto it = cfg["subos"].begin(); it != cfg["subos"].end(); ++it)
                registered.insert(it.key());
        }
        std::error_code ec;
        for (auto it = fs::directory_iterator(luban::subos::HomeView{p.homeDir}.subos_root(), ec);
             !ec && it != std::default_sentinel; it.increment(ec)) {
            const auto name = it->path().filename().string();
            if (name.empty() || name.starts_with('.') || name == "current") continue;
            std::error_code entryEc;
            if (it->is_symlink(entryEc) || !it->is_directory(entryEc)) continue;
            if (registered.contains(name)) continue;
            const auto home = destructive_log::measure(it->path() / "home");
            add({
                .kind       = FindingKind::SubosUnregistered,
                .level      = FindingLevel::Warning,
                .target     = name,
                .detail     = std::format(
                    "{} is a subos directory no registration names "
                    "(home {} in {} file(s))",
                    Config::display_path(it->path()),
                    destructive_log::human_bytes(home.bytes), home.files),
                .remedyNote = std::format(
                    "to use it again as it is: `xlings subos new {}` (asks "
                    "before adopting it); --fix leaves it untouched", name),
            });
        }
    }

    // index_repos entries against what the default index declares.
    for (const auto& repo : Config::global_index_repos()) {
        const auto kind = xim::classify_index_entry(repo);
        if (kind == xim::IndexEntryKind::DeclaredSubIndex) {
            const auto legacy = Config::repo_dir_for(repo, false);
            const auto effective = xim::effective_repo_dir(repo, false);
            std::error_code ec;
            if (legacy == effective || !fs::exists(legacy, ec)) continue;
            // Only once the sub-index tree has content: until then the old
            // copy is still what serves this index.
            if (!fs::exists(effective / "pkgs", ec)) continue;
            const auto size = destructive_log::measure(legacy);
            add({
                .kind    = FindingKind::IndexCacheDuplicate,
                .level   = FindingLevel::Notice,
                .target  = repo.name,
                .detail  = std::format(
                    "{} is a second copy of index '{}' ({}); '{}' configures "
                    "the sub-index the default index declares, which is read "
                    "from {}",
                    Config::display_path(legacy), repo.name,
                    destructive_log::human_bytes(size.bytes), repo.name,
                    Config::display_path(effective)),
                .remedy  = "xlings self doctor --fix",
            });
        } else if (kind == xim::IndexEntryKind::NameCollision) {
            add({
                .kind       = FindingKind::IndexNameCollision,
                .level      = FindingLevel::Warning,
                .target     = repo.name,
                .detail     = std::format(
                    "index_repos entry '{}' ({}) takes the name of a sub-index "
                    "the default index declares ({}); two repositories cannot "
                    "answer to one namespace",
                    repo.name, repo.url, xim::declared_sub_index_url(repo.name)),
                .remedyNote = std::format(
                    "rename the entry: `xlings config --rm-index-repo {}`, then "
                    "add it back under another name with "
                    "`xlings config --index-repo <name>:{}`",
                    repo.name, repo.url),
            });
        }
    }

    // The one finding says how many symptoms it stands for.
    //
    // Patched here rather than formatted at the top, because the link count is
    // only known after the sysroot walk -- and a count that arrives too late
    // to be printed is how "suppressed" turns into "hidden".
    if (st.relocation && relocatedLinks > 0) {
        for (auto& f : scan.findings) {
            if (f.kind != FindingKind::HomeRelocated) continue;
            f.detail += std::format(
                "; {} sysroot link(s) point into the old path and will be "
                "re-pointed", relocatedLinks);
            break;
        }
    }

    return scan;
}

}  // namespace xlings::xself
