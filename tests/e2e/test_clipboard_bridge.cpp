// The clipboard tools a sandbox is given (design 2026-10-24 §8.1, J60): in a
// desktop session they are the system's own -- the session's compositor is
// the clipboard -- and never the host's through the broker; whatever goes
// wrong is said on standard error, and nothing is pasted.
import luban.testkit;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

E2E ClipboardBridge__InADesktopSessionTheToolsAreTheSystemsOwnAndAFailurePastesNothing{"ClipboardBridge.InADesktopSessionTheToolsAreTheSystemsOwnAndAFailurePastesNothing", tag{"desktop"}, tag{"area:subos"}, clause{"LUBAN-CLIPBOARD-SESSION"}, clause{"SUBOS-CLIPBOARD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("clipboard-bridge");
    const auto root = home.root();
    const auto bridge = root / "bridge", real = root / "real", runtime = root / "runtime";
    for (const auto& d : {bridge, real, runtime}) fs::create_directories(d);
    fs::create_symlink(tk::xlings_binary(), bridge / "wl-paste");
    tk::write_file(real / "wl-paste", "#!/bin/sh\necho \"the system's own $*\"\n");
    fs::permissions(real / "wl-paste", fs::perms::owner_all);
    tk::write_file(runtime / "wayland-0", "");   // the session's compositor answers here
    auto env = home.env();
    env["XLINGS_CLIPBOARD_BRIDGE"] = bridge.string();
    env["PATH"] = bridge.string() + ":" + real.string() + ":/usr/bin:/bin";
    env["WAYLAND_DISPLAY"] = "wayland-0";
    env["XDG_RUNTIME_DIR"] = runtime.string();
    auto r = tk::run({.argv = {(bridge / "wl-paste").string(), "--no-newline"}, .env = env, .timeout = 20s});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(eq(r.out, "the system's own --no-newline\n"));
    // A desktop without one: said, and nothing on standard output to paste.
    fs::remove(real / "wl-paste");
    r = tk::run({.argv = {(bridge / "wl-paste").string(), "--no-newline"}, .env = env, .timeout = 20s, .pty = true});
    expect(ne(r.exit_code, 0));
    expect(eq(r.out.find("the system"), std::string::npos));
    expect(ne(r.transcript().find("no wl-paste of its own"), std::string::npos)) << r.transcript();
    // Not in a desktop and no broker: said on standard error only.
    env.erase("WAYLAND_DISPLAY");
    r = tk::run({.argv = {(bridge / "wl-paste").string(), "--no-newline"}, .env = env, .timeout = 20s});
    expect(ne(r.exit_code, 0));
    expect(static_cast<bool>(r.out.empty())) << r.transcript();
    expect(!static_cast<bool>(r.err.empty()));
}};
