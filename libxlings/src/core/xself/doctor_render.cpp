// self doctor's report: the counts and the rendering of findings and repairs (split from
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
import xlings.core.xim.trust;

namespace xlings::xself {

namespace glyph = mcpplibs::cliui::glyph;

Counts count_(const Scan& scan) {
    Counts c;
    std::set<std::string> aliasTargets;
    std::set<std::string> bakedTargets;
    std::set<std::string> duplicateReleases;
    for (const auto& f : scan.findings) {
        switch (f.kind) {
            // One drifted table is one problem, however many names it
            // covers -- the remedy is the same single command either way.
            // Notice level (stale entries only) must not reach the exit code;
            // see the level choice at the finding site.
            case FindingKind::ShimTableDrift:
                if (f.level != FindingLevel::Notice) ++c.missing;
                break;
            // Never counted: it sets no exit code and asks for nothing. A
            // file that is not ours being left alone is the correct outcome,
            // not a defect.
            case FindingKind::ForeignBinEntry: break;
            case FindingKind::ShimDispatcherStale:
                if (f.level != FindingLevel::Notice) ++c.staleShims;
                break;
            case FindingKind::LegacyAliasShim: ++c.orphans; break;
            case FindingKind::BrokenPayload:   ++c.broken;  break;
            case FindingKind::ForeignPayload:  ++c.foreignPayloads; break;
            case FindingKind::ShimAnchor: ++c.warnings; break;
            // Counted per TARGET, because that is how they are printed. A
            // count that does not match the list is the shape the old summary
            // had -- "broken payloads 1" with nothing in the list to explain
            // it -- and it sends people looking for a line that is not there.
            // An alias that a host command satisfies is a Notice and counts
            // as nothing; one that resolves nowhere is an Error and counts as
            // an issue. They used to be the same warning, which is how a real
            // break stayed invisible inside thirty-four false ones.
            case FindingKind::AliasUnresolved:
                if (f.level != FindingLevel::Error) break;
                if (aliasTargets.insert(f.target).second) ++c.aliasBroken;
                break;
            case FindingKind::ReleaseAnchor:   break;
            case FindingKind::InactiveInstalled: ++c.inactive; break;
            // Per TARGET, matching how they are printed (see render_).
            case FindingKind::SubosPathBaked:
                if (bakedTargets.insert(f.target).second) ++c.warnings;
                break;
            case FindingKind::SysrootDangling: ++c.warnings; break;
            // A declared destination that is not there. Counted as a warning,
            // beside its mirror image: the user's next move is the same
            // command, and one of the two shapes existing without the other
            // is what let 1173 deletions become unobservable.
            case FindingKind::SysrootMissing:  ++c.warnings; break;
            // One fact, one issue. Reaching the exit code matters here more
            // than usual: the symptoms it stands in for are deliberately not
            // reported, so without this a moved home would exit 0.
            case FindingKind::HomeRelocated:   ++c.relocated; break;
            case FindingKind::HomeMarkerMissing: break;
            case FindingKind::BindingState:
                if (f.level != FindingLevel::Notice) ++c.binding;
                break;
            case FindingKind::OtherSubos:      ++c.otherSubos; break;
            case FindingKind::InterpRuntimeDrift:
                // A Notice. The binaries work; this changes no exit code.
                break;
            case FindingKind::LoaderLibcSplit:
            case FindingKind::PayloadForeignMachine:
            case FindingKind::RunnerUnresolved:
            case FindingKind::DeclarationNotSelected:
            case FindingKind::DeclarationNotInstalled:
                // A selection, counted as the binding state is, so it reaches the exit code.
                ++c.binding;
                break;
            case FindingKind::FollowOutsideRange:
                // Counted as broken, so it reaches the exit code. A finding
                // that prints and then exits 0 is how a check gets ignored by
                // every script that wraps it.
                ++c.broken;
                break;
            case FindingKind::NssResolution:
                // Only the failing one counts. The passing case is a Notice
                // that exists to say the cell RAN -- counting it would make a
                // healthy home report a problem, and a cell that cries wolf
                // gets read as noise by the second week.
                if (f.level == FindingLevel::Error) ++c.broken;
                break;
            case FindingKind::SubosDoubleBinding:
                // Counted for the same reason, and for a second one: `healed`
                // is computed as before-minus-after over this count, so an
                // uncounted finding that --fix repairs reports "healed 0" --
                // repair and report disagreeing about whether anything
                // happened.
                ++c.broken;
                break;
            // The three below were Error-level and absent from this switch, so
            // doctor printed `✗ subos env orphan …` and then exited 0. Two
            // consequences, and the second is the quieter one:
            //
            //   1. every script wrapping `xlings self doctor` saw success;
            //   2. `healed` is before-minus-after over this count, so --fix
            //      repairing an orphan reported "healed 0" -- the repairer
            //      acted and the reporter said nothing. That is the
            //      reporter/repairer split this repo has produced three times,
            //      arrived at from the counting side rather than the
            //      predicate side.
            case FindingKind::SubosManifest:
            case FindingKind::SubosEnvOrphan:
            case FindingKind::SubosEnvUnresolved:
                ++c.subos;
                break;
            case FindingKind::SubosEnvConflict:
                ++c.warnings;
                break;
            case FindingKind::SubosRuntimeMissing:
                if (f.level == FindingLevel::Error) ++c.subos;
                else if (f.level == FindingLevel::Warning) ++c.warnings;
                break;
            case FindingKind::SubosRuntimeDrift:
                ++c.warnings;
                break;
            case FindingKind::VersionsDbDivergence:
                // Same bucket as the other drift: dispatch still resolves,
                // just from the older copy of one record.
                ++c.warnings;
                break;
            case FindingKind::HomeConfigUnreadable:
                ++c.subos;
                break;
            case FindingKind::SubosRuntimeUnknown:
                // Counts as nothing, on purpose, and for the reason spelled
                // out on UnverifiedPayload: it reports state we could not
                // observe, not a defect we found. A home whose subos honestly
                // cannot name its libc is not broken -- exiting non-zero over
                // it would train everyone to ignore the command.
                break;
            case FindingKind::IncompletePayload:
                // Counted as broken for both reasons the comment above gives:
                // it must reach the exit code, and `healed` is computed as
                // before-minus-after over this count, so an uncounted finding
                // that --fix repairs reports "healed 0".
                ++c.broken;
                break;
            // Counted the same way and for the same two reasons as
            // IncompletePayload just above.
            case FindingKind::SweptPayload:
                ++c.broken;
                break;
            // A configuration that no longer matches the host: counted like
            // a broken payload, so it reaches the exit code and `healed`.
            case FindingKind::HostFactsChanged:
                ++c.broken;
                break;
            case FindingKind::HostLibCache:
                if (f.level == FindingLevel::Error) ++c.broken;
                else ++c.warnings;
                break;
            case FindingKind::UnverifiedPayload:
                // Counts as nothing, on purpose. It is a Notice about state we
                // could not observe, not a defect we found -- and a home with
                // 29 of them exiting non-zero would train everyone to ignore
                // the command. The line still prints, with the command that
                // settles it.
                break;
            case FindingKind::PolicyClientUnsupported:
                if (f.level == FindingLevel::Error) ++c.subos;
                else ++c.warnings;
                break;
            case FindingKind::EntryBinaryDrift:
                // Counts as nothing either: both shapes it reports are states
                // a user may have chosen on purpose. It must be visible, not
                // fatal.
                break;
            case FindingKind::DuplicateVersionKey:
                // Per RELEASE (groupKey), matching how they are printed; and
                // counted, so that `--fix` merging them reports as healed
                // rather than as "healed 0" with a list of things it did.
                if (duplicateReleases.insert(f.groupKey).second) ++c.binding;
                break;
            // A Warning, not an Error: the unreadable subos is one package's
            // worth of damage, and it must not move the exit code the way an
            // Error-level finding would.
            case FindingKind::SubosUnreadable: ++c.warnings; break;
            case FindingKind::SubosUnregistered: ++c.warnings; break;
            case FindingKind::IndexNameCollision: ++c.warnings; break;
            // Reclaimable space, not a defect: the exit code must not move.
            case FindingKind::IndexCacheDuplicate: break;
        }
    }
    return c;
}

void render_(const Scan& scan, const RepairReport& repair, bool fix,
             bool dryRun, bool verbose, EventStream& stream) {
    nlohmann::json fields = nlohmann::json::array();
    const auto add = [&](std::string_view label, std::string value,
                         bool hl = false) {
        fields.push_back({{"label", std::string(label)},
                          {"value", std::move(value)},
                          {"highlight", hl}});
    };
    // How many of a kind there are, for a reader of the text: a terminal lists each and is spared the sum.
    const auto count = [&](std::string_view label, int n) {
        if (n == 0) return;
        add(label, std::to_string(n));
        fields.back()["count"] = true;
    };
    std::string repairs;   // the command that repairs what is left

    const auto counts = count_(scan);

    // Broken payloads, one line per payload rather than one per program.
    //
    // A missing payload directory takes out every program registered against
    // it. On the measured home that is nine lines for llvm and three each for
    // two virtualbox entries -- twenty lines describing four problems, with
    // twenty remedies of which four were distinct.
    std::map<std::string, std::vector<const Finding*>> payloadGroups;
    std::vector<std::string> groupOrder;
    for (const auto& f : scan.findings) {
        if (f.kind != FindingKind::BrokenPayload
            && f.kind != FindingKind::ForeignPayload) continue;
        auto [it, inserted] = payloadGroups.try_emplace(f.groupKey);
        if (inserted) groupOrder.push_back(f.groupKey);
        it->second.push_back(&f);
    }
    for (const auto& key : groupOrder) {
        const auto& group = payloadGroups.at(key);
        const auto* head = group.front();
        const bool foreign = head->kind == FindingKind::ForeignPayload;
        std::string label = foreign
            ? glyph::mark(glyph::failed,
                          std::format("broken payload [subos: {}]",
                          [&] {
                              std::string list;
                              for (const auto& s : head->subos) {
                                  if (!list.empty()) list += ", ";
                                  list += s;
                              }
                              return list;
                          }()))
            : (std::ranges::any_of(group, [](const Finding* f) {
                   return f->active;
               }) ? glyph::mark(glyph::failed, "broken payload [active]")
                  : glyph::mark(glyph::failed, "broken payload"));

        std::string detail = head->detail;
        if (group.size() > 1) {
            std::string names;
            for (const auto* f : group) {
                if (!names.empty()) names += ", ";
                names += f->target;
            }
            detail += std::format("\n    {} programs from this payload: {}",
                                  group.size(), names);
        }
        add(label, std::move(detail));
        if (!head->remedy.empty()) {
            add("  " + glyph::mark(glyph::remedy, "run"), head->remedy);
            if (!head->remedyNote.empty())
                add("  " + glyph::mark(glyph::note, "note"), head->remedyNote);
        } else if (!scan.probeAvailable) {
            // No catalog was built for this scan -- "no remedy" here is
            // "unknown", not "no package exists". Saying the latter when the
            // index was simply never consulted is the same false negative
            // D1 exists to remove, one level down: the catalog can fail to
            // rebuild (see cmd_doctor) even though it is now always
            // attempted, and that failure must not read as a verdict about
            // the package.
            add("  " + glyph::mark(glyph::note, "no remedy"),
                std::string("index unavailable — could not check whether a "
                            "package provides this entry"));
        } else {
            // No command would help. Saying that is the useful output; a
            // plausible-looking `xlings install <target>` is not.
            // Past tense only when it happened. `--dry-run` sets `fix`
            // too, and this line used to tell a run that changed nothing
            // that the registration "was dropped".
            add("  " + glyph::mark(glyph::note, "no remedy"), fix && !dryRun
                ? std::string("no package provides this entry — the "
                              "registration was dropped")
                : std::string("no package in any index provides this entry; "
                              "`--fix` will drop the registration"));
        }
    }

    // Everything else, in a stable order.
    std::set<std::string> aliasTargetsShown;
    std::map<std::string, int> aliasVersionCount;
    std::set<std::string> bakedTargetsShown;
    std::map<std::string, int> bakedVersionCount;
    // One line per (subos, payload), not per link. A release that leaked left
    // its whole footprint: 274 links for one glib, 98 for one musl, 110 in
    // total on the home this was measured against. Same collapse the alias
    // and baked-path reports use, keyed on the payload instead of the target.
    std::set<std::string> danglingGroupsShown;
    std::map<std::string, int> danglingGroupCount;
    // One line per RELEASE for duplicate keys: an elfutils install registers
    // thirteen targets, and every one of them carries the same pair.
    std::set<std::string> duplicateReleasesShown;
    std::map<std::string, int> duplicateReleaseCount;
    for (const auto& f : scan.findings) {
        // Errors only: the "+N other version(s)" suffix is printed on an
        // error line, so counting notices into it would inflate a number the
        // user cannot see the rest of.
        if (f.kind == FindingKind::AliasUnresolved
            && f.level == FindingLevel::Error) ++aliasVersionCount[f.target];
        else if (f.kind == FindingKind::SubosPathBaked) ++bakedVersionCount[f.target];
        else if (f.kind == FindingKind::SysrootDangling) ++danglingGroupCount[f.groupKey];
        else if (f.kind == FindingKind::DuplicateVersionKey) ++duplicateReleaseCount[f.groupKey];
    }
    for (const auto& f : scan.findings) {
        switch (f.kind) {
            case FindingKind::ShimTableDrift:
                if (f.level == FindingLevel::Notice) {
                    if (verbose) add(glyph::mark(glyph::note, "shim table"), f.detail);
                } else {
                    add(glyph::mark(glyph::failed, "shim table"), f.detail);
                }
                break;
            case FindingKind::ForeignBinEntry:
                if (verbose) add(glyph::mark(glyph::note, "not ours"), f.detail);
                break;
            case FindingKind::ShimDispatcherStale:
                if (f.level == FindingLevel::Notice) {
                    if (!verbose) break;
                    add(glyph::mark(glyph::note, "outdated shim"), f.detail);
                } else {
                    add(glyph::mark(glyph::failed, "outdated shim"), f.detail);
                }
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::LegacyAliasShim:
                add(glyph::mark(glyph::failed, "legacy alias shim"), f.detail); break;
            case FindingKind::InactiveInstalled:
                add(glyph::mark(glyph::failed, "no active version"), f.detail);
                // Printed before the remedy, because it changes what the
                // remedy means: not "run this to fix it" but "run this to
                // choose this package over that one".
                if (!f.conflict.empty()) {
                    add("  " + glyph::mark(glyph::warn, "conflict"),
                        std::format("{} — `--fix` will not choose between "
                                    "them", f.conflict));
                }
                add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::ShimAnchor:
                add(glyph::mark(glyph::warn, "shim anchor"), f.detail); break;
            case FindingKind::AliasUnresolved:
                // One line per TARGET, not per version. The alias is a
                // property of the recipe, so every version of a package
                // registers the same one and reports the same way -- five
                // identical `claude` lines on the measured home. Collapsing
                // the repeats is the fix; hiding the category is not, because
                // a genuinely missing alias binary is the only signal there
                // is.
                //
                // The Notice level is "a host command answers this", which is
                // a portability fact rather than a defect. It is summarised
                // like the other notices and printed only under `--all`, so
                // the Error level -- an alias with nothing to exec anywhere --
                // is the only thing this category shows by default. That is
                // the whole point of splitting it: the error used to be one
                // line among thirty-four identical-looking warnings.
                if (f.level == FindingLevel::Notice) {
                    if (verbose) {
                        add(glyph::mark(glyph::note, "host alias"), f.detail);
                    }
                    break;
                }
                if (verbose || aliasTargetsShown.insert(f.target).second) {
                    add(glyph::mark(glyph::failed, "alias unresolved"), verbose ? f.detail
                        : std::format("{}{}", f.detail,
                            aliasVersionCount.at(f.target) > 1
                                ? std::format("  (+{} other version(s))",
                                              aliasVersionCount.at(f.target) - 1)
                                : std::string{}));
                }
                break;
            case FindingKind::SysrootDangling: {
                if (!verbose && !danglingGroupsShown.insert(f.groupKey).second) {
                    break;
                }
                const auto siblings = danglingGroupCount.at(f.groupKey) - 1;
                add(glyph::mark(glyph::warn, "dangling sysroot link"),
                    verbose || siblings <= 0
                        ? f.detail
                        : std::format("{}\n    +{} more link(s) into the same "
                                      "payload", f.detail, siblings));
                // A link in ANOTHER subos is reported here and repaired
                // there, so the generic "run `xlings self doctor --fix`"
                // footer is wrong for it -- that command, from here, will
                // leave it exactly where it is. Name the one that works.
                if (!f.subos.empty() && !f.remedy.empty()) {
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                    if (!f.remedyNote.empty())
                        add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                }
                break;
            }
            case FindingKind::SysrootMissing:
                add(glyph::mark(glyph::warn, "missing sysroot link"), f.detail);
                break;
            case FindingKind::HomeMarkerMissing:
                add(glyph::mark(glyph::note, "home marker"), f.detail);
                break;
            case FindingKind::HomeRelocated:
                add(glyph::mark(glyph::failed, "home relocated"), f.detail);
                if (!f.remedy.empty()) {
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                }
                if (!f.remedyNote.empty()) {
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                }
                break;
            case FindingKind::SubosPathBaked:
                // One line per TARGET. A single gcc install bakes the path
                // into fourteen registrations (gcc, g++, cc, c++ and the
                // triple-prefixed spellings, times two versions), and
                // fourteen identical lines bury everything else -- the same
                // reason `alias unresolved` collapses.
                if (verbose || bakedTargetsShown.insert(f.target).second) {
                    add(glyph::mark(glyph::warn, "subos path"), verbose
                        ? f.detail
                        : std::format("{}{}", f.detail,
                            bakedVersionCount.at(f.target) > 1
                                ? std::format("  (+{} other registration(s))",
                                              bakedVersionCount.at(f.target) - 1)
                                : std::string{}));
                }
                break;
            case FindingKind::BindingState:
                if (f.level == FindingLevel::Notice) {
                    if (verbose) add(glyph::mark(glyph::note, "binding state"), f.detail);
                } else {
                    add(glyph::mark(glyph::failed, "binding state"), f.detail);
                }
                break;
            case FindingKind::OtherSubos:
                if (verbose || f.level != FindingLevel::Notice) {
                    add(f.level == FindingLevel::Notice ? glyph::mark(glyph::note, "other subos")
                                                        : glyph::mark(glyph::warn, "other subos"),
                        f.detail);
                }
                break;
            case FindingKind::ReleaseAnchor:
                if (verbose) add(glyph::mark(glyph::note, "release anchor"), f.detail);
                break;
            case FindingKind::SubosManifest:
                add(glyph::mark(glyph::failed, "subos manifest"), f.detail);
                // The remedy for an unreadable file is not `--fix`, so it has
                // to be printed rather than left to the generic footer.
                if (!f.remedy.empty() && f.remedy != "xlings self doctor --fix") {
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                    if (!f.remedyNote.empty())
                        add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                }
                break;
            case FindingKind::SubosEnvOrphan:
                add(glyph::mark(glyph::failed, "subos env orphan"), f.detail);
                break;
            case FindingKind::SubosDoubleBinding:
                // Not collapsed into a count: which versions are bound is the
                // finding, and there is at most a handful.
                add(glyph::mark(glyph::failed, "subos double binding"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::SubosEnvUnresolved:
                add(glyph::mark(glyph::failed, "subos env unresolved"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::SubosEnvConflict:
                // Never collapsed into a count, unlike the notice categories:
                // there is one per contested variable, the number is small,
                // and which packages disagree is the whole content.
                add(glyph::mark(glyph::warn, "subos env conflict"), f.detail);
                break;
            case FindingKind::SubosRuntimeMissing:
                if (f.level == FindingLevel::Notice) {
                    if (verbose) add(glyph::mark(glyph::note, "subos runtime"), f.detail);
                    break;
                }
                add(f.level == FindingLevel::Error
                        ? glyph::mark(glyph::failed, "subos runtime")
                        : glyph::mark(glyph::warn, "subos runtime"),
                    f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::SubosRuntimeDrift:
                add(glyph::mark(glyph::warn, "subos runtime drift"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::HomeConfigUnreadable:
                add(glyph::mark(glyph::failed, "home config"), f.detail);
                add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::VersionsDbDivergence:
                add(glyph::mark(glyph::warn, "versions dual-source drift"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::SubosRuntimeUnknown:
                // Always printed, though it counts as nothing.
                //
                // It was behind --verbose until it was tried: doctor inspects
                // the ACTIVE subos and no other, so there is at most ONE of
                // these per run and the "a home with dozens would bury the
                // real findings" worry does not apply. Hidden, it is a notice
                // nobody ever sees -- and it is the one line that explains why
                // a downstream tool is about to degrade.
                add(glyph::mark(glyph::note, "subos runtime"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::InterpRuntimeDrift:
                // No command. The binaries work, and the only thing that
                // would change what they start on is a reinstall the user has
                // to choose. What the reader needs is the list: the note.
                add(glyph::mark(glyph::note, "runtime drift"), f.detail);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::LoaderLibcSplit:
                // Not collapsed into a count, and never abbreviated: the two
                // paths ARE the finding. A reader who gets only "1 problem"
                // has to reproduce the whole investigation this check exists
                // to remove.
                add(glyph::mark(glyph::failed, "loader/libc split"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::FollowOutsideRange:
                add(glyph::mark(glyph::failed, "follows"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::DeclarationNotSelected:
            case FindingKind::DeclarationNotInstalled:
                add(glyph::mark(glyph::failed, "declaration"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::RunnerUnresolved:
                add(glyph::mark(glyph::failed, "runner"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::PayloadForeignMachine:
                add(glyph::mark(glyph::failed, "foreign machine"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::NssResolution:
                add(f.level == FindingLevel::Error
                        ? glyph::mark(glyph::failed, "nss resolution")
                        : glyph::mark(glyph::done, "nss resolution"),
                    f.detail);
                break;
            case FindingKind::IncompletePayload:
                add(glyph::mark(glyph::failed, "incomplete install"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::HostFactsChanged:
                add(glyph::mark(glyph::failed, "host facts changed"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::HostLibCache:
                add(f.level == FindingLevel::Error ? glyph::mark(glyph::failed, "loader cache")
                                                   : glyph::mark(glyph::note, "loader cache"),
                    f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::SweptPayload:
                add(glyph::mark(glyph::failed, "swept payload"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::UnverifiedPayload:
                // Summarised into one counted line when not verbose -- see
                // below. Twenty-nine of these would bury everything else,
                // which is the failure mode the notice-collapsing block
                // downstream was built for.
                if (verbose) {
                    add(glyph::mark(glyph::note, "unverified install"),
                        f.detail);
                    if (!f.remedy.empty())
                        add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                    if (!f.remedyNote.empty())
                        add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                }
                break;
            case FindingKind::PolicyClientUnsupported:
                add(glyph::mark(glyph::failed, "policy client"), f.detail);
                if (!f.remedy.empty()) add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty()) add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::EntryBinaryDrift:
                // Printed in full, always -- NOT collapsed into the notice
                // summary. There are at most two of these, and each one
                // describes the single file every other tool in the home is
                // dispatched through; a collapsed count would say "1 notice"
                // about the fact that explains everything else on the page.
                add(glyph::mark(glyph::note, "entry binary"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::DuplicateVersionKey: {
                if (!verbose
                    && !duplicateReleasesShown.insert(f.groupKey).second) {
                    break;
                }
                const auto siblings = duplicateReleaseCount.at(f.groupKey) - 1;
                add(glyph::mark(glyph::failed, "duplicate version key"),
                    verbose || siblings <= 0
                        ? f.detail
                        : std::format("{}\n    +{} more record(s) of the "
                                      "same release", f.detail, siblings));
                add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            }
            case FindingKind::SubosUnreadable:
                add(glyph::mark(glyph::warn, "subos unreadable"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::SubosUnregistered:
                add(glyph::mark(glyph::warn, "subos unregistered"), f.detail);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            case FindingKind::IndexCacheDuplicate:
                add(glyph::mark(glyph::note, "index copy"), f.detail);
                if (!f.remedy.empty())
                    add("  " + glyph::mark(glyph::remedy, "run"), f.remedy);
                break;
            case FindingKind::IndexNameCollision:
                add(glyph::mark(glyph::warn, "index name"), f.detail);
                if (!f.remedyNote.empty())
                    add("  " + glyph::mark(glyph::note, "note"), f.remedyNote);
                break;
            default: break;
        }
    }

    std::string verdict, notes;   // the same, in one sentence each, for a frontend that shows a healthy home as such
    // Notices that are not defects get one counted line unless asked for.
    // Thirty `release anchor` lines saying "nothing is wrong here" is how the
    // four lines that matter got lost.
    if (!verbose) {
        int anchors = 0, foreignEntries = 0, staleShims = 0, handoffShims = 0;
        int bindingNotices = 0, subosNotices = 0;
        int unverified = 0;
        // Per TARGET, like the warning line it replaced: one package's alias
        // is one fact however many versions of it are registered.
        std::set<std::string> hostAliasTargets;
        for (const auto& f : scan.findings) {
            if (f.kind == FindingKind::UnverifiedPayload) ++unverified;
            else if (f.kind == FindingKind::ReleaseAnchor) ++anchors;
            else if (f.kind == FindingKind::ForeignBinEntry) ++foreignEntries;
            else if (f.kind == FindingKind::ShimDispatcherStale
                     && f.level == FindingLevel::Notice) ++handoffShims;
            else if (f.kind == FindingKind::ShimTableDrift
                     && f.level == FindingLevel::Notice) ++staleShims;
            else if (f.kind == FindingKind::BindingState
                     && f.level == FindingLevel::Notice) ++bindingNotices;
            else if (f.kind == FindingKind::OtherSubos
                     && f.level == FindingLevel::Notice) ++subosNotices;
            else if (f.kind == FindingKind::AliasUnresolved
                     && f.level == FindingLevel::Notice) {
                hostAliasTargets.insert(f.target);
            }
        }
        std::string summary;
        const auto part = [&](int n, std::string_view one, std::string_view many) {
            if (n == 0) return;
            if (!summary.empty()) {
                summary += std::format(" {} ", std::string(glyph::bullet));
            }
            summary += std::format("{} {}", n, n == 1 ? one : many);
        };
        part(anchors, "release anchor", "release anchors");
        part(static_cast<int>(hostAliasTargets.size()), "host alias", "host aliases");
        part(foreignEntries, "file not ours", "files not ours");
        part(staleShims, "stale shim table", "stale shim tables");
        part(handoffShims, "outdated shim dir (hands off)", "outdated shim dirs (hands off)");
        part(bindingNotices, "binding notice", "binding notices");
        part(subosNotices, "other-subos notice", "other-subos notices");
        part(unverified, "unverified install", "unverified installs");
        if (!summary.empty()) {
            add(glyph::mark(glyph::note, "nothing to do"), summary + "  —  `--all` to list them");
            notes = summary + ": nothing to do (--all lists them)";
        }
    }

    // Deduplicated, order preserved.
    //
    // The repair driver calls repair_state_ and repair_local_ three times by
    // design (a re-registration creates state the earlier pass could not have
    // seen), so a condition that persists across passes -- an unwritable
    // manifest on a read-only home -- produced the same line three times and
    // the same "home stamp" line twice. Three identical lines are not three
    // facts.
    {
        std::set<std::pair<std::string, std::string>> shown;
        for (const auto& [label, text] : repair.notes) {
            if (!shown.emplace(label, text).second) continue;
            add(label, text);
        }
    }
    for (const auto& planned : repair.planned) add(glyph::mark(glyph::remedy, "would run"), planned);
    if (dryRun) {
        add("dry run", std::format(
            "{} action(s) planned; nothing was changed",
            repair.planned.size()), true);
    }

    if (counts.issues() == 0 && counts.warnings == 0
        && counts.foreignPayloads == 0 && counts.otherSubos == 0) {
        // Three verdicts, not two: clean, lossy, and broken.
        //
        // A prune DROPS registrations -- the record that a package was ever
        // installed here -- and it is the last rung of the ladder, so by the
        // time it runs there is nothing left to restore. That is a legitimate
        // outcome and it stays legitimate; what was not legitimate is saying
        // "workspace, shims, and payloads are all consistent" about a home
        // that was made consistent by deleting the inconsistent parts.
        // Measured on a home whose payload was genuinely gone: `pruned 1`
        // printed directly above `OK — ... all consistent` (issue #583).
        //
        // The exit code deliberately does NOT move. It answers "does this
        // home still need attention", and after a legitimate prune it does
        // not. Making it non-zero would merge "something was lost" into
        // "something is broken" -- the very conflation this block exists to
        // undo, just pointed the other way.
        if (repair.pruned > 0 || repair.removedAssets > 0) {
            // BOTH losses, not just the one that was noticed first.
            //
            // This block was added for the prune and asked only about it, so
            // a run that deleted 1173 sysroot links -- files, out of the
            // sysroot the compiler reads -- still printed "all consistent"
            // and exited 0. Deleting a file is not a smaller loss than
            // dropping a record of one.
            std::string what;
            if (repair.pruned > 0) {
                what = std::format("{} registration(s) dropped", repair.pruned);
            }
            if (repair.removedAssets > 0) {
                if (!what.empty()) what += " and ";
                what += std::format("{} sysroot link(s) removed",
                                    repair.removedAssets);
            }
            add("status", std::format(
                "{} — nothing here could restore them; the rest of the home "
                "is consistent", what), true);
        } else {
            // The scope it checked (F4, design 2026-12-11 §5.6): a SubOS, or a project over its base.
            const auto scope = Config::subos_scope();
            const auto where = scope.project.empty()
                ? std::format("subos {}", scope.name)
                : std::format("project {} (over {})", Config::display_path(scope.project), scope.base);
            add("status", std::format("OK — {}: workspace, shims, and payloads are all consistent", where), true);
            verdict = std::format("{} is consistent: its workspace, shims and payloads",
                                  scope.project.empty() ? "SubOS " + scope.name : Config::scope_label());
        }
    } else {
        count("missing shims", counts.missing);
        count("orphan shims", counts.orphans);
        count("outdated shims", counts.staleShims);
        count("broken payloads", counts.broken);
        count("subos issues", counts.subos);
        count("binding state", counts.binding);
        count("no active version", counts.inactive);
        count("unresolvable aliases", counts.aliasBroken);
        count("warnings", counts.warnings);
        // Reported apart from the counts above because they are apart from the
        // exit code: they belong to a subos this run is not in.
        if (counts.foreignPayloads > 0)
            add("owned by another subos", std::format(
                "{} in other subos — --fix repairs them there",
                counts.foreignPayloads));
        count("other subos findings", counts.otherSubos);
    }

    // A declaration, a runner and a follow are answered by the command said with each; `--fix` repairs the rest.
    const auto answered = std::ranges::count_if(scan.findings, [](const Finding& f) {
        return f.kind == FindingKind::DeclarationNotSelected || f.kind == FindingKind::DeclarationNotInstalled
            || f.kind == FindingKind::RunnerUnresolved || f.kind == FindingKind::FollowOutsideRange;
    });
    if (fix) {
        count("healed", repair.healed);
        count("pruned", repair.pruned);
        if (counts.issues() > 0)
            add("hint", "some findings remain — see the reasons above", true);
    } else if (counts.issues() > answered || counts.otherSubos > 0) {
        // With outdated shims, `xlings` on PATH IS one of them: the hint has
        // to name the entry binary, or it sends the user to the old client.
        repairs = counts.staleShims > 0 ? entry_command(Config::paths().homeDir, "self doctor --fix") : "xlings self doctor --fix";
        add("hint", std::format("run `{}` to repair", repairs), true);
    }

    // The nudge, for a home the running client has not yet verified. Last
    // field of the same panel rather than a panel of its own: a second panel
    // renders its own (empty) header, which reads as a broken frame rather
    // than a footnote.
    //
    // Gated on `recorded_verified_version() != Info::VERSION`, not on
    // `migration_hint`'s own comparison -- a home the running client has
    // already verified has nothing to report here even if `migration_hint`
    // would otherwise have something to say about the SETUP version, and a
    // successful `--fix` stamping "verifiedBy" is what turns this field off.
    if (auto verified = Config::recorded_verified_version();
        verified != Info::VERSION) {
        if (auto hint = migration_hint(
                Config::recorded_client_version(),
                verified.empty() ? std::string(Info::VERSION) : verified)) {
            add(glyph::mark(glyph::note, "home"), *hint);
        }
    }

    // Where the certificates an HTTPS server is verified by come from, where it is not the system (D309).
    if (const auto roots = xim::trust::source(); roots.from != "system") {
        if (roots.from.empty())
            add("trust roots", "none here: no HTTPS server can be verified; `xlings install ca-certificates`");
        else if (roots.from == "SSL_CERT_FILE")
            add("trust roots", std::format("SSL_CERT_FILE, {}", roots.detail));
        else
            add("trust roots", std::format("{}, of {}; this system has none", roots.from == "xlings" ? "those xlings brings" : roots.from,
                                           roots.detail));
    }

    nlohmann::json payload;
    payload["title"]  = "xlings self doctor";
    payload["fields"] = std::move(fields);
    if (!verdict.empty()) payload["verdict"] = verdict;
    if (!notes.empty()) payload["notes"] = notes;
    if (!repairs.empty()) payload["repairs"] = repairs;
    stream.emit(DataEvent{"info_panel", payload.dump()});
}

}  // namespace xlings::xself
