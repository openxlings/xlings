// tests/unit/test_shim_table.cpp — the routing table's whole decision.
//
// WHAT THESE DEFEND. A shim file is a link to the entry binary: it carries no
// version and no owner, so it can only mean ROUTING ("this name dispatches
// through xlings"), never STATE ("this subos has that version active"). Before
// this module those two meanings shared one directory, written by two scopes
// and read by three readers that each assumed a different one — and the files
// that most needed reporting, a project-scope install's entries in the global
// bin, were the ones no reader could see at all.
//
// So the load-bearing properties here are not "the diff is a set difference".
// They are:
//
//   * a name is desired because the WORKSPACE says so, never because a file
//     exists or a payload looks healthy (an earlier draft probed the payload
//     and would have dropped every alias package and every broken install out
//     of the table, downgrading dispatch's precise error into the shell's
//     "command not found");
//   * a file that is NOT one of our shims is never removed, however much its
//     name looks like ours;
//   * the entry binary's own link is never removed, and IS created when the
//     workspace actually has it — both directions, for different reasons.
import std;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.shim_table;
import xlings.core.xvm.shim;
import xlings.core.system;
import xlings.core.xself;
import xlings.core.xself.upgrade;
import xlings.home.format;
import xlings.entry.record;
import nlohmann.json;
import luban.platform;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace xvm = xlings::xvm;
namespace fs = std::filesystem;

namespace {

// Platform suffix, spelled out rather than taken from the module under test:
// if `shim_filename` ever stopped adding `.exe` these tests must fail, and
// they cannot if they ask the same function for the answer.
std::string named(std::string_view base) {
    if constexpr (luban::platform::is_windows) {
        return std::string(base) + ".exe";
    } else {
        return std::string(base);
    }
}

xvm::VersionDB db_with_program(const std::string& target,
                               const std::string& version,
                               const std::string& kind = "program") {
    xvm::VersionDB db;
    xvm::add_version(db, target, version, "/pkg/" + target, kind, "", "");
    return db;
}

fs::path make_temp_dir(std::string_view tag) {
    auto root = fs::temp_directory_path()
        / std::format("xlings-shim-table-{}-{}", tag,
                      std::chrono::steady_clock::now()
                          .time_since_epoch().count());
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

} // namespace

// ─── compute_desired: the workspace decides, and only the workspace ──
UTest ShimTableDesired__ActiveProgramIsDesired{"ShimTableDesired.ActiveProgramIsDesired", [] {
    auto db = db_with_program("node", "22.17.1");
    xvm::Workspace active{{"node", "22.17.1"}};

    auto desired = xvm::compute_desired(db, active, {});

    expect(static_cast<bool>(desired.contains(named("node"))));
    expect(eq(desired.size(), 1u));
}};

// The clause that actually excluded all 23 leaked names measured on a real
// home. They were registered, they had payloads — they simply were not active
// in the subos whose bin held the file.
UTest ShimTableDesired__RegisteredButNotActiveIsNotDesired{"ShimTableDesired.RegisteredButNotActiveIsNotDesired", [] {
    auto db = db_with_program("slang", "2025.10");
    xvm::Workspace active;   // nothing active here

    expect(static_cast<bool>(xvm::compute_desired(db, active, {}).empty()));
}};

UTest ShimTableDesired__EmptyVersionIsNotAnActiveVersion{"ShimTableDesired.EmptyVersionIsNotAnActiveVersion", [] {
    auto db = db_with_program("node", "22.17.1");
    xvm::Workspace active{{"node", ""}};

    expect(static_cast<bool>(xvm::compute_desired(db, active, {}).empty()));
}};

// lib and files packages are registered in xvm on purpose — they need version
// management too — but nothing execs them, so they get no name on PATH.
UTest ShimTableDesired__NonProgramKindsAreNotDesired{"ShimTableDesired.NonProgramKindsAreNotDesired", [] {
    for (const auto* kind : {"lib", "files"}) {
        auto db = db_with_program("libfoo", "1.0", kind);
        xvm::Workspace active{{"libfoo", "1.0"}};
        expect(static_cast<bool>(xvm::compute_desired(db, active, {}).empty()))
            << "kind=" << kind;
    }
}};

// A name active in the workspace but absent from the DB cannot be spelled or
// dispatched. Skipped rather than guessed at.
UTest ShimTableDesired__ActiveWithoutDbEntryIsNotDesired{"ShimTableDesired.ActiveWithoutDbEntryIsNotDesired", [] {
    xvm::VersionDB db;
    xvm::Workspace active{{"ghost", "1.0"}};

    expect(static_cast<bool>(xvm::compute_desired(db, active, {}).empty()));
}};

// The reason the table exists at all: a project's own bin is never on PATH, so
// its command names have to appear in the bin directory that is.
UTest ShimTableDesired__ProjectCommandsJoinTheTable{"ShimTableDesired.ProjectCommandsJoinTheTable", [] {
    auto db = db_with_program("cmake", "3.30");
    xvm::Workspace active{{"cmake", "3.30"}};

    std::vector<xvm::ProjectContribution> projects{
        { .root = "/home/u/work/api", .commands = {"node", "npm"} },
    };

    auto desired = xvm::compute_desired(db, active, projects);

    expect(static_cast<bool>(desired.contains(named("cmake"))));
    expect(static_cast<bool>(desired.contains(named("node"))));
    expect(static_cast<bool>(desired.contains(named("npm"))));
}};

// A project whose state file is gone or unparseable contributes nothing. This
// IS the reclamation path for a deleted project: its names simply stop being
// desired, and the next rebuild takes them out of every subos.
UTest ShimTableDesired__UnreadableProjectContributesNothing{"ShimTableDesired.UnreadableProjectContributesNothing", [] {
    xvm::VersionDB db;
    std::vector<xvm::ProjectContribution> projects{
        { .root = "/gone", .commands = {"node"}, .readable = false },
    };

    expect(static_cast<bool>(xvm::compute_desired(db, {}, projects).empty()));
}};

// ─── plan_table: what a rebuild would change ────────────────────────
UTest ShimTablePlan__AddsMissingAndRemovesStale{"ShimTablePlan.AddsMissingAndRemovesStale", [] {
    std::set<std::string> desired{named("node"), named("npm")};
    xvm::ActualScan actual;
    actual.ours = {named("npm"), named("slang")};

    auto diff = xvm::plan_table(desired, actual, {});

    expect(fatal(eq(diff.toAdd.size(), 1u)));
    expect(eq(diff.toAdd.front(), named("node")));
    expect(fatal(eq(diff.toRemove.size(), 1u)));
    expect(eq(diff.toRemove.front(), named("slang")));
}};

UTest ShimTablePlan__MatchingTableIsEmptyDiff{"ShimTablePlan.MatchingTableIsEmptyDiff", [] {
    std::set<std::string> desired{named("node")};
    xvm::ActualScan actual;
    actual.ours = {named("node")};

    expect(static_cast<bool>(xvm::plan_table(desired, actual, {}).empty()));
}};

// Someone's own binary sitting in a bin directory. It is reported and left
// alone — and, critically, a desired name that collides with it is NOT queued
// for creation, because creating it would overwrite their file.
UTest ShimTablePlan__ForeignFileIsNeverRemovedNorOverwritten{"ShimTablePlan.ForeignFileIsNeverRemovedNorOverwritten", [] {
    std::set<std::string> desired{named("node"), named("npm")};
    xvm::ActualScan actual;
    actual.ours = {};
    actual.foreign = {named("node")};

    auto diff = xvm::plan_table(desired, actual, {});

    expect(fatal(eq(diff.toAdd.size(), 1u)));
    expect(eq(diff.toAdd.front(), named("npm")));
    expect(static_cast<bool>(diff.toRemove.empty()));
    expect(fatal(eq(diff.foreign.size(), 1u)));
    expect(eq(diff.foreign.front(), named("node")));
}};

// `ensure_subos_shims` puts the entry binary's link in a home subos that never
// installed the package. Nothing in the workspace justifies that file, so an
// unguarded diff reads it as stale and deletes the one file every other shim
// points at.
UTest ShimTablePlan__ReservedNameIsNeverRemoved{"ShimTablePlan.ReservedNameIsNeverRemoved", [] {
    std::set<std::string> desired;            // workspace knows nothing
    xvm::ActualScan actual;
    actual.ours = {named("xlings")};

    auto diff = xvm::plan_table(desired, actual, {"xlings"});

    expect(static_cast<bool>(diff.toRemove.empty()));
    expect(static_cast<bool>(diff.toAdd.empty()));
}};

// The other direction. `xlings` is also a real package: installing it into a
// subos must give that subos its shim. Protection is removal-only.
UTest ShimTablePlan__ReservedNameIsStillAddedWhenActive{"ShimTablePlan.ReservedNameIsStillAddedWhenActive", [] {
    std::set<std::string> desired{named("xlings")};
    xvm::ActualScan actual;                   // nothing on disk yet

    auto diff = xvm::plan_table(desired, actual, {"xlings"});

    expect(fatal(eq(diff.toAdd.size(), 1u)));
    expect(eq(diff.toAdd.front(), named("xlings")));
}};

// ─── stale shims (#615): ours, so the same keep/remove rule ──────────
UTest ShimTablePlan__DesiredStaleShimIsRepointedNotAdded{"ShimTablePlan.DesiredStaleShimIsRepointedNotAdded", [] {
    xvm::ActualScan actual;
    actual.stale = {{named("mcpp"), false}};

    auto diff = xvm::plan_table({named("mcpp")}, actual, {});

    expect(eq(diff.toRepoint, std::vector<std::string>{named("mcpp")}));
    expect(static_cast<bool>(diff.toAdd.empty()))
        << "a name that has a (stale) file must be relinked, not re-added";
    expect(static_cast<bool>(diff.toRemove.empty()));
    expect(!static_cast<bool>(diff.empty()));
}};

UTest ShimTablePlan__UndesiredStaleShimIsRemoved{"ShimTablePlan.UndesiredStaleShimIsRemoved", [] {
    xvm::ActualScan actual;
    actual.stale = {{named("gone"), true}};

    auto diff = xvm::plan_table({}, actual, {});

    expect(eq(diff.toRemove, std::vector<std::string>{named("gone")}));
    expect(static_cast<bool>(diff.toRepoint.empty()));
}};

// The entry's own name in a subos that never installed the package: kept
// by the reserved rule, and kept CURRENT -- this is the PATH `xlings` that
// printed the previous version after every Windows upgrade.
UTest ShimTablePlan__ReservedStaleShimIsRepointed{"ShimTablePlan.ReservedStaleShimIsRepointed", [] {
    xvm::ActualScan actual;
    actual.stale = {{named("xlings"), false}};

    auto diff = xvm::plan_table({}, actual, {"xlings"});

    expect(eq(diff.toRepoint, std::vector<std::string>{named("xlings")}));
    expect(static_cast<bool>(diff.toRemove.empty()));
}};

UTest ShimTablePlan__UnreadableFileIsNeverReplaced{"ShimTablePlan.UnreadableFileIsNeverReplaced", [] {
    xvm::ActualScan actual;
    actual.unknown = {named("node")};

    auto diff = xvm::plan_table({named("node")}, actual, {});

    expect(static_cast<bool>(diff.toAdd.empty()));
    expect(static_cast<bool>(diff.toRepoint.empty()));
    expect(static_cast<bool>(diff.toRemove.empty()));
    expect(eq(diff.unknown, std::vector<std::string>{named("node")}));
}};

// ─── scan_actual: which files are ours ──────────────────────────────
UTest ShimTableScan__ClassifiesLinksToTheEntryBinaryAsOurs{"ShimTableScan.ClassifiesLinksToTheEntryBinaryAsOurs", [] {
    auto root = make_temp_dir("scan");
    auto entry = root / "xlings-entry";
    auto bin = root / "bin";
    fs::create_directories(bin);
    { std::ofstream out(entry); out << "entry"; }

    std::error_code ec;
    fs::create_symlink(entry, bin / named("node"), ec);
    if (ec) {
        // No symlink privilege (unprivileged Windows): a hard link is what
        // `create_shim` falls back to, and `equivalent` must answer for it too.
        ec.clear();
        fs::create_hard_link(entry, bin / named("node"), ec);
    }
    expect(fatal(!static_cast<bool>(ec))) << ec.message();

    { std::ofstream out(bin / named("their-tool")); out << "not ours"; }

    auto scan = xvm::scan_actual(bin, entry);

    expect(static_cast<bool>(scan.ours.contains(named("node"))));
    expect(!static_cast<bool>(scan.ours.contains(named("their-tool"))));
    expect(fatal(eq(scan.foreign.size(), 1u)));
    expect(eq(scan.foreign.front(), named("their-tool")));

    fs::remove_all(root, ec);
}};

// Windows-only in origin, asserted everywhere because the filter is.
//
// A shim that cannot be unlinked because it is running gets renamed to
// `<name>.xlings.old` and scheduled for deletion at reboot. That leftover is
// still a link to the entry binary, so an unfiltered scan would claim it,
// find no desired name matching, queue it for removal, and rename it aside
// again — one suffix per rebuild, forever.
UTest ShimTableScan__DisplacementDebrisIsNotAnEntry{"ShimTableScan.DisplacementDebrisIsNotAnEntry", [] {
    auto root = make_temp_dir("debris");
    auto entry = root / "xlings-entry";
    auto bin = root / "bin";
    fs::create_directories(bin);
    { std::ofstream out(entry); out << "entry"; }

    std::error_code ec;
    for (const auto* name : {"slang.xlings.old", "slang.xlings.old1"}) {
        ec.clear();
        fs::create_symlink(entry, bin / name, ec);
        if (ec) { ec.clear(); fs::create_hard_link(entry, bin / name, ec); }
        expect(fatal(!static_cast<bool>(ec))) << ec.message();
    }

    auto scan = xvm::scan_actual(bin, entry);

    expect(static_cast<bool>(scan.ours.empty()))
        << "displacement debris was claimed as a routing entry";
    expect(static_cast<bool>(scan.foreign.empty()))
        << "displacement debris was reported as somebody's file";

    fs::remove_all(root, ec);
}};

UTest ShimTableScan__MissingBinDirectoryIsEmptyNotAnError{"ShimTableScan.MissingBinDirectoryIsEmptyNotAnError", [] {
    auto scan = xvm::scan_actual("/nonexistent/xlings/bin", "/nonexistent/x");
    expect(static_cast<bool>(scan.ours.empty()));
    expect(static_cast<bool>(scan.foreign.empty()));
}};

// ─── apply_table: idempotent, and never touches what is not ours ────
UTest ShimTableApply__CreatesRemovesAndConverges{"ShimTableApply.CreatesRemovesAndConverges", [] {
    auto root = make_temp_dir("apply");
    auto entry = root / "xlings-entry";
    auto bin = root / "bin";
    fs::create_directories(bin);
    { std::ofstream out(entry); out << "entry"; }

    // A stale entry to remove, and a foreign file that must survive.
    std::error_code ec;
    fs::create_symlink(entry, bin / named("stale"), ec);
    if (ec) { ec.clear(); fs::create_hard_link(entry, bin / named("stale"), ec); }
    expect(fatal(!static_cast<bool>(ec))) << ec.message();
    { std::ofstream out(bin / named("theirs")); out << "not ours"; }

    auto scan = xvm::scan_actual(bin, entry);
    auto diff = xvm::plan_table({named("node")}, scan, {});
    auto report = xvm::apply_table(diff, bin, entry);

    expect(eq(report.added, std::vector<std::string>{named("node")}));
    expect(eq(report.removed, std::vector<std::string>{named("stale")}));
    expect(static_cast<bool>(report.failed.empty()));
    expect(static_cast<bool>(fs::exists(bin / named("node"))));
    expect(!static_cast<bool>(fs::exists(bin / named("stale"))));
    expect(static_cast<bool>(fs::exists(bin / named("theirs"))))
        << "a file that is not ours was removed";

    // Idempotent: a second pass has nothing to do. A rebuild that keeps
    // finding work is a rebuild whose desired set does not match what it
    // writes, and it would churn the bin directory on every install.
    auto scan2 = xvm::scan_actual(bin, entry);
    auto diff2 = xvm::plan_table({named("node")}, scan2, {});
    expect(static_cast<bool>(diff2.empty()));

    fs::remove_all(root, ec);
}};

// The invariant the whole design turns on, stated as a test so it cannot be
// re-derived away: a file's presence is not a claim about any version.
UTest ShimTableApply__PresenceOfAFileAssertsNothingAboutActivation{"ShimTableApply.PresenceOfAFileAssertsNothingAboutActivation", [] {
    auto root = make_temp_dir("invariant");
    auto entry = root / "xlings-entry";
    auto bin = root / "bin";
    fs::create_directories(bin);
    { std::ofstream out(entry); out << "entry"; }

    // A project contributes `node`; this subos has no `node` active at all.
    auto db = db_with_program("cmake", "3.30");
    xvm::Workspace active{{"cmake", "3.30"}};
    std::vector<xvm::ProjectContribution> projects{
        { .root = "/home/u/work/api", .commands = {"node"} },
    };

    auto desired = xvm::compute_desired(db, active, projects);
    auto report = xvm::apply_table(
        xvm::plan_table(desired, xvm::scan_actual(bin, entry), {}), bin, entry);

    expect(static_cast<bool>(fs::exists(bin / named("node"))))
        << "a project's command name must reach the bin directory on PATH";
    expect(!static_cast<bool>(active.contains("node")))
        << "and it must be there without the workspace claiming a version";

    std::error_code ec;
    fs::remove_all(root, ec);
}};

// An ok program other than xlings names the loader in its record only where the entry starts a
// program's image with its own arguments (a door that carries XLINGS_DOOR_LOADER_V2); an entry
// with V1 alone gave every image xlings' start words, so there the record falls back to the image,
// which starts the program through the entry's okrun role.
UTest ShimRecords__OkProgramNamesTheLoaderOnlyWhereTheEntryStartsPrograms{"ShimRecords.OkProgramNamesTheLoaderOnlyWhereTheEntryStartsPrograms", clause{"ENTRY-OK-PROGRAM"}, [] {
    namespace rec = xlings::entry::record;
    auto root = make_temp_dir("ok-records");
    const auto payload = root / "data" / "xpkgs" / "xim-x-tool" / "1.0.0";
    fs::create_directories(payload);
    { std::ofstream out(payload / "tool.okb"); out << "okb"; }
    auto db = db_with_program("tool", "1.0.0");
    auto& data = db.at("tool").versions.at("1.0.0");
    data.path = payload.string();
    data.file = "tool.okb";
    data.format = "ok";
    const xvm::Workspace active{{"tool", "1.0.0"}};
    const auto scope = root / "subos" / "default";
    fs::create_directories(scope / "bin");
    for (const bool starts : {false, true}) {
        xvm::ShimRecordContext ctx;
        ctx.home_dir = root;
        ctx.entry_starts_programs = starts;
        xvm::write_shim_records(scope, active, db, {}, ctx);
        const auto r = rec::read(rec::record_file(scope, "tool"));
        expect(fatal(r.has_value())) << (r ? std::string{} : r.error());
        if (starts) {
            expect(!r->fallback);
            expect(eq(r->format, std::string("ok")));
            expect(eq(r->run, std::vector<std::string>{"@loader"}));
        } else {
            expect(r->fallback) << "an entry without the V2 marker gives a program's image xlings' start words";
        }
    }
    // A condition the entry's libokrun does not meet is never the entry's, marker or not.
    data.runner = "xim:okrun>=9.0.0";
    xvm::ShimRecordContext ctx;
    ctx.home_dir = root;
    ctx.entry_starts_programs = true;
    xvm::write_shim_records(scope, active, db, {}, ctx);
    const auto r = rec::read(rec::record_file(scope, "tool"));
    expect(fatal(r.has_value()));
    expect(r->fallback);
    std::error_code ec;
    fs::remove_all(root, ec);
}};

// A program's name may hold a dot (#807): only the suffix the system gives a program's file is
// taken off a name, so `ld.mold` is not `ld` with an extension.
UTest ShimNames__OnlyTheProgramSuffixComesOff{"ShimNames.OnlyTheProgramSuffixComesOff", clause{"PROGRAM-NAME-DOTTED"}, [] {
    namespace rec = xlings::entry::record;
    for (const std::string_view name : {"ld.mold", "python3.12", "g++-16.2", "a.b.c", "gcc", ".hidden"}) {
        const std::string n(name);
        expect(eq(rec::program_name_of(n, ""), n));
        expect(eq(rec::program_name_of("/home/u/.xlings/subos/default/bin/" + n, ""), n));
        for (const std::string_view suffix : {".exe", ".EXE", ".Exe"})
            expect(eq(rec::program_name_of(n + std::string(suffix), ".exe"), n));
        expect(eq(rec::program_name_of(n, ".exe"), n)) << "started without the suffix";
        // The machine's own forms, and the inverse of the shim's file name.
        expect(eq(rec::program_name_of(named(n)), n));
        expect(eq(xvm::extract_program_name(named(n).c_str()), n));
        expect(eq(xvm::shim_filename(n), named(n)));
        expect(eq(xlings::program_name_of(xvm::shim_filename(n)), n));
    }
    expect(eq(rec::program_name_of(".exe", ".exe"), std::string(".exe")));
    // xlings' own file under another extension is still xlings; a name that only begins alike is not.
    for (const std::string_view file : {"/opt/xlings/lib/x86_64/xlings.oke", "xlings.real", "xlings"})
        expect(eq(xvm::extract_program_name(std::string(file).c_str()), std::string("xlings"))) << file;
    expect(eq(xvm::extract_program_name("xlings-door"), std::string("xlings-door")));
}};

UTest ShimRecords__ADottedNameHasItsOwnRecord{"ShimRecords.ADottedNameHasItsOwnRecord", clause{"PROGRAM-NAME-DOTTED"}, [] {
    namespace rec = xlings::entry::record;
    auto root = make_temp_dir("dotted-records");
    const auto payload = root / "data" / "xpkgs" / "xim-x-mold" / "1.0.0";
    fs::create_directories(payload / "bin");
    { std::ofstream out(payload / "bin" / named("ld.mold")); out << "mold"; }
    auto db = db_with_program("ld.mold", "1.0.0");
    db.at("ld.mold").versions.at("1.0.0").path = payload.string();
    const xvm::Workspace active{{"ld.mold", "1.0.0"}};
    const auto scope = root / "subos" / "default";
    fs::create_directories(scope / "bin");
    // What releases up to 2026.12.25.1 wrote for it: a record `ld` that falls back.
    rec::Record stale;
    stale.name = "ld";
    stale.fallback = true;
    expect(rec::write(rec::record_file(scope, "ld"), stale).has_value());

    xvm::ShimRecordContext ctx;
    ctx.home_dir = root;
    xvm::write_shim_records(scope, active, db, {}, ctx);
    const auto r = rec::read(rec::record_file(scope, "ld.mold"));
    expect(fatal(r.has_value())) << (r ? std::string{} : r.error());
    expect(!r->fallback);
    expect(eq(r->name, std::string("ld.mold")));
    expect(eq(fs::path(r->file).filename().string(), named("ld.mold")));
    std::error_code ec;
    expect(!fs::exists(rec::record_file(scope, "ld"), ec)) << "nothing is named `ld` here";

    // An `ld` that is wanted keeps its own record.
    { std::ofstream out(payload / "bin" / named("ld")); out << "ld"; }
    auto both = db;
    xvm::add_version(both, "ld", "1.0.0", payload.string(), "program", "", "");
    xvm::write_shim_records(scope, {{"ld.mold", "1.0.0"}, {"ld", "1.0.0"}}, both, {}, ctx);
    const auto ld = rec::read(rec::record_file(scope, "ld"));
    expect(fatal(ld.has_value()));
    expect(!ld->fallback);
    expect(eq(fs::path(ld->file).filename().string(), named("ld")));
    fs::remove_all(root, ec);
}};

// What the entry does with a door in the registrations it does with one here (EntryResolve.ARegisteredDoorIsNoClient).
UTest ShimRecords__ARegisteredDoorIsLeftToTheRegistrations{"ShimRecords.ARegisteredDoorIsLeftToTheRegistrations", clause{"ENTRY-RESOLVE"}, [] {
    const auto home = make_temp_dir("door-record");
    const auto subos = home / "subos" / "default";
    fs::create_directories(subos / "bin");
    luban::testkit::write_file(home / ".xlings.json", "{}");
    for (const bool door : {false, true}) {
        const auto version = door ? "9.9.9" : "9.9.8";
        const auto payload = home / "data/xpkgs/xim-x-xlings" / version / "bin";
        // Assembled, so that this file is no door's marker.
        luban::testkit::write_file(payload / named("xlings"), door ? std::string("..XLINGS_DOOR_") + "BUILD=2026.12.18.1.." : "a client");
        xvm::VersionDB db;
        xvm::add_version(db, "xlings", version, payload.string(), "program", "", "");
        xvm::write_shim_records(subos, {{"xlings", version}}, db, {}, {.home_dir = home});
        const auto r = xlings::entry::record::read(xlings::entry::record::record_file(subos, "xlings"));
        expect(fatal(static_cast<bool>(r)));
        expect(eq(r->fallback, door)) << r->file;
    }
    std::error_code ec;
    fs::remove_all(home, ec);
}};

UTest ShimNames__TheCommandListAndTheProgramIndexKeepWholeNames{"ShimNames.TheCommandListAndTheProgramIndexKeepWholeNames", clause{"PROGRAM-NAME-DOTTED"}, [] {
    auto root = make_temp_dir("dotted-index");
    const auto bin = root / "subos" / "default" / "bin";
    fs::create_directories(bin);
    for (const auto& file : {named("ld.mold"), named("python3.12"), named("xlings"), named("xvm-alias"),
                             std::string("ld.mold.okrun")}) {
        std::ofstream out(bin / file);
    }
    expect(eq(xlings::xself::command_names_in(bin), std::vector<std::string>{"ld.mold", "python3.12"}));

    auto db = db_with_program("ld.mold", "1.0.0");
    db.at("ld.mold").filename = named("ld.mold");
    const auto index = xvm::program_index_to_json(db);
    expect(eq(index.value("ld.mold", std::string{}), std::string("ld.mold")));

    // A home of an earlier release holds the short name; the upgrade step writes the index again.
    nlohmann::json config;
    config["versions"] = xvm::versions_to_record(db, root.string());
    config["dbIndex"] = nlohmann::json{{"ld.mold", "ld"}};
    { std::ofstream out(root / ".xlings.json"); out << config.dump(); }
    const auto steps = xlings::xself::upgrade::format_steps();
    const auto step = std::ranges::find(steps, std::string_view("program-index"), &xlings::home::format::Step::name);
    expect(fatal(step != steps.end()));
    expect(step->needed(root));
    expect(step->apply(root).has_value());
    expect(!step->needed(root));
    std::ifstream in(root / ".xlings.json");
    const auto now = nlohmann::json::parse(in, nullptr, false);
    expect(eq(now["dbIndex"].value("ld.mold", std::string{}), std::string("ld.mold")));
    std::error_code ec;
    fs::remove_all(root, ec);
}};
