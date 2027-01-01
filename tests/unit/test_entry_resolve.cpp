import std;
import mcpplibs.mtest;
import mcpplibs.os;
import luban.testkit;
import xlings.entry.resolve;
import xlings.core.xself.init;
import xlings.core.xvm.runner;
import xlings.core.xim.extract;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace rs = xlings::entry::resolve;
namespace fs = std::filesystem;

namespace {

constexpr std::string_view program_name() {
    if constexpr (mcpplibs::os::is_windows) return "xlings.exe";
    else return "xlings";
}

// A door's bytes: the marker naming its release (built here so that this file is no marker).
std::string door_bytes(std::string_view build) {
    return std::string("\x7f" "ELF...") + "XLINGS_DOOR_" + "BUILD=" + std::string(build) + std::string(1, '\0') + "...";
}

// A home whose registrations name `entries` (key -> registration JSON) and whose SubOS `default`
// (and `dev`) select `defaultSel` (and `devSel`).
void write_home(const fs::path& home, std::string_view entries, std::string_view defaultSel,
                std::string_view devSel = {}, std::string_view active = "default") {
    tk::write_file(home / ".xlings.json", std::format(R"({{"activeSubos":"{}","versions":{{"xlings":{{"versions":{{{}}}}}}}}})",
                                                     active, entries));
    const auto ws = [](std::string_view sel) {
        return sel.empty() ? std::string("{\"workspace\":{}}") : std::format(R"({{"workspace":{{"xlings":"{}"}}}})", sel);
    };
    tk::write_file(home / "subos" / "default" / ".xlings.json", ws(defaultSel));
    tk::write_file(home / "subos" / "dev" / ".xlings.json", ws(devSel));
}

}  // namespace

UTest EntryResolve__NonDefaultScopeFollowsTheHome{"EntryResolve.NonDefaultScopeFollowsTheHome", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-home");
    const auto home = h.dir();
    const auto payload = home / "data/xpkgs/xim-x-xlings/2026.12.18.1";
    tk::write_file(payload / "xlings.okb", "okb");
    write_home(home, R"("xim:2026.12.18.1":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.18.1","format":"ok","file":"xlings.okb"})",
               "xim:2026.12.18.1");
    const auto t = rs::registered(home, home / "subos" / "dev", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, payload / "xlings.okb"));
    expect(eq(t.source, std::string("home")));
}};

// A slip in the home config costs the member it is in, here as in xlings itself (#797).
UTest EntryResolve__ASlipInTheHomeConfigKeepsTheRegistration{"EntryResolve.ASlipInTheHomeConfigKeepsTheRegistration", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-slip");
    const auto home = h.dir();
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.18.1/xlings.okb", "okb");
    write_home(home, R"("xim:2026.12.18.1":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.18.1","format":"ok","file":"xlings.okb"})",
               "xim:2026.12.18.1");
    auto config = tk::read_file(home / ".xlings.json");
    tk::write_file(home / ".xlings.json", "{\"mirror\": CN, " + config.substr(1));
    const auto t = rs::registered(home, home / "subos" / "dev", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, home / "data/xpkgs/xim-x-xlings/2026.12.18.1/xlings.okb"));
}};

UTest EntryResolve__OwnSelectionWins{"EntryResolve.OwnSelectionWins", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-own");
    const auto home = h.dir();
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.18.1/xlings.okb", "okb");
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.5.3/bin" / program_name(), "native");
    write_home(home,
               R"("xim:2026.12.18.1":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.18.1","format":"ok","file":"xlings.okb"},)"
               R"("xim:2026.12.5.3":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.5.3/bin"})",
               "xim:2026.12.18.1", "xim:2026.12.5.3");
    const auto t = rs::registered(home, home / "subos" / "dev", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Native));
    expect(eq(t.source, std::string("scope")));
    expect(eq(t.file.filename().string(), std::string(program_name())));
}};

UTest EntryResolve__AReleasesEntryStandsForItsImage{"EntryResolve.AReleasesEntryStandsForItsImage", clause{"ENTRY-RESOLVE"}, clause{"SHIM-NAME-KEPT"}, [] {
    auto h = tk::Home::isolated("entry-resolve-release");
    const auto home = h.dir();
    // The payload of the install script, registered as a program: that release's image, not the newest of the store.
    const auto payload = home / "data/xpkgs/xim-x-xlings/2026.12.17.1";
    tk::write_file(payload / "bin" / program_name(), door_bytes("2026.12.17.1"));
    tk::write_file(payload / "lib/x86_64/xlings.oke", "oke");
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.18.1/xlings.okb", "okb");
    write_home(home, R"("xim:2026.12.17.1":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.17.1/bin"})", "xim:2026.12.17.1");
    const auto t = rs::registered(home, home / "subos" / "default", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, payload / "lib/x86_64/xlings.oke"));

    expect(eq(rs::image_of_entry(payload / "bin" / program_name(), "x86_64"), payload / "lib/x86_64/xlings.oke"));
    expect(rs::image_of_entry(payload / "bin" / program_name(), "aarch64").empty());
    const auto okb = home / "data/xpkgs/xim-x-xlings/2026.12.18.1";
    expect(eq(rs::image_of_entry(okb / program_name(), "x86_64"), okb / "xlings.okb"));
}};

UTest EntryResolve__ARegisteredDoorIsNoClient{"EntryResolve.ARegisteredDoorIsNoClient", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-door");
    const auto home = h.dir();
    // A door copied in as a native program: running it would only resolve the selection again.
    tk::write_file(home / "data/xpkgs/xim-x-xlings/9.9.9/bin" / program_name(), door_bytes("2026.12.18.1"));
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.17.1/xlings.okb", "okb");
    write_home(home, R"("xim:9.9.9":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/9.9.9/bin"})", "xim:9.9.9");
    expect(eq(rs::registered(home, home / "subos" / "default", "x86_64").kind, rs::Target::Kind::None));
    const auto t = rs::unregistered(home, "x86_64", {});
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, home / "data/xpkgs/xim-x-xlings/2026.12.17.1/xlings.okb"));
}};

UTest EntryResolve__BrokenRegistrationIsNamedNotGuessed{"EntryResolve.BrokenRegistrationIsNamedNotGuessed", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-broken");
    const auto home = h.dir();
    // Another version's image is in the store; the selected one's payload is gone.
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.9.1/lib/x86_64/xlings.oke", "oke");
    write_home(home, R"("xim:2026.12.18.1":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.18.1","format":"ok","file":"xlings.okb"})",
               "xim:2026.12.18.1");
    const auto t = rs::registered(home, home / "subos" / "default", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Broken));
    expect(t.what.find("2026.12.18.1") != std::string::npos) << t.what;
}};

UTest EntryResolve__AnUnregisteredSelectionRunsItsOwnStoreImage{"EntryResolve.AnUnregisteredSelectionRunsItsOwnStoreImage", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-unregistered");
    const auto home = h.dir();
    // The home config lost its registrations; the selected version's image is in the store, beside
    // a newer one that is not selected.
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.18.1/lib/x86_64/xlings.oke", "oke");
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.19.1/lib/x86_64/xlings.oke", "oke");
    write_home(home, "", "xim:2026.12.18.1");
    const auto t = rs::registered(home, home / "subos" / "default", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, home / "data/xpkgs/xim-x-xlings/2026.12.18.1/lib/x86_64/xlings.oke"));
    // Neither registered nor in the store: named, not guessed.
    write_home(home, "", "xim:2026.12.20.1");
    expect(eq(rs::registered(home, home / "subos" / "default", "x86_64").kind, rs::Target::Kind::Broken));
}};

UTest EntryResolve__OlderClientRegistration{"EntryResolve.OlderClientRegistration", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-compat");
    const auto home = h.dir();
    const auto payload = home / "data/xpkgs/xim-x-xlings/2026.12.18.1";
    tk::write_file(payload / "xlings.okb", "okb");
    tk::write_file(payload / "xlings", "door");
    // An older client registered the payload root and selected it in its active SubOS only.
    write_home(home, R"("2026.12.18.1":{"path":"${XLINGS_HOME}/data/xpkgs/xim-x-xlings/2026.12.18.1"})", "",
               "2026.12.18.1", "dev");
    const auto t = rs::registered(home, home / "subos" / "default", "x86_64");
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, payload / "xlings.okb"));
}};

UTest EntryResolve__UnregisteredScansByVersion{"EntryResolve.UnregisteredScansByVersion", clause{"ENTRY-RESOLVE"}, [] {
    auto h = tk::Home::isolated("entry-resolve-scan");
    const auto home = h.dir();
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.9.1/lib/x86_64/xlings.oke", "oke");
    tk::write_file(home / "data/xpkgs/xim-x-xlings/2026.12.17.1/xlings.okb", "okb");
    const auto t = rs::unregistered(home, "x86_64", {});
    expect(eq(t.kind, rs::Target::Kind::Image));
    expect(eq(t.file, home / "data/xpkgs/xim-x-xlings/2026.12.17.1/xlings.okb"));
    expect(eq(rs::unregistered(home / "nowhere", "x86_64", {}).kind, rs::Target::Kind::None));
    expect(rs::compare_versions("2026.12.17.1", "2026.12.5.3") > 0);
    expect(rs::compare_versions("0.4.52", "2026.7.1.1") < 0);
    expect(eq(rs::compare_versions("2026.12.5", "2026.12.5.0"), 0));
    // The platform a release was taken from is no part of its order.
    expect(rs::compare_versions("2027.1.2.10", "2027.1.2.2+openkal") > 0);
    expect(eq(rs::compare_versions("2027.1.2.2+openkal", "2027.1.2.2"), 0));
}};

// The entry moves only forward (design 2026-12-17 D150): a door names the release it was built for
// in a marker read from the file, and replaces the entry only when that release is later.

UTest EntryResolve__TheEntryMovesOnlyForward{"EntryResolve.TheEntryMovesOnlyForward", clause{"ENTRY-FORWARD"}, [] {
    auto h = tk::Home::isolated("entry-forward");
    const auto entry = h.dir() / "bin" / "xlings";
    const auto newer = h.dir() / "newer";
    const auto older = h.dir() / "older";
    const auto door = door_bytes;
    tk::write_file(entry, door("2026.12.17.1"));
    tk::write_file(newer, door("2026.12.18.1"));
    tk::write_file(older, door("2026.12.5.3"));
    expect(eq(xlings::xself::door_build_of(entry), std::string("2026.12.17.1")));
    expect(xlings::xself::door_moves_forward(entry, newer));
    expect(!xlings::xself::door_moves_forward(entry, older));
    expect(!xlings::xself::door_moves_forward(entry, entry));
    expect(eq(xlings::xself::door_build_of(h.dir() / "missing"), std::string{}));
    // The marker's name alone (a reader's text) is not a marker; the one that follows it is read.
    const auto both = h.dir() / "both";
    tk::write_file(both, std::string("XLINGS_DOOR_") + "BUILD=" + std::string(1, '\0') + door_bytes("2026.12.18.1"));
    expect(eq(rs::door_build_of(both), std::string("2026.12.18.1")));
    const auto client = h.dir() / "client";
    tk::write_file(client, std::string("client XLINGS_DOOR_") + "BUILD=" + std::string(1, '\0'));
    expect(eq(rs::door_build_of(client), std::string{}));
}};

// Which okrun a home's entry carries is read from the entry (openkal-image 0.9.0): a program that asks for a later one
// than an old door links is not given to it.
UTest EntryResolve__TheEntryStatesTheOkrunItCarries{"EntryResolve.TheEntryStatesTheOkrunItCarries", clause{"ENTRY-OKRUN"}, [] {
    auto h = tk::Home::isolated("entry-okrun");
    const auto door = h.dir() / "door", before = h.dir() / "before", client = h.dir() / "client";
    const std::string loader = "XLINGS_DOOR_LOADER_V1";
    tk::write_file(door, loader + std::string(1, '\0') + "XLINGS_DOOR_" + "OKRUN=0.9.0" + std::string(1, '\0'));
    tk::write_file(before, loader);
    tk::write_file(client, "a client");
    expect(eq(xlings::xself::entry_okrun_of(door), std::string("0.9.0")));
    expect(eq(xlings::xself::entry_okrun_of(before), std::string("0.8.0"))) << "the least a door links";
    expect(eq(xlings::xself::entry_okrun_of("/h/data/xpkgs/xim-x-okrun/0.8.6/bin/okrun"), std::string("0.8.6")));
    expect(xlings::xself::entry_okrun_of(client).empty());
    expect(xlings::xself::entry_okrun_of({}).empty());
}};

UTest PayloadDoor__ADoorIsExecutable{"PayloadDoor.ADoorIsExecutable", clause{"ENTRY-DOOR-MODE"},
    except{mcpplibs::mtest::platform::windows}, [] {
    // xlings#780: the archive member is 0644, and a copy of it is a payload file no shim can
    // start. A door placed now, and one an earlier client left without the bits, may be started
    // by every class (mcpplibs::os::fs::set_executable); the rest of the mode is the umask's.
    constexpr auto want = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
    auto h = tk::Home::isolated("door-mode");
    const auto payload = h.dir() / "data/xpkgs/xim-x-xlings/2026.12.18.1";
    const auto member = std::format("libexec/xlings/{}/xlings-door", xlings::xvm::runner::host_format());
    fs::create_directories(payload);
    const std::vector<xlings::xim::TarEntry> entries{
        {.path = "libexec", .mode = 0755, .directory = true},
        {.path = "libexec/xlings", .mode = 0755, .directory = true},
        {.path = fs::path(member).parent_path().generic_string(), .mode = 0755, .directory = true},
        {.path = member, .content = door_bytes("2026.12.18.1"), .mode = 0644}};
    auto written = xlings::xim::write_tar_gz_entries(payload / "xlings.okb", entries);
    expect(fatal(written.has_value())) << (written ? std::string{} : written.error());

    const auto placed = xlings::xself::payload_door(payload);
    expect(fatal(eq(placed, payload / "bin" / "xlings")));
    expect(eq(static_cast<int>(fs::status(placed).permissions() & want), static_cast<int>(want)))
        << "a placed door";

    fs::permissions(placed, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read
                                | fs::perms::others_read);
    expect(fatal(eq(xlings::xself::payload_door(payload), placed)));
    expect(eq(static_cast<int>(fs::status(placed).permissions() & want), static_cast<int>(want)))
        << "a door found in place without the bits";
}};

UTest PayloadDoor__TheMachinesDoorOnWindows{"PayloadDoor.TheMachinesDoorOnWindows", clause{"WINDOWS-MACHINE-DOOR"},
    only{mcpplibs::mtest::platform::windows}, [] {
    // A Windows package has one `bin/xlings.exe`, the x86_64 door; the door of the machine's
    // architecture, beside it under libexec, is the one a home's entry is (mcpp design 2026-12-18
    // §11.1, W4). The machine's architecture is the system's answer, as the payload's is.
    auto h = tk::Home::isolated("door-machine");
    const auto payload = h.dir() / "data/xpkgs/xim-x-xlings/2026.12.20.1";
    tk::write_file(payload / "bin" / "xlings.exe", door_bytes("2026.12.20.1"));
    expect(fatal(eq(xlings::xself::payload_door(payload), payload / "bin" / "xlings.exe")))
        << "a package without the machine's door keeps its launcher";
    const auto own = payload / "libexec" / "xlings" / xlings::xvm::runner::host_format() / "xlings-door.exe";
    tk::write_file(own, door_bytes("2026.12.20.1"));
    expect(eq(xlings::xself::payload_door(payload), own)) << "the machine's door is not the payload's door";
}};

UTest EntryResolve__ADoorOfAnotherArchitectureReadsItsPackage{"EntryResolve.ADoorOfAnotherArchitectureReadsItsPackage",
    clause{"WINDOWS-MACHINE-DOOR"}, [] {
    // The launcher (bin/) and a door the package carries for another architecture
    // (libexec/xlings/<system>/, Windows on ARM64) name one package; another door names its own
    // directory's parent, as before.
    const fs::path root = fs::path("pkg") / "xlings-2026.12.20.1-openkal-bundle";
    expect(eq(rs::package_of(root / "bin" / "xlings.exe"), root));
    expect(eq(rs::package_of(root / "libexec" / "xlings" / "windows-aarch64" / "xlings-door.exe"), root));
    const fs::path home = fs::path("home") / ".xlings";
    expect(eq(rs::package_of(home / "bin" / "xlings"), home));
    expect(eq(rs::package_of(fs::path("other") / "libexec" / "tools" / "door"), fs::path("other") / "libexec"));
    // `door_of` is the one spelling of that place, and `package_of` reads it back; a Windows
    // system's door is an `.exe`, another's is not, whichever system asks.
    expect(eq(rs::door_of(root, "windows-aarch64"),
              root / "libexec" / "xlings" / "windows-aarch64" / "xlings-door.exe"));
    expect(eq(rs::door_of(root, "linux-x86_64").filename(), fs::path("xlings-door")));
    expect(eq(rs::package_of(rs::door_of(root, "macos-aarch64")), root));
    expect(eq(rs::door_of({}, "linux-aarch64"), fs::path("libexec") / "xlings" / "linux-aarch64" / "xlings-door"))
        << "the member of a package's archive";
}};
