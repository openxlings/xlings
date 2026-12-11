// The host door's provider on this system (design 2026-12-12-host-door-design.md, D2, HD7): it
// answers who the program runs as, owners and the user database where the system has them, and
// asks for administrator rights only where somebody may and can be asked -- recording each request.
import std;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace hostdoor = luban::hostdoor;
namespace os = mcpplibs::os;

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
