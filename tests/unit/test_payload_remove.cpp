// Unit tests for removing a payload something may be holding.
//
// Design: .agents/docs/2026-08-17-547-and-three-merged-prs-review.md §5
//
// The behaviour this covers is Windows-only in its CAUSE -- read-only
// attributes off a .vsix, `vctip.exe` still running inside the toolset it was
// launched from, a process whose working directory is in the tree. None of
// that reproduces on Linux.
//
// What DOES reproduce on Linux is every branch of the recovery, because each
// one is reachable by making a rename fail, and a rename fails on POSIX for a
// reason POSIX has: a directory without write permission cannot have entries
// removed from it. That is what these tests use, and it is why the two
// defects below were findable at all:
//
//   * the rollback `remove_all`d the staging directory, which held the files
//     it had already moved. "Half-moved is worse than untouched" was in the
//     comment; the code turned half-moved into half-DELETED with no copy
//     anywhere.
//   * the staging directory was created NEXT TO the version directories, and
//     seven places in this tree read every subdirectory of `xpkgs/<pkg>/` as
//     a version without skipping dotfiles.
//
// Both shipped. Neither was reachable by a test, because the function lived
// in an anonymous namespace inside installer.cpp -- which is the third
// finding, and the reason this file exists.

import std;
import xlings.core.xim.payload;
import xlings.platform;
import xlings.subos.door;

import mcpplibs.os;
import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace xim = xlings::xim;
namespace fs = std::filesystem;

namespace {

// A store-shaped tree: <root>/data/xpkgs/<pkg>/<version>/...
// The shape matters -- `payload_trash_root` derives the staging location from
// it, and refuses to displace anything when it cannot find a store.
struct StoreFixture {
    fs::path root;

    explicit StoreFixture(std::string_view tag) {
        root = fs::temp_directory_path() /
               ("xlings-payload-rm-" + std::string(tag));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(payload() / "bin", ec);
        fs::create_directories(payload() / "lib", ec);
    }
    ~StoreFixture() {
        std::error_code ec;
        // Put permissions back before cleanup, or the fixture leaks the very
        // unwritable directory it created.
        for (auto& d : {payload() / "bin", payload() / "lib"}) {
            fs::permissions(d, fs::perms::owner_all, fs::perm_options::add, ec);
        }
        fs::remove_all(root, ec);
    }

    StoreFixture(const StoreFixture&) = delete;
    StoreFixture& operator=(const StoreFixture&) = delete;

    fs::path store()   const { return root / "data" / "xpkgs"; }
    fs::path pkgDir()  const { return store() / "xim-x-node"; }
    fs::path payload() const { return pkgDir() / "22.17.1"; }

    void file(const fs::path& rel, std::string_view body = "x") const {
        std::error_code ec;
        fs::create_directories((payload() / rel).parent_path(), ec);
        std::ofstream(payload() / rel) << body;
    }

    std::size_t file_count() const {
        std::error_code ec;
        std::size_t n = 0;
        for (auto it = fs::recursive_directory_iterator(payload(), ec);
             !ec && it != std::default_sentinel; it.increment(ec)) {
            if (it->is_regular_file(ec)) ++n;
        }
        return n;
    }

    // Every direct child of the package directory, which is what seven other
    // places in this tree read as "the versions of this package".
    std::vector<std::string> versions_as_seen_by_the_store() const {
        std::error_code ec;
        std::vector<std::string> names;
        for (auto it = fs::directory_iterator(pkgDir(), ec);
             !ec && it != std::default_sentinel; it.increment(ec)) {
            if (it->is_directory(ec)) names.push_back(it->path().filename().string());
        }
        std::ranges::sort(names);
        return names;
    }
};

// Make renames OUT of `dir` fail, the POSIX way: removing an entry from a
// directory needs write permission on that directory.
void freeze_(const fs::path& dir) {
    std::error_code ec;
    fs::permissions(dir, fs::perms::owner_write | fs::perms::group_write
                             | fs::perms::others_write,
                    fs::perm_options::remove, ec);
}
void thaw_(const fs::path& dir) {
    std::error_code ec;
    fs::permissions(dir, fs::perms::owner_write, fs::perm_options::add, ec);
}

// Windows has no equivalent of "this directory refuses to give up entries",
// so the rollback tests skip there rather than assert something else.
bool running_as_root() { return mcpplibs::os::is_windows || xlings::subos::door::is_admin(); }

}  // namespace

// ── the ordinary case ────────────────────────────────────────────────
Suite PayloadRemove__RemovesAnUnheldPayload{"PayloadRemove.RemovesAnUnheldPayload", [] {
    StoreFixture fx{"plain"};
    fx.file("bin/node");
    fx.file("lib/x.so");

    expect(eq(xim::remove_payload_dir(fx.payload()), xim::RemoveOutcome::Removed));
    expect(!static_cast<bool>(fs::exists(fx.payload())));
}};

Suite PayloadRemove__AnAbsentPayloadIsAlreadyRemoved{"PayloadRemove.AnAbsentPayloadIsAlreadyRemoved", [] {
    StoreFixture fx{"absent"};
    std::error_code ec;
    fs::remove_all(fx.payload(), ec);
    expect(eq(xim::remove_payload_dir(fx.payload()), xim::RemoveOutcome::Removed));
}};

// A read-only file is the first of Windows' three refusals, and the only one
// with a POSIX analogue we can set: clearing the bit must be enough.
Suite PayloadRemove__ClearsReadOnlyAndRetries{"PayloadRemove.ClearsReadOnlyAndRetries", [] {
    StoreFixture fx{"readonly"};
    fx.file("bin/node");
    std::error_code ec;
    fs::permissions(fx.payload() / "bin" / "node", fs::perms::owner_read, ec);

    expect(eq(xim::remove_payload_dir(fx.payload()), xim::RemoveOutcome::Removed));
    expect(!static_cast<bool>(fs::exists(fx.payload())));
}};

// ── where displaced files go ─────────────────────────────────────────
Suite PayloadRemove__TrashLivesOutsideTheStore{"PayloadRemove.TrashLivesOutsideTheStore", [] {
    StoreFixture fx{"trashroot"};
    const auto trash = xim::payload_trash_root(fx.payload());

    expect(fatal(!static_cast<bool>(trash.empty())));
    expect(eq(trash, fx.root / "data" / "trash"));

    // The assertion that matters is not where it IS but where it is NOT:
    // anything under `xpkgs/` is read as a package or a version by seven
    // other places, none of which skip dotfiles.
    auto rel = trash.lexically_relative(fx.store());
    expect(static_cast<bool>(rel.empty() || *rel.begin() == ".."))
        << "trash at " << trash << " is inside the store and would be read "
           "as a package";
}};

Suite PayloadRemove__APayloadOutsideAnyStoreIsNotDisplaced{"PayloadRemove.APayloadOutsideAnyStoreIsNotDisplaced", [] {
    // No `xpkgs` ancestor -> the move strategy has nowhere legitimate to put
    // things, and an untouched payload beats one scattered somewhere nothing
    // will ever sweep.
    auto loose = fs::temp_directory_path() / "xlings-payload-rm-loose" / "thing";
    std::error_code ec;
    fs::remove_all(loose.parent_path(), ec);
    fs::create_directories(loose, ec);
    expect(static_cast<bool>(xim::payload_trash_root(loose).empty()));
    fs::remove_all(loose.parent_path(), ec);
}};

// ── what happens when something really is holding a file ─────────────
//
// Two earlier versions of this section asserted things that could not
// happen, and each failure taught the code something:
//
//   1. "a partial move restores every file it displaced" -- no. The fast path
//      is `remove_all`, which on a partially held tree deletes everything it
//      can reach BEFORE reporting failure. "Roll back to untouched" was never
//      an available outcome, in this version or the one that shipped.
//   2. "freezing a directory makes the removal fail" -- no. `clear_readonly_`
//      chmods it straight back, which is exactly what it is for. On POSIX
//      NOTHING in a tree we own resists us: an open fd does not prevent
//      unlink, and we can always restore write permission. The `Partial`
//      BRANCH is genuinely unreachable on Linux and macOS.
//
// So the branch is not asserted end-to-end here, because it would be
// asserting on a path the test never enters -- a green that means nothing.
// What IS asserted is the verdict function the branch ends in, driven with
// real leftovers. It is production code, not a stub.
Suite PayloadRemove__LeftoversAreStampedIncompleteSoAReinstallRebuilds{"PayloadRemove.LeftoversAreStampedIncompleteSoAReinstallRebuilds", [] {
    StoreFixture fx{"partial"};
    fx.file("lib/held");   // what a holding process would leave behind

    expect(eq(xim::settle_removal(fx.payload(), "22.17.1"), xim::RemoveOutcome::Partial));
    expect(static_cast<bool>(xim::stamped_incomplete(fx.payload())))
        << "without the stamp `payload_has_content` reports a package that is "
           "not there, and the next `xlings install` adopts the leftovers "
           "instead of rebuilding them";
}};

// The other direction, and the one a wrong implementation passes by accident:
// a payload that came off cleanly must NOT be stamped. Stamping there would
// recreate the directory that was just deleted.
Suite PayloadRemove__ACleanRemovalStampsNothing{"PayloadRemove.ACleanRemovalStampsNothing", [] {
    StoreFixture fx{"nostamp"};
    fx.file("bin/f0");

    expect(fatal(eq(xim::remove_payload_dir(fx.payload(), "22.17.1"), xim::RemoveOutcome::Removed)));
    expect(!static_cast<bool>(fs::exists(fx.payload())))
        << "a removal that reported success must leave no directory behind";
}};

// A skeleton of empty directories is the third Windows refusal (a process
// whose working directory is in the tree) and it is NOT a partial removal: a
// payload with no files is not installed, which is what uninstall promises.
Suite PayloadRemove__AnEmptySkeletonIsRemovedNotPartial{"PayloadRemove.AnEmptySkeletonIsRemovedNotPartial", [] {
    StoreFixture fx{"skeleton"};
    // bin/ and lib/ exist, no files anywhere.
    expect(eq(xim::settle_removal(fx.payload(), "22.17.1"), xim::RemoveOutcome::Removed));
    expect(!static_cast<bool>(xim::stamped_incomplete(fx.payload())))
        << "stamping an empty skeleton would make an uninstalled package look "
           "like a broken install forever";
}};

Suite PayloadRemove__AnAlreadyGonePayloadSettlesAsRemoved{"PayloadRemove.AnAlreadyGonePayloadSettlesAsRemoved", [] {
    StoreFixture fx{"settled-gone"};
    std::error_code ec;
    fs::remove_all(fx.payload(), ec);
    expect(eq(xim::settle_removal(fx.payload(), "22.17.1"), xim::RemoveOutcome::Removed));
    expect(!static_cast<bool>(fs::exists(fx.payload())));
}};

// A removal must never add something the store reads as a version. The
// staging directory used to be created beside the version directories, and
// seven places in this tree enumerate `xpkgs/<pkg>/*` as versions without
// skipping dotfiles.
Suite PayloadRemove__RemovalAddsNothingTheStoreReadsAsAVersion{"PayloadRemove.RemovalAddsNothingTheStoreReadsAsAVersion", [] {
    StoreFixture fx{"noversion"};
    for (int i = 0; i < 4; ++i) fx.file("bin/f" + std::to_string(i));
    fx.file("lib/g");

    xim::remove_payload_dir(fx.payload(), "22.17.1");

    // The package directory may be empty now (everything came off), but it
    // must never have gained an entry.
    for (const auto& name : fx.versions_as_seen_by_the_store()) {
        expect(eq(name, "22.17.1"))
            << "removal invented '" << name << "', which every store scan "
               "in this tree reads as a version of this package";
    }
}};

// ── the sweep ────────────────────────────────────────────────────────
Suite PayloadRemove__SweepClearsWhatAnEarlierRemovalParked{"PayloadRemove.SweepClearsWhatAnEarlierRemovalParked", [] {
    StoreFixture fx{"sweep"};
    const auto trash = xim::payload_trash_root(fx.payload());
    std::error_code ec;
    fs::create_directories(trash / "xim-x-node-1.0.0", ec);
    std::ofstream(trash / "xim-x-node-1.0.0" / "leftover") << "x";

    expect(eq(xim::sweep_payload_trash(trash), 0));
    expect(!static_cast<bool>(fs::exists(trash / "xim-x-node-1.0.0")));
    expect(!static_cast<bool>(fs::exists(trash)))
        << "an empty trash directory is noise in the data dir";
}};

Suite PayloadRemove__SweepingNothingIsFine{"PayloadRemove.SweepingNothingIsFine", [] {
    StoreFixture fx{"sweep-empty"};
    expect(eq(xim::sweep_payload_trash(xim::payload_trash_root(fx.payload())), 0));
    expect(eq(xim::sweep_payload_trash({}), 0));
}};

// ── replacing a stale payload (#620) ─────────────────────────────────
//
// The reinstall of a payload whose recipe revision moved on must never leave
// the version without a payload: the old tree is set aside, the new one is
// installed at the real path, and the old one is either deleted (commit) or
// put back (rollback, or destruction without commit).

namespace {

std::string read_(const fs::path& p) {
    std::ifstream in(p);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

Suite PayloadReplace__SetAsideLeavesAnEmptyPathAndParksOutsideTheStore{"PayloadReplace.SetAsideLeavesAnEmptyPathAndParksOutsideTheStore", [] {
    StoreFixture fx{"replace-aside"};
    fx.file("bin/node", "old");
    fx.file(".mcpp_ok", "mcpp");

    auto aside = xim::set_aside_payload(fx.payload());
    expect(fatal(static_cast<bool>(aside))) << aside.error();

    expect(static_cast<bool>(fs::is_directory(fx.payload())));
    expect(static_cast<bool>(fs::is_empty(fx.payload())))
        << "the install hook needs its install_dir, and an empty one";
    expect(eq(read_(aside->parked() / "bin" / "node"), "old"));
    expect(eq(aside->parked().parent_path(), fx.root / "data" / "stale"));

    // Parked where no store scan reads it as a version of this package.
    expect(eq(fx.versions_as_seen_by_the_store(), std::vector<std::string>{"22.17.1"}));
    aside->commit();
}};

Suite PayloadReplace__CommitDeletesTheOldTreeWithWhatOtherToolsWroteIntoIt{"PayloadReplace.CommitDeletesTheOldTreeWithWhatOtherToolsWroteIntoIt", [] {
    StoreFixture fx{"replace-commit"};
    fx.file("bin/node", "old");
    fx.file(".mcpp_ok", "mcpp");
    fx.file(".mcpp-fixup.json", "{}");

    auto aside = xim::set_aside_payload(fx.payload());
    expect(fatal(static_cast<bool>(aside))) << aside.error();
    const auto parked = aside->parked();
    fx.file("bin/node", "new");
    aside->commit();

    expect(eq(read_(fx.payload() / "bin" / "node"), "new"));
    expect(!static_cast<bool>(fs::exists(fx.payload() / ".mcpp_ok")))
        << "a marker written about the old payload must not describe the new one";
    expect(!static_cast<bool>(fs::exists(fx.payload() / ".mcpp-fixup.json")));
    expect(!static_cast<bool>(fs::exists(parked)));
    expect(!static_cast<bool>(fs::exists(fx.root / "data" / "stale")))
        << "an empty parking directory is noise in the data dir";
}};

Suite PayloadReplace__RollbackPutsTheOldPayloadBackAndDropsThePartialOne{"PayloadReplace.RollbackPutsTheOldPayloadBackAndDropsThePartialOne", [] {
    StoreFixture fx{"replace-rollback"};
    fx.file("bin/node", "old");
    fx.file(".mcpp_ok", "mcpp");

    auto aside = xim::set_aside_payload(fx.payload());
    expect(fatal(static_cast<bool>(aside))) << aside.error();
    fx.file("bin/node", "partial");
    fx.file("lib/half-written.so", "partial");

    expect(eq(aside->rollback(), ""));
    expect(eq(read_(fx.payload() / "bin" / "node"), "old"));
    expect(static_cast<bool>(fs::exists(fx.payload() / ".mcpp_ok")));
    expect(!static_cast<bool>(fs::exists(fx.payload() / "lib" / "half-written.so")));
    expect(!static_cast<bool>(fs::exists(fx.root / "data" / "stale")));
}};

// Every early exit of an install step is a scope exit. The destructor is what
// makes all of them restore the old payload without each remembering to.
Suite PayloadReplace__LeavingScopeWithoutCommitRollsBack{"PayloadReplace.LeavingScopeWithoutCommitRollsBack", [] {
    StoreFixture fx{"replace-scope"};
    fx.file("bin/node", "old");
    {
        auto aside = xim::set_aside_payload(fx.payload());
        expect(fatal(static_cast<bool>(aside))) << aside.error();
        fx.file("bin/node", "partial");
    }
    expect(eq(read_(fx.payload() / "bin" / "node"), "old"));
}};

Suite PayloadReplace__AMoveThatIsRefusedLeavesThePayloadInPlace{"PayloadReplace.AMoveThatIsRefusedLeavesThePayloadInPlace", [] {
    if (running_as_root()) skip((std::ostringstream{} << "root ignores directory write bits").str());
    StoreFixture fx{"replace-refused"};
    fx.file("bin/node", "old");
    freeze_(fx.pkgDir());

    auto aside = xim::set_aside_payload(fx.payload());
    thaw_(fx.pkgDir());

    expect(!static_cast<bool>(aside)) << "a reinstall that cannot keep the old payload "
                           "recoverable must not start";
    expect(eq(read_(fx.payload() / "bin" / "node"), "old"));
}};

// ── recovering a parked payload after a crash ─────────────────────────
//
// PayloadReplacement's rollback is a destructor: a kill between the rename
// in `set_aside_payload` and that destructor never runs it, and nothing else
// ever revisits `<data>/stale/` again. These tests drive the marker and the
// sweep that finishes the job on a LATER run, once the parking process is
// gone.

namespace {

// A pid that is guaranteed not to be running: spawn a trivial child and
// reap it before returning, rather than guessing a number. Cross-platform
// through the same process primitives the rest of xlings uses to run one.
int dead_pid_() {
    auto handle = xlings::platform::spawn_command("exit 0");
    auto [code, output] = xlings::platform::wait_or_kill(
        handle, nullptr, std::chrono::seconds(5));
    (void)code; (void)output;
    return handle.pid;
}

fs::path make_stale_root_(std::string_view tag) {
    auto root = fs::temp_directory_path() /
        ("xlings-payload-stale-" + std::string(tag));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    return root;
}

}  // namespace

Suite ParkedPayloadMarker__RoundTrips{"ParkedPayloadMarker.RoundTrips", [] {
    auto stale = make_stale_root_("marker-roundtrip");
    const auto parked = stale / "xim-x-node-22.17.1.stale-4242";
    // A path with characters JSON would otherwise treat as its own escapes,
    // to exercise the escape/unescape pair rather than only the common case.
    const auto original = fs::temp_directory_path() /
        "xpkgs" / "xim-x-node" / "a \"quoted\" \\ name" / "22.17.1";

    xim::write_parked_payload_marker(parked, original, 4242);
    auto marker = xim::read_parked_payload_marker(parked);
    expect(fatal(static_cast<bool>(marker.has_value())));
    expect(eq(marker->payloadDir, original));
    expect(eq(marker->pid, 4242));

    xim::remove_parked_payload_marker(parked);
    expect(!static_cast<bool>(xim::read_parked_payload_marker(parked).has_value()));

    std::error_code ec;
    fs::remove_all(stale, ec);
}};

Suite ParkedPayloadMarker__NoMarkerReadsAsNullopt{"ParkedPayloadMarker.NoMarkerReadsAsNullopt", [] {
    auto stale = make_stale_root_("marker-absent");
    expect(!static_cast<bool>(xim::read_parked_payload_marker(stale / "nothing-here")
                     .has_value()));
    std::error_code ec;
    fs::remove_all(stale, ec);
}};

Suite RecoverParkedPayloads__RestoresAParkedPayloadWhoseOriginalPathIsMissing{"RecoverParkedPayloads.RestoresAParkedPayloadWhoseOriginalPathIsMissing", [] {
    auto stale = make_stale_root_("recover-missing");
    const auto parked = stale / "xim-x-node-22.17.1.stale-1";
    std::error_code ec;
    fs::create_directories(parked / "bin", ec);
    std::ofstream(parked / "bin" / "node") << "old";

    const auto original = fs::temp_directory_path() /
        "xlings-payload-stale-recover-missing-orig" / "22.17.1";
    fs::remove_all(original.parent_path(), ec);   // make sure it is absent

    xim::write_parked_payload_marker(parked, original, dead_pid_());

    expect(eq(xim::recover_parked_payloads(stale), 1));
    expect(static_cast<bool>(fs::exists(original / "bin" / "node")))
        << "the parked payload should have moved back to its original path";
    expect(eq(read_(original / "bin" / "node"), "old"));
    expect(!static_cast<bool>(fs::exists(parked))) << "the parked directory should be gone";
    expect(!static_cast<bool>(fs::exists(stale)))
        << "an emptied stale root is noise in the data dir";

    fs::remove_all(original.parent_path(), ec);
}};

Suite RecoverParkedPayloads__RestoresAParkedPayloadWhoseOriginalIsTheEmptyPlaceholder{"RecoverParkedPayloads.RestoresAParkedPayloadWhoseOriginalIsTheEmptyPlaceholder", [] {
    // The exact shape set_aside_payload leaves behind when a crash lands
    // between the rename and the destructor running: the parked copy holds
    // the old payload, and the real path holds the empty directory
    // set_aside_payload recreates right after parking it.
    auto stale = make_stale_root_("recover-placeholder");
    const auto parked = stale / "xim-x-node-22.17.1.stale-1";
    std::error_code ec;
    fs::create_directories(parked / "bin", ec);
    std::ofstream(parked / "bin" / "node") << "old";

    const auto original = fs::temp_directory_path() /
        "xlings-payload-stale-recover-placeholder-orig" / "22.17.1";
    fs::remove_all(original.parent_path(), ec);
    fs::create_directories(original, ec);   // empty placeholder

    xim::write_parked_payload_marker(parked, original, dead_pid_());

    expect(eq(xim::recover_parked_payloads(stale), 1));
    expect(eq(read_(original / "bin" / "node"), "old"));
    expect(!static_cast<bool>(fs::exists(parked)));

    fs::remove_all(original.parent_path(), ec);
}};

Suite RecoverParkedPayloads__DeletesAParkedPayloadWhoseOriginalHoldsANewerPayload{"RecoverParkedPayloads.DeletesAParkedPayloadWhoseOriginalHoldsANewerPayload", [] {
    auto stale = make_stale_root_("recover-superseded");
    const auto parked = stale / "xim-x-node-22.17.1.stale-1";
    std::error_code ec;
    fs::create_directories(parked / "bin", ec);
    std::ofstream(parked / "bin" / "node") << "old";

    const auto original = fs::temp_directory_path() /
        "xlings-payload-stale-recover-superseded-orig" / "22.17.1";
    fs::remove_all(original.parent_path(), ec);
    fs::create_directories(original / "bin", ec);
    std::ofstream(original / "bin" / "node") << "new";   // already replaced

    xim::write_parked_payload_marker(parked, original, dead_pid_());

    expect(eq(xim::recover_parked_payloads(stale), 1));
    expect(!static_cast<bool>(fs::exists(parked)))
        << "the superseded parked copy should be discarded";
    expect(eq(read_(original / "bin" / "node"), "new"))
        << "recovery must never overwrite what already replaced the parked "
           "payload";

    fs::remove_all(original.parent_path(), ec);
}};

Suite RecoverParkedPayloads__EntriesOfALiveProcessAreUntouched{"RecoverParkedPayloads.EntriesOfALiveProcessAreUntouched", [] {
    auto stale = make_stale_root_("recover-live");
    const auto parked = stale / "xim-x-node-22.17.1.stale-1";
    std::error_code ec;
    fs::create_directories(parked / "bin", ec);
    std::ofstream(parked / "bin" / "node") << "old";

    const auto original = fs::temp_directory_path() /
        "xlings-payload-stale-recover-live-orig" / "22.17.1";
    fs::remove_all(original.parent_path(), ec);   // absent, same as the
                                                    // crash case above

    xim::write_parked_payload_marker(parked, original, xlings::platform::get_pid());

    expect(eq(xim::recover_parked_payloads(stale), 0))
        << "an entry whose owning process is still running must not be "
           "touched -- it may yet run its own rollback";
    expect(static_cast<bool>(fs::exists(parked)));
    expect(static_cast<bool>(xim::read_parked_payload_marker(parked).has_value()));
    expect(!static_cast<bool>(fs::exists(original)))
        << "recovery must not act on this entry at all";

    fs::remove_all(stale, ec);
    fs::remove_all(original.parent_path(), ec);
}};

Suite RecoverParkedPayloads__AnEntryWithNoMarkerIsLeftAlone{"RecoverParkedPayloads.AnEntryWithNoMarkerIsLeftAlone", [] {
    // Not every directory under stale/ is necessarily ours: nothing says a
    // marker-less one is safe to touch, so it is left exactly as found.
    auto stale = make_stale_root_("recover-no-marker");
    const auto mystery = stale / "something-else.stale-1";
    std::error_code ec;
    fs::create_directories(mystery, ec);
    std::ofstream(mystery / "file") << "x";

    expect(eq(xim::recover_parked_payloads(stale), 0));
    expect(static_cast<bool>(fs::exists(mystery / "file")));

    fs::remove_all(stale, ec);
}};

Suite RecoverParkedPayloads__SweepingAnAbsentStaleRootIsFine{"RecoverParkedPayloads.SweepingAnAbsentStaleRootIsFine", [] {
    expect(eq(xim::recover_parked_payloads({}), 0));
    expect(eq(xim::recover_parked_payloads(
                  fs::temp_directory_path() / "xlings-no-such-stale-root"), 0));
}};
