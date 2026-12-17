import std;
import mcpplibs.mtest;
import mcpplibs.os;
import luban.testkit;
import xlings.entry.resolve;
import xlings.core.xself.init;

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
