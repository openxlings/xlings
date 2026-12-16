// tests/unit/test_self_repair.cpp — the `self doctor --fix` repair ladder.
//
// The ladder is the part of the repair path that can make a user worse off
// than before (R3 removes a package and then reinstalls it), so it is written
// as a pure decision table over an injected command runner and tested as one.
// Every case below asserts BOTH the verdict and the exact commands run: a
// rung that quietly skipped its work and returned "healed" would otherwise
// pass, which is this codebase's recurring failure shape.
import luban.testkit;
import std;
import xlings.core.xself.repair;
import xlings.core.xself.update;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using xlings::xself::Dependent;
using xlings::xself::RepairKind;
using xlings::xself::RepairPolicy;
using xlings::xself::RepairTask;
using xlings::xself::is_shell_safe_token;
using xlings::xself::migration_hint;
using xlings::xself::probe_reinstallable;
using xlings::xself::repair_one;

namespace {

// Records every command and answers from a scripted list of exit codes.
// Anything past the end of the script is an error rather than a default,
// because "ran one more command than expected" is exactly the bug worth
// catching in a ladder.
struct FakeRunner {
    std::vector<std::string> ran;
    std::vector<int>         codes;
    std::size_t              next { 0 };
    bool                     overran { false };

    int operator()(const std::string& cmd) {
        ran.push_back(cmd);
        if (next >= codes.size()) { overran = true; return 0; }
        return codes[next++];
    }
};

RepairTask task(bool reinstallable = true) {
    return RepairTask{
        .kind          = RepairKind::BrokenPayload,
        .target        = "linux-headers",
        .version       = "5.11.1",
        .detail        = "executable not found",
        .reinstallable = reinstallable,
    };
}

auto runner_of(FakeRunner& f) {
    return [&f](const std::string& cmd) { return f(cmd); };
}

} // namespace

// ---------------------------------------------------------------- R2
UTest SelfRepairLadder__ReRegisterAloneIsEnoughWhenInstallSucceeds{"SelfRepairLadder.ReRegisterAloneIsEnoughWhenInstallSucceeds", [] {
    FakeRunner f{.codes = {0}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f));

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "re-register"));
    expect(fatal(eq(f.ran.size(), 1u)));
    expect(eq(f.ran[0], "xlings install linux-headers@5.11.1 --reconfig -y --no-declare"));
    expect(!static_cast<bool>(f.overran));
}};

// A SweptPayload task must never stop at R2: the payload it describes is
// already registered and on disk (that is the whole reason
// repair_incomplete_ alone cannot fix one -- see doctor.cpp's
// repair_swept_), so an `install` that trivially succeeds there is "already
// installed", not a repair. Verified by the exact command sequence: R2 must
// not even run.
UTest SelfRepairLadder__SweptPayloadSkipsReRegisterAndGoesStraightToRemoveAndInstall{"SelfRepairLadder.SweptPayloadSkipsReRegisterAndGoesStraightToRemoveAndInstall", [] {
    FakeRunner f{.codes = {0, 0}};   // remove ok, install ok -- only two calls
    auto t = task();
    t.kind = RepairKind::SweptPayload;
    auto r = repair_one(t, RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return true;    // really gone
                        });

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(fatal(eq(f.ran.size(), 2u))) << "R2 must not run for a swept payload";
    expect(eq(f.ran[0], "xlings remove linux-headers@5.11.1 --force -y"));
    expect(eq(f.ran[1], "xlings install linux-headers@5.11.1 -y --no-declare"));
}};

// A BrokenPayload task is unaffected: R2 still runs and can still heal on
// its own, exactly as before this kind existed.
UTest SelfRepairLadder__BrokenPayloadStillTriesReRegisterFirst{"SelfRepairLadder.BrokenPayloadStillTriesReRegisterFirst", [] {
    FakeRunner f{.codes = {0}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f));

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "re-register"));
    expect(fatal(eq(f.ran.size(), 1u)));
}};

// "Already installed, configuration current" exits 0 and changes nothing.
// Taken at its word, doctor reported the finding healed and met it again on
// the next pass. The rung is judged by the finding, not by the exit code.
UTest SelfRepairLadder__AReRegisterThatLeavesTheFindingFallsThroughToReinstall{"SelfRepairLadder.AReRegisterThatLeavesTheFindingFallsThroughToReinstall", tag{"area:self"}, clause{"DOCTOR-LADDER"}, [] {
    FakeRunner f{.codes = {0, 0, 0}};
    int asked = 0;
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f), nullptr, nullptr,
                        [&] { return ++asked == 1; });   // still there after R2, gone after R3
    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(fatal(eq(f.ran.size(), 3u)));
    expect(eq(f.ran[0], "xlings install linux-headers@5.11.1 --reconfig -y --no-declare"));
}};

UTest SelfRepairLadder__AFindingThatOutlivesAReinstallBlamesTheCheck{"SelfRepairLadder.AFindingThatOutlivesAReinstallBlamesTheCheck", tag{"area:self"}, clause{"DOCTOR-LADDER"}, [] {
    FakeRunner f{.codes = {0, 0, 0}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f), nullptr, nullptr, [] { return true; });
    expect(!static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(ne(r.note.find("the check, not the package"), std::string::npos)) << r.note;
    expect(ne(r.note.find("self doctor --all"), std::string::npos)) << r.note;
}};

// ---------------------------------------------------------------- R3
UTest SelfRepairLadder__FallsBackToRemoveThenInstall{"SelfRepairLadder.FallsBackToRemoveThenInstall", [] {
    FakeRunner f{.codes = {1, 0, 0}};   // install fails, remove ok, install ok
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f));

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(fatal(eq(f.ran.size(), 3u)));
    expect(eq(f.ran[0], "xlings install linux-headers@5.11.1 --reconfig -y --no-declare"));
    expect(eq(f.ran[1], "xlings remove linux-headers@5.11.1 --force -y"));
    expect(eq(f.ran[2], "xlings install linux-headers@5.11.1 -y --no-declare"));
}};

// The outcome that leaves the user worse off than before the repair. It must
// be reported as a failure, must name the rung that did the damage, and must
// hand back the command that finishes the job.
UTest SelfRepairLadder__RemovedButCouldNotReinstallIsLoudAndActionable{"SelfRepairLadder.RemovedButCouldNotReinstallIsLoudAndActionable", [] {
    FakeRunner f{.codes = {1, 0, 1}};   // install fails, remove ok, install fails
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f));

    expect(!static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(ne(r.note.find("REMOVED"), std::string::npos));
    expect(ne(r.note.find("xlings install linux-headers@5.11.1"), std::string::npos));
}};

// `remove`'s exit code is not trusted for control flow (nor for what gets
// reported): 2026.9.12's `remove` withdraws the version DB entry, workspace
// binding and shim BEFORE the recipe's uninstall() hook runs, so a thrown
// hook exits non-zero with the record already gone. Reading that exit code
// as "could not be removed" (as this rung used to) skipped the reinstall a
// genuinely-removed package needed. The verifier, not the exit code, decides
// both whether R3 succeeded and what gets reported.
UTest SelfRepairLadder__RunsInstallEvenWhenRemoveExitsNonZeroAndReportsByVerifier{"SelfRepairLadder.RunsInstallEvenWhenRemoveExitsNonZeroAndReportsByVerifier", [] {
    FakeRunner f{.codes = {1, 1, 0}};   // install fails, remove "fails" (hook), install ok
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return true;    // verifier: really gone
                        });

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(fatal(eq(f.ran.size(), 3u)))
        << "a non-zero exit from remove must not skip the reinstall";
    expect(eq(f.ran[2], "xlings install linux-headers@5.11.1 -y --no-declare"));
}};

// Same non-zero exit from remove, but the verifier says the record is still
// there: reported as "still registered", never as a bare "could not be
// removed" that hides whether the reinstall even ran.
UTest SelfRepairLadder__RemoveExitingNonZeroWithASurvivingRecordIsReportedByTheVerifier{"SelfRepairLadder.RemoveExitingNonZeroWithASurvivingRecordIsReportedByTheVerifier", [] {
    FakeRunner f{.codes = {1, 1, 0}};   // install fails, remove "fails", install ok
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return false;   // verifier: still registered
                        });

    expect(!static_cast<bool>(r.healed));
    expect(fatal(eq(f.ran.size(), 3u)))
        << "the reinstall must still be attempted regardless of remove's exit code";
    expect(ne(r.note.find("still registered"), std::string::npos)) << r.note;
}};

// ------------------------------------------------- destructive-rung gates
UTest SelfRepairLadder__NeverRemovesWhatTheIndexCannotSupplyAgain{"SelfRepairLadder.NeverRemovesWhatTheIndexCannotSupplyAgain", [] {
    FakeRunner f{.codes = {1}};
    auto r = repair_one(task(/*reinstallable=*/false), RepairPolicy{},
                        runner_of(f));

    expect(!static_cast<bool>(r.healed));
    expect(fatal(eq(f.ran.size(), 1u))) << "removal must not be attempted";
    expect(ne(r.note.find("not available from the index"), std::string::npos));
}};

UTest SelfRepairLadder__ReinstallCanBeDisabledWithoutDisablingRepair{"SelfRepairLadder.ReinstallCanBeDisabledWithoutDisablingRepair", [] {
    FakeRunner f{.codes = {1}};
    RepairPolicy p{.allowNetwork = true, .allowReinstall = false};
    auto r = repair_one(task(), p, runner_of(f));

    expect(!static_cast<bool>(r.healed));
    expect(fatal(eq(f.ran.size(), 1u))) << "R2 still runs; only R3 is off";
    expect(ne(r.note.find("not permitted"), std::string::npos));
}};

UTest SelfRepairLadder__ALocalOnlyPassRunsNothing{"SelfRepairLadder.ALocalOnlyPassRunsNothing", [] {
    FakeRunner f{.codes = {0}};
    RepairPolicy p{.allowNetwork = false};
    auto r = repair_one(task(), p, runner_of(f));

    expect(!static_cast<bool>(r.healed));
    expect(eq(r.rung, "none"));
    expect(static_cast<bool>(f.ran.empty()));
}};

// ------------------------------------------- R3 removal actually removed
//
// `xlings remove` exits 0 on a multi-subos home while leaving the record in
// place: it detaches the current subos and keeps the version whenever another
// subos still references it. R3 read that zero as "the entry is gone" and
// reported the version REMOVED -- a claim about the user's disk that was not
// true, made in the one message they are most likely to act on.
UTest SelfRepairLadder__DoesNotClaimRemovalWhenTheRecordSurvives{"SelfRepairLadder.DoesNotClaimRemovalWhenTheRecordSurvives", [] {
    FakeRunner f{.codes = {1, 0, 0}};   // install fails, remove 0, reinstall 0
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return false;   // still registered
                        });

    expect(!static_cast<bool>(r.healed));
    expect(eq(r.note.find("REMOVED"), std::string::npos))
        << "must not claim a removal that did not happen: " << r.note;
    expect(ne(r.note.find("still registered"), std::string::npos));
    expect(ne(r.note.find("another subos"), std::string::npos));
}};

// A remove that exited 0 must ALWAYS be followed by the install, whatever the
// verifier says.
//
// The verifier used to short-circuit here, and that made the ladder perform
// the destructive half of remove-and-reinstall and skip the half that puts it
// back. On a real home it uninstalled a working `musl-gcc`: the recipe names
// targets the release does not own, those are skipped, so the finding's entry
// outlived the removal -- and the ladder read "records survived" as a reason
// not to reinstall the package it had just taken out.
UTest SelfRepairLadder__ReinstallsEvenWhenTheRecordSurvivedRemoval{"SelfRepairLadder.ReinstallsEvenWhenTheRecordSurvivedRemoval", [] {
    FakeRunner f{.codes = {1, 0, 0}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return false;   // still registered
                        });

    expect(fatal(eq(f.ran.size(), 3u))) << "the package was removed and left out";
    expect(eq(f.ran[1], "xlings remove linux-headers@5.11.1 --force -y"));
    expect(eq(f.ran[2], "xlings install linux-headers@5.11.1 -y --no-declare"));
    expect(eq(r.rung, "reinstall"));
}};

// ...and when that reinstall fails, the message is the one that says the user
// is now worse off, not the survivor diagnosis.
UTest SelfRepairLadder__ReportsRemovedWhenTheFollowUpInstallFails{"SelfRepairLadder.ReportsRemovedWhenTheFollowUpInstallFails", [] {
    FakeRunner f{.codes = {1, 0, 1}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return true;
                        });

    expect(!static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(ne(r.note.find("REMOVED but could not reinstall"), std::string::npos)) << r.note;
}};

// F7 (2026.9.12): the terminal, worst-case outcome also names what it may
// have broken. The dependents provider is asked ONLY here -- see the next
// test -- and its answer lands on the result, not folded into `note`'s own
// wording, so a caller can render it however it wants.
UTest SelfRepairLadder__RemovedButCouldNotReinstallNamesItsDependents{"SelfRepairLadder.RemovedButCouldNotReinstallNamesItsDependents", [] {
    FakeRunner f{.codes = {1, 0, 1}};
    bool consulted = false;
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return true;    // really gone
                        },
                        [&](const std::string& target) {
                            consulted = true;
                            expect(eq(target, "linux-headers"));
                            return std::vector<Dependent>{
                                {"gcc", "16.1.0"}, {"binutils", "2.42"}};
                        });

    expect(!static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(fatal(eq(r.dependents.size(), 2u)));
    expect(eq(r.dependents[0].name, "gcc"));
    expect(eq(r.dependents[0].version, "16.1.0"));
    expect(eq(r.dependents[1].name, "binutils"));
    expect(static_cast<bool>(consulted));
}};

// Asked ONLY for that one outcome -- not for a healthy re-register, not for
// a reinstall that actually succeeded, and not for the OTHER `!healed`
// shape ("remove --force did not drop it"). Paying for a dependents lookup
// on every ladder run just to answer a question nobody asked would be the
// wrong trade for what is otherwise a rare, worst-case diagnostic.
UTest SelfRepairLadder__DependentsProviderIsNotConsultedWhenNotNeeded{"SelfRepairLadder.DependentsProviderIsNotConsultedWhenNotNeeded", [] {
    {
        FakeRunner f{.codes = {0}};   // R2 succeeds
        bool consulted = false;
        auto r = repair_one(task(), RepairPolicy{}, runner_of(f), nullptr,
                            [&](const std::string&) {
                                consulted = true;
                                return std::vector<Dependent>{};
                            });
        expect(static_cast<bool>(r.healed));
        expect(!static_cast<bool>(consulted)) << "re-register alone healed it";
        expect(static_cast<bool>(r.dependents.empty()));
    }
    {
        FakeRunner f{.codes = {1, 0, 0}};   // R3 reinstall succeeds
        bool consulted = false;
        auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                            [](const std::string&, const std::string&) {
                                return true;    // really gone, and put back
                            },
                            [&](const std::string&) {
                                consulted = true;
                                return std::vector<Dependent>{};
                            });
        expect(static_cast<bool>(r.healed));
        expect(!static_cast<bool>(consulted)) << "the reinstall succeeded; nothing broke";
        expect(static_cast<bool>(r.dependents.empty()));
    }
    {
        // "remove --force did not drop it", and the reinstall that followed
        // happened to succeed anyway -- rung "reinstall", !healed (see
        // ReinstallsEvenWhenTheRecordSurvivedRemoval above), but NOT the
        // removed-for-real outcome this provider is about: the record
        // survived, so nothing was actually removed.
        FakeRunner f{.codes = {1, 0, 0}};
        bool consulted = false;
        auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                            [](const std::string&, const std::string&) {
                                return false;   // still registered
                            },
                            [&](const std::string&) {
                                consulted = true;
                                return std::vector<Dependent>{};
                            });
        expect(!static_cast<bool>(r.healed));
        expect(eq(r.rung, "reinstall"));
        expect(!static_cast<bool>(consulted)) << "the record survived; nothing was removed";
        expect(static_cast<bool>(r.dependents.empty()));
    }
}};

// A caller that supplies nothing gets the old behaviour: no dependents, no
// crash from an unset std::function. This is what every OTHER test above
// (written before this provider existed) already relies on.
UTest SelfRepairLadder__NoDependentsProviderMeansNoDependentsReported{"SelfRepairLadder.NoDependentsProviderMeansNoDependentsReported", [] {
    FakeRunner f{.codes = {1, 0, 1}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string&, const std::string&) {
                            return true;
                        });
    expect(!static_cast<bool>(r.healed));
    expect(static_cast<bool>(r.dependents.empty()));
}};

UTest SelfRepairLadder__ProceedsWhenTheVerifierConfirmsTheRemoval{"SelfRepairLadder.ProceedsWhenTheVerifierConfirmsTheRemoval", [] {
    FakeRunner f{.codes = {1, 0, 0}};
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [](const std::string& t, const std::string& v) {
                            expect(eq(t, "linux-headers"));
                            expect(eq(v, "5.11.1"));
                            return true;    // really gone
                        });

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "reinstall"));
    expect(fatal(eq(f.ran.size(), 3u)));
}};

// The verifier only ever runs after a removal, so a repair that never reaches
// R3 must not pay for it -- and, more importantly, a caller passing one must
// not change what R2 does.
UTest SelfRepairLadder__VerifierIsNotConsultedWhenReRegisterSucceeds{"SelfRepairLadder.VerifierIsNotConsultedWhenReRegisterSucceeds", [] {
    FakeRunner f{.codes = {0}};
    bool consulted = false;
    auto r = repair_one(task(), RepairPolicy{}, runner_of(f),
                        [&](const std::string&, const std::string&) {
                            consulted = true;
                            return true;
                        });

    expect(static_cast<bool>(r.healed));
    expect(eq(r.rung, "re-register"));
    expect(!static_cast<bool>(consulted));
}};

// ---------------------------------------------------------------- shell safety

// Names come from the versions DB, which recipes write, and the ladder builds
// command lines for std::system. A metacharacter here is not a repair case.
UTest SelfRepairLadder__RefusesNamesThatAreNotSafeForAShell{"SelfRepairLadder.RefusesNamesThatAreNotSafeForAShell", [] {
    for (const auto& bad : {"gcc; rm -rf /", "gcc$(id)", "gcc`id`",
                            "gcc|tee", "gcc&", "gcc>out", "a b", "-rf"}) {
        FakeRunner f{.codes = {0}};
        auto t = task();
        t.target = bad;
        auto r = repair_one(t, RepairPolicy{}, runner_of(f));

        expect(!static_cast<bool>(r.healed)) << bad;
        expect(static_cast<bool>(f.ran.empty())) << "ran a command for: " << bad;
        expect(ne(r.note.find("not safe"), std::string::npos)) << bad;
    }
}};

UTest SelfRepairLadder__RefusesVersionsThatAreNotSafeForAShell{"SelfRepairLadder.RefusesVersionsThatAreNotSafeForAShell", [] {
    FakeRunner f{.codes = {0}};
    auto t = task();
    t.version = "1.0; touch /tmp/pwned";
    auto r = repair_one(t, RepairPolicy{}, runner_of(f));

    expect(!static_cast<bool>(r.healed));
    expect(static_cast<bool>(f.ran.empty()));
}};

// ------------------------------------------------- which client runs it

// The ladder must be driven by the client that decided what to repair, not by
// whatever `xlings` happens to resolve to on PATH. They differ whenever doctor
// was started by absolute path -- which is exactly how the upgrade simulation
// runs a candidate build, so the released client on PATH would otherwise be
// the one doing the work.
UTest SelfRepairLadder__UsesTheInjectedClientPathForEveryRung{"SelfRepairLadder.UsesTheInjectedClientPathForEveryRung", [] {
    FakeRunner f{.codes = {1, 0, 0}};   // force all three commands
    RepairPolicy p;
    p.client = "/opt/xlings/bin/xlings";
    auto r = repair_one(task(), p, runner_of(f));

    expect(static_cast<bool>(r.healed));
    expect(fatal(eq(f.ran.size(), 3u)));
    for (const auto& cmd : f.ran) {
        expect(eq(cmd.rfind("/opt/xlings/bin/xlings ", 0), 0u))
            << "rung did not use the injected client: " << cmd;
    }
}};

UTest SelfRepairProbe__UsesTheInjectedClientToo{"SelfRepairProbe.UsesTheInjectedClientToo", [] {
    FakeRunner f{.codes = {0}};
    expect(static_cast<bool>(probe_reinstallable("llvm", "20.1.7", runner_of(f),
                                    "/opt/xlings/bin/xlings")));
    expect(fatal(eq(f.ran.size(), 1u)));
    expect(eq(f.ran[0].rfind("/opt/xlings/bin/xlings info llvm@20.1.7", 0), 0u));
}};

// ---------------------------------------------------------------- probe
UTest SelfRepairProbe__ReinstallabilityComesFromInfoNotFromInstallsExitCode{"SelfRepairProbe.ReinstallabilityComesFromInfoNotFromInstallsExitCode", [] {
    FakeRunner ok{.codes = {0}};
    expect(static_cast<bool>(probe_reinstallable("llvm", "20.1.7", runner_of(ok))));
    expect(fatal(eq(ok.ran.size(), 1u)));
    expect(ne(ok.ran[0].find("xlings info llvm@20.1.7"), std::string::npos));
    // The probe's output must not land in doctor's report.
    expect(ne(ok.ran[0].find(">"), std::string::npos));

    FakeRunner absent{.codes = {1}};
    expect(!static_cast<bool>(probe_reinstallable("nope", "1.0", runner_of(absent))));
}};

UTest SelfRepairProbe__RefusesToProbeUnsafeNames{"SelfRepairProbe.RefusesToProbeUnsafeNames", [] {
    FakeRunner f{.codes = {0}};
    expect(!static_cast<bool>(probe_reinstallable("gcc; id", "1.0", runner_of(f))));
    expect(static_cast<bool>(f.ran.empty()));
}};

// ---------------------------------------------------------------- hint
UTest SelfRepairHint__AppearsOnlyWhenTheRecordedClientDiffers{"SelfRepairHint.AppearsOnlyWhenTheRecordedClientDiffers", [] {
    auto hint = migration_hint("v0.4.69", "2026.7.28.1");
    expect(fatal(static_cast<bool>(hint.has_value())));
    expect(ne(hint->find("0.4.69"), std::string::npos));
    expect(ne(hint->find("2026.7.28.1"), std::string::npos));
    // This is a fact for a doctor report, not a repeat of the command that
    // report is already part of.
    expect(eq(hint->find("--fix"), std::string::npos));
}};

// After a successful --fix stamps the field, the hint has to stop. The `v`
// prefix is written by self install and not by the stamp, so the comparison
// must ignore it or the nag would survive its own cure.
UTest SelfRepairHint__StopsOnceTheVersionsAgree{"SelfRepairHint.StopsOnceTheVersionsAgree", [] {
    expect(!static_cast<bool>(migration_hint("2026.7.28.1", "2026.7.28.1").has_value()));
    expect(!static_cast<bool>(migration_hint("v2026.7.28.1", "2026.7.28.1").has_value()));
    expect(!static_cast<bool>(migration_hint("2026.7.28.1", "v2026.7.28.1").has_value()));
}};

// A home with no recorded version has nothing to compare against; nagging
// about it would be permanent and unactionable.
UTest SelfRepairHint__SaysNothingWhenThereIsNoRecord{"SelfRepairHint.SaysNothingWhenThereIsNoRecord", [] {
    expect(!static_cast<bool>(migration_hint("", "2026.7.28.1").has_value()));
    expect(!static_cast<bool>(migration_hint("v", "2026.7.28.1").has_value()));
}};

UTest SelfRepairShellSafety__AcceptsTheShapesRealPackagesUse{"SelfRepairShellSafety.AcceptsTheShapesRealPackagesUse", [] {
    expect(static_cast<bool>(is_shell_safe_token("gcc")));
    expect(static_cast<bool>(is_shell_safe_token("linux-headers")));
    expect(static_cast<bool>(is_shell_safe_token("libc++.so.1")));
    expect(static_cast<bool>(is_shell_safe_token("xim:llvm")));
    expect(static_cast<bool>(is_shell_safe_token("16.1.0")));
    expect(static_cast<bool>(is_shell_safe_token("glibc-2.39")));
    expect(static_cast<bool>(is_shell_safe_token("2026.7.28.1")));

    expect(!static_cast<bool>(is_shell_safe_token("")));
    expect(!static_cast<bool>(is_shell_safe_token("--yes")));
    expect(!static_cast<bool>(is_shell_safe_token("a\nb")));
}};

// ── `self update` must not report success without updating (#554) ────────
//
// Measured on a real home the day 2026.8.17.1 shipped: `self update` exited 0
// and left the user on 0.4.51. `use xlings latest` resolves WITHIN the
// currently active provider, so a home that ever carried a `local:` build
// keeps re-picking it -- and `use` returns 0 because it did activate
// something.
//
// The rule is about the PROVIDER, not the version. Both directions matter and
// the wrong implementation passes only one of them.
UTest SelfUpdateLanding__ABareVersionIsTheIndexBuild{"SelfUpdateLanding.ABareVersionIsTheIndexBuild", [] {
    expect(static_cast<bool>(xlings::xself::update_landed_on_index_build("2026.8.17.1")));
    expect(static_cast<bool>(xlings::xself::update_landed_on_index_build("0.4.51")));
}};

UTest SelfUpdateLanding__ALocalBuildIsNot{"SelfUpdateLanding.ALocalBuildIsNot", [] {
    expect(!static_cast<bool>(xlings::xself::update_landed_on_index_build("local:0.4.51")));
}};

// Since 2026.9.2.1 version keys are spelled by identity, so an install from
// the default index may record `xim:2026.9.2.1` -- and a sub-index records its
// own namespace. Both ARE index builds. Judging them by "has a colon" reported
// a successful upgrade as "nothing was upgraded" on a real home (#579).
UTest SelfUpdateLanding__ANamespacedIndexBuildStillIs{"SelfUpdateLanding.ANamespacedIndexBuildStillIs", [] {
    expect(static_cast<bool>(xlings::xself::update_landed_on_index_build("xim:2026.9.2.1")));
    expect(static_cast<bool>(xlings::xself::update_landed_on_index_build("scode:1.0")));
}};

// The false positive that the obvious implementation ships with: an
// already-current home changes nothing, and that is success. A check on "did
// the version move" fails every no-op update.
UTest SelfUpdateLanding__AnAlreadyCurrentHomeIsNotAFailure{"SelfUpdateLanding.AnAlreadyCurrentHomeIsNotAFailure", [] {
    expect(static_cast<bool>(xlings::xself::update_landed_on_index_build("2026.8.17.1")))
        << "running `self update` twice must not start failing the second time";
}};

// No observation is not a verdict -- the same rule entry_binary::version_of
// follows. A workspace that records no active version has a different defect,
// and this command must not claim to have diagnosed it.
UTest SelfUpdateLanding__NoRecordedActiveVersionIsNotAVerdict{"SelfUpdateLanding.NoRecordedActiveVersionIsNotAVerdict", [] {
    expect(static_cast<bool>(xlings::xself::update_landed_on_index_build("")));
}};
