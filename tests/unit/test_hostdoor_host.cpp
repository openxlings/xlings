// The host door's provider on this system (design 2026-12-12-host-door-design.md, D2, HD7): it
// answers who the program runs as, owners and the user database where the system has them, and
// asks for administrator rights only where somebody may and can be asked -- recording each request.
import std;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace hostdoor = luban::hostdoor;
namespace os = mcpplibs::os;
namespace tk = xlings::test;
namespace cap = xlings::test::cap;

namespace {

std::filesystem::path scratch(std::string_view name) {
    auto dir = std::filesystem::temp_directory_path() / std::format("hostdoor-host-{}-{}", name, std::random_device{}());
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

}  // namespace

UTest HostDoorHost__WhoAndWhere{"HostDoorHost.WhoAndWhere", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-IDENTITY"}, [] {
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    auto id = door.call("identity");
    expect(fatal(static_cast<bool>(id))) << id.reason;
    expect(!id.value.value("home", std::string()).empty());
    const auto dir = scratch("who");
    auto w = door.call("writable", hostdoor::json{{"path", dir.string()}});
    expect(w && w.value.value("writable", false));
    if constexpr (os::is_posix) {
        expect(!id.value.value("user", std::string()).empty());
        auto o = door.call("owner", hostdoor::json{{"path", dir.string()}});
        expect(fatal(static_cast<bool>(o))) << o.reason;
        expect(eq(o.value.value("uid", 1u << 31), id.value.value("uid", 0u)));
        auto own = door.call("own", hostdoor::json{{"path", dir.string()}, {"uid", id.value.value("uid", 0u)},
                                                    {"gid", id.value.value("gid", 0u)}, {"tree", true}});
        expect(static_cast<bool>(own)) << own.reason;
        auto home = door.call("home_of", hostdoor::json{{"user", id.value.value("user", std::string())}});
        expect(static_cast<bool>(home)) << home.reason;
    } else {
        expect(door.unavailable("owner").has_value());
        expect(door.call("own").kind == hostdoor::Answer::Kind::Unavailable);
    }
    std::filesystem::remove_all(dir);
}};

UTest HostDoorHost__NobodyToAskRunsNothing{"HostDoorHost.NobodyToAskRunsNothing", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-ELEVATE-RECORDED"}, [] {
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    auto id = door.call("identity");
    expect(fatal(static_cast<bool>(id)));
    const auto dir = scratch("elevate");
    const auto marker = dir / "ran";
    const auto log = dir / "logs" / "elevation.ndjson";
    std::vector<std::string> argv;
    if constexpr (os::is_windows) argv = {"cmd.exe", "/c", "type nul > " + marker.string()};
    else argv = {"/bin/sh", "-c", "touch '" + marker.string() + "'"};
    auto a = door.call("elevate", hostdoor::json{{"argv", argv}, {"purpose", "a test of nobody to ask"},
                                                  {"log", log.string()}, {"ask", false}});
    expect(fatal(static_cast<bool>(a))) << a.reason;
    std::ifstream in(log);
    std::string line;
    expect(fatal(static_cast<bool>(std::getline(in, line)))) << "nothing recorded at " << log.string();
    in.close();   // a file still open cannot be removed on Windows
    const auto rec = hostdoor::json::parse(line);
    expect(eq(rec.value("purpose", std::string()), std::string("a test of nobody to ask")));
    if (id.value.value("admin", false) || a.value.value("exit", 0) != hostdoor::host::kNobodyToAsk) {
        // Rights held, or granted without a question (a machine whose sudo asks nothing): it ran.
        expect(std::filesystem::exists(marker));
    } else {
        expect(!std::filesystem::exists(marker));
        expect(eq(rec.value("refused", std::string()), std::string("nobody to ask")));
    }
    std::filesystem::remove_all(dir);
}};

// A program this one did not start is ended by its identifier (a keeper an older xlings left):
// here one this case started, which the door does not know from any other.
UTest HostDoorHost__AProgramIsEndedByItsIdentifier{"HostDoorHost.AProgramIsEndedByItsIdentifier", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-END-PROGRAM"}, [] {
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    os::process::spawn_options o;
    if constexpr (os::is_windows) {
        o.program = std::filesystem::path(std::getenv("SystemRoot") ? std::getenv("SystemRoot") : "C:\\Windows")
                    / "System32" / "PING.EXE";
        o.args = {"-n", "60", "127.0.0.1"};
    } else {
        o.program = "/bin/sleep";
        o.args = {"60"};
    }
    o.in = o.out = o.err = os::process::stdio::null;
    auto child = os::process::process::spawn(o);
    expect(fatal(static_cast<bool>(child))) << (child ? std::string() : child.error().message());
    const auto began = std::chrono::steady_clock::now();
    auto a = door.call("end_program", hostdoor::json{{"id", child->id()}, {"grace_ms", 2000}});
    expect(fatal(static_cast<bool>(a))) << a.reason;
    expect(a.value.value("ended", false));
    expect(lt(std::chrono::steady_clock::now() - began, std::chrono::seconds(10)));
    expect(static_cast<bool>(child->wait()));
    expect(door.call("end_program").kind == hostdoor::Answer::Kind::Failed) << "no program named";
    // Only a Linux machine's init is asked; elsewhere the verb says why it is not answered. (On
    // Linux it is not called: a case run as root would ask this machine's init.)
    if constexpr (!os::is_linux) expect(door.unavailable("restart_user_space").has_value());
}};

UTest HostDoorHost__TheDevicesOfAKindAreTheNodesThisMachineHas{"HostDoorHost.TheDevicesOfAKindAreTheNodesThisMachineHas", tag{"area:hostdoor"}, clause{"ISO-GPU-DOOR"}, [] {
    // The answer from what exists: WSL's GPU alone is a GPU; none at all is an empty list.
    const auto wsl = hostdoor::host::device_nodes("gpu", [](const std::string& p) { return p == "/dev/dxg"; });
    expect(fatal(static_cast<bool>(wsl)));
    expect(eq(wsl->nodes, std::vector<std::string>{"/dev/dxg"}));
    expect(eq(wsl->views, std::vector<std::string>{"/sys"}));
    const auto none = hostdoor::host::device_nodes("gpu", [](const std::string&) { return false; });
    expect(fatal(static_cast<bool>(none)));
    expect(static_cast<bool>(none->nodes.empty()));
    expect(!static_cast<bool>(hostdoor::host::device_nodes("camera", [](const std::string&) { return true; })));
    // The verb: answered where a sandbox binds a node (Linux), declined with its reason elsewhere.
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    if constexpr (os::is_linux) {
        auto a = door.call("devices", hostdoor::json{{"kind", "gpu"}});
        expect(fatal(static_cast<bool>(a))) << a.reason;
        expect(a.value.at("nodes").is_array());
        expect(door.call("devices", hostdoor::json{{"kind", "camera"}}).kind == hostdoor::Answer::Kind::Failed);
    } else {
        expect(door.unavailable("devices").has_value());
    }
}};

// The door program an image starts (D4): the same answers over the channel at its input as in
// this process, the SubOS environment's tool verb with them.
UTest HostDoorHost__TheDoorProgramAnswersOverAChannel{"HostDoorHost.TheDoorProgramAnswersOverAChannel", tag{"area:hostdoor"}, clause{"HOSTDOOR-TRANSPORTS-AGREE"}, cap::xlings_bin, [] {
    if (!os::channel::available()) {
        skip("no channels on this system");
        return;
    }
    hostdoor::Client door{hostdoor::start(tk::xlings_binary(), {"__door"})};
    const auto provider = hostdoor::host::provider();
    hostdoor::Client here{hostdoor::in_process(provider)};
    auto there = door.call("identity");
    expect(fatal(static_cast<bool>(there))) << there.reason;
    auto mine = here.call("identity");
    expect(eq(there.value.value("user", std::string()), mine.value.value("user", std::string())));
    expect(eq(there.value.value("admin", true), mine.value.value("admin", false)));
    expect(!door.unavailable("tool").has_value()) << door.unavailable("tool").value_or("");
    auto none = door.call("tool", hostdoor::json{{"name", "no-such-tool"}, {"home", std::filesystem::temp_directory_path().string()}});
    expect(fatal(static_cast<bool>(none))) << none.reason;
    expect(none.value["found"].empty());
}};
