// self doctor's repairs of the scope, the home layout, its state and the other SubOSes (split from
// doctor.cpp by responsibility).
module xlings.core.xself.doctor;

import xlings.home.format;
import xlings.store;
import xlings.core.xself.upgrade;
import std;
import xlings.core.state.selection;
import xlings.core.state.store;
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
import luban.subos.home_view;

namespace xlings::xself {

namespace glyph = mcpplibs::cliui::glyph;

// Everything below the payload layer: shims and pure state-file edits. All of
// it is local, none of it can fail halfway in a way the user has to unpick.
// What the versions DB says this sysroot link should point at, or empty.
//
// Asked of the DB, never derived from the link's current target. On the
// measured freetype case the link named a directory the payload does not have
// while the record was correct all along -- reading the broken pointer to
// decide where to re-point it would have preserved the break and called it a
// repair. The DB is the only party that knows what a placement was supposed
// to be.
//
// Matching is by DESTINATION name, which is what a placed link is named
// (`library_placement().name`), and only among versions this subos has
// active: an inactive version's library is deliberately not in the sysroot,
// so re-pointing at one would install a library `use` never asked for.
std::string sysroot_link_source_(const DoctorState& st,
                                 const std::filesystem::path& link) {
    const auto wanted = link.filename().string();
    if (wanted.empty()) return {};
    // All matches, not the first: one destination name reachable from two
    // active entries is a question with two answers, and picking either would
    // be a confident wrong repair -- the shape everything else in this change
    // exists to remove. Measured on a real home: 95 active library entries,
    // zero contested names, so refusing costs nothing that happens.
    std::vector<std::string> sources;
    for (const auto& [target, info] : st.db) {
        const auto wit = st.ws.find(target);
        if (wit == st.ws.end()) continue;          // nothing active here
        const auto& active = wit->second;
        const auto vit = info.versions.find(active);
        if (vit == info.versions.end()) continue;
        if (xvm::effective_kind(info, vit->second) != "lib") continue;
        const auto placement =
            xvm::library_placement(st.db, target, active, st.homeStr);
        if (placement.empty() || placement.name != wanted) continue;
        sources.push_back(placement.source);
    }
    std::error_code ec;
    if (sources.size() == 1) {
        if (std::filesystem::exists(sources.front(), ec)) return sources.front();
        // The DB knows the source and names the root this home used to be at.
        // Asking only the recorded path is what turned a moved home's whole
        // library farm into "nothing can say where this belongs" and deleted
        // it -- 1173 links on the measured home, every target present under
        // the new root.
        if (auto here = recoverable_here_(st, sources.front()); !here.empty()) {
            return here;
        }
    }

    // Nothing in the DB claims this destination -- `files` assets are keyed by
    // fileDst rather than by library name, so a header link never matches the
    // loop above. The link itself still carries an answer: where it points,
    // translated to the current root.
    if (st.relocation) {
        ec.clear();
        auto target = std::filesystem::read_symlink(link, ec);
        if (!ec) {
            if (auto here = recoverable_here_(st, target.string());
                !here.empty()) {
                return here;
            }
        }
    }
    return {};
}

// `dryRun` is a MODE of this function, not a second function that predicts
// it.
//
// `--fix --dry-run` used to skip repair_local_ entirely, so it planned the
// payload ladder and said nothing about the local repairs -- on a moved home
// it announced `411 action(s) planned` and the real run then deleted 1173
// sysroot links on top of them. A preview that omits the destructive half is
// worse than no preview: it is read as reassurance. Threading the mode through
// the same branches is what keeps the plan and the act from drifting, which is
// this file's oldest bug shape.
void repair_local_(const DoctorState& st, const Scan& scan,
                   RepairReport& out, bool dryRun) {
    auto& p = Config::paths();
    const auto note = [&](std::string label, std::string text) {
        out.notes.emplace_back(std::move(label), std::move(text));
    };
    const auto plan = [&](std::string what) {
        out.planned.push_back(std::move(what));
    };
    // An action note describes something that happened. Under `--dry-run` the
    // manifest block still walks its rules to decide whether it WOULD write,
    // and printing its notes there would report actions nobody took -- the
    // same defect as the past-tense prune wording, one branch over.
    const auto actionNote = [&](std::string label, std::string text) {
        if (dryRun) return;
        out.notes.emplace_back(std::move(label), std::move(text));
    };

    // Subos manifest repairs. Driven by the findings detection produced, not
    // by a second reading of the rules -- so what `--fix` touches is exactly
    // what was reported.
    {
        namespace mf = luban::subos::manifest;
        const bool wantsBlock = std::ranges::any_of(
            scan.findings, [](const Finding& f) {
                return f.kind == FindingKind::SubosManifest
                       && f.remedy == "xlings self doctor --fix";
            });
        std::vector<std::string> orphans;
        for (const auto& f : scan.findings)
            if (f.kind == FindingKind::SubosEnvOrphan) orphans.push_back(f.version);

        // A runtime declaration that contradicts what this subos actually runs.
        // Keyed on the finding, and the adopted value is read back through the
        // same `observed_runtime` the detection used, so the repairer cannot
        // decide something the reporter did not say.
        //
        // Only the Error shape is adopted: a declaration with NO active runtime
        // is a cold intent (`subos new --runtime X` before installing X), and
        // overwriting that would undo a decision someone took.
        std::string adoptRuntime;
        for (const auto& f : scan.findings) {
            if (f.kind != FindingKind::SubosRuntimeMissing) continue;
            if (f.level != FindingLevel::Error) continue;
            if (!f.remedy.starts_with("xlings self doctor --fix")) continue;
            adoptRuntime = f.version;   // the declared binding; family only
            break;
        }

        // A contested binding is deliberately NOT repaired here. It is reported
        // precisely because nothing can say which version was meant -- the
        // package has no active version -- and picking the highest, or the
        // newest on disk, would be this codebase's recurring defect rather than
        // a repair: a second answerer invented at the read end. Its remedy is
        // `xlings use`, which makes the choice a decision someone took.

        if (wantsBlock || !orphans.empty() || !adoptRuntime.empty()) {
            auto doc = mf::read_document(p.subosDir);
            nlohmann::json document = doc ? *doc : nlohmann::json::object();
            if (!doc && fs::exists(mf::config_path(p.subosDir))) {
                // Unreadable rather than absent. Detection already said so and
                // offered no `--fix` remedy; do not overwrite it here either.
                note(glyph::mark(glyph::failed, "subos manifest"),
                     std::format("{} is not readable JSON; left untouched",
                                 Config::display_path(
                                     mf::config_path(p.subosDir))));
            } else {
                bool changed = false;
                if (!document.contains("workspace"))
                    document["workspace"] = nlohmann::json::object();
                if (wantsBlock) {
                    // A broken block can still carry a valid runtime binding.
                    // Rewriting with DEFAULT_RUNTIME here used to re-declare
                    // the subos against whatever the current default is — a
                    // repair must not change what the subos IS. Describe, so
                    // an unprovable runtime comes back EMPTY and is written
                    // as an absent key rather than as the default.
                    const auto keptRuntime = mf::runtime_for(
                        p.subosDir, document, mf::Intent::Describe);
                    document[std::string(mf::BLOCK)] = mf::describe_block(
                        p.subosDir, document,
                        std::format("xlings {}", Info::VERSION),
                        luban::platform::host_glibc_version());
                    changed = true;
                    actionNote(glyph::mark(glyph::bullet, "subos manifest"),
                         std::format("described subos '{}' (runtime {})",
                                     p.activeSubos,
                                     keptRuntime.empty()
                                         ? "unknown — nothing here records or "
                                           "serves one"
                                         : keptRuntime));
                }
                if (!adoptRuntime.empty()) {
                    const auto observed = mf::observed_runtime(
                        document, mf::binding_name(adoptRuntime));
                    if (observed.empty()) {
                        note(glyph::mark(glyph::warn, "subos runtime"),
                             std::format("cannot adopt: subos '{}' has no "
                                         "active {} to record",
                                         p.activeSubos,
                                         mf::binding_name(adoptRuntime)));
                    } else if (observed != adoptRuntime) {
                        document[std::string(mf::BLOCK)]["runtime"] = observed;
                        changed = true;
                        actionNote(glyph::mark(glyph::bullet, "subos runtime"),
                             std::format("subos '{}' now declares {} "
                                         "(was {}, never activated here)",
                                         p.activeSubos, observed,
                                         adoptRuntime));
                    }
                }
                for (const auto& binding : orphans) {
                    if (!mf::remove_provider(document, binding)) continue;
                    changed = true;
                    actionNote(glyph::mark(glyph::bullet, "subos env dropped"),
                         std::format("{} is not installed here", binding));
                }

                if (changed && dryRun) {
                    plan(std::format("update {}",
                                     Config::display_path(
                                         mf::config_path(p.subosDir))));
                } else if (changed) {
                    try {
                        luban::platform::write_string_to_file(
                            mf::config_path(p.subosDir).string(),
                            document.dump(2));
                    } catch (const std::exception& e) {
                        note(glyph::mark(glyph::failed, "subos manifest"),
                             std::format("could not write {}: {}",
                                         Config::display_path(
                                             mf::config_path(p.subosDir)),
                                         std::string(e.what())));
                    }
                }
            }
        }
    }

    // Stale shims: one relink pass for the whole home, however many bin
    // directories reported. `repoint_stale_shims` takes the state lock and
    // re-classifies under it, so what it changes is what is stale NOW.
    if (std::ranges::any_of(scan.findings, [](const Finding& f) {
            return f.kind == FindingKind::ShimDispatcherStale;
        })) {
        if (dryRun) {
            plan("re-point outdated shims to bin/xlings");
        } else {
            const auto summary = repoint_stale_shims(p.homeDir);
            if (summary.repointed != 0) {
                note(glyph::mark(glyph::bullet, "shims re-pointed"),
                     std::format("{} to {}", summary.repointed,
                                 Config::display_path(st.xlingsBin)));
            }
            if (summary.refused) {
                note(glyph::mark(glyph::failed, "outdated shims"),
                     "not re-pointed: the state lock is held");
            }
            for (const auto& [path, why] : summary.failed) {
                note(glyph::mark(glyph::failed, "shim repair failed"),
                     std::format("{}: {}", Config::display_path(path), why));
            }
        }
    }

    for (const auto& f : scan.findings) {
        if (f.kind == FindingKind::ShimTableDrift) {
            // Rebuild by applying the diff, not by wiping and recreating.
            //
            // A wipe (what proto's `regen` and pyenv-win's `Rehash` do) leaves
            // a window where PATH resolves nothing, and on Windows one file
            // held open fails the whole pass. A diff touches only what changed
            // and is idempotent, so a partial failure converges next run.
            //
            // Removals are not asked about. A stale entry resolves to nothing
            // in this subos both before and after -- there is no choice to
            // offer -- but they ARE listed, because "nothing happened" and
            // "it worked" must never print the same.
            if (!fs::exists(st.xlingsBin)) continue;

            if (dryRun) {
                auto projects = project_contributions();
                auto diff = plan_shim_table(p.subosDir, st.ws, st.db, projects);
                plan(std::format("rebuild the shim table (+{}, -{})",
                                 diff.toAdd.size(), diff.toRemove.size()));
                continue;
            }

            // Under the home's state lock, and re-planned inside it.
            //
            // The table is DERIVED from the workspace, so a concurrent
            // install writing the workspace between the scan and this repair
            // would have us delete a shim it had just added. The scan's diff
            // is a report; the repair needs its own, computed against state
            // nobody else can be moving. Same shape as `repair_state_`.
            auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
            if (!lock) {
                note(glyph::mark(glyph::failed, "shim table"),
                     std::format("cannot rebuild: {}", lock.error()));
                continue;
            }
            Config::reload_state();
            auto projects = project_contributions();
            auto diff = plan_shim_table(p.subosDir, Config::workspace(),
                                        Config::versions(), projects);
            auto report = apply_shim_table(p.subosDir, diff);
            if (!report.added.empty()) {
                note(glyph::mark(glyph::bullet, "shims created"),
                     join_names_(report.added, 8));
            }
            if (!report.removed.empty()) {
                note(glyph::mark(glyph::bullet, "stale shims removed"),
                     join_names_(report.removed, 8));
            }
            if (!report.repointed.empty()) {
                note(glyph::mark(glyph::bullet, "shims re-pointed"),
                     join_names_(report.repointed, 8));
            }
            for (const auto& [name, why] : report.failed) {
                note(glyph::mark(glyph::failed, "shim repair failed"),
                     std::format("{}: {}", name, why));
            }
        } else if (f.kind == FindingKind::SysrootDangling) {
            // Another subos's link is reported, not removed. A second shell
            // can have that subos active right now, and repairing state out
            // from under it is the multi-subos boundary this codebase keeps
            // everywhere else. The finding carries the exact command.
            if (!f.subos.empty()) continue;
            std::error_code ec;

            // Re-point before deleting.
            //
            // "The target does not exist" is not the same fact as "the target
            // cannot be recovered", and this branch used to treat them as
            // one: every dangling link was deleted. On the measured freetype
            // case that would have thrown away three working placements --
            // the DB knew the correct source the whole time, only the link
            // was stale. Deletion is what you do when nothing can say where
            // the link belongs, not when you have not asked.
            if (auto source = sysroot_link_source_(st, f.shimPath);
                !source.empty()) {
                if (dryRun) {
                    plan(std::format("re-point {} → {}",
                                     Config::display_path(f.shimPath),
                                     Config::display_path(source)));
                    continue;
                }
                auto claims = xvm::materialize::collect_claims(st.db, st.wsInstalled,
                    Config::paths().subosDir, Config::paths().libDir, st.homeStr);
                if (claims) {
                    const auto store = (Config::paths().dataDir / "xpkgs").lexically_normal();
                    const auto payload = [&](fs::path path) {
                        path = path.lexically_normal();
                        while (!path.empty() && path != path.parent_path()) {
                            if (path.parent_path().parent_path() == store) return path;
                            path = path.parent_path();
                        }
                        return fs::path{};
                    };
                    ec.clear();
                    auto old = fs::read_symlink(f.shimPath, ec);
                    if (!ec) {
                        if (old.is_relative()) old = f.shimPath.parent_path() / old;
                        old = old.lexically_normal();
                        const auto owner = payload(source);
                        const bool exists = fs::exists(f.shimPath, ec);
                        if (!ec && !exists && !owner.empty() && payload(old) == owner &&
                            old.filename() == fs::path(source).filename())
                            claims->push_back({old, f.shimPath, false});
                    }
                }
                const auto placed = claims
                    ? xvm::place_asset(source, f.shimPath, *claims)
                    : xvm::MaterializationResult(std::unexpected(claims.error()));
                if (!placed) {
                    note(glyph::mark(glyph::failed, "sysroot repair failed"), placed.error());
                    continue;
                }
                ec.clear();
                if (fs::exists(f.shimPath, ec)) {
                    note(glyph::mark(glyph::bullet, "link repointed"),
                         std::format("{} → {}",
                                     Config::display_path(f.shimPath),
                                     Config::display_path(source)));
                    continue;
                }
                note(glyph::mark(glyph::failed, "sysroot repair failed"),
                     std::format("could not repoint {}",
                                 Config::display_path(f.shimPath)));
                continue;
            }

            // Last guard before a deletion.
            //
            // sysroot_link_source_ above already re-points anything a moved
            // home can recover, so this should be unreachable on a relocated
            // home -- which is exactly why it is here. The two branches used
            // to be one predicate apart and drifted; a deletion that the
            // reporter half of this pair would not have asked for must fail
            // closed, not silently take a file with it.
            ec.clear();
            if (auto target = fs::read_symlink(f.shimPath, ec);
                !ec && !recoverable_here_(st, target.string()).empty()) {
                note(glyph::mark(glyph::failed, "kept"), std::format(
                    "{} points into the path this home was moved from, and "
                    "its target is present here — not deleted",
                    Config::display_path(f.shimPath)));
                continue;
            }

            if (dryRun) {
                plan(std::format("delete dangling link {}",
                                 Config::display_path(f.shimPath)));
                continue;
            }

            // remove(), not remove_all(): the link is being deleted, and if
            // it were somehow followable, remove_all would delete the
            // package payload behind it.
            ec.clear();
            fs::remove(f.shimPath, ec);
            if (!ec) {
                // Same shape the removal path leaves behind. Without this a
                // release that leaked 274 links into `usr/include/glib-2.0/
                // gio/` would be repaired into an empty directory tree, and
                // the next reader would have to decide whether that was
                // deliberate.
                xvm::prune_empty_asset_dirs(f.shimPath, p.subosDir);
                ++out.removedAssets;
                note(glyph::mark(glyph::bullet, "dangling link removed"),
                     Config::display_path(f.shimPath));
            } else {
                note(glyph::mark(glyph::failed, "sysroot repair failed"),
                     std::format("could not remove {}",
                                 Config::display_path(f.shimPath)));
            }
        } else if (f.kind == FindingKind::SysrootMissing) {
            // Place what the active selection says belongs there.
            //
            // The source is re-derived here rather than carried on the
            // finding: between detection and repair the relocation pass may
            // have re-pointed the record, and a repair that used the detected
            // source would place a link into the path this home was moved
            // from. Same reason the shim table re-plans inside its lock.
            const auto lib =
                xvm::library_placement(st.db, f.target, f.version, st.homeStr);
            const auto file =
                xvm::file_placement(st.db, f.target, f.version, st.homeStr);
            const bool isLib =
                !lib.empty() && f.shimPath.filename().string() == lib.name;
            const auto source = isLib ? lib.source : file.source;
            if (source.empty()) continue;
            std::error_code sec;
            if (!fs::exists(source, sec)) continue;
            if (dryRun) {
                plan(std::format("place {} → {}",
                                 Config::display_path(f.shimPath),
                                 Config::display_path(source)));
                continue;
            }
            const auto claims = xvm::materialize::collect_claims(st.db, st.wsInstalled,
                Config::paths().subosDir, Config::paths().libDir, st.homeStr);
            const auto placed = claims
                ? xvm::place_asset(source, f.shimPath, *claims)
                : xvm::MaterializationResult(std::unexpected(claims.error()));
            if (!placed) {
                note(glyph::mark(glyph::failed, "sysroot repair failed"), placed.error());
                continue;
            }
            std::error_code pec;
            if (fs::exists(f.shimPath, pec)) {
                note(glyph::mark(glyph::bullet, "link placed"),
                     std::format("{} → {}", Config::display_path(f.shimPath),
                                 Config::display_path(source)));
            } else {
                note(glyph::mark(glyph::failed, "sysroot repair failed"),
                     std::format("could not place {}",
                                 Config::display_path(f.shimPath)));
            }
        } else if (f.kind == FindingKind::LegacyAliasShim) {
            if (dryRun) {
                plan(std::format("remove legacy shim {}",
                                 Config::display_path(f.shimPath)));
                continue;
            }
            std::error_code ec;
            fs::remove(f.shimPath, ec);
            if (!ec) {
                note(glyph::mark(glyph::bullet, "shim removed"), Config::display_path(f.shimPath));
            } else {
                note(glyph::mark(glyph::failed, "shim repair failed"), std::format(
                    "could not remove {}", Config::display_path(f.shimPath)));
            }
        }
    }
}

// The three state-file repairs, in an order that matters.
//
// Dangling edges first: they are repairable without guessing, and leaving one
// in place keeps the release it names unresolvable, which would make the
// deactivation pass below see a problem that is really this one. Unregistered
// actives next, for the same reason in reverse: an active pointer into nothing
// makes a release look incoherent when it is merely absent.
// Repairs to the home's own layout that detection named: a second copy of a
// declared sub-index, and a subos config that cannot be parsed. Neither
// touches user data -- the index copy is derived, and the subos repair keeps
// the unreadable file and never looks at the home.
void repair_home_layout_(const Scan& scan, bool dryRun, RepairReport& out) {
    auto& p = Config::paths();
    for (const auto& f : scan.findings) {
        if (f.kind == FindingKind::IndexCacheDuplicate) {
            const auto& repos = Config::global_index_repos();
            const auto it = std::ranges::find_if(repos,
                [&](const IndexRepo& r) { return r.name == f.target; });
            if (it == repos.end()) continue;
            const auto legacy = Config::repo_dir_for(*it, false);
            if (dryRun) {
                out.planned.push_back(std::format(
                    "delete {} (a second copy of index '{}')",
                    Config::display_path(legacy), f.target));
                continue;
            }
            const auto size = destructive_log::measure(legacy);
            std::error_code ec;
            fs::remove_all(legacy, ec);  // subos-remove-all-ok: index data, not a subos
            destructive_log::record({
                .op = "index-copy", .path = legacy, .bytes = size.bytes,
                .files = size.files, .confirmedBy = "automatic",
                .detail = ec ? "incomplete: " + ec.message() : std::string{},
            });
            out.notes.emplace_back(
                glyph::mark(ec ? glyph::failed : glyph::done, "index copy"),
                ec ? std::format("could not delete {}: {}",
                                 Config::display_path(legacy), ec.message())
                   : std::format("deleted {} ({})", Config::display_path(legacy),
                                 destructive_log::human_bytes(size.bytes)));
        } else if (f.kind == FindingKind::SubosUnreadable) {
            const auto subos = luban::subos::HomeView{p.homeDir}.instance(f.target);
            // The selection is its own file; without it, the one written for earlier clients says what it was.
            const auto own = state::selection_file(subos);
            std::error_code there;
            const bool ownBroken = fs::exists(own, there) && !home::read_json_for_update(own);
            const auto config = ownBroken ? own : subos / ".xlings.json";
            if (dryRun) {
                out.planned.push_back(std::format(
                    "keep {} as {}.corrupt-<time> and write a fresh one",
                    Config::display_path(config), config.filename().string()));
                continue;
            }
            // ':' is not a filename character on Windows.
            auto stamp = luban::subos::manifest::utc_now_iso();
            std::ranges::replace(stamp, ':', '-');
            const auto kept = config.parent_path() / (config.filename().string() + ".corrupt-" + stamp);
            std::error_code ec;
            fs::rename(config, kept, ec);
            if (!ec && !ownBroken) {
                std::ofstream fresh(config);
                fresh << nlohmann::json{{"workspace", nlohmann::json::object()}}.dump(2)
                      << '\n';
                if (!fresh) ec = std::make_error_code(std::errc::io_error);
            }
            out.notes.emplace_back(
                glyph::mark(ec ? glyph::failed : glyph::done, "subos config"),
                ec ? std::format("could not replace {}: {}",
                                 Config::display_path(config), ec.message())
                   : ownBroken ? std::format("subos '{}': the unreadable selection is kept as {}; it is made again of "
                                             "the subos's .xlings.json", f.target, Config::display_path(kept))
                   : std::format("subos '{}': the unreadable config is kept as {}; "
                                 "a fresh one was written (its home was not "
                                 "touched; run `xlings use` for its packages again)",
                                 f.target, Config::display_path(kept)));
        }
    }
}

std::vector<PendingStep> upgrade_check() {
    std::vector<PendingStep> out;
    const auto state = load_state_();
    const CoordinateProbe resolvable = [](const xvm::InstallCoordinate&) { return true; };
    const auto scan = detect_(state, resolvable, AuditSelection{});
    for (const auto& f : scan.findings) {
        if (f.level == FindingLevel::Notice || f.remedy.empty()) continue;
        if (std::ranges::any_of(out, [&](const PendingStep& p) { return p.what == f.detail; })) continue;
        out.push_back({f.detail, f.remedy, !f.groupKey.empty() ? f.groupKey : f.remedy});
    }
    return out;
}

void repair_state_(RepairReport& out) {
    const auto note = [&](std::string label, std::string text) {
        out.notes.emplace_back(std::move(label), std::move(text));
    };

    // The home config first: everything below reads it.
    if (!home_health::read(Config::paths().homeDir).found.empty()) {
        auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
        if (!lock) {
            note(glyph::mark(glyph::failed, "home config"), lock.error());
        } else if (auto repaired = home_health::repair(Config::paths().homeDir); !repaired) {
            note(glyph::mark(glyph::failed, "home config"), repaired.error());
        } else {
            note(glyph::mark(glyph::bullet, "home config"),
                 std::format("rebuilt; the file as it was is {}", Config::display_path(repaired->kept)));
            for (const auto& n : repaired->notes) note(glyph::mark(glyph::bullet, "  "), n);
            Config::reload_state();
        }
    }

    // The home's format (xlings.home.format): the same steps the upgrade
    // runs, so the command the upgrade names repairs what it could not.
    {
        const auto format = home::format::run(Config::paths().homeDir, upgrade::format_steps(),
                                              {.from = "doctor", .to = std::string(Info::VERSION)});
        for (const auto& [step, what] : format.done) note(glyph::mark(glyph::bullet, "home layout"), what);
        for (const auto& [step, why] : format.failed)
            note(glyph::mark(glyph::failed, "home layout"), std::format("{}: {}", step, why));
        if (!format.backup.empty())
            note(glyph::mark(glyph::bullet, "home layout"), std::format("the files as they were are kept in {}",
                                                                      Config::display_path(format.backup)));
        // Every instance's routes, as a command acting on it leaves them (design 2026-12-17 D145).
        Config::reload_state();
        for (const auto& [name, why] : rebuild_routes_all())
            note(glyph::mark(glyph::failed, "command routes"), std::format("subos '{}': {}", name, why));
        // The entry moves forward to the selected version's door (design 2026-12-17 D150).
        if (auto moved = advance_entry_to_selection(Config::paths().homeDir); !moved)
            note(glyph::mark(glyph::failed, "entry"), moved.error());
        else if (*moved)
            note(glyph::mark(glyph::bullet, "entry"), "moved forward to the selected version's door");
    }

    // A versions DB file that disagrees with the home config's `versions`
    // field (detect_versions_sources_). The file is DERIVED: removing it
    // hands authority back to the config -- readers fall back to the field,
    // and the next save_versions regenerates the file from the merged
    // truth. Deleting what this home provably derives is not a user-data
    // deletion.
    if (const auto place = state::place_of_home(Config::paths().homeDir); !state::edited(place).empty()) {
        if (std::error_code ec; fs::remove(place.index, ec) && !ec)
            note(glyph::mark(glyph::bullet, "release records"), "read again as they were edited");
        Config::reload_state();
    }
    {
        const auto dbPath = versions_db_path(Config::paths().homeDir);
        std::error_code ec;
        if (fs::is_regular_file(dbPath, ec) && !ec) {
            nlohmann::json dbRoot = nlohmann::json::value_t::discarded;
            try {
                dbRoot = nlohmann::json::parse(
                    luban::platform::read_file_to_string(dbPath.string()),
                    nullptr, false);
            } catch (...) {
            }
            auto doc = read_home_config(Config::paths().homeDir);
            auto field = doc.find("versions");
            auto wrapped = dbRoot.is_object() ? dbRoot.find("versions")
                                              : dbRoot.end();
            if (dbRoot.is_object() && wrapped != dbRoot.end()
                && wrapped->is_object() && field != doc.end()
                && field->is_object() && wrapped->dump() != field->dump()) {
                std::error_code rmEc;
                if (fs::remove(dbPath, rmEc) && !rmEc) {
                    note(glyph::mark(glyph::bullet, "versions file"),
                         std::format("removed stale {} (the home config's "
                                     "versions field stays authoritative)",
                                     Config::display_path(dbPath)));
                    Config::reload_state();
                }
            }
        }
    }

    auto db = Config::versions();
    if (auto pruning = xvm::plan_dangling_edge_pruning(db); !pruning.empty()) {
        auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
        if (!lock) {
            note(glyph::mark(glyph::failed, "binding state"), std::format(
                "cannot drop dangling binding edges: {}", lock.error()));
        } else {
            Config::reload_state();
            auto& mutableDb = Config::versions_mut();
            const auto replanned = xvm::plan_dangling_edge_pruning(mutableDb);
            if (xvm::apply_dangling_edge_pruning(mutableDb, replanned) > 0) {
                Config::save_versions();
                for (const auto& e : replanned.edges) {
                    note(glyph::mark(glyph::bullet, "edge dropped"), std::format(
                        "{} no longer points at unregistered {}",
                        xvm::display_coordinate(e.target, e.version),
                        xvm::display_coordinate(e.peerTarget, e.peerVersion)));
                }
            }
        }
    }

    // Twin records: one version registered under two spellings of its key.
    //
    // The record carrying the binding group stays, the other goes, and every
    // subos that named the loser is pointed at the winner. EVERY subos, not
    // just this one: the version database is shared by all of them, so a
    // reference left behind in another subos would dangle the moment the
    // record is gone -- and the rename changes nothing about what that subos
    // runs, since both keys name the same payload.
    db = Config::versions();
    if (auto merges = xvm::plan_twin_merges(db); !merges.empty()) {
        auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
        if (!lock) {
            note(glyph::mark(glyph::failed, "duplicate version key"), std::format(
                "cannot merge duplicate version keys: {}", lock.error()));
        } else {
            Config::reload_state();
            auto& mutableDb = Config::versions_mut();
            const auto replanned = xvm::plan_twin_merges(mutableDb);
            for (const auto& merge : replanned) {
                xvm::apply_twin_merge_to_workspace(
                    Config::workspace_mut(),
                    Config::workspace_installed_mut(), merge);
                xvm::apply_twin_merge_to_db(mutableDb, merge);
                note(glyph::mark(glyph::bullet, "merged"), std::format(
                    "{} folded into {}",
                    xvm::display_coordinate(merge.target, merge.loser),
                    xvm::display_coordinate(merge.target, merge.winner)));
            }
            if (!replanned.empty()) {
                Config::save_versions();
                Config::save_workspace();
                // The other subos, through their own files. The current one
                // was just written, so re-reading it changes nothing.
                for (const auto& snapshot :
                         profile::load_subos_snapshots(Config::paths().homeDir)) {
                    auto workspace = snapshot.workspace;
                    std::size_t changed = 0;
                    for (const auto& merge : replanned) {
                        changed += xvm::apply_twin_merge_to_workspace(
                            workspace.active, workspace.installed, merge);
                    }
                    if (changed == 0) continue;
                    if (!profile::save_subos_workspace(Config::paths().homeDir, snapshot.dir, workspace)) {
                        note(glyph::mark(glyph::failed, "duplicate version key"),
                             std::format(
                                 "could not rewrite the state file of subos "
                                 "'{}'; it still names a merged record",
                                 snapshot.name));
                        continue;
                    }
                    note(glyph::mark(glyph::bullet, "merged"), std::format(
                        "{}: {} reference(s) moved to the surviving record",
                        snapshot.name, changed));
                }
            }
        }
    }

    // Baked subos paths. Rewritten to `<home>/subos/current`, NOT to the
    // subos this run happens to resolve to.
    //
    // Rewriting to the active subos only moved the pin: the record went on
    // naming one concrete subos, so the very next `doctor` in a different one
    // reported it again, and `--fix` could never clear its own finding.
    // `current` is the symlink `self init` creates and `subos use --global`
    // maintains, so the repaired record is correct from every subos at once --
    // and exec-time normalization still substitutes the truly active
    // directory, including under XLINGS_ACTIVE_SUBOS and project subos, where
    // a symlink cannot follow.
    {
        const auto homeStr = Config::paths().homeDir.string();
        const auto has_baked = [&](const xvm::VersionDB& src) {
            if (homeStr.empty()) return false;
            for (const auto& [name, vinfo] : src) {
                for (const auto& [version, vdata] : vinfo.versions) {
                    if (!vdata.alias.empty()
                        && xvm::pin_subos_paths(vdata.alias[0], homeStr)
                               != vdata.alias[0]) {
                        return true;
                    }
                    for (const auto& [k, v] : vdata.envs) {
                        if (xvm::pin_subos_paths(v, homeStr) != v) return true;
                    }
                }
            }
            return false;
        };
        if (has_baked(Config::versions())) {
            auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
            if (!lock) {
                note(glyph::mark(glyph::failed, "subos path"), std::format(
                    "cannot rewrite install-time subos paths: {}",
                    lock.error()));
            } else {
                Config::reload_state();
                auto& mutableDb = Config::versions_mut();
                std::size_t rewritten = 0;
                for (auto& [name, vinfo] : mutableDb) {
                    for (auto& [version, vdata] : vinfo.versions) {
                        bool touched = false;
                        // The real migration: the concrete subos becomes the
                        // placeholder, so the finding disappears instead of
                        // moving to whichever subos ran doctor. Rewriting it
                        // to another subos -- including `current` -- would
                        // leave a subos path in a shared database, and the
                        // next run would be right to report it again.
                        for (auto& a : vdata.alias) {
                            auto fixed = xvm::pin_subos_paths(a, homeStr);
                            if (fixed != a) { a = std::move(fixed); touched = true; }
                        }
                        // Envs get the same treatment, which they could not
                        // when this was a flag: the defect is a property of
                        // the value, not of any particular argument syntax.
                        for (auto& [k, v] : vdata.envs) {
                            auto fixed = xvm::pin_subos_paths(v, homeStr);
                            if (fixed != v) { v = std::move(fixed); touched = true; }
                        }
                        if (touched) {
                            ++rewritten;
                            note(glyph::mark(glyph::bullet, "subos path"),
                                 std::format(
                                     "{} no longer records a subos",
                                     xvm::display_coordinate(name, version)));
                        }
                    }
                }
                if (rewritten > 0) Config::save_versions();
            }
        }
    }

    // This subos's references into nothing: an active version, or an
    // installed[] entry, the shared database has no registration for. The
    // same function every metadata transaction normalizes its candidate with
    // (xvm::plan_scope_reference_repair, mcpp design 2026-10-17 X2/X3), so
    // what --fix drops here is exactly what an install would have dropped.
    db = Config::versions();
    auto ws = Config::own_workspace();
    if (auto stale = xvm::plan_scope_reference_repair(db, ws, Config::workspace_installed());
        !stale.deactivate.empty() || !stale.dropInstalled.empty()) {
        auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
        if (!lock) {
            note(glyph::mark(glyph::failed, "binding state"), std::format(
                "cannot drop references to unregistered versions: {}", lock.error()));
        } else {
            Config::reload_state();
            const auto replanned = xvm::plan_scope_reference_repair(
                Config::versions(), Config::workspace(), Config::workspace_installed());
            for (const auto& target : replanned.deactivate)
                note(glyph::mark(glyph::bullet, "deactivated"), std::format(
                    "{} was active at a version that is not registered — run "
                    "`xlings use {} <version>` to select one",
                    xvm::display_coordinate(target, Config::workspace().at(target)), target));
            for (const auto& [target, version] : replanned.dropInstalled)
                note(glyph::mark(glyph::bullet, "dropped"), std::format(
                    "{} from this subos: it is not registered",
                    xvm::display_coordinate(target, version)));
            xvm::SubosWorkspace scope{.active = Config::workspace(),
                                      .installed = Config::workspace_installed()};
            if (xvm::apply_subos_metadata_repair(scope, replanned) > 0) {
                Config::workspace_mut() = std::move(scope.active);
                Config::workspace_installed_mut() = std::move(scope.installed);
                Config::save_workspace();
            }
        }
    }

    db = Config::versions();
    ws = Config::own_workspace();
    if (auto plan = xvm::plan_incoherent_deactivation(db, ws);
        !plan.targets.empty()) {
        auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
        if (!lock) {
            note(glyph::mark(glyph::failed, "binding state"), std::format(
                "cannot deactivate incoherent releases: {}", lock.error()));
        } else {
            Config::reload_state();
            auto& mutableWs = Config::workspace_mut();
            std::size_t dropped = 0;
            for (const auto& [target, label] : plan.targets) {
                if (mutableWs.erase(target) == 0) continue;
                ++dropped;
                note(glyph::mark(glyph::bullet, "deactivated"), std::format(
                    "{} (was part of {}) — run `xlings use {} <version>` to "
                    "select a release", target, label, target));
            }
            if (dropped > 0) Config::save_workspace();
        }
    }
}

// Other subos: the deletions doctor could already describe exactly.
//
// Nothing is installed and nothing is chosen. `active` entries pointing at a
// version the shared database does not have are dropped, and `installed[]`
// entries likewise -- both are references into nothing, and both are what the
// report used to hand back as a list of commands for the user to run one subos
// at a time.
void repair_other_subos_(const DoctorState& st, RepairReport& out) {
    auto plan = xvm::plan_subos_metadata_repair(Config::versions(),
                                                st.otherSubos);
    if (plan.empty()) return;

    auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
    if (!lock) {
        out.notes.emplace_back(glyph::mark(glyph::failed, "other subos"), std::format(
            "cannot repair other subos state: {}", lock.error()));
        return;
    }

    for (const auto& entry : plan.entries) {
        const auto snapshotIt = std::ranges::find_if(
            st.otherSnapshots,
            [&](const auto& s) { return s.name == entry.subos; });
        if (snapshotIt == st.otherSnapshots.end()) continue;

        // Re-read: the snapshot was taken before the repairs above ran, and
        // one of them may have rewritten this very file.
        auto fresh = profile::load_subos_snapshots(Config::paths().homeDir);
        const auto freshIt = std::ranges::find_if(
            fresh, [&](const auto& s) { return s.dir == snapshotIt->dir; });
        if (freshIt == fresh.end()) continue;

        auto workspace = freshIt->workspace;
        // Re-PLAN against the re-read file too, not just re-apply the plan
        // made from the scan's snapshot. A repair above may have changed
        // what this file names -- the twin merge moves an `active` from a
        // record it deletes to the record that survives -- and the stale
        // plan, made when the deleted record still existed, would then
        // deactivate a version that is registered. Measured: the merge moved
        // `other` to the surviving record, and this dropped it.
        const auto replanned = xvm::plan_subos_metadata_repair(
            Config::versions(),
            {xvm::SubosRef{
                .subos     = freshIt->name,
                .active    = workspace.active,
                .installed = workspace.installed,
            }});
        if (replanned.empty()) continue;
        const auto& live = replanned.entries.front();
        const auto dropped =
            xvm::apply_subos_metadata_repair(workspace, live);
        if (dropped == 0) continue;
        if (!profile::save_subos_workspace(Config::paths().homeDir, snapshotIt->dir, workspace)) {
            out.notes.emplace_back(glyph::mark(glyph::failed, "other subos"), std::format(
                "could not write the state file of subos '{}'", live.subos));
            continue;
        }
        for (const auto& target : live.deactivate) {
            out.notes.emplace_back(glyph::mark(glyph::bullet, "other subos repaired"), std::format(
                "{}: deactivated '{}' — it named a version that is not "
                "registered; run `xlings subos use {}` then `xlings use {} "
                "<version>` to choose one", live.subos, target,
                live.subos, target));
        }
        for (const auto& [target, version] : live.dropInstalled) {
            out.notes.emplace_back(glyph::mark(glyph::bullet, "other subos repaired"), std::format(
                "{}: dropped stale installed entry {}", live.subos,
                xvm::display_coordinate(target, version)));
        }
    }
}

// A ForeignPayload or OtherSubos finding names a real defect, but repairing
// it means running `xlings install`/`use` against a DIFFERENT subos's
// workspace -- which this process cannot do while it is anchored to the one
// it started in (see the `--subos` override at the top of cmd_doctor).
// Walking every such subos in its own subprocess is how a plain `--fix`
// reaches them without first making the user run `xlings subos use <name>
// && xlings self doctor --fix` by hand -- the remedy 38 findings carried on
// a measured home.
//
// The caller is responsible for not calling this from a process already
// anchored via `--subos`: a child invoked WITH --subos must not walk again,
// or two subprocesses would race to repair each other's findings (and,
// unguarded, never terminate).
// How long a single `self doctor --fix --subos <name>` child may run before
// this process gives up on it.
//
// Nothing bounded this before: `platform::exec`'s `std::system` waits for
// the child to exit, however long that takes, and a child wedged on (say) a
// network stall behind a broken mirror hung the PARENT right along with it
// -- indistinguishable, from the parent's own output, from any other slow
// repair. `XLINGS_LOCK_TIMEOUT` does not help here: that bounds waiting for
// ANOTHER xlings's lock, not waiting for a child THIS process itself
// started and is blocking on.
//
// Env override in seconds, `0` disables the bound entirely (waits forever,
// the pre-existing behaviour) -- the same escape hatch shape
// `XLINGS_LOCK_TIMEOUT` uses, for the same reason: a machine that legitimately
// does long installs must be able to say so.
constexpr std::string_view doctor_child_timeout_env_() {
    return "XLINGS_DOCTOR_CHILD_TIMEOUT";
}

constexpr int default_doctor_child_timeout_seconds_() { return 1800; }  // 30 min

int doctor_child_timeout_seconds_() {
    const auto configured =
        utils::get_env_or_default(std::string(doctor_child_timeout_env_()));
    if (configured.empty()) return default_doctor_child_timeout_seconds_();
    long long seconds = 0;
    const auto* first = configured.data();
    const auto* last = first + configured.size();
    if (auto [ptr, ec] = std::from_chars(first, last, seconds);
        ec == std::errc{} && ptr == last && seconds >= 0) {
        return static_cast<int>(seconds);
    }
    return default_doctor_child_timeout_seconds_();
}

// The kill a bounded child gets past its limit (platform::run_shell_unattended):
// what tells "timed out" apart from the repair's own non-zero exits.
constexpr int child_timed_out_rc_() { return 124; }

void repair_other_subos_walk_(const Scan& scan, const std::string& client,
                              bool dryRun, RepairReport& out,
                              const std::function<void(std::string_view)>& onStep) {
    std::set<std::string> owners;
    for (const auto& f : scan.findings) {
        if ((f.kind == FindingKind::ForeignPayload
             || f.kind == FindingKind::OtherSubos)
            && !f.subos.empty()) {
            owners.insert(f.subos.front());
        }
    }
    for (const auto& name : owners) {
        // Same guard every other shelled-out value in this file gets
        // (client/target/version). A name that fails it is never executed
        // -- reported as a failed subos instead, with a hand-run remedy, so
        // it still gates the exit code and the stamp rather than silently
        // dropping out of the walk. `is_shell_safe_token` refuses a leading
        // '-' too, which is also exactly what would make the CHILD's own
        // `--subos <value>` parser read the name as another flag and fail
        // in some other, more confusing way -- one check covers both.
        if (!is_shell_safe_token(name)) {
            out.failedSubos.emplace_back(name, -1);
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "cross-subos repair skipped"),
                std::format(
                    "subos '{}' — name is not a safe shell token; run "
                    "`xlings subos use {} && xlings self doctor --fix` by "
                    "hand", name, name));
            continue;
        }
        const auto cmd = std::format(
            "{} self doctor --fix --subos {}{}", client, name,
            dryRun ? " --dry-run" : "");
        if (dryRun) {
            out.planned.push_back(std::format("would run {}", cmd));
            continue;
        }
        if (onStep) onStep(std::format(
            "repairing subos {} — running `{}`", name, cmd));

        // Bounded in process (its session on POSIX, a Job Object on
        // Windows): no timeout(1) that would put the child in a process
        // group of its own. Its output goes to a log a failure names.
        const int timeoutSeconds = doctor_child_timeout_seconds_();
        const auto log = Config::paths().homeDir / "logs" / "doctor" / (name + ".log");
        const int rc = run_unattended(
            cmd + logged_suffix(log),
            timeoutSeconds > 0 ? std::optional(std::chrono::seconds(timeoutSeconds)) : std::nullopt);
        if (timeoutSeconds > 0 && rc == child_timed_out_rc_()) {
            // -2: distinct from every real exit code a child can produce on
            // its own (0..127 from a normal exit, 128+signal from one it
            // caught) and from the -1 the shell-safety guard above already
            // uses for "never even run". A caller reading `failedSubos`
            // needs a fourth bucket for "we do not know what state it left
            // things in, because we killed it".
            out.failedSubos.emplace_back(name, -2);
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "cross-subos repair"),
                std::format(
                    "subos '{}' — `{}` timed out after {}s and was ended; its output: {} "
                    "(raise {} first if it is a slow, legitimate install)",
                    name, cmd, timeoutSeconds, log.string(), doctor_child_timeout_env_()));
        } else if (rc == 2) {
            // The child ran unattended (run_unattended) and stopped at a step
            // only a person can answer -- administrator rights, a confirmation.
            out.failedSubos.emplace_back(name, rc);
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "cross-subos repair"),
                std::format("subos '{}' needs an answer only you can give (administrator "
                            "rights or a confirmation); run `xlings subos use {} && "
                            "xlings self doctor --fix` at a terminal", name, name));
        } else if (rc != 0) {
            out.failedSubos.emplace_back(name, rc);
            out.notes.emplace_back(
                glyph::mark(glyph::failed, "cross-subos repair"),
                std::format("subos '{}' — `{}` exited {}; its output: {}",
                            name, cmd, rc, log.string()));
        } else {
            out.notes.emplace_back(
                glyph::mark(glyph::bullet, "other subos repaired"),
                std::format("subos '{}' repaired via `self doctor --fix "
                            "--subos {}`", name, name));
        }
    }
}

// ── the payload ladder ───────────────────────────────────────────────

}  // namespace xlings::xself
