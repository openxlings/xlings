// Carriers (SubOS design part 3 §5): where a SubOS runs, and how this xlings
// reaches it -- through one launcher prefix and the NDJSON interface.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.carrier;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace cr = luban::subos::carrier;

namespace {

cr::Probe yes(std::string_view) { return {.supported = true}; }
cr::Probe no_wsl(std::string_view name) {
    if (name == "local") return {.supported = true};
    return {.supported = false, .reason = "WSL is not installed", .route = "wsl --install --no-distribution"};
}

}  // namespace

E2E Carrier__TheChoiceFollowsWhatTheSubosIsNotWhereItIsAskedFrom{"Carrier.TheChoiceFollowsWhatTheSubosIsNotWhereItIsAskedFrom", tag{"area:subos"}, clause{"CARRIER-LOCAL"}, clause{"CARRIER-UNAVAILABLE"}, [] {
    // Linux: one kernel, every SubOS here.
    auto lin = cr::choose("linux", {.abi = "native", .root = true}, yes);
    expect(fatal(static_cast<bool>(lin)));
    expect(eq(lin->carrier, "local"));
    // Windows: its own programs stay here; a Linux one or a root goes to WSL2.
    expect(eq(cr::choose("windows", {}, yes)->carrier, "local"));
    expect(eq(cr::choose("windows", {.abi = "linux"}, yes)->carrier, "wsl2"));
    expect(eq(cr::choose("windows", {.root = true}, yes)->carrier, "wsl2"));
    expect(eq(cr::choose("macos", {.root = true}, yes)->carrier, "vz"));
    expect(eq(cr::choose("macos", {.strong = true}, yes)->carrier, "vz"));
    // Unavailable: refused with the route, and a native SubOS is unaffected.
    auto refused = cr::choose("windows", {.abi = "linux"}, no_wsl);
    expect(fatal(!static_cast<bool>(refused)));
    expect(eq(refused.error().route, "wsl --install --no-distribution"));
    expect(static_cast<bool>(cr::choose("windows", {}, no_wsl)));
    // Asked for by name: honoured or refused, never silently replaced.
    expect(!static_cast<bool>(cr::choose("linux", {.requested = "wsl2"}, yes)));
    expect(!static_cast<bool>(cr::choose("windows", {.requested = "local", .abi = "linux"}, yes)));
    expect(eq(cr::choose("windows", {.requested = "wsl2"}, yes)->carrier, "wsl2"));
}};

E2E Carrier__ALocalSubosRecordsWhereItRunsAndAForeignCarrierIsRefusedWithItsRoute{"Carrier.ALocalSubosRecordsWhereItRunsAndAForeignCarrierIsRefusedWithItsRoute", tag{"area:subos"}, clause{"CARRIER-LOCAL"}, clause{"CARRIER-UNAVAILABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("carrier-local");
    auto made = home.xlings({"subos", "new", "box", "--carrier", "local"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    auto instance = nlohmann::json::parse(tk::read_file(home.dir() / "config/subos/box/instance.json"));
    expect(eq(instance["carrier"], "local"));
    expect(eq(instance["abi"], "native"));
    // A Linux ABI on Linux is the native one: nothing to record.
    expect(fatal(eq(home.xlings({"subos", "new", "plain", "--abi", "linux"}).exit_code, 0)));
    expect(!static_cast<bool>(fs::exists(home.dir() / "config/subos/plain/instance.json")));

    auto listed = home.xlings({"interface", "list_subos"});
    expect(fatal(eq(listed.exit_code, 0))) << listed.transcript();
    bool seen = false;
    for (const auto& j : listed.json_lines()) {
        if (j.value("dataKind", "") != "subos_list") continue;
        for (const auto& e : j["payload"]["entries"]) {
            if (e["name"] != "box") continue;
            seen = true;
            expect(eq(e["carrier"], "local"));
            expect(eq(e["abi"], "native"));
            expect(eq(e["view"], "overlay"));
        }
    }
    expect(static_cast<bool>(seen)) << listed.transcript();

    auto foreign = home.xlings({"subos", "new", "far", "--carrier", "wsl2"});
    expect(eq(foreign.exit_code, 125)) << foreign.transcript();
    expect(ne(foreign.transcript().find("does not exist on linux"), std::string::npos)) << foreign.transcript();
    expect(ne(foreign.transcript().find("--carrier local"), std::string::npos)) << foreign.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/far")));
}};

E2E Carrier__AnEndpointIsReachedThroughItsLauncherWithTheNdjsonInterface{"Carrier.AnEndpointIsReachedThroughItsLauncherWithTheNdjsonInterface", tag{"area:subos"}, clause{"CARRIER-LOCAL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    // What wsl.exe -d <distro> --exec does for the wsl2 carrier, /usr/bin/env
    // does here: a prefix that runs the command "there", with that home.
    auto home = tk::Home::isolated("carrier-launcher");
    expect(fatal(eq(home.xlings({"subos", "new", "guest"}).exit_code, 0)));
    const cr::Endpoint at{.carrier = "test", .instance = "guest-machine",
                          .launcher = {"/usr/bin/env", "XLINGS_HOME=" + home.dir().string(),
                                       "HOME=" + home.root().string()},
                          .xlings = tk::xlings_binary().string()};
    auto reply = cr::control(at, "list_subos", nlohmann::json::object());
    expect(fatal(static_cast<bool>(reply))) << reply.error();
    expect(eq(reply->exit_code, 0)) << reply->diagnostics;
    bool guest = false;
    for (const auto& e : reply->events)
        if (e.value("dataKind", "") == "subos_list")
            for (const auto& entry : e["payload"]["entries"]) guest |= entry["name"] == "guest";
    expect(static_cast<bool>(guest));
    const std::vector<std::string> version{"--version"};
    expect(eq(cr::terminal(at, version), 0));
    const std::vector<std::string> unknown{"subos", "info", "no-such-subos"};
    expect(ne(cr::terminal(at, unknown), 0)) << "the exit code is the command's, through the launcher";
}};

E2E Carrier__AnUnreadableRecordOfWhereASubosRunsIsRefusedNotTakenAsLocal{"Carrier.AnUnreadableRecordOfWhereASubosRunsIsRefusedNotTakenAsLocal", tag{"area:subos"}, clause{"CARRIER-LOCAL"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("carrier-unreadable");
    expect(fatal(eq(home.xlings({"subos", "new", "box", "--carrier", "local"}).exit_code, 0)));
    tk::write_file(home.dir() / "config/subos/box/instance.json", "{ not json");
    auto r = home.xlings({"subos", "remove", "box", "-y"});
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(ne(r.transcript().find("where this SubOS runs is not known"), std::string::npos)) << r.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "subos/box"))) << "nothing removed on a guess";
}};
