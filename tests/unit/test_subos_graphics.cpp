// Unit tests for the graphics wiring reader behind `xlings subos info`.
//
// Design: .agents/docs/2026-08-10-graphics-stack-architecture-review-and-plan.md
//
// The module takes a subos directory and reads two things — a symlink and a
// small text file — so every case here is a few files in a temp tree. No home,
// no store, no GPU.
//
// What these tests are actually defending: the graphics stack's failure mode
// is that it succeeds. Every assertion below is really the same assertion —
// that a stack which will silently fall back to another driver does not render
// as a healthy one.

import std;
import xlings.subos.graphics;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace gfx = xlings::subos::graphics;
namespace fs = std::filesystem;

namespace {

// A subos with a `lib/libGLX.so.0` symlink into a fake libglvnd payload.
//
// The farm entry has to be a real symlink: following it IS what the reader
// does, and a regular file would test a path nothing takes. Creating one
// needs a privilege Windows does not grant by default, so `wire_dispatch`
// skips rather than fails there — the graphics stack is ELF-only and does not
// exist on Windows at all, while everything below that parses or formats the
// record still runs on every platform.
struct Tree {
    fs::path root;
    fs::path subos;
    fs::path payload;      // <root>/store/libglvnd
    fs::path vendorDir;    // <payload>/lib/glx-vendor

    explicit Tree(std::string_view tag) {
        root = fs::temp_directory_path() /
               ("xlings-gfx-" + std::string(tag) + "-" +
                std::to_string(counter_()));
        std::error_code ec;
        fs::remove_all(root, ec);
        subos = root / "subos" / "default";
        payload = root / "store" / "libglvnd";
        vendorDir = payload / "lib" / "glx-vendor";
        fs::create_directories(subos / "lib");
        fs::create_directories(payload / "lib");
    }
    ~Tree() { std::error_code ec; fs::remove_all(root, ec); }

    Tree(const Tree&) = delete;
    Tree& operator=(const Tree&) = delete;

    // The dispatch library, plus the farm symlink that points at it.
    [[nodiscard]] bool wire_dispatch() {
        auto real = payload / "lib" / "libGLX.so.0";
        std::ofstream(real) << "not really an elf";
        std::error_code ec;
        fs::create_symlink(real, subos / "lib" / "libGLX.so.0", ec);
        return !ec;
    }
    void add_vendor(std::string_view soname) {
        fs::create_directories(vendorDir);
        std::ofstream(vendorDir / std::string(soname)) << "vendor";
    }
    // The nvidia payload records the host driver version it was wired for.
    // The vendor entry is a symlink into that payload, so the stamp is reached
    // by following the link the loader would follow — the same discipline the
    // rest of this module uses instead of searching the store.
    void stamp_driver(std::string_view version) {
        fs::create_directories(vendorDir);
        auto nv = root / "store" / "nvidia";
        fs::create_directories(nv / "lib");
        std::ofstream(nv / "lib" / "libGLX_nvidia.so.0") << "vendor";
        std::ofstream(nv / ".host-driver-version") << version << "\n";
        std::error_code ec;
        fs::remove(vendorDir / "libGLX_nvidia.so.0", ec);
        fs::create_symlink(nv / "lib" / "libGLX_nvidia.so.0",
                           vendorDir / "libGLX_nvidia.so.0", ec);
    }
    void write_record(std::string_view text) {
        fs::create_directories(vendorDir);
        std::ofstream(vendorDir / ".wiring") << text;
    }

private:
    static int counter_() { static int n = 0; return ++n; }
};

// The graphics stack is wired, or the case is skipped: it reads an ELF-only stack through
// symlinks, which do not exist on such a platform.
template <class T>
void wire_or_skip(T& t) {
    if (!t.wire_dispatch())
        skip("symlinks unavailable here; the graphics stack this "
             "reads is ELF-only and does not exist on such a platform");
}

} // namespace

// ─── the three absences ────────────────────────────────────────────────────

// Most subos do no graphics. They must be untouched by this — an extra
// section on every `subos info` would be noise, and worse, a "graphics: none"
// row invites the reading that something is missing.
Suite SubosGraphics__NoDispatchMeansTheSubosSimplyDoesNoGL{"SubosGraphics.NoDispatchMeansTheSubosSimplyDoesNoGL", [] {
    Tree t("nodispatch");
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(eq(w.status, gfx::WiringStatus::NoDispatch));
    expect(!static_cast<bool>(w.has_dispatch()));
}};

// The failure the whole mechanism exists to catch, and the one that needs no
// record: glvnd with an empty vendor directory dispatches to nothing, falls
// back to llvmpipe, and reports success.
Suite SubosGraphics__DispatchWithNoVendorsIsTheSoftwareFallbackFailure{"SubosGraphics.DispatchWithNoVendorsIsTheSoftwareFallbackFailure", [] {
    Tree t("novendors");
    wire_or_skip(t);
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(eq(w.status, gfx::WiringStatus::NoVendors));
    expect(static_cast<bool>(w.has_dispatch()));
    expect(eq(w.vendorFiles, 0));
}};

// A stack wired by a graphics recipe older than the probe. The vendors may
// well be fine — but nothing measured them, and reporting "ok" for an
// unmeasured vendor is the silent-success bug in a new place.
Suite SubosGraphics__VendorsWithNoRecordAreUnrecordedNotHealthy{"SubosGraphics.VendorsWithNoRecordAreUnrecordedNotHealthy", [] {
    Tree t("unrecorded");
    wire_or_skip(t);
    t.add_vendor("libGLX_nvidia.so.0");
    t.add_vendor("libGLX_mesa.so.0");
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(eq(w.status, gfx::WiringStatus::Unrecorded));
    expect(eq(w.vendorFiles, 2));
    expect(static_cast<bool>(w.vendors.empty()));
}};

// A farm entry pointing at a payload that has been deleted is a BROKEN stack,
// not an absent one. `fs::exists` follows the link and answers no, which
// would report "this subos does no GL" about a subos wired to something gone.
Suite SubosGraphics__DanglingDispatchSymlinkIsNotReadAsNoGraphics{"SubosGraphics.DanglingDispatchSymlinkIsNotReadAsNoGraphics", [] {
    Tree t("dangling");
    wire_or_skip(t);
    fs::remove_all(t.payload);
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(static_cast<bool>(w.has_dispatch()));
    expect(eq(w.status, gfx::WiringStatus::NoVendors));
}};

// ─── the record ────────────────────────────────────────────────────────────
Suite SubosGraphics__RecordedStatesAreReadBackPerVendor{"SubosGraphics.RecordedStatesAreReadBackPerVendor", [] {
    Tree t("recorded");
    wire_or_skip(t);
    t.add_vendor("libGLX_nvidia.so.0");
    t.write_record(
        "dispatch=" + t.payload.string() + "\n"
        "vendor=libGLX_nvidia.so.0 state=ok\n"
        "vendor=libEGL_nvidia.so.0 state=broken reason=runpath-not-transitive\n"
        "vendor=libGLESv2_nvidia.so.2 state=broken missing=libpthread.so.0,librt.so.1\n"
        "vendor=libGLX_mesa.so.0 state=native\n");

    auto w = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w.status, gfx::WiringStatus::Recorded)));
    expect(fatal(eq(w.vendors.size(), 4u)));
    expect(!static_cast<bool>(w.dispatchMismatch));

    expect(static_cast<bool>(w.vendors[0].is_ok()));
    expect(static_cast<bool>(w.vendors[1].is_broken()));
    expect(eq(w.vendors[1].reason, "runpath-not-transitive"));
    expect(static_cast<bool>(w.vendors[2].is_broken()));
    expect(fatal(eq(w.vendors[2].missing.size(), 2u)));
    expect(eq(w.vendors[2].missing[0], "libpthread.so.0"));
    expect(eq(w.vendors[2].missing[1], "librt.so.1"));
    // `native` passes, and it is a different fact from `ok`: no host driver
    // sits behind it, so there was no closure to complete.
    expect(static_cast<bool>(w.vendors[3].is_ok()));
    expect(!static_cast<bool>(w.vendors[3].is_broken()));

    expect(eq(w.broken_count(), 2));
}};

// The measured shape on a real NVIDIA host: GLX loads and renders on the GPU
// while all three of the same vendor's other entry points cannot load at all.
// A probe covering only what the GLX wiring touches called this stack healthy.
Suite SubosGraphics__OneVendorCanBeGoodOnGLXAndBrokenOnEveryOtherEntryPoint{"SubosGraphics.OneVendorCanBeGoodOnGLXAndBrokenOnEveryOtherEntryPoint", [] {
    Tree t("percontext");
    wire_or_skip(t);
    t.write_record(
        "vendor=libGLX_nvidia.so.0 state=ok\n"
        "vendor=libEGL_nvidia.so.0 state=broken reason=runpath-not-transitive\n"
        "vendor=libGLESv1_CM_nvidia.so.1 state=broken reason=runpath-not-transitive\n"
        "vendor=libGLESv2_nvidia.so.2 state=broken reason=runpath-not-transitive\n");
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w.vendors.size(), 4u)));
    expect(!static_cast<bool>(w.vendors[0].is_broken()));
    expect(eq(w.broken_count(), 3));
}};

// The farm was rebuilt onto a different libglvnd without re-running the
// assembler, so the record describes libraries nobody here will load. Silence
// about that would present another stack's verdict as this one's.
Suite SubosGraphics__RecordFromAnotherPayloadIsFlaggedAsStale{"SubosGraphics.RecordFromAnotherPayloadIsFlaggedAsStale", [] {
    Tree t("stale");
    wire_or_skip(t);
    t.write_record(
        "dispatch=/somewhere/else/xim-x-libglvnd/1.6.0\n"
        "vendor=libGLX_nvidia.so.0 state=ok\n");
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(eq(w.status, gfx::WiringStatus::Recorded));
    expect(static_cast<bool>(w.dispatchMismatch));
}};

// Both sides get canonicalized before comparing. A record written through a
// symlinked prefix (/tmp on macOS, a bind-mounted home) names the same
// payload by a different string, and a textual compare would report every
// such machine as stale. One-sided resolution has produced exactly this class
// of false finding here before.
Suite SubosGraphics__EquivalentPathsSpelledDifferentlyAreNotStale{"SubosGraphics.EquivalentPathsSpelledDifferentlyAreNotStale", [] {
    Tree t("canonical");
    wire_or_skip(t);
    auto viaDotDot = t.payload / "lib" / ".." ;
    t.write_record("dispatch=" + viaDotDot.string() + "\n"
                   "vendor=libGLX_mesa.so.0 state=native\n");
    auto w = gfx::read_graphics_wiring(t.subos);
    expect(!static_cast<bool>(w.dispatchMismatch));
}};

// ─── parser robustness ─────────────────────────────────────────────────────

// A newer writer must be able to add a key without this reader reporting an
// empty stack. Forward compatibility here is not politeness: the index ships
// independently of the client, so a new field WILL reach an old xlings.
Suite SubosGraphics__UnknownKeysAndLinesAreSkippedNotFatal{"SubosGraphics.UnknownKeysAndLinesAreSkippedNotFatal", [] {
    auto rec = gfx::parse_wiring_record(
        "schema=2\n"
        "dispatch=/p\n"
        "# a comment nobody promised\n"
        "vendor=libGLX_nvidia.so.0 state=ok driver_version=550.144.03\n"
        "\n"
        "something-else\n");
    expect(eq(rec.dispatch, "/p"));
    expect(fatal(eq(rec.vendors.size(), 1u)));
    expect(eq(rec.vendors[0].state, "ok"));
}};

// A write interrupted mid-line leaves a vendor entry naming no library and
// carrying no state. Rendering it as a row with a blank name and an unknown
// verdict would put a fourth meaning on the panel; dropping it leaves the
// stack described by the lines that did land.
Suite SubosGraphics__ATruncatedRecordDropsTheIncompleteEntry{"SubosGraphics.ATruncatedRecordDropsTheIncompleteEntry", [] {
    auto rec = gfx::parse_wiring_record(
        "vendor=libGLX_nvidia.so.0 state=ok\n"
        "vendor=");
    expect(fatal(eq(rec.vendors.size(), 1u)));
    expect(eq(rec.vendors[0].soname, "libGLX_nvidia.so.0"));
}};

// A vendor line with no state must not read as a pass.
Suite SubosGraphics__AMissingStateFailsClosed{"SubosGraphics.AMissingStateFailsClosed", [] {
    auto rec = gfx::parse_wiring_record("vendor=libEGL_nvidia.so.0\n");
    expect(fatal(eq(rec.vendors.size(), 1u)));
    expect(eq(rec.vendors[0].state, "unverified"));
    expect(!static_cast<bool>(rec.vendors[0].is_ok()));
    expect(!static_cast<bool>(rec.vendors[0].is_broken()));
}};

// A state this client has never heard of is neither ok nor broken. Treating
// an unknown verdict as a pass is how a client older than the index turns a
// new failure category into silence.
// The verdict that depends on who opens it. `vendor_closure_gaps` judges the
// interposer in isolation and is right about the interposer; a consumer's
// DT_RPATH is transitive and covers the whole chain, so the same vendor is
// usable from an installed program and unusable from one the user just built.
// Measured: DT_RUNPATH consumer cannot open libEGL_nvidia, DT_RPATH loads it.
Suite SubosGraphics__NeedsTransitiveConsumerIsNeitherOkNorBroken{"SubosGraphics.NeedsTransitiveConsumerIsNeitherOkNorBroken", [] {
    auto rec = gfx::parse_wiring_record(
        "vendor=libEGL_nvidia.so.0 state=needs-transitive-consumer\n");
    expect(fatal(eq(rec.vendors.size(), 1u)));
    const auto& v = rec.vendors[0];
    expect(static_cast<bool>(v.needs_transitive_consumer()));
    // Not `ok`: a program the user builds here still cannot load it.
    expect(!static_cast<bool>(v.is_ok()));
    // Not `broken` either: installed programs reach the GPU through it, and
    // calling that broken is the under-reporting this state exists to end.
    expect(!static_cast<bool>(v.is_broken()));
}};

// The description has to answer the question that brings someone to the panel:
// "the GL app I just compiled renders in software — why". Naming the tag alone
// would read as trivia.
Suite SubosGraphics__NeedsTransitiveConsumerSaysWhichProgramsAreAffected{"SubosGraphics.NeedsTransitiveConsumerSaysWhichProgramsAreAffected", [] {
    gfx::VendorWiring v{"libEGL_nvidia.so.0", "needs-transitive-consumer", "", {}};
    auto d = gfx::describe(v);
    expect(ne(d.find("installed"), std::string::npos));
    expect(ne(d.find("build"), std::string::npos));
}};

Suite SubosGraphics__AnUnknownStateIsNeitherOkNorBroken{"SubosGraphics.AnUnknownStateIsNeitherOkNorBroken", [] {
    auto rec = gfx::parse_wiring_record("vendor=libGLX_x.so.0 state=quarantined\n");
    expect(fatal(eq(rec.vendors.size(), 1u)));
    expect(!static_cast<bool>(rec.vendors[0].is_ok()));
    expect(!static_cast<bool>(rec.vendors[0].is_broken()));
}};

// Paths may contain spaces; `dispatch=` therefore takes the rest of its line.
Suite SubosGraphics__ADispatchPathWithSpacesSurvives{"SubosGraphics.ADispatchPathWithSpacesSurvives", [] {
    auto rec = gfx::parse_wiring_record("dispatch=/home/a b/xlings/store\n");
    expect(eq(rec.dispatch, "/home/a b/xlings/store"));
}};

// ─── display mapping ───────────────────────────────────────────────────────
Suite SubosGraphics__EveryEntryPointGetsAReadableLabel{"SubosGraphics.EveryEntryPointGetsAReadableLabel", [] {
    struct { std::string_view soname, vendor, api; } cases[] = {
        {"libGLX_nvidia.so.0",       "nvidia", "GLX"},
        {"libEGL_nvidia.so.0",       "nvidia", "EGL"},
        {"libGLESv1_CM_nvidia.so.1", "nvidia", "GLESv1"},
        {"libGLESv2_nvidia.so.2",    "nvidia", "GLESv2"},
        {"libGLX_mesa.so.0",         "mesa",   "GLX"},
    };
    for (auto& c : cases) {
        auto l = gfx::label_for(c.soname);
        expect(fatal(static_cast<bool>(l.has_value()))) << c.soname;
        expect(eq(l->vendor, c.vendor));
        expect(eq(l->api, c.api));
    }
}};

// An entry point this client does not know is shown verbatim rather than
// guessed at — the caller falls back to the SONAME when there is no label.
Suite SubosGraphics__AnUnrecognizedSonameHasNoLabel{"SubosGraphics.AnUnrecognizedSonameHasNoLabel", [] {
    expect(!static_cast<bool>(gfx::label_for("libGLX_.so.0").has_value()));
    expect(!static_cast<bool>(gfx::label_for("libVulkan_nvidia.so.1").has_value()));
}};

// The description carries the consequence, not just the verdict. "broken" on
// its own reads as "this feature is unavailable"; what actually happens is
// that GL keeps working on a different driver and says nothing, which is why
// nobody noticed for so long.
Suite SubosGraphics__ABrokenVendorSaysWhatWillActuallyHappen{"SubosGraphics.ABrokenVendorSaysWhatWillActuallyHappen", [] {
    gfx::VendorWiring v{"libEGL_nvidia.so.0", "broken", "runpath-not-transitive", {}};
    auto d = gfx::describe(v);
    expect(ne(d.find("BROKEN"), std::string::npos));
    expect(ne(d.find("without saying so"), std::string::npos));
}};

// The index ships independently of the client, so a recipe writing a verdict
// this xlings has never heard of is a matter of time. Showing the bare word
// would read as a state that is fine — the panel has to say it cannot
// interpret it.
Suite SubosGraphics__AnUnknownStateSaysThisClientCannotReadIt{"SubosGraphics.AnUnknownStateSaysThisClientCannotReadIt", [] {
    gfx::VendorWiring v{"libGLX_x.so.0", "quarantined", "", {}};
    auto d = gfx::describe(v);
    expect(ne(d.find("quarantined"), std::string::npos));
    expect(ne(d.find("newer than this xlings"), std::string::npos));
    expect(ne(d.find("unassessed"), std::string::npos));
}};

// ─── host driver drift ─────────────────────────────────────────────────────
//
// The NVIDIA userspace driver is the one part of this stack we do not own: it
// is in lockstep with the host's kernel module, so we link to the host's files
// rather than shipping them, and a distribution update moves it under us. The
// wiring recorded at install then describes a driver that is no longer there.
Suite SubosGraphics__AgreeingDriverVersionsAreNotDrift{"SubosGraphics.AgreeingDriverVersionsAreNotDrift", [] {
    Tree t("drift-same");
    wire_or_skip(t);
    t.add_vendor("libGLX_nvidia.so.0");
    t.stamp_driver("550.144.03");
    auto d = gfx::read_driver_stamp(t.vendorDir);
    expect(static_cast<bool>(d.known));
    expect(eq(d.builtFor, "550.144.03"));
}};

// An unknown on either side is NOT drift. A machine whose kernel module is not
// loaded right now has not changed driver — it has no driver running — and
// reporting that as a change would cry wolf on every laptop with the GPU
// asleep, which is how the previous generation of hints in this codebase
// became noise and got commented out.
Suite SubosGraphics__AnUnreadableSideIsNotDrift{"SubosGraphics.AnUnreadableSideIsNotDrift", [] {
    Tree t("drift-unknown");
    wire_or_skip(t);
    t.add_vendor("libGLX_nvidia.so.0");
    t.stamp_driver("550.144.03");
    auto d = gfx::read_driver_stamp(t.vendorDir);
    // hostNow comes from /sys and is empty on any machine without the module.
    gfx::DriverStamp probe{true, "550.144.03", "", };
    expect(!static_cast<bool>(probe.drifted()));
    gfx::DriverStamp nostamp{false, "", "560.1", };
    expect(!static_cast<bool>(nostamp.drifted()));
    gfx::DriverStamp real{true, "550.144.03", "560.35.03", };
    expect(static_cast<bool>(real.drifted())) << "a genuine version change must be reported";
    (void)d;
}};

// A stack with no stamp at all (installed by a recipe older than the stamp)
// must not be reported as drifted — nobody recorded what it was built for.
Suite SubosGraphics__NoStampIsNotDrift{"SubosGraphics.NoStampIsNotDrift", [] {
    Tree t("drift-nostamp");
    wire_or_skip(t);
    t.add_vendor("libGLX_nvidia.so.0");
    auto d = gfx::read_driver_stamp(t.vendorDir);
    expect(!static_cast<bool>(d.known));
    expect(!static_cast<bool>(d.drifted()));
}};

Suite SubosGraphics__AMissingClosureNamesTheLibraries{"SubosGraphics.AMissingClosureNamesTheLibraries", [] {
    gfx::VendorWiring v{"libGLX_nvidia.so.0", "broken", "",
                        {"libpthread.so.0", "librt.so.1"}};
    auto d = gfx::describe(v);
    expect(ne(d.find("libpthread.so.0"), std::string::npos));
    expect(ne(d.find("librt.so.1"), std::string::npos));
}};

// ─── provenance: has this verdict outlived what it describes? ──────────────
//
// The record is written by ONE package (`graphics`) and every line in it is
// about ANOTHER (mesa, libglvnd, nvidia-gl-host-link). Those upgrade
// independently and nothing made the record expire when they did — measured
// on a real home, the record was written 57 seconds BEFORE the nvidia payload
// it speaks for.
//
// The whole criterion has to be answerable from local state: `subos info` is
// an instant local query by contract and must not parse the index. So the
// question is never "is this the current version of that package" — it is
// "does the symlink still land where the verdict says it was measured".
Suite SubosGraphics__PayloadIsParsedAndTakesTheRestOfTheLine{"SubosGraphics.PayloadIsParsedAndTakesTheRestOfTheLine", [] {
    // A path may contain a space, which is why the writer puts it last and
    // this takes the remainder — the same rule `dispatch=` already follows.
    auto rec = gfx::parse_wiring_record(
        "vendor=libGLX_nvidia.so.0 state=ok payload=/store/my payloads/nv/0.1\n");
    expect(fatal(eq(rec.vendors.size(), 1u)));
    expect(eq(rec.vendors[0].state, "ok"));
    expect(eq(rec.vendors[0].payload, "/store/my payloads/nv/0.1"));
}};

Suite SubosGraphics__AVendorWiredElsewhereThanRecordedIsStale{"SubosGraphics.AVendorWiredElsewhereThanRecordedIsStale", [] {
    Tree t("stale-moved");
    wire_or_skip(t);
    // Two payload versions of the same vendor; wire the NEW one, record the OLD.
    auto oldv = t.root / "store" / "nvidia" / "0.1.2";
    auto newv = t.root / "store" / "nvidia" / "0.1.3";
    fs::create_directories(oldv / "lib");
    fs::create_directories(newv / "lib");
    std::ofstream(oldv / "lib" / "libGLX_nvidia.so.0") << "old";
    std::ofstream(newv / "lib" / "libGLX_nvidia.so.0") << "new";
    fs::create_directories(t.vendorDir);
    std::error_code ec;
    fs::create_symlink(newv / "lib" / "libGLX_nvidia.so.0",
                       t.vendorDir / "libGLX_nvidia.so.0", ec);
    expect(fatal(!static_cast<bool>(ec)));
    t.write_record("dispatch=" + t.payload.string() + "\n"
                   "vendor=libGLX_nvidia.so.0 state=ok payload="
                   + oldv.string() + "\n");

    auto w = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w.vendors.size(), 1u)));
    expect(static_cast<bool>(w.vendors[0].stale))
        << "the vendor was upgraded and the assembler was not re-run";
    // And it must FAIL CLOSED: a verdict measured against a payload that is
    // no longer in place is not evidence that anything passes. The panel
    // replaces the text today, but the next caller to reach for is_ok() must
    // not read `ok` off an expired record.
    expect(!static_cast<bool>(w.vendors[0].is_ok()));
    // And the reassuring word must be GONE, not footnoted: six confident
    // `native` rows once described a stack wired to nothing.
    auto d = gfx::describe(w.vendors[0]);
    expect(ne(d.find("STALE"), std::string::npos));
    expect(eq(d.find("ok  ("), std::string::npos));
}};

Suite SubosGraphics__AVendorStillInsideItsRecordedPayloadIsNotStale{"SubosGraphics.AVendorStillInsideItsRecordedPayloadIsNotStale", [] {
    Tree t("stale-ok");
    wire_or_skip(t);
    auto nv = t.root / "store" / "nvidia" / "0.1.2";
    fs::create_directories(nv / "lib");
    std::ofstream(nv / "lib" / "libGLX_nvidia.so.0") << "vendor";
    fs::create_directories(t.vendorDir);
    std::error_code ec;
    fs::create_symlink(nv / "lib" / "libGLX_nvidia.so.0",
                       t.vendorDir / "libGLX_nvidia.so.0", ec);
    expect(fatal(!static_cast<bool>(ec)));
    t.write_record("dispatch=" + t.payload.string() + "\n"
                   "vendor=libGLX_nvidia.so.0 state=ok payload="
                   + nv.string() + "\n");

    auto w = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w.vendors.size(), 1u)));
    expect(!static_cast<bool>(w.vendors[0].stale));
}};

// EGL and GLES vendors are found through the glvnd JSON, not through
// glx-vendor/ — so there is no symlink to follow. The record is still about a
// file, so ask whether that file is still there.
Suite SubosGraphics__AnUnwiredVendorIsStaleWhenItsPayloadNoLongerHoldsIt{"SubosGraphics.AnUnwiredVendorIsStaleWhenItsPayloadNoLongerHoldsIt", [] {
    Tree t("stale-gone");
    wire_or_skip(t);
    auto nv = t.root / "store" / "nvidia" / "0.1.2";
    fs::create_directories(nv / "lib");
    t.add_vendor("libGLX_nvidia.so.0");     // something in the dir, not the EGL one
    t.write_record("dispatch=" + t.payload.string() + "\n"
                   "vendor=libEGL_nvidia.so.0 state=ok payload="
                   + nv.string() + "\n");

    auto w = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w.vendors.size(), 1u)));
    expect(static_cast<bool>(w.vendors[0].stale))
        << "the payload no longer holds the library the verdict is about";

    // ... and it is NOT stale once the file is there.
    std::ofstream(nv / "lib" / "libEGL_nvidia.so.0") << "vendor";
    auto w2 = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w2.vendors.size(), 1u)));
    expect(!static_cast<bool>(w2.vendors[0].stale));
}};

// THE COMPATIBILITY HALF, and the one that decides whether this ships.
//
// Every record written before graphics 0.1.5 has no `payload=`. Calling those
// stale would mark every existing home's stack suspect on the strength of a
// field nobody wrote — the same mistake as spending an absent `registered`
// count as a zero.
Suite SubosGraphics__ARecordWithoutProvenanceProducesNoVerdict{"SubosGraphics.ARecordWithoutProvenanceProducesNoVerdict", [] {
    Tree t("stale-oldrecord");
    wire_or_skip(t);
    t.add_vendor("libGLX_nvidia.so.0");
    t.write_record("dispatch=" + t.payload.string() + "\n"
                   "vendor=libGLX_nvidia.so.0 state=ok\n"
                   "vendor=libEGL_nvidia.so.0 state=native\n");

    auto w = gfx::read_graphics_wiring(t.subos);
    expect(fatal(eq(w.vendors.size(), 2u)));
    for (const auto& v : w.vendors) {
        expect(!static_cast<bool>(v.stale)) << v.soname << " has no recorded payload, so "
                                 "there is nothing to have drifted from";
        expect(static_cast<bool>(v.is_ok()));
    }
}};
