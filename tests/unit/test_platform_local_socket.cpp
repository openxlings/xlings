// Local stream sockets and the lock a process holds while it lives (design
// 2026-10-19 §3.2, §3.3, §3.7): what the Luban OS tray and its windows speak
// over, on Linux, macOS and Windows.
import xlings.test.support;
import std;
import xlings.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

// A short directory: a socket path has ~100 bytes.
fs::path short_dir(std::string_view name) {
    const auto dir = fs::temp_directory_path() / std::format("xl-{}-{}", name, xlings::platform::current_pid());
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

// Whether a socket file is there: by its directory's listing (Windows'
// AF_UNIX socket is a reparse point that stat cannot open).
bool present(const fs::path& path) {
    std::error_code ec;
    for (fs::directory_iterator it(path.parent_path(), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() == path.filename()) return true;
    return false;
}

std::string read_line(xlings::platform::LocalStream& s) {
    std::string got;
    std::array<char, 256> buf{};
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (!got.ends_with('\n') && std::chrono::steady_clock::now() < until) {
        auto n = s.poll_receive(buf, 200ms);
        if (!n || (*n && **n == 0)) break;
        if (*n) got.append(buf.data(), **n);
    }
    return got;
}

}  // namespace

Suite PlatformLocalSocket__TwoEndsTalkAndAClosedEndIsSeen{"PlatformLocalSocket.TwoEndsTalkAndAClosedEndIsSeen", tag{"area:platform"}, clause{"LUBAN-OS-TRAY-PROCESS"}, [] {
    const auto dir = short_dir("sock");
    const auto path = dir / "t.sock";
    auto listener = xlings::platform::LocalListener::listen(path);
    expect(fatal(static_cast<bool>(listener.has_value()))) << listener.error();
    expect(static_cast<bool>(present(path)));
    if constexpr (tk::is_posix) {
        const auto perms = fs::status(path).permissions();
        expect(eq(perms & (fs::perms::group_all | fs::perms::others_all), fs::perms::none)) << "owner-only";
    }
    auto client = xlings::platform::LocalStream::connect(path);
    expect(fatal(static_cast<bool>(client.has_value()))) << client.error();
    auto accepted = listener->accept(2s);
    expect(fatal(static_cast<bool>(accepted.has_value() && accepted->has_value()))) << (accepted ? "timed out" : accepted.error());
    auto server = std::move(**accepted);

    expect(fatal(static_cast<bool>(client->send_all("{\"hello\":1}\n", 2s).has_value())));
    const std::array<std::intptr_t, 2> handles{listener->native(), server.native()};
    const auto ready = xlings::platform::wait_readable(handles, 2s);
    expect(fatal(eq(ready, std::vector<std::size_t>{1}))) << "the stream, not the listener";
    expect(eq(read_line(server), "{\"hello\":1}\n"));
    expect(fatal(static_cast<bool>(server.send_all("{\"raise\":{}}\n", 2s).has_value())));
    expect(eq(read_line(*client), "{\"raise\":{}}\n"));

    std::array<char, 16> buf{};
    auto quiet = server.poll_receive(buf, 50ms);
    expect(fatal(static_cast<bool>(quiet.has_value())));
    expect(!static_cast<bool>(quiet->has_value())) << "nothing sent: the wait expires";
    client->close();
    auto ended = server.poll_receive(buf, 2s);
    expect(fatal(static_cast<bool>(ended.has_value() && ended->has_value())));
    expect(eq(**ended, 0u)) << "the other end closed";

    listener->close();
    expect(!static_cast<bool>(present(path))) << "the socket file goes with its listener";
    expect(!static_cast<bool>(xlings::platform::LocalStream::connect(path, 200ms).has_value()));
    fs::remove_all(dir);
}};

Suite PlatformLocalSocket__ALeftSocketFileIsReplacedAndALongPathIsSaid{"PlatformLocalSocket.ALeftSocketFileIsReplacedAndALongPathIsSaid", tag{"area:platform"}, clause{"LUBAN-OS-TRAY-PROCESS"}, [] {
    const auto dir = short_dir("stale");
    const auto path = dir / "t.sock";
    // A listener that crashed leaves its socket file behind; the next one (it
    // holds the lock that says the old one is gone) listens there anyway.
    std::ofstream(path) << "stale";
    auto again = xlings::platform::LocalListener::listen(path);
    expect(fatal(static_cast<bool>(again.has_value()))) << again.error();
    expect(static_cast<bool>(xlings::platform::LocalStream::connect(path).has_value()));
    const auto longPath = dir / std::string(xlings::platform::local_socket_path_max() + 10, 'x');
    auto tooLong = xlings::platform::LocalListener::listen(longPath);
    expect(fatal(!static_cast<bool>(tooLong.has_value())));
    expect(ne(tooLong.error().find("longer than"), std::string::npos)) << tooLong.error();
    fs::remove_all(dir);
}};

Suite PlatformLocalSocket__ALockIsHeldByOneAndFreedWithIt{"PlatformLocalSocket.ALockIsHeldByOneAndFreedWithIt", tag{"area:platform"}, clause{"LUBAN-OS-TRAY-PROCESS"}, [] {
    const auto dir = short_dir("lock");
    const auto path = dir / "tray.lock";
    std::string error;
    xlings::platform::FileLock held;
    expect(fatal(static_cast<bool>(held.try_acquire(path, error)))) << error;
    xlings::platform::FileLock other;
    expect(!static_cast<bool>(other.try_acquire(path, error)));
    expect(static_cast<bool>(error.empty())) << "held by another is not an error: " << error;
    held.release();
    expect(static_cast<bool>(other.try_acquire(path, error))) << error;
    other.release();
    fs::remove_all(dir);
}};

// A program started apart (design 2026-10-19 §3.2: a window starts the tray):
// it runs on its own, its output in the log, on every platform.
Suite PlatformLocalSocket__AProgramStartedApartRunsWithItsOutputLogged{"PlatformLocalSocket.AProgramStartedApartRunsWithItsOutputLogged", tag{"area:platform"}, clause{"LUBAN-OS-TRAY-PROCESS"}, [] {
    const auto dir = short_dir("spawn");
    const auto log = dir / "out.log";
    const std::vector<std::string> argv = tk::is_windows ? std::vector<std::string>{"cmd.exe", "/c", "echo started-apart"}
                                                         : std::vector<std::string>{"/bin/sh", "-c", "echo started-apart"};
    const auto pid = xlings::platform::spawn_detached(argv, log);
    expect(fatal(static_cast<bool>(pid.has_value())));
    expect(gt(*pid, 0));
    std::string got;
    for (int k = 0; k < 100 && got.find("started-apart") == std::string::npos; ++k) {
        std::this_thread::sleep_for(50ms);
        std::ifstream in(log);
        got.assign(std::istreambuf_iterator<char>(in), {});
    }
    expect(ne(got.find("started-apart"), std::string::npos)) << got;
    std::error_code ec;
    fs::remove_all(dir, ec);
}};
