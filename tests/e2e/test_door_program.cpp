// The host door's program in xlings (`xlings __door`, design 2026-12-12-host-door-design.md D4): it answers
// over a channel at its input as luban.hostdoor.host does in this process.
import std;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace hostdoor = luban::hostdoor;
namespace os = mcpplibs::os;
namespace tk = luban::testkit;
namespace cap = luban::testkit::cap;

// The door program an image starts (D4): the same answers over the channel at its input as in
// this process, the SubOS environment's tool verb with them.
E2E HostDoorHost__TheDoorProgramAnswersOverAChannel{"HostDoorHost.TheDoorProgramAnswersOverAChannel", tag{"area:hostdoor"}, clause{"HOSTDOOR-TRANSPORTS-AGREE"}, cap::xlings_bin, cap::native_xlings, [] {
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
