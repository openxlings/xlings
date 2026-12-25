// tests/unit/test_shim_identity.cpp — what a file in a subos bin IS (#615).
//
// WHAT THESE DEFEND. A shim used to be "ours" and "current" for one reason:
// it was the entry binary's file object. Windows shims are hard links, and an
// upgrade replaces the entry's file object on purpose, so after `self update`
// every shim was at once "somebody else's file" and still running the
// previous client -- with nothing able to put it back.
//
// The load-bearing properties:
//
//   * ownership comes from CONTENT (the marker, or the legacy fingerprint),
//     never from what a file links to;
//   * currency comes from identity or identical bytes, so the copy fallback
//     is not rewritten on every rebuild;
//   * an unreadable file is Unknown, never Stale -- nothing that could not be
//     read is replaced;
//   * the #615 mechanism itself, reproduced on POSIX with hard links, so the
//     Linux CI exercises the code the Windows fix depends on.
import std;
import xlings.core.xvm.shim_identity;
import xlings.entry.resolve;
import xlings.core.xvm.shim_table;
import xlings.core.entry_binary;
import xlings.core.xself.init;
import luban.platform;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace xvm = xlings::xvm;
namespace fs = std::filesystem;

namespace {

fs::path make_temp_dir(std::string_view tag) {
    auto root = fs::temp_directory_path()
        / std::format("xlings-shim-identity-{}-{}", tag,
                      std::chrono::steady_clock::now()
                          .time_since_epoch().count());
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

void write_file(const fs::path& p, std::string_view content) {
    std::ofstream out(p, std::ios::binary);
    out << content;
}

// A "build": the statement plus something that makes this build's bytes its own.
std::string marked_build(std::string_view tag) {
    return std::format("MZ..{}..{}..", xvm::multicall_statement(), tag);
}

// A door as the releases placed it: 2026.12.17.1 stated its loader protocol, the ones after it their release too.
std::string door_build(std::string_view release) {
    return std::format("MZ..{}..{}{}..", xvm::door_statement(), release.empty() ? "" : "XLINGS_DOOR_BUILD=", release);
}

// From 2026.12.23.1 on a door carries the marker of every xlings entry too.
std::string marked_door_build(std::string_view release) { return door_build(release) + xvm::multicall_statement(); }

std::string legacy_build(std::string_view tag) {
    return std::format("MZ..[xlings:self]: failed to create shim {{}} - {{}}..{}",
                       tag);
}

bool hard_link(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_hard_link(from, to, ec);
    return !ec;
}

} // namespace

UTest ShimIdentity__SameFileObjectIsCurrent{"ShimIdentity.SameFileObjectIsCurrent", [] {
    auto root = make_temp_dir("same");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    expect(fatal(static_cast<bool>(hard_link(entry, root / "node"))));

    xvm::ShimClassifier c(entry);
    expect(eq(c.classify(root / "node").state, xvm::ShimState::Current));
    fs::remove_all(root);
}};

UTest ShimIdentity__SymlinkToTheEntryIsCurrent{"ShimIdentity.SymlinkToTheEntryIsCurrent", [] {
    auto root = make_temp_dir("symlink");
    auto entry = root / "entry";
    write_file(entry, "anything");
    std::error_code ec;
    fs::create_symlink(entry, root / "node", ec);
    if (ec) skip((std::ostringstream{} << "no symlink privilege").str());

    xvm::ShimClassifier c(entry);
    expect(eq(c.classify(root / "node").state, xvm::ShimState::Current));
    fs::remove_all(root);
}};

// What `create_shim` writes on a filesystem without hard links. Calling it
// stale would rewrite it on every rebuild, forever.
UTest ShimIdentity__ByteIdenticalCopyIsCurrent{"ShimIdentity.ByteIdenticalCopyIsCurrent", [] {
    auto root = make_temp_dir("copy");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    fs::copy_file(entry, root / "node");

    xvm::ShimClassifier c(entry);
    expect(eq(c.classify(root / "node").state, xvm::ShimState::Current));
    fs::remove_all(root);
}};

// The #615 state: a pre-marker build left behind by an older client.
UTest ShimIdentity__LegacyBuildIsStaleWithoutHandoff{"ShimIdentity.LegacyBuildIsStaleWithoutHandoff", [] {
    auto root = make_temp_dir("legacy");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    write_file(root / "mcpp", legacy_build("2026.9.20.1"));

    xvm::ShimClassifier c(entry);
    auto id = c.classify(root / "mcpp");
    expect(eq(id.state, xvm::ShimState::Stale));
    expect(!id.hands_off())
        << "a legacy build runs its own dispatcher; it cannot hand off";
    fs::remove_all(root);
}};

UTest ShimIdentity__MarkedOlderBuildIsStaleAndHandsOff{"ShimIdentity.MarkedOlderBuildIsStaleAndHandsOff", [] {
    auto root = make_temp_dir("marked");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    write_file(root / "clang", marked_build("v1"));

    xvm::ShimClassifier c(entry);
    auto id = c.classify(root / "clang");
    expect(eq(id.state, xvm::ShimState::Stale));
    expect(id.hands_off());
    fs::remove_all(root);
}};

// A home's entry is a door since 2026.12.17.1, and its shims are links to it. One of another release read as
// somebody's program: after `self update` no shim followed the entry, and doctor called each "not ours" (#800).
UTest ShimIdentity__ADoorOfAnotherReleaseIsStaleAndRunsItsOwnCode{"ShimIdentity.ADoorOfAnotherReleaseIsStaleAndRunsItsOwnCode", [] {
    auto root = make_temp_dir("door");
    auto entry = root / "entry";
    write_file(entry, marked_door_build("2026.12.24.1"));
    const auto kind_of = [&](std::string_view name, const std::string& build) {
        write_file(root / name, build);
        const auto id = xvm::ShimClassifier(entry).classify(root / name);
        expect(eq(id.state, xvm::ShimState::Stale)) << name;
        return id;
    };
    for (const auto& door : {kind_of("first", door_build("")), kind_of("unmarked", door_build("2026.12.22.2")),
                             kind_of("marked", marked_door_build("2026.12.23.1"))}) {
        expect(!door.hands_off()) << "a door runs itself, not the entry";
        expect(door.dispatches()) << "and starts xlings for the home it is in";
    }
    // The program before the door, or a door before the program: each follows the entry the home has.
    expect(kind_of("older", marked_build("2026.12.5.3")).hands_off());
    // The program knew the door's words until it put them together, and is the program.
    expect(kind_of("both", door_build("") + "XLINGS_DOOR_BUILD=" + marked_build("2026.12.22.2")).hands_off());
    expect(!kind_of("legacy", legacy_build("2026.9.20.1")).dispatches());
    fs::remove_all(root);
}};

// The text the library looks for is the one the two programs carry; the library itself does not hold it.
UTest ShimIdentity__TheTextLookedForIsTheOneAnEntryCarries{"ShimIdentity.TheTextLookedForIsTheOneAnEntryCarries", [] {
    expect(eq(xvm::multicall_statement(), std::string(xlings::entry::resolve::kMulticallMarker)));
}};

// The scanner reads in chunks; a marker straddling a chunk boundary must
// still be found, or a large real build would read as somebody's program.
UTest ShimIdentity__MarkerAcrossAChunkBoundaryIsFound{"ShimIdentity.MarkerAcrossAChunkBoundaryIsFound", [] {
    auto root = make_temp_dir("boundary");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    std::string big((1u << 20) - 10, 'x');
    big += xvm::multicall_statement();
    big += "tail";
    write_file(root / "big", big);

    xvm::ShimClassifier c(entry);
    auto id = c.classify(root / "big");
    expect(eq(id.state, xvm::ShimState::Stale));
    expect(id.hands_off());
    fs::remove_all(root);
}};

UTest ShimIdentity__SomebodysProgramIsForeign{"ShimIdentity.SomebodysProgramIsForeign", [] {
    auto root = make_temp_dir("foreign");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    write_file(root / "theirs", "\x7f" "ELF a real program that is not xlings");

    xvm::ShimClassifier c(entry);
    expect(eq(c.classify(root / "theirs").state, xvm::ShimState::Foreign));
    fs::remove_all(root);
}};

// A symlink to anything but the entry is not a shim this home wrote -- even
// when its target happens to be an xlings build.
UTest ShimIdentity__SymlinkElsewhereIsForeignWhateverItPointsAt{"ShimIdentity.SymlinkElsewhereIsForeignWhateverItPointsAt", [] {
    auto root = make_temp_dir("symlink-elsewhere");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    write_file(root / "other-xlings", marked_build("v1"));
    std::error_code ec;
    fs::create_symlink(root / "other-xlings", root / "node", ec);
    if (ec) skip((std::ostringstream{} << "no symlink privilege").str());

    xvm::ShimClassifier c(entry);
    expect(eq(c.classify(root / "node").state, xvm::ShimState::Foreign));
    fs::remove_all(root);
}};

// "Could not read" is not evidence. A file xlings would replace must be one
// it could prove is an xlings build.
UTest ShimIdentity__UnreadableIsUnknownNeverStale{"ShimIdentity.UnreadableIsUnknownNeverStale", [] {
    if constexpr (luban::platform::is_windows) {
        skip((std::ostringstream{} << "POSIX permission bits").str());
    } else {
        auto root = make_temp_dir("unreadable");
        auto entry = root / "entry";
        write_file(entry, marked_build("v2"));
        write_file(root / "locked", legacy_build("old"));
        fs::permissions(root / "locked", fs::perms::none);
        std::ifstream probe(root / "locked");
        if (probe.is_open()) {
            fs::permissions(root / "locked", fs::perms::owner_all);
            fs::remove_all(root);
            skip((std::ostringstream{} << "running with permission to read anything (root)").str());
        }

        xvm::ShimClassifier c(entry);
        expect(eq(c.classify(root / "locked").state, xvm::ShimState::Unknown));
        fs::permissions(root / "locked", fs::perms::owner_all);
        fs::remove_all(root);
    }
}};

// ─── the #615 mechanism, reproduced where CI can see it ─────────────
//
// Hard links, as on Windows: replace the entry the way an upgrade does, and
// the shim that was current a moment ago is an older build than the entry.
// The table then relinks it -- the name stays, the file behind it changes.
UTest ShimIdentity__ReplacingTheEntryDetachesHardLinkShimsAndRepointHeals{"ShimIdentity.ReplacingTheEntryDetachesHardLinkShimsAndRepointHeals", [] {
  for (const auto& build : {marked_build, door_build, marked_door_build}) {
    auto root = make_temp_dir("mechanism");
    auto bin = root / "bin";
    fs::create_directories(bin);
    auto entry = root / "entry";
    write_file(entry, build("v1"));
    expect(fatal(static_cast<bool>(hard_link(entry, bin / "mcpp"))));
    expect(fatal(eq(xvm::ShimClassifier(entry).classify(bin / "mcpp").state, xvm::ShimState::Current)));

    auto payload = root / "payload";
    write_file(payload, build("v2"));
    expect(fatal(static_cast<bool>(luban::platform::atomic_replace_executable(payload, entry))));

    auto scan = xvm::scan_actual(bin, entry);
    expect(fatal(static_cast<bool>(scan.stale.contains("mcpp"))))
        << "an upgrade detached the shim and nothing noticed";
    expect(static_cast<bool>(scan.foreign.empty()))
        << "an older xlings build was read as somebody else's program";

    auto diff = xvm::plan_table({"mcpp"}, scan, {});
    expect(fatal(eq(diff.toRepoint, std::vector<std::string>{"mcpp"})));
    expect(static_cast<bool>(diff.toAdd.empty()));
    expect(static_cast<bool>(diff.toRemove.empty()));

    auto report = xvm::apply_table(diff, bin, entry);
    expect(eq(report.repointed, std::vector<std::string>{"mcpp"}));
    expect(static_cast<bool>(report.failed.empty()));
    expect(static_cast<bool>(xvm::same_bytes(bin / "mcpp", entry)));
    expect(static_cast<bool>(xvm::plan_table({"mcpp"}, xvm::scan_actual(bin, entry), {})
                    .empty()))
        << "a relink that leaves work behind churns on every rebuild";
    fs::remove_all(root);
  }
}};

// What a running program held at an update stands beside each shim as `<name>.xlings.old`. The entry's own says when
// the program has ended: with it, every directory's go, and nothing that is not xlings' does.
UTest ShimIdentity__WhatAnUpdatePutAsideIsRemovedOnceNothingRunsFromIt{"ShimIdentity.WhatAnUpdatePutAsideIsRemovedOnceNothingRunsFromIt", [] {
    const auto home = make_temp_dir("displaced");
    const std::string exe = luban::platform::on_windows() ? ".exe" : "";
    for (const auto* dir : {"bin", "subos/default/bin", "subos/other/bin"}) fs::create_directories(home / dir);
    write_file(home / "bin" / ("xlings" + exe), door_build("v2"));
    const auto entrys = home / "bin" / ("xlings" + exe + ".xlings.old");
    std::vector<fs::path> shims;
    for (const auto* subos : {"default", "other"}) {
        shims.push_back(home / "subos" / subos / "bin" / ("node" + exe + ".xlings.old"));
        write_file(shims.back(), door_build("v1"));
    }
    const auto theirs = home / "subos" / "other" / "bin" / "their-tool.xlings.old";
    write_file(theirs, "a program of the person's");
    const auto note = home / "bin" / ".xlings-put-aside";
    expect(eq(xlings::xself::sweep_displaced_shims(home), 0u)) << "nothing in bin/ says so: one listing, nothing read";
    expect(fs::exists(shims.front()));

    // `self update` through a SubOS's shim (#802): the entry's own goes at once, the running shim's stays, and the
    // change that put it aside noted it in bin/.
    write_file(note, "");
    expect(eq(xlings::xself::sweep_displaced_shims(home), 2u));
    for (const auto& shim : shims) expect(!fs::exists(shim)) << shim.string();
    expect(!fs::exists(note)) << "nothing is left to remove";
    expect(fs::exists(theirs));

    // The entry's own, still there, says as much.
    write_file(entrys, door_build("v1"));
    write_file(shims.back(), door_build("v1"));
    expect(eq(xlings::xself::sweep_displaced_shims(home), 2u));
    expect(!fs::exists(entrys));
    expect(!fs::exists(shims.back()));
    expect(fs::exists(theirs));
    expect(fs::exists(home / "bin" / ("xlings" + exe)));
    fs::remove_all(home);
}};

// What the relinking of an upgrade cannot remove yet is noted, and goes with a later change. Removal is refused
// here by the directory; a system that lets this user remove it anyway has nothing to show.
UTest ShimIdentity__WhatIsStillHeldIsRemovedByALaterChange{"ShimIdentity.WhatIsStillHeldIsRemovedByALaterChange", except{mcpplibs::mtest::platform::windows}, [] {
    const auto home = make_temp_dir("held");
    for (const auto* dir : {"bin", "subos/default/bin"}) fs::create_directories(home / dir);
    write_file(home / "bin" / "xlings", door_build("v2"));
    const auto bin = home / "subos" / "default" / "bin";
    const auto aside = bin / "node.xlings.old";
    write_file(aside, door_build("v1"));
    fs::permissions(bin, fs::perms::owner_read | fs::perms::owner_exec);
    const auto summary = xlings::xself::repoint_stale_shims(home);
    fs::permissions(bin, fs::perms::owner_all);
    if (summary.swept == 0) {
        expect(fs::exists(home / "bin" / ".xlings-put-aside"));
        expect(eq(xlings::xself::sweep_displaced_shims(home), 1u));
    }
    expect(!fs::exists(aside));
    fs::remove_all(home);
}};

// `self update` replaced the entry twice per run with the same bytes, and on
// Windows every replacement detaches every shim. Identical bytes are not a
// replacement.
UTest ShimIdentity__ReplacingWithIdenticalBytesKeepsTheFileObject{"ShimIdentity.ReplacingWithIdenticalBytesKeepsTheFileObject", [] {
    auto root = make_temp_dir("identical");
    auto entry = root / "entry";
    write_file(entry, marked_build("v2"));
    expect(fatal(static_cast<bool>(hard_link(entry, root / "shim"))));
    auto payload = root / "payload";
    fs::copy_file(entry, payload);

    expect(fatal(static_cast<bool>(xlings::entry_binary::replace_with(payload, entry,
                                                   "xlings@2", "2"))));
    std::error_code ec;
    expect(static_cast<bool>(fs::equivalent(root / "shim", entry, ec)))
        << "an identical payload replaced the entry's file object anyway";
    fs::remove_all(root);
}};

UTest ShimIdentity__SameBytes{"ShimIdentity.SameBytes", [] {
    auto root = make_temp_dir("bytes");
    write_file(root / "a", "same");
    write_file(root / "b", "same");
    write_file(root / "c", "diff");
    expect(static_cast<bool>(xvm::same_bytes(root / "a", root / "b")));
    expect(!static_cast<bool>(xvm::same_bytes(root / "a", root / "c")));
    expect(!static_cast<bool>(xvm::same_bytes(root / "a", root / "missing")))
        << "a read failure must never read as 'nothing to do'";
    fs::remove_all(root);
}};

// ─── a home that takes a newer runner (mcpp-community/mcpp design 2026-12-21 D17) ───
//
// A runner home's names are links to the runner (copies where the system makes no link). The
// runner itself is not an xlings build, so a name made with the previous runner version read as
// somebody else's program and went on starting that version. Given the previous version as a
// former entry, the link and the copy are this home's and follow the runner the home has now.
UTest ShimIdentity__NamesOfAPreviousRunnerVersionFollowTheRunner{"ShimIdentity.NamesOfAPreviousRunnerVersionFollowTheRunner", [] {
    auto root = make_temp_dir("runner-version");
    auto bin = root / "bin";
    fs::create_directories(bin);
    auto older = root / "xim-x-okrun" / "0.8.3" / "bin" / "okrun";
    auto newer = root / "xim-x-okrun" / "0.8.4" / "bin" / "okrun";
    fs::create_directories(older.parent_path());
    fs::create_directories(newer.parent_path());
    write_file(older, "a runner, 0.8.3");
    write_file(newer, "a runner, 0.8.4");
    write_file(bin / "copied", "a runner, 0.8.3");
    std::error_code ec;
    fs::create_symlink(older, bin / "linked", ec);
    const bool linked = !ec;

    auto without = xvm::scan_actual(bin, newer);
    expect(!without.stale.contains("copied")) << "a copy of another program is not this home's";

    auto scan = xvm::scan_actual(bin, newer, {older});
    expect(fatal(static_cast<bool>(scan.stale.contains("copied")))) << "a copy of the previous runner was not this home's";
    if (linked) expect(static_cast<bool>(scan.stale.contains("linked"))) << "a link to the previous runner was not this home's";

    auto report = xvm::apply_table(xvm::plan_table({"copied", "linked"}, scan, {}), bin, newer);
    expect(static_cast<bool>(report.failed.empty()));
    expect(static_cast<bool>(xvm::same_bytes(bin / "copied", newer)));
    if (linked) expect(static_cast<bool>(xvm::same_bytes(bin / "linked", newer)));
    fs::remove_all(root);
}};
