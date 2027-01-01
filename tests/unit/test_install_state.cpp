// Unit tests for the one answerer to "is this package installed".
//
// Design: .agents/docs/2026-08-11-five-issues-triage-and-plan.md
//
// The question had four answerers reading four sources, and on a real home all
// four disagreed at once. What these tests defend is not "the predicate is
// right" but the two directions it can be wrong in, which have very different
// costs:
//
//   * saying `installed` about a payload that registered nothing is how a
//     graphics stack wired to nothing reported success;
//   * saying `incomplete` about the 86 superseded payloads a normal home
//     accumulates would reinstall them forever.
//
// So most of these tests assert that something is NOT reported -- they are the
// falsification half. A predicate that only ever says "incomplete" would pass
// the interesting-looking tests and fail these.

import std;
import xlings.core.xim.install_state;
import xlings.core.xim.payload;
import xlings.core.xvm.types;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace xim = xlings::xim;
namespace xvm = xlings::xvm;
namespace fs = std::filesystem;

namespace {

fs::path make_temp_root(const std::string& leaf) {
    auto root = fs::temp_directory_path()
              / ("xlings-install-state-" + leaf
                 + luban::testkit::case_slug());
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    return root;
}

// `<store>/xpkgs/<ns>-x-<name>/<version>` -- the layout `installation_state`
// recovers the package identity from. Writing it out rather than composing it
// from a helper is deliberate: the layout IS the contract with
// coordinate_from_payload_path, and a helper shared with the code under test
// would let both drift together.
fs::path payload_dir(const fs::path& home, const std::string& ns,
                     const std::string& name, const std::string& version) {
    auto dir = home / "data" / "xpkgs"
             / (ns.empty() ? name : ns + "-x-" + name) / version;
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

void write_file(const fs::path& p, const std::string& text) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    out << text;
}

// A ledger that references one payload directory, in the shape the real DB
// stores it: a target whose VData.path points into the payload.
xvm::VersionDB ledger_with(const std::string& target,
                           const std::string& versionKey,
                           const fs::path& path) {
    xvm::VersionDB db;
    xvm::VData data;
    data.path = path.string();
    data.kind = "lib";
    xvm::VInfo info;
    info.type = "lib";
    info.versions.emplace(versionKey, std::move(data));
    db.emplace(target, std::move(info));
    return db;
}

}  // namespace

// ── the direction that reports a problem ───────────────────────────────────

// The state that used to be unrecoverable. A hook that fails leaves a payload
// directory behind; every older probe answered "already installed" from that
// directory alone, so the hook never ran again and the failure was permanent.
UTest InstallState__FailedInstallIsIncompleteAndRerunsTheHook{"InstallState.FailedInstallIsIncompleteAndRerunsTheHook", [] {
    const auto home = make_temp_root("failed");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "lib" / "libdemo.so", "partial");
    xim::write_payload_failure_marker(dir, "1.0", "install hook returned false");

    const xim::LedgerIndex ledger(xvm::VersionDB{}, home.string());
    const auto state = xim::installation_state(ledger, "xim", "demo", "1.0", dir);

    expect(static_cast<bool>(state.is_incomplete()));
    expect(static_cast<bool>(state.should_run_install_hook()));
    fs::remove_all(home);
}};

// The marker is of the payload's platform, which its directory names: an unfinished image is unfinished, and not for
// another platform.
UTest InstallState__AFailedInstallOfAnotherPlatformIsIncomplete{"InstallState.AFailedInstallOfAnotherPlatformIsIncomplete", [] {
    const auto home = make_temp_root("failed-openkal");
    const auto dir = payload_dir(home, "xim", "demo", "1.0+openkal");
    write_file(dir / "demo.okb", "partial");
    xim::write_payload_failure_marker(dir, "1.0", "install hook returned false");

    expect(static_cast<bool>(xim::stamped_incomplete(dir)));
    expect(xim::classify_payload_platform(dir) == xim::PayloadPlatform::Host);
    fs::remove_all(home);
}};

// The same failure, with nothing unpacked at all. Both shapes a failed install
// leaves must reach the same verdict, or the retry depends on how far the hook
// got before it died.
UTest InstallState__FailedInstallWithEmptyPayloadIsAlsoIncomplete{"InstallState.FailedInstallWithEmptyPayloadIsAlsoIncomplete", [] {
    const auto home = make_temp_root("failed-empty");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    xim::write_payload_failure_marker(dir, "1.0", "install hook returned false");

    const xim::LedgerIndex ledger(xvm::VersionDB{}, home.string());
    const auto state = xim::installation_state(ledger, "xim", "demo", "1.0", dir);

    expect(static_cast<bool>(state.is_incomplete()));
    // The marker must not make an empty directory look like a payload: that
    // confusion is what made the failure unrecoverable to begin with.
    expect(!static_cast<bool>(state.payloadPresent));
    fs::remove_all(home);
}};

// An install that recorded work it cannot show. This is the graphics stack's
// shape on a real home: stamp present, `installed` reported, ledger empty.
UTest InstallState__StampClaimingRegistrationsTheLedgerLacksIsIncomplete{"InstallState.StampClaimingRegistrationsTheLedgerLacksIsIncomplete", [] {
    const auto home = make_temp_root("claimed");
    const auto dir = payload_dir(home, "xim", "libglvnd", "1.7.0.1");
    write_file(dir / "lib" / "libGLX.so.0", "payload");
    xim::write_payload_stamp(dir, "1.7.0.1", /*registered=*/12);

    const xim::LedgerIndex ledger(xvm::VersionDB{}, home.string());
    const auto state =
        xim::installation_state(ledger, "xim", "libglvnd", "1.7.0.1", dir);

    expect(static_cast<bool>(state.is_incomplete()));
    expect(eq(state.stampedRegistrations, 12));
    fs::remove_all(home);
}};

// The other direction of divergence: records naming files that are gone.
UTest InstallState__LedgerWithoutPayloadIsIncomplete{"InstallState.LedgerWithoutPayloadIsIncomplete", [] {
    const auto home = make_temp_root("no-payload");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    const auto db = ledger_with("libdemo.so", "1.0", dir);

    const xim::LedgerIndex ledger(db, home.string());
    const auto state = xim::installation_state(ledger, "xim", "demo", "1.0", dir);

    expect(static_cast<bool>(state.is_incomplete()));
    fs::remove_all(home);
}};

// ── the direction that must stay quiet ─────────────────────────────────────

// 86 payloads on the home this was written against are superseded versions
// whose ledger entry a newer install replaced: `linux-headers` with a full
// include tree, twenty-five old `xlings`. They have no stamp because they
// predate it. Reporting them would reinstall them forever -- the
// non-convergence this repo already has a postmortem about.
UTest InstallState__PreStampPayloadWithNoLedgerEntryGetsNoVerdict{"InstallState.PreStampPayloadWithNoLedgerEntryGetsNoVerdict", [] {
    const auto home = make_temp_root("pre-stamp");
    const auto dir = payload_dir(home, "xim", "linux-headers", "5.11.1");
    write_file(dir / "include" / "linux" / "types.h", "typedef int a;");

    const xim::LedgerIndex ledger(xvm::VersionDB{}, home.string());
    const auto state =
        xim::installation_state(ledger, "xim", "linux-headers", "5.11.1", dir);

    expect(!static_cast<bool>(state.is_incomplete()));
    expect(!static_cast<bool>(state.should_run_install_hook()));
    expect(eq(state.stampedRegistrations, xim::kRegisteredUnrecorded));
    fs::remove_all(home);
}};

// A package that legitimately registers nothing declares it, and zero is a
// declaration -- not the absence of one.
UTest InstallState__StampDeclaringZeroRegistrationsIsInstalled{"InstallState.StampDeclaringZeroRegistrationsIsInstalled", [] {
    const auto home = make_temp_root("zero");
    const auto dir = payload_dir(home, "xim", "graphics", "0.1.3");
    write_file(dir / ".xpkg.lua", "-- meta package");
    xim::write_payload_stamp(dir, "0.1.3", /*registered=*/0);

    const xim::LedgerIndex ledger(xvm::VersionDB{}, home.string());
    const auto state =
        xim::installation_state(ledger, "xim", "graphics", "0.1.3", dir);

    expect(static_cast<bool>(state.is_installed()));
    expect(!static_cast<bool>(state.should_run_install_hook()));
    fs::remove_all(home);
}};

// The ordinary healthy case, and the one that must never pay for the checks
// above: payload on disk, ledger pointing into it.
UTest InstallState__PayloadAndLedgerAgreeingIsInstalled{"InstallState.PayloadAndLedgerAgreeingIsInstalled", [] {
    const auto home = make_temp_root("healthy");
    const auto dir = payload_dir(home, "xim", "zlib", "1.3.1");
    write_file(dir / "lib" / "libz.so.1", "payload");
    xim::write_payload_stamp(dir, "1.3.1", /*registered=*/3);
    const auto db = ledger_with("libz.so.1", "1.3.1", dir / "lib");

    const xim::LedgerIndex ledger(db, home.string());
    const auto state = xim::installation_state(ledger, "xim", "zlib", "1.3.1", dir);

    expect(static_cast<bool>(state.is_installed()));
    expect(static_cast<bool>(state.ledgerPresent));
    fs::remove_all(home);
}};

// Nothing anywhere.
UTest InstallState__NothingOnDiskAndNothingRecordedIsAbsent{"InstallState.NothingOnDiskAndNothingRecordedIsAbsent", [] {
    const auto home = make_temp_root("absent");
    const auto dir = payload_dir(home, "xim", "demo", "9.9");

    const xim::LedgerIndex ledger(xvm::VersionDB{}, home.string());
    const auto state = xim::installation_state(ledger, "xim", "demo", "9.9", dir);

    expect(eq(state.state, xim::InstallState::Absent));
    expect(static_cast<bool>(state.should_run_install_hook()));
    fs::remove_all(home);
}};

// A ledger entry for a DIFFERENT version must not vouch for this one. The
// store keys payloads by version and so must the predicate; without this the
// upgrade case ("0.1.1 is registered, 0.1.2 is a wreck") reads as healthy.
UTest InstallState__LedgerEntryForAnotherVersionDoesNotCount{"InstallState.LedgerEntryForAnotherVersionDoesNotCount", [] {
    const auto home = make_temp_root("other-version");
    const auto older = payload_dir(home, "xim", "demo", "0.1.1");
    const auto newer = payload_dir(home, "xim", "demo", "0.1.2");
    write_file(older / "lib" / "libdemo.so", "old");
    write_file(newer / "lib" / "libdemo.so", "new");
    xim::write_payload_stamp(newer, "0.1.2", /*registered=*/5);
    const auto db = ledger_with("libdemo.so", "0.1.1", older / "lib");

    const xim::LedgerIndex ledger(db, home.string());
    expect(static_cast<bool>(ledger.references("xim", "demo", "0.1.1")));
    expect(!static_cast<bool>(ledger.references("xim", "demo", "0.1.2")));
    expect(static_cast<bool>(xim::installation_state(ledger, "xim", "demo", "0.1.2", newer)
            .is_incomplete()));
    fs::remove_all(home);
}};

// ── the stamp itself ───────────────────────────────────────────────────────

// Absent is not zero. A stamp written before the field existed describes a run
// we never observed, and a default in place of an observation states something
// about it we do not know.
UTest InstallState__StampWithoutTheFieldReportsUnrecordedNotZero{"InstallState.StampWithoutTheFieldReportsUnrecordedNotZero", [] {
    const auto home = make_temp_root("unrecorded");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "lib" / "libdemo.so", "payload");
    xim::write_payload_stamp(dir, "1.0");   // old signature, no count

    expect(eq(xim::stamped_registration_count(dir), xim::kRegisteredUnrecorded));
    expect(ne(xim::stamped_registration_count(dir), 0));
    fs::remove_all(home);
}};

// A successful install must clear a previous failure, or the marker outlives
// the repair and the package is stuck the other way round.
UTest InstallState__SuccessfulStampClearsAnEarlierFailureMarker{"InstallState.SuccessfulStampClearsAnEarlierFailureMarker", [] {
    const auto home = make_temp_root("clears");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "lib" / "libdemo.so", "payload");
    xim::write_payload_failure_marker(dir, "1.0", "install hook returned false");
    expect(fatal(static_cast<bool>(xim::stamped_incomplete(dir))));

    xim::write_payload_stamp(dir, "1.0", /*registered=*/2);
    expect(!static_cast<bool>(xim::stamped_incomplete(dir)));
    fs::remove_all(home);
}};

// The failure marker is diagnostic, and the reader is hand-written. A reason
// carrying a quote must not make the stamp unreadable -- an unparseable stamp
// reads as "no failure recorded", which is the failure hiding itself.
UTest InstallState__FailureReasonWithQuotesStaysReadable{"InstallState.FailureReasonWithQuotesStaysReadable", [] {
    const auto home = make_temp_root("quotes");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "lib" / "libdemo.so", "payload");
    xim::write_payload_failure_marker(
        dir, "1.0", "hook said \"no\"\nand stopped");

    expect(static_cast<bool>(xim::stamped_incomplete(dir)));
    fs::remove_all(home);
}};

// ── the packaging revision (#620) ──────────────────────────────────────────
//
// One rule: a payload is current iff the revision its stamp records equals
// the recipe's. What these defend is the reading of the two shapes that carry
// no field -- an older stamp (revision 0, so a recipe bump reaches it) and no
// stamp at all (no verdict, so nothing pre-stamp starts reinstalling).

namespace {

// A stamp as a client before revisions wrote it: every field but `revision`.
void write_prerevision_stamp(const fs::path& dir, const std::string& version) {
    write_file(dir / ".xpkg-install.json",
               "{\n  \"os\": \"linux\",\n  \"version\": \"" + version
               + "\",\n  \"xlings_version\": \"2026.9.26.3\",\n"
                 "  \"registered\": 1\n}\n");
}

}  // namespace

UTest InstallStateRevision__TheStampRecordsTheRevisionItWasGiven{"InstallStateRevision.TheStampRecordsTheRevisionItWasGiven", [] {
    const auto home = make_temp_root("rev-roundtrip");
    const auto dir = payload_dir(home, "xim", "glibc", "2.44.3");
    write_file(dir / "lib" / "libc.so.6", "payload");

    xim::write_payload_stamp(dir, "2.44.3", /*registered=*/3, /*revision=*/2);
    expect(eq(xim::stamped_revision(dir), 2));
    expect(eq(xim::stamped_registration_count(dir), 3));

    // Written even when it is 0: this client's stamps never rely on the
    // absent-field reading.
    xim::write_payload_stamp(dir, "2.44.3");
    expect(eq(xim::stamped_revision(dir), 0));
    std::string text;
    {
        // Closed before remove_all: Windows refuses to delete an open file.
        std::ifstream in(dir / ".xpkg-install.json");
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    expect(ne(text.find("\"revision\": 0"), std::string::npos)) << text;
    fs::remove_all(home);
}};

UTest InstallStateRevision__AStampWithoutTheFieldIsRevisionZero{"InstallStateRevision.AStampWithoutTheFieldIsRevisionZero", [] {
    const auto home = make_temp_root("rev-absent");
    const auto dir = payload_dir(home, "xim", "glibc", "2.44.3");
    write_file(dir / "lib" / "libc.so.6", "payload");
    write_prerevision_stamp(dir, "2.44.3");

    expect(eq(xim::stamped_revision(dir), 0));

    // A recipe that states none leaves every older payload alone ...
    expect(!static_cast<bool>(xim::payload_revision_verdict(dir, 0, 0).stale));
    // ... and one that states 1 reaches every older payload.
    const auto bumped = xim::payload_revision_verdict(dir, 1, 1);
    expect(static_cast<bool>(bumped.stale));
    expect(!bumped.usable);
    expect(eq(bumped.recorded, 0));
    expect(eq(bumped.recipe, 1));
    expect(eq(bumped.reason(), "recipe revision 1, installed revision 0"));
    fs::remove_all(home);
}};

UTest InstallStateRevision__CurrentIffTheTwoRevisionsAreEqual{"InstallStateRevision.CurrentIffTheTwoRevisionsAreEqual", [] {
    const auto home = make_temp_root("rev-equal");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "bin" / "demo", "payload");
    xim::write_payload_stamp(dir, "1.0", /*registered=*/1, /*revision=*/2);

    expect(!static_cast<bool>(xim::payload_revision_verdict(dir, 2, 2).stale));
    expect(static_cast<bool>(xim::payload_revision_verdict(dir, 3, 3).stale));
    // Equality, not order: a recipe that went back to an earlier packaging
    // is still a different packaging from the one on disk.
    expect(static_cast<bool>(xim::payload_revision_verdict(dir, 1, 1).stale));
    fs::remove_all(home);
}};

// What a dependency is judged by (design 2026-12-29 D275): packaged again above the floor leaves it usable.
UTest InstallStateRevision__UsableFromTheFloorOn{"InstallStateRevision.UsableFromTheFloorOn", clause{"REVISION-USABLE"}, [] {
    const auto home = make_temp_root("rev-floor");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "bin" / "demo", "payload");
    xim::write_payload_stamp(dir, "1.0", /*registered=*/1, /*revision=*/2);
    const auto usable = [&](int revision, int floor) { return xim::payload_revision_verdict(dir, revision, floor).usable; };
    expect(usable(2, 2) && usable(3, 0) && usable(3, 2));
    expect(!usable(3, 3));
    // A recipe that went back in its packaging: its floor is not above its own revision.
    expect(usable(1, 1) && usable(1, 9));
    fs::remove_all(home);
}};

// The falsification half: nothing observed, nothing decided.
UTest InstallStateRevision__NoStampGivesNoVerdict{"InstallStateRevision.NoStampGivesNoVerdict", [] {
    const auto home = make_temp_root("rev-nostamp");
    const auto dir = payload_dir(home, "xim", "linux-headers", "5.11.1");
    write_file(dir / "include" / "linux" / "types.h", "payload");

    const auto verdict = xim::payload_revision_verdict(dir, 4, 4);
    expect(!static_cast<bool>(verdict.stale));
    expect(eq(verdict.recorded, xim::kRevisionUnrecorded));
    expect(eq(xim::stamped_revision(dir), xim::kRevisionUnrecorded));
    fs::remove_all(home);
}};

// An incomplete payload is reinstalled by the incomplete path; the revision
// verdict does not claim it a second time, and an absent payload is not stale.
UTest InstallStateRevision__IncompleteOrAbsentPayloadIsNotStale{"InstallStateRevision.IncompleteOrAbsentPayloadIsNotStale", [] {
    const auto home = make_temp_root("rev-incomplete");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    write_file(dir / "lib" / "libdemo.so", "partial");
    xim::write_payload_failure_marker(dir, "1.0", "install hook returned false");
    expect(!static_cast<bool>(xim::payload_revision_verdict(dir, 1, 1).stale));

    const auto empty = payload_dir(home, "xim", "demo", "2.0");
    expect(!static_cast<bool>(xim::payload_revision_verdict(empty, 1, 1).stale));
    expect(!static_cast<bool>(xim::payload_revision_verdict(home / "missing", 1, 1).stale));
    fs::remove_all(home);
}};

// ── configured_verdict (#632) ────────────────────────────────────────
//
// Whether an install may leave a present payload's config() alone: only when
// the scope's record names the recipe's current revision AND every ledger
// entry the payload owns is claimed by the scope's installed[]. Anything less
// configures again -- the safe direction.
UTest ConfiguredVerdict__NoRecordConfiguresAgain{"ConfiguredVerdict.NoRecordConfiguresAgain", [] {
    const auto home = make_temp_root("cv-norecord");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    auto db = ledger_with("demo", "1.0", dir);
    xvm::WorkspaceInstalled installed{ { "demo", { "1.0" } } };
    auto v = xim::configured_verdict(std::nullopt, 0, db, installed,
                                     "xim", "demo", "1.0");
    expect(!static_cast<bool>(v.configured));
    expect(!static_cast<bool>(v.reason.empty()));
    fs::remove_all(home);
}};

UTest ConfiguredVerdict__OtherRevisionConfiguresAgain{"ConfiguredVerdict.OtherRevisionConfiguresAgain", [] {
    const auto home = make_temp_root("cv-rev");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    auto db = ledger_with("demo", "1.0", dir);
    xvm::WorkspaceInstalled installed{ { "demo", { "1.0" } } };
    auto v = xim::configured_verdict(0, 1, db, installed,
                                     "xim", "demo", "1.0");
    expect(!static_cast<bool>(v.configured));
    expect(ne(v.reason.find("revision 0"), std::string::npos)) << v.reason;
    fs::remove_all(home);
}};

UTest ConfiguredVerdict__RecordAndClaimedRegistrationsAreConfigured{"ConfiguredVerdict.RecordAndClaimedRegistrationsAreConfigured", [] {
    const auto home = make_temp_root("cv-ok");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    auto db = ledger_with("demo", "1.0", dir);
    xvm::WorkspaceInstalled installed{ { "demo", { "1.0" } } };
    auto v = xim::configured_verdict(0, 0, db, installed,
                                     "xim", "demo", "1.0");
    expect(static_cast<bool>(v.configured)) << v.reason;
    fs::remove_all(home);
}};

// The record outlived its binding: a registration this scope does not claim
// means config must run again, whatever the record says.
UTest ConfiguredVerdict__UnclaimedRegistrationConfiguresAgain{"ConfiguredVerdict.UnclaimedRegistrationConfiguresAgain", [] {
    const auto home = make_temp_root("cv-unclaimed");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    auto db = ledger_with("demo", "1.0", dir);
    xvm::WorkspaceInstalled installed;   // nothing claimed here
    auto v = xim::configured_verdict(0, 0, db, installed,
                                     "xim", "demo", "1.0");
    expect(!static_cast<bool>(v.configured));
    expect(ne(v.reason.find("demo@1.0"), std::string::npos)) << v.reason;
    fs::remove_all(home);
}};

// A package that registers nothing has nothing to claim: the record decides.
UTest ConfiguredVerdict__NoRegistrationsIsDecidedByTheRecord{"ConfiguredVerdict.NoRegistrationsIsDecidedByTheRecord", [] {
    const auto home = make_temp_root("cv-noreg");
    payload_dir(home, "xim", "demo", "1.0");
    xvm::VersionDB db;
    xvm::WorkspaceInstalled installed;
    expect(static_cast<bool>(xim::configured_verdict(3, 3, db, installed, "xim", "demo", "1.0").configured));
    expect(!static_cast<bool>(xim::configured_verdict(std::nullopt, 3, db, installed,
                                         "xim", "demo", "1.0").configured));
    fs::remove_all(home);
}};

// Version keys are spelled bare or namespaced in different records; the claim
// is about the version, not its spelling.
UTest ConfiguredVerdict__BareAndNamespacedKeysAreOneClaim{"ConfiguredVerdict.BareAndNamespacedKeysAreOneClaim", [] {
    const auto home = make_temp_root("cv-ns");
    const auto dir = payload_dir(home, "xim", "demo", "1.0");
    auto db = ledger_with("demo", "xim:1.0", dir);
    xvm::WorkspaceInstalled installed{ { "demo", { "1.0" } } };
    expect(static_cast<bool>(xim::configured_verdict(0, 0, db, installed, "xim", "demo", "1.0").configured));
    fs::remove_all(home);
}};

// Another package's registrations are not this one's to claim.
UTest ConfiguredVerdict__AnotherPackagesRegistrationIsIgnored{"ConfiguredVerdict.AnotherPackagesRegistrationIsIgnored", [] {
    const auto home = make_temp_root("cv-other");
    const auto other = payload_dir(home, "xim", "other", "1.0");
    payload_dir(home, "xim", "demo", "1.0");
    auto db = ledger_with("other", "1.0", other);
    xvm::WorkspaceInstalled installed;
    expect(static_cast<bool>(xim::configured_verdict(0, 0, db, installed, "xim", "demo", "1.0").configured));
    fs::remove_all(home);
}};

// meson registers a program in python's directory, for python runs it: that is meson's, by its provider.
UTest InstallState__AProgramInAnothersDirectoryIsItsProviders{"InstallState.AProgramInAnothersDirectoryIsItsProviders", [] {
    const auto home = make_temp_root("is-borrowed");
    const auto python = payload_dir(home, "xim", "python", "3.15.0");
    write_file(python / "bin" / "python3", "x");
    auto db = ledger_with("meson", "1.8.2", python / "bin");
    db.at("meson").versions.at("1.8.2").bindingGroup = {.provider = "xim:meson", .providerVersion = "1.8.2", .group = "meson"};
    expect(eq(xim::count_ledger_registrations(db, "xim", "meson", "1.8.2"), 1));
    expect(eq(xim::count_ledger_registrations(db, "xim", "python", "3.15.0"), 0));

    // Whether this scope has meson says nothing of python.
    expect(static_cast<bool>(xim::configured_verdict(0, 0, db, {}, "xim", "python", "3.15.0").configured));
    expect(!static_cast<bool>(xim::configured_verdict(0, 0, db, {}, "xim", "meson", "1.8.2").configured));

    // And meson being there does not say that what python registered still is.
    xim::write_payload_stamp(python, "3.15.0", 5, 0);
    const auto state = [&] {
        return xim::installation_state(xim::LedgerIndex(db, home.string()), "xim", "python", "3.15.0", python);
    };
    expect(state().is_incomplete()) << state().reason;
    db.merge(ledger_with("python", "3.15.0", python / "bin"));
    expect(state().is_installed()) << state().reason;
    fs::remove_all(home);
}};

UTest ConfiguredVerdict__IdentityIsNamespaceNameAndVersion{"ConfiguredVerdict.IdentityIsNamespaceNameAndVersion", [] {
    expect(eq(xim::configured_identity("xim", "glibc", "2.44"), "xim:glibc@2.44"));
}};
