// self doctor's repairs of payloads, registrations, host facts and a relocated home (split from
// doctor.cpp by responsibility).
module xlings.core.xself.doctor;

import xlings.home.format;
import xlings.store;
import xlings.core.xself.upgrade;
import std;
import xlings.core.xself.init;
import xlings.compat.xself;
import xlings.core.config;
import mcpplibs.cliui.glyph;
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
import xlings.core.xvm.inspect;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.lock;
import xlings.core.xvm.owner;
import xlings.core.xvm.relocation;
// prune_empty_asset_dirs: `--fix` deletes the same links the removal path
// deletes and must leave the same shape behind.
import xlings.core.xvm.materialize;
import xlings.core.xself.repair;
import xlings.core.xim.catalog;
import xlings.core.xim.payload;
import xlings.core.xim.install_state;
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
import luban.subos.home_view;

namespace xlings::xself {

namespace glyph = mcpplibs::cliui::glyph;

// Drop one (target, version) registration: erase the versions-DB entry,
// clear it out of the workspace and installed[] if it was named there, and
// drop any binding edge that would otherwise outlive it and leave the
// release it belonged to unresolvable.
//
// The caller owns the lock, the reload, and the save -- this is only the
// per-victim body, shared by repair_payloads_'s unclaimed-but-owned prune
// (D2, below) and by the dead-registration ladder rung further down, so
// there is exactly one place that knows how to make a (target, version)
// disappear from the DB. Returns whether anything was actually dropped
// (false when the entry was already gone by the time this ran).
bool prune_one_(xvm::VersionDB& db, xvm::Workspace& ws,
                xvm::WorkspaceInstalled& installed,
                const std::string& target, const std::string& version,
                RepairReport& out, std::string_view reason) {
    const auto infoIt = db.find(target);
    if (infoIt == db.end()) return false;
    if (infoIt->second.versions.erase(version) == 0) return false;
    out.notes.emplace_back(glyph::mark(glyph::bullet, "dropped"), std::format(
        "{} — {}", xvm::display_coordinate(target, version), reason));
    out.prunedEntries.emplace_back(target, version);

    if (const auto wit = ws.find(target);
        wit != ws.end() && wit->second == version) {
        ws.erase(wit);
    }
    if (const auto iit = installed.find(target); iit != installed.end()) {
        std::erase(iit->second, version);
        if (iit->second.empty()) installed.erase(iit);
    }
    for (auto& [_, info] : db) {
        for (auto edgeIt = info.bindings.begin();
             edgeIt != info.bindings.end();) {
            if (edgeIt->first == target) {
                std::erase_if(edgeIt->second, [&](const auto& edge) {
                    return edge.second == version;
                });
            }
            if (edgeIt->second.empty()) {
                edgeIt = info.bindings.erase(edgeIt);
            } else {
                ++edgeIt;
            }
        }
    }
    if (infoIt->second.versions.empty()) {
        db.erase(infoIt);
    }
    return true;
}

// `onStep`, because the repair below shells out to `xlings install` and that
// can be a large download with nothing on screen.
//
// In a plain terminal the child's own output is visible. In the agent and TUI
// modes it is NOT: `platform::exec` appends `>/dev/null 2>&1` when
// `tui_mode_` is set (platform.cppm), so the same repair is a genuinely
// silent multi-hundred-megabyte wait there. Saying what is about to run, and
// that it may download, is the difference between waiting and giving up.
void repair_payloads_(const DoctorState& st, const Scan& scan,
                      const CoordinateProbe& probe, bool dryRun,
                      RepairReport& out,
                      const std::function<void(std::string_view)>& onStep,
                      xim::PackageCatalog* catalogForDependents) {
    // Collapse the findings onto their owning package: one install per
    // release, not one per program in it. A broken llvm reports nine targets;
    // reinstalling llvm nine times would be nine downloads for one problem.
    std::map<xvm::InstallCoordinate, std::vector<const Finding*>> byOwner;
    std::vector<const Finding*> unowned;
    for (const auto& f : scan.findings) {
        if (f.kind != FindingKind::BrokenPayload) continue;
        if (auto coord =
                owning_coordinate_(st.db, f.target, f.version, probe)) {
            byOwner[*coord].push_back(&f);
        } else {
            unowned.push_back(&f);
        }
    }

    // D2: an owner exists, but if EVERY finding it covers is unclaimed --
    // no subos anywhere references this (target, version), not even the one
    // running this repair -- reinstalling only recreates a payload nothing
    // will use again. Measured on a real home: 65 of 107 broken payloads
    // were old mcpp versions no subos referenced, and the index still
    // provides mcpp for all of them, so the plain ladder would have
    // re-downloaded every one. Pruning the registration is the correct
    // repair here: the very command this loop would otherwise have run
    // brings the entry straight back if anyone ever references it again.
    //
    // A group is only moved here when ALL its findings are unclaimed --
    // a payload shared by a claimed and an unclaimed target (rare, but the
    // grouping is by payload directory, not by target) still gets installed,
    // because dropping it would take the claimed one down too.
    std::map<xvm::InstallCoordinate, std::vector<const Finding*>> toInstall;
    std::map<xvm::InstallCoordinate, std::vector<const Finding*>> toPrune;
    for (auto& [coord, covered] : byOwner) {
        const bool allUnclaimed = std::ranges::all_of(
            covered, [](const Finding* f) { return f->unclaimed; });
        (allUnclaimed ? toPrune : toInstall).emplace(coord, std::move(covered));
    }

    // `f->unclaimed` is never true while `st.unreadableSubos` is non-empty
    // (see reportBrokenPayload's Check 3) -- a subos this scan could not
    // open might be the one still referencing an entry that otherwise looks
    // abandoned, so nothing above is routed to `toPrune` for that reason.
    // Said here, once, rather than left for the reader to notice `toPrune`
    // came back emptier than the findings suggested.
    if (!st.unreadableSubos.empty() && !byOwner.empty()) {
        out.notes.emplace_back(glyph::mark(glyph::bullet, "prune skipped"),
            std::format(
                "{} subos here could not be read, so an otherwise-"
                "unreferenced entry is reinstalled instead of pruned here -- "
                "it might still be the one that references it. Repair the "
                "unreadable subos (see the finding above) and rerun to "
                "prune anything that remains truly unused.",
                st.unreadableSubos.size()));
    }

    if (dryRun) {
        for (const auto& [coord, covered] : toInstall) {
            out.planned.push_back(std::format(
                "{}   ({} entr{})", coord.install_command(), covered.size(),
                covered.size() == 1 ? std::string("y")
                                    : std::string("ies")));
        }
        for (const auto& [coord, covered] : toPrune) {
            for (const auto* f : covered) {
                out.planned.push_back(std::format(
                    "prune {} (unreferenced; `{}` brings it back)",
                    xvm::display_coordinate(f->target, f->version),
                    coord.install_command()));
            }
        }
        for (const auto* f : unowned) {
            out.planned.push_back(std::format(
                "prune {} (no package provides it and its payload is gone)",
                xvm::display_coordinate(f->target, f->version)));
        }
        return;
    }

    if (!toPrune.empty()) {
        auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
        if (!lock) {
            out.notes.emplace_back(glyph::mark(glyph::failed, "prune"), std::format(
                "cannot drop unreferenced registration(s): {}", lock.error()));
            for (const auto& [coord, covered] : toPrune) {
                for (const auto* f : covered) {
                    out.failedEntries.emplace_back(f->target, f->version);
                }
            }
        } else {
            Config::reload_state();
            auto& db = Config::versions_mut();
            auto& ws = Config::workspace_mut();
            auto& installed = Config::workspace_installed_mut();
            std::size_t dropped = 0;
            for (const auto& [coord, covered] : toPrune) {
                const auto reason = std::format(
                    "registration dropped — {} brings it back",
                    coord.install_command());
                for (const auto* f : covered) {
                    if (prune_one_(db, ws, installed, f->target, f->version,
                                   out, reason)) {
                        ++dropped;
                    }
                }
            }
            if (dropped > 0) {
                Config::save_versions();
                Config::save_workspace();
                out.pruned += static_cast<int>(dropped);
            }
        }
    }

    const CommandRunner run = [](const std::string& cmd) { return run_unattended(cmd); };

    // Repair with the client that is running, not with whatever `xlings`
    // resolves to on PATH. Normally the same binary; not when doctor was
    // started by absolute path, and then the repair would be carried out by a
    // different client than the one that decided what needed repairing.
    RepairPolicy policy;
    policy.client = running_client();

    for (const auto& [coord, covered] : toInstall) {
        if (onStep) {
            onStep(std::format("repairing {} — running `{}` (this may download)",
                               coord.package, coord.install_command()));
        }
        // R3's remove exited 0 — did the records actually go? Asked of the
        // FINDINGS the repair covers, not of the package name it ran the
        // command with: a package name is not a key in the versions DB, so
        // looking it up there finds nothing and reads as "removed".
        const RemovalVerifier removalDone =
            [&](const std::string&, const std::string&) {
                Config::reload_state();
                const auto current = Config::versions();
                for (const auto* c : covered) {
                    const auto* vi = xvm::get_vinfo(current, c->target);
                    if (vi && vi->versions.contains(c->version)) return false;
                }
                return true;
            };
        RepairTask task{
            .kind          = RepairKind::BrokenPayload,
            .target        = coord.package,
            .version       = coord.version,
            .detail        = std::format("{} broken entr{}", covered.size(),
                                         covered.size() == 1 ? std::string("y")
                                                             : std::string("ies")),
            .coordinate    = coord.canonical(),
            .reinstallable = true,   // confirmed by the probe above
        };
        // Only consulted for R3's terminal outcome (see repair.cppm's
        // DependentsProvider) -- cheap to pass unconditionally, since a
        // healthy re-register or a successful reinstall never calls it.
        DependentsProvider dependentsOf;
        if (catalogForDependents) {
            dependentsOf = dependents_in_(*catalogForDependents);
        }
        // The finding itself, asked again after a rung: the same two checks
        // the scan made (the payload's directory; the executable a shim
        // would exec), so "healed" means the scan will not report it again.
        const FindingCheck stillFound = [&] {
            Config::reload_state();
            const auto current = Config::versions();
            const auto home = Config::paths().homeDir.string();
            for (const auto* c : covered) {
                const auto* vi = xvm::get_vinfo(current, c->target);
                if (!vi) continue;
                const auto vit = vi->versions.find(c->version);
                if (vit == vi->versions.end()) continue;
                std::error_code ec;
                if (!fs::is_directory(xvm::expand_path(vit->second.path, home), ec)) return true;
                if (c->detail.find("executable") != std::string::npos && vit->second.alias.empty()
                    && xvm::resolve_executable(c->target, vit->second.path, home).empty())
                    return true;
            }
            return false;
        };
        auto result = repair_one(task, policy, run, removalDone, dependentsOf, stillFound);
        if (!result.healed) {
            for (const auto* c : covered) {
                out.failedEntries.emplace_back(c->target, c->version);
            }
            // R3's terminal, worst-case outcome: `remove --force` actually
            // dropped the records and the reinstall that was meant to put
            // them back failed too. `result.rung == "reinstall"` alone does
            // not say this -- the OTHER `!healed` shape from that rung
            // ("`remove --force` did not drop it") also reports rung
            // "reinstall" when its own install attempt happened to succeed.
            // `removalDone` is what actually tells the two apart: it is the
            // same, side-effect-free query `repair_one` itself just asked
            // (re-detect from the versions DB, no mutation), so calling it
            // again here reads back the identical verdict rather than
            // re-deriving it from `result.note`'s wording.
            if (result.rung == "reinstall" && removalDone
                && removalDone(coord.package, coord.version)) {
                out.removedNotReinstalled.push_back(coord.canonical());

                // `remove --force` bypasses cmd_remove's own reverse-
                // dependency guard by design (this ladder rung already
                // decided the removal has to happen) -- but bypassing the
                // question is not the same as it having no answer.
                // `result.dependents` is that answer, asked once inside
                // `repair_one` itself for exactly this outcome (see
                // DependentsProvider): whatever named this package as a
                // runtime dependency is now broken, and this is the only
                // place that will ever say so.
                if (!result.dependents.empty()) {
                    std::string names;
                    for (const auto& d : result.dependents) {
                        if (!names.empty()) names += ", ";
                        names += std::format("{}@{}", d.name, d.version);
                    }
                    out.notes.emplace_back(
                        glyph::mark(glyph::failed, "may be broken"),
                        std::format(
                            "{} may be broken -- {} depended on {}, which "
                            "is now gone and could not be put back",
                            names,
                            result.dependents.size() == 1 ? "it" : "they",
                            coord.canonical()));
                }
            }
            out.notes.emplace_back(glyph::mark(glyph::failed, "repair failed"), std::format(
                "{} — {}", coord.canonical(),
                result.note.empty() ? "the finding it covers is still there"
                                    : result.note));
        }
    }
}

// Activate what is installed and inactive, by running `use`.
//
// Deliberately a subprocess and deliberately the exact command the finding
// prints. Activating a release is not a workspace write: it places the
// release's libraries and headers in the sysroot and writes a shim per
// member, and xvm's `use` path is the only code that does all of it. Setting
// `workspace[name]` here would activate the name and leave the sysroot
// holding whatever the previous release put there -- the half-switched state
// plan_use_switch was written to make impossible.
//
// `use` moves the WHOLE release, which can take a name from another provider:
// node's release owns `npm`, and a separately installed npm package may hold
// that name today. That is not a side effect this hides -- it is what the
// printed remedy does when the user runs it by hand, and a `--fix` that did
// something narrower than the command it advertises would be a third
// behaviour to reason about. The install path is where "do not take a name
// from another provider" belongs, and that is where it now lives
// (registration.cppm); by the time doctor is looking at the wreckage, the
// user has asked for repair.
void repair_inactive_(const Scan& scan, const std::string& client,
                      const CommandRunner& run, bool dryRun,
                      RepairReport& out) {
    for (const auto& f : scan.findings) {
        if (f.kind != FindingKind::InactiveInstalled) continue;
        // Known in advance to be a repair another repair would undo. Not
        // attempted, and said so out loud: choosing between two packages that
        // register the same program name is the user's decision, and `--fix`
        // running `use` here would only start the fight described in
        // activation_conflict_.
        if (!f.conflict.empty()) continue;
        if (!is_shell_safe_token(f.target) || !is_shell_safe_token(f.version)) {
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "activation skipped"),
                std::format("{} — name or version is not a safe shell token",
                            xvm::display_coordinate(f.target, f.version)));
            continue;
        }
        const auto cmd = std::format("{} use {}@{}", client, f.target,
                                     f.version);
        if (dryRun) {
            out.planned.push_back(cmd);
            continue;
        }
        if (run(cmd + quiet_suffix()) == 0) {
            out.notes.emplace_back(glyph::mark(glyph::bullet, "activated"),
                                   std::format("{}@{}", f.target, f.version));
        } else {
            out.failedEntries.emplace_back(f.target, f.version);
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "activation failed"),
                std::format("{} — run `{}` to see why",
                            xvm::display_coordinate(f.target, f.version),
                            f.remedy));
        }
    }
}

// Configure again what was configured from host facts that changed (xpkg
// `host_facts`). The remedy is the whole repair: the scope's record no longer
// matches the host, so `install --reconfig` runs config() against the host as
// it is and records what it read. Whether that brought it current is not taken
// from the exit code: the re-detection after this phase reads the record and
// the host again, and a finding that outlives it is reported as outstanding.
void repair_host_facts_(const Scan& scan, const std::string& client,
                        const CommandRunner& run, bool dryRun, RepairReport& out) {
    for (const auto& f : scan.findings) {
        if (f.kind != FindingKind::HostFactsChanged || f.remedy.empty()) continue;
        if (!is_shell_safe_token(f.target)
            || std::ranges::any_of(f.subos, [](const auto& n) { return !is_shell_safe_token(n); })) {
            out.notes.emplace_back(glyph::mark(glyph::failed, "reconfigure skipped"),
                                   std::format("{} — its name is not a safe shell token", f.target));
            continue;
        }
        const auto cmd = client + f.remedy.substr(std::string_view("xlings").size());
        if (dryRun) {
            out.planned.push_back(f.remedy);
            continue;
        }
        if (run(cmd + quiet_suffix()) == 0) {
            out.notes.emplace_back(glyph::mark(glyph::bullet, "configured again"), f.target);
        } else {
            out.failedEntries.emplace_back(f.target, f.version);
            out.notes.emplace_back(glyph::mark(glyph::failed, "reconfigure failed"),
                                   std::format("{} — run `{}` to see why", f.target, f.remedy));
        }
    }
}

// Re-run the install of a payload whose own stamp records that it failed.
//
// Separate from repair_payloads_ and NOT routed through owning_coordinate_,
// because these findings come from the store rather than the version database
// and the database is exactly what does not know about them. The coordinate
// was recovered from the store layout when the finding was made -- the payload
// path IS the package identity (xvm/owner.cppm) -- so the remedy already names
// the right package and there is nothing left to resolve.
//
// Re-running the install is the whole repair: the failure marker makes
// `installation_state` report Incomplete, which is what makes the installer
// run the hook again instead of concluding "already installed" from the files
// the failure left behind.
//
// NOT used for FindingKind::SweptPayload, even though that finding is also
// store-derived and also carries an `xlings install <coordinate>` remedy: a
// swept payload's version database entry already agrees with it (nothing
// marked it incomplete, because nothing failed -- the sweep happened
// DURING a successful-looking install), so a plain reinstall would see
// "already installed" and exit 0 having touched nothing. See repair_swept_.
void repair_incomplete_(const Scan& scan, const std::string& client,
                        const CommandRunner& run,
                        bool dryRun, RepairReport& out,
                        const std::function<void(std::string_view)>& onStep) {
    for (const auto& f : scan.findings) {
        if (f.kind != FindingKind::IncompletePayload) continue;
        if (f.remedy.empty()) continue;
        // The WHOLE remedy, not just target and version.
        //
        // This finding is built by walking the store, so its namespace comes
        // from a directory NAME on disk rather than from the index -- and the
        // remedy is handed to a shell. Checking target and version while
        // letting the namespace through would leave the one component that
        // this check, alone among the repairs here, takes from the filesystem.
        if (!is_shell_safe_token(f.target) || !is_shell_safe_token(f.version)
            || f.remedy.find_first_of(";&|$`\n<>()") != std::string::npos) {
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "reinstall skipped"),
                std::format("{} — its coordinate is not a safe shell token",
                            xvm::display_coordinate(f.target, f.version)));
            continue;
        }
        if (dryRun) {
            out.planned.push_back(f.remedy);
            continue;
        }
        // Said out loud for the reason repair_payloads_ documents: in agent
        // and TUI mode platform::exec silences the child, so an install that
        // downloads is an indefinite silent wait.
        if (onStep) {
            onStep(std::format("reinstalling {} (may download)",
                               xvm::display_coordinate(f.target, f.version)));
        }
        // `f.remedy` is `"xlings install <coordinate>"` -- correct as
        // PRINTED advice (the user's own `xlings` is what their shell
        // resolves), wrong as a command THIS process runs: bare `xlings`
        // depends on PATH, which is exactly what doctor cannot assume --
        // it can be started by absolute path (the upgrade simulation does
        // this to test a candidate build), and a home with no shim on
        // PATH at all made this rung silently no-op with "command not
        // found" swallowed by `quiet_suffix()`. Same fix repair_payloads_
        // already applies to its own R2/R3 commands; substitute the
        // running client in for the leading word rather than trusting it.
        const auto space = f.remedy.find(' ');
        const auto actualCmd = space == std::string::npos
            ? f.remedy
            : client + f.remedy.substr(space);
        if (run(actualCmd + quiet_suffix()) == 0) {
            out.notes.emplace_back(glyph::mark(glyph::bullet, "reinstalled"),
                                   xvm::display_coordinate(f.target, f.version));
        } else {
            out.failedEntries.emplace_back(f.target, f.version);
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "reinstall failed"),
                std::format("{} — run `{}` to see why",
                            xvm::display_coordinate(f.target, f.version),
                            f.remedy));
        }
    }
}

// Repairs a FindingKind::SweptPayload: a payload that reads as successfully
// installed -- its version database entry agrees with the files on disk --
// but whose top level still carries another package's archive or
// download-cache sidecar (mcpp-community/mcpp#636, see xim::swept_payload_marker).
//
// R2 of the usual ladder (`xlings install <coordinate>` alone) is exactly
// the operation that produced this state's false "installed" reading in
// the first place: the installer sees a non-empty, already-registered
// install_dir and does nothing further, so calling it again would report
// this repair "healed" while the swept-in files stayed exactly where they
// were. `repair_one` skips R2 for RepairKind::SweptPayload for that
// reason and goes straight to R3: remove, then install. The removal
// empties install_dir; the install that follows reaches the
// private-extraction staging fallback (installer.cpp) with nothing
// already sitting there, and ends up with exactly the entries of the
// package's own archive -- a fresh install under xpkg-manifest-v1 §6.
//
// Not routed through repair_payloads_'s owning_coordinate_ grouping, for
// the same reason repair_incomplete_ is not (see there): this finding
// comes from the store, and its coordinate -- namespace included -- was
// already recovered from the store layout when the finding was made.
void repair_swept_(const Scan& scan, const std::string& client,
                   const CommandRunner& run,
                   bool dryRun, RepairReport& out,
                   const std::function<void(std::string_view)>& onStep,
                   xim::PackageCatalog* catalogForDependents) {
    for (const auto& f : scan.findings) {
        if (f.kind != FindingKind::SweptPayload) continue;
        if (f.remedy.empty()) continue;
        // `f.remedy` is `"xlings install <coordinate>"`; the coordinate is
        // the last word and, unlike the namespace-vs-target split
        // elsewhere, is what both R3 commands below and the reinstallable
        // probe need whole.
        const auto sep = f.remedy.rfind(' ');
        const auto coordinate = sep == std::string::npos
            ? f.remedy : f.remedy.substr(sep + 1);
        if (!is_shell_safe_token(coordinate)) {
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "reinstall skipped"),
                std::format("{} — its coordinate is not a safe shell token",
                            xvm::display_coordinate(f.target, f.version)));
            continue;
        }

        if (dryRun) {
            out.planned.push_back(std::format(
                "remove {} then reinstall it (clears a swept download "
                "directory)", coordinate));
            continue;
        }

        if (onStep) {
            onStep(std::format(
                "repairing {} — removing and reinstalling to clear a swept "
                "download directory (this may download)", coordinate));
        }

        const RemovalVerifier removalDone =
            [&](const std::string& target, const std::string& version) {
                Config::reload_state();
                const auto current = Config::versions();
                const auto* vi = xvm::get_vinfo(current, target);
                return !(vi && vi->versions.contains(version));
            };
        DependentsProvider dependentsOf;
        if (catalogForDependents) {
            dependentsOf = dependents_in_(*catalogForDependents);
        }

        RepairPolicy policy;
        policy.client = client;
        // "Can the index supply this package again" -- the same question
        // `probe_reinstallable` asks, asked here with the whole coordinate
        // (namespace included) rather than that helper's bare target@version,
        // because a store-derived finding may be namespaced and `xlings info`
        // resolves the same coordinate grammar `install`/`remove` do.
        const bool reinstallable =
            run(std::format("{} info {}{}", client, coordinate,
                            quiet_suffix())) == 0;
        RepairTask task{
            .kind          = RepairKind::SweptPayload,
            .target        = f.target,
            .version       = f.version,
            .detail        = f.detail,
            .coordinate    = coordinate,
            .reinstallable = reinstallable,
        };
        // Asked of the disk after each rung: the fingerprint is the finding.
        const FindingCheck swept = [dir = f.payloadDir] {
            return !dir.empty() && !xim::swept_payload_marker(dir).empty();
        };
        auto result = repair_one(task, policy, run, removalDone, dependentsOf, swept);
        if (!result.healed) {
            out.failedEntries.emplace_back(f.target, f.version);
            // Same terminal-outcome check repair_payloads_ makes for R3: did
            // `remove --force` actually drop the record while the reinstall
            // meant to follow it failed too.
            if (result.rung == "reinstall" && removalDone
                && removalDone(f.target, f.version)) {
                out.removedNotReinstalled.push_back(coordinate);
                if (!result.dependents.empty()) {
                    std::string names;
                    for (const auto& d : result.dependents) {
                        if (!names.empty()) names += ", ";
                        names += std::format("{}@{}", d.name, d.version);
                    }
                    out.notes.emplace_back(
                        glyph::mark(glyph::failed, "may be broken"),
                        std::format(
                            "{} may be broken -- {} depended on {}, which "
                            "is now gone and could not be put back",
                            names,
                            result.dependents.size() == 1 ? "it" : "they",
                            coordinate));
                }
            }
            out.notes.emplace_back(glyph::mark(glyph::failed, "repair failed"),
                std::format("{} — {}", coordinate,
                    result.note.empty() ? "the finding it covers is still there"
                                        : result.note));
        }
    }
}

// Rebase every occurrence of the old root in one string. True when it changed.
//
// Occurrences, not a prefix: `path` is a bare path, but an alias is a command
// line (`gcc --sysroot=<root>/subos/default`) and an env value can hold a
// list, so the root sits in the middle of the string as often as at the start.
//
// A match only counts when what follows it is not part of a longer NAME. That
// is what keeps `<root>-backup/...` and `<root>.bak` -- directories a user
// makes precisely when they are moving a home around -- from being rewritten
// into a path that was never theirs.
bool rebase_root_(std::string& s, const xvm::HomeRelocation& reloc) {
    if (s.empty() || reloc.oldRoot.empty()) return false;
    const auto& from = reloc.oldRoot;
    const auto& to   = reloc.newRoot;
    bool changed = false;
    std::size_t at = 0;
    while ((at = s.find(from, at)) != std::string::npos) {
        const std::size_t after = at + from.size();
        bool continuesTheName = false;
        if (after < s.size()) {
            const char c = s[after];
            continuesTheName =
                (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        }
        if (continuesTheName) {
            // Resume one character in, not past the replacement that did not
            // happen: advancing by the NEW root's length here would skip a
            // real occurrence whenever the new root is the longer of the two.
            at += 1;
            continue;
        }
        s.replace(at, from.size(), to);
        changed = true;
        at += to.size();
    }
    return changed;
}

// The same, over every string in a JSON document.
bool rebase_json_(nlohmann::json& j, const xvm::HomeRelocation& reloc) {
    bool changed = false;
    if (j.is_string()) {
        auto s = j.get<std::string>();
        if (rebase_root_(s, reloc)) { j = std::move(s); changed = true; }
    } else if (j.is_object() || j.is_array()) {
        for (auto& child : j) changed |= rebase_json_(child, reloc);
    }
    return changed;
}

// Put a symlink back on the current root, atomically.
//
// NOT xvm::place_asset, and the difference is the whole reason this exists:
// place_asset short-circuits on `fs::equivalent(destination, source)`, and a
// home reached through a compensating symlink at the old path makes the stale
// link equivalent to the correct one. Measured on such a home: 866 links still
// naming the old path after a full `--fix`, every one of them "already
// correct" by that test. What is wrong here is the link's TEXT, which
// equivalence cannot see.
bool repoint_link_(const fs::path& link, const fs::path& target) {
    std::error_code ec;
    const auto staging =
        link.parent_path() / (link.filename().string() + ".xlings-new");
    fs::remove(staging, ec);
    ec.clear();
    fs::create_symlink(target, staging, ec);
    if (ec) return false;
    ec.clear();
    fs::rename(staging, link, ec);
    if (ec) {
        fs::remove(staging, ec);
        return false;
    }
    return true;
}

// A home that was moved: put what xlings owns back on the current root.
//
// Runs in phase 1, BEFORE the payload ladder, and that ordering is the point.
// Left to the ladder, a moved home is either a mass re-download (411 broken
// payloads, every one of them present on disk) or a mass deregistration (409
// of those 411 had no reinstall coordinate and went straight to the prune).
// Neither is a repair; both are the consequence of asking about the recorded
// path instead of the payload.
//
// TWO HALVES, and both are needed. Rewriting the records alone leaves 1173
// links pointing at a path that is gone. Re-pointing the links alone leaves
// every record naming it, so the next run diagnoses the same move again.
//
// WHAT IT DOES NOT TOUCH: anything inside a payload. `PT_INTERP` is read
// literally by the kernel, linker scripts name absolute paths, and
// `.xlings-resolution.json` records the directories a build resolved against.
// Those are not xlings's bookkeeping, they are the payload's content, and a
// repair that made the home look clean while the toolchain stayed broken
// would be worse than one that says so. The finding's remedyNote says so.
void repair_relocation_(const DoctorState& st, bool dryRun, RepairReport& out) {
    if (!st.relocation) return;
    const auto& reloc = *st.relocation;
    auto& p = Config::paths();

    if (dryRun) {
        out.planned.push_back(std::format(
            "re-point {} registration(s) and every sysroot link from {} to {}",
            reloc.entries, reloc.oldRoot, reloc.newRoot));
        return;
    }

    // 1. The records.
    {
        auto lock = xvm::acquire_state_lock(p.homeDir);
        if (!lock) {
            out.notes.emplace_back(glyph::mark(glyph::failed, "relocation"),
                std::format("cannot re-point the versions database: {}",
                            lock.error()));
            return;
        }
        Config::reload_state();
        auto& db = Config::versions_mut();
        std::size_t records = 0;
        for (auto& [target, info] : db) {
            for (auto& [version, data] : info.versions) {
                bool touched = false;
                const auto fix = [&](std::string& s) {
                    touched |= rebase_root_(s, reloc);
                };
                fix(data.path);
                fix(data.includedir);
                fix(data.libdir);
                for (auto& alias : data.alias) fix(alias);
                for (auto& [key, value] : data.envs) fix(value);
                if (touched) ++records;
            }
        }
        // A record read by its identity is this home's already; what it says of the old root is its
        // derived path, written again here (reloc.entries counts the records that name it).
        records = std::max(records, reloc.entries);
        if (records > 0) {
            Config::save_versions();
            out.notes.emplace_back(
                glyph::mark(glyph::bullet, "records re-pointed"),
                std::format("{} registration(s): {} → {}", records,
                            reloc.oldRoot, reloc.newRoot));
        }
    }

    // 2. The index caches.
    //
    // Derived data that stores ABSOLUTE recipe paths, so a moved home cannot
    // resolve a single package from its own index -- and that is not a
    // cosmetic staleness: the repair ladder asks the catalog whether a broken
    // entry is reinstallable, gets "no package provides this" for everything,
    // and the prune below is what happens next. Measured with the records
    // fixed but the caches left alone: 45 registrations dropped that the same
    // home, unmoved, repaired by reinstalling 40 of them.
    //
    // `data/xpkgs` is excluded by construction (depth 2, and the payload
    // store is skipped): a payload's own JSON records the paths it was
    // installed with, and those belong to the payload, not to us.
    {
        std::size_t caches = 0;
        std::error_code dec;
        const auto dataDir = p.dataDir;
        std::vector<fs::path> candidates;
        // `std::default_sentinel`, not a default-constructed iterator: libc++
        // gives the filesystem iterators only `operator==(default_sentinel_t)`
        // under C++20, so the two-iterator spelling does not compile on macOS
        // or Windows. Same call the sysroot scan above documents.
        auto collect = [&](const fs::path& dir) {
            std::error_code ec;
            auto it = fs::directory_iterator(dir, ec);
            if (ec) return;
            for (; it != std::default_sentinel; it.increment(ec)) {
                if (ec) break;
                std::error_code fec;
                if (it->is_regular_file(fec)
                    && it->path().extension() == ".json") {
                    candidates.push_back(it->path());
                }
            }
        };
        if (fs::is_directory(dataDir, dec)) {
            collect(dataDir);
            std::error_code ec;
            auto it = fs::directory_iterator(dataDir, ec);
            if (!ec) {
                for (; it != std::default_sentinel; it.increment(ec)) {
                    if (ec) break;
                    std::error_code fec;
                    if (!it->is_directory(fec)) continue;
                    if (it->path().filename() == "xpkgs") continue;
                    collect(it->path());
                }
            }
        }
        for (const auto& file : candidates) {
            std::string text;
            try {
                text = luban::platform::read_file_to_string(file.string());
            } catch (const std::exception&) { continue; }
            if (text.find(reloc.oldRoot) == std::string::npos) continue;
            auto doc = nlohmann::json::parse(text, nullptr, false);
            if (doc.is_discarded()) continue;
            if (!rebase_json_(doc, reloc)) continue;
            try {
                luban::platform::write_string_to_file(file.string(), doc.dump());
                ++caches;
            } catch (const std::exception& e) {
                out.notes.emplace_back(glyph::mark(glyph::failed, "index cache"),
                    std::format("could not re-point {}: {}",
                                Config::display_path(file), e.what()));
            }
        }
        if (caches > 0) {
            out.notes.emplace_back(
                glyph::mark(glyph::bullet, "index re-pointed"),
                std::format("{} index cache(s) named the old path", caches));
        }
    }

    // 3. The subos manifests, and 4. the links -- one walk over every subos.
    //
    // Manifests are rare and real: 1 of 97 subos on the measured home carries
    // an absolute payload path in a `subos_info.envs` value. Rebased through
    // the JSON parser rather than as text, so a Windows document's escaped
    // separators are rewritten as the characters they stand for. An
    // unreadable manifest is left alone -- detection already reports it, and
    // this file's rule is never to rewrite a document it could not read.
    //
    // EVERY subos, not just the active one. Repair elsewhere in this file
    // stays inside the active subos because a second shell may be live in
    // another one, and changing which version is active there would be a
    // decision taken behind someone's back. Re-pointing a link at the same
    // file's new address is not that decision: nothing switches, nothing is
    // chosen -- and the alternative is telling a user with 97 subos to visit
    // each one.
    std::size_t manifests = 0, repointed = 0, failed = 0;
    std::vector<fs::path> subosRoots{p.subosDir};
    {
        std::error_code sec;
        const auto activeRoot = fs::weakly_canonical(p.subosDir, sec);
        for (const auto& name : Config::list_subos_names()) {
            auto root = luban::subos::HomeView{p.homeDir}.instance(name);
            std::error_code rec;
            if (fs::weakly_canonical(root, rec) == activeRoot) continue;
            subosRoots.push_back(std::move(root));
        }
    }

    for (const auto& root : subosRoots) {
        if (auto doc = luban::subos::manifest::read_document(root)) {
            if (rebase_json_(*doc, reloc)) {
                try {
                    luban::platform::write_string_to_file(
                        luban::subos::manifest::config_path(root).string(),
                        doc->dump(2));
                    ++manifests;
                } catch (const std::exception& e) {
                    out.notes.emplace_back(
                        glyph::mark(glyph::failed, "subos manifest"),
                        std::format("could not re-point {}: {}",
                                    Config::display_path(
                                        luban::subos::manifest::config_path(root)),
                                    e.what()));
                }
            }
        }

        for (const auto* sub : {"usr", "etc", "share", "lib", "lib64"}) {
            const auto dir = root / sub;
            std::error_code dec;
            if (!fs::is_directory(dir, dec)) continue;
            auto walker = fs::recursive_directory_iterator(
                dir, fs::directory_options::skip_permission_denied, dec);
            if (dec) continue;
            for (; walker != std::default_sentinel; walker.increment(dec)) {
                if (dec) break;
                if (walker.depth() >= 10) walker.disable_recursion_pending();
                const auto& link = walker->path();
                std::error_code lec;
                // Windows places assets as hard links or copies, so there is
                // no link text to rebase there -- and a hard link survives a
                // move of the tree it lives in, so there is nothing to repair
                // either.
                if (!fs::is_symlink(link, lec)) continue;
                auto target = fs::read_symlink(link, lec);
                if (lec) continue;
                auto rebased = target.string();
                if (!rebase_root_(rebased, reloc)) continue;
                std::error_code tec;
                if (!fs::exists(rebased, tec)) continue;
                if (repoint_link_(link, rebased)) ++repointed;
                else ++failed;
            }
        }
    }

    if (manifests > 0) {
        out.notes.emplace_back(glyph::mark(glyph::bullet, "subos re-pointed"),
            std::format("{} subos manifest(s) named the old path", manifests));
    }
    if (repointed > 0) {
        out.notes.emplace_back(glyph::mark(glyph::bullet, "links re-pointed"),
            std::format("{} sysroot link(s) across {} subos", repointed,
                        subosRoots.size()));
    }
    if (failed > 0) {
        out.notes.emplace_back(glyph::mark(glyph::failed, "links"),
            std::format("{} sysroot link(s) could not be re-pointed", failed));
    }
}

// The last rung: drop a registration that is provably dead.
//
// Runs after the ladder and after a reload, on findings that SURVIVED it. That
// ordering is the whole safety argument -- pruning is not a guess about
// whether an entry could be revived, it is what is left once the attempt to
// revive it has been made and has failed.
//
// Three things have to be true, and re-detection has already established the
// first two:
//   - the payload is gone, or present with nothing runnable in it and no
//     release to anchor. There is nothing to lose that has not already been
//     lost.
//   - the repair ladder ran and the finding is still there.
//   - nothing else in the home still resolves through it. The workspace entry
//     and the installed[] entry go with it, in the same transaction, or the
//     prune would trade a broken payload for a dangling pointer.
//
// What it buys: the eleven `repair skipped` and nine `repair failed` lines on
// the measured home -- entries whose namespace index no longer exists, and
// aliases a foreign platform registered -- stop coming back on every run, and
// the migration marker can finally land.
void prune_dead_registrations_(const DoctorState& st, const Scan& remaining,
                               RepairReport& out) {
    std::vector<std::pair<std::string, std::string>> victims;
    for (const auto& f : remaining.findings) {
        if (f.kind != FindingKind::BrokenPayload) continue;
        // Not if another subos still claims it.
        //
        // A BrokenPayload finding means THIS subos claims the entry; it does
        // not mean this subos is alone. Dropping a version another subos has
        // active turns a broken payload over there into an active pointer at
        // nothing over there -- trading a repairable state for a worse one, in
        // a subos the user is not even in. Caught by the multi-subos e2e,
        // which pruned a version `other` was still using and then exited 0.
        // Not if the payload is present under this home's CURRENT root.
        //
        // "The recorded path does not exist" and "the payload is gone" are
        // two different facts, and this rung used to treat them as one. On a
        // home that had been moved that cost 367 registrations in 42 seconds
        // -- every payload directory still on disk -- and the line it printed
        // about each of them, `its payload is gone and nothing can restore
        // it`, was false in both halves: `xlings install <pkg>@<ver>`
        // restores one in about a second without downloading anything.
        if (const auto* vd = xvm::get_vdata(st.db, f.target, f.version);
            vd && !vd->path.empty()) {
            const auto expanded = xvm::expand_path(vd->path, st.homeStr);
            if (auto here = recoverable_here_(st, expanded); !here.empty()) {
                out.notes.emplace_back(glyph::mark(glyph::failed, "kept"), std::format(
                    "{} — its payload is present at {}; this home was moved "
                    "from {}",
                    xvm::display_coordinate(f.target, f.version),
                    Config::display_path(here), st.relocation->oldRoot));
                continue;
            }
        }

        const auto owner = xvm::subos_ownership(
            st.ws, st.wsInstalled, st.otherSubos, f.target, f.version);
        if (!owner.otherSubos.empty()) {
            std::string list;
            for (const auto& other : owner.otherSubos) {
                if (!list.empty()) list += ", ";
                list += other;
            }
            out.notes.emplace_back(glyph::mark(glyph::failed, "kept"), std::format(
                "{} could not be restored, but subos {} still uses it — "
                "repair or remove it there",
                xvm::display_coordinate(f.target, f.version), list));
            out.failedEntries.emplace_back(f.target, f.version);
            continue;
        }
        victims.emplace_back(f.target, f.version);
    }
    if (victims.empty()) return;

    auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
    if (!lock) {
        out.notes.emplace_back(glyph::mark(glyph::failed, "prune"), std::format(
            "cannot drop dead registrations: {}", lock.error()));
        for (const auto& victim : victims) out.failedEntries.push_back(victim);
        return;
    }
    Config::reload_state();
    auto& db = Config::versions_mut();
    auto& ws = Config::workspace_mut();
    auto& installed = Config::workspace_installed_mut();

    std::size_t dropped = 0;
    for (const auto& [target, version] : victims) {
        if (prune_one_(db, ws, installed, target, version, out,
                       "its payload is gone and nothing can restore it")) {
            ++dropped;
        }
    }
    if (dropped > 0) {
        Config::save_versions();
        Config::save_workspace();
        out.pruned += static_cast<int>(dropped);
    }
}

}  // namespace xlings::xself
