// A desktop with no window (design 2026-10-24 §4, §5): its supervisor starts
// it on a virtual display, everything about it is a path on the bus -- the
// display (described, captured, given input), the desktop's own state, the
// session (status, displays, end) -- and the desktop's programs are placed
// under the system's path. Here the desktop is xdesk as built, run in this
// host's environment (`--here`): what the bus and the displays do, without a
// system to install.
import xlings.test.support;
import std;
import nlohmann.json;
import xlings.platform;
import luban.vm;
import luban.xbus.address;
import luban.xbus.node;
import openhal.display;
import openhal.emu;
import openbus;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

std::optional<fs::path> luban_bin_() {
    if (const char* forced = std::getenv("LUBAN_BIN"); forced && *forced) return fs::path(forced);
    const auto xlings = tk::xlings_binary();
    if (xlings.empty()) return std::nullopt;
    for (const auto& candidate : {xlings.parent_path() / "luban", xlings.parent_path() / "luban-tool" / "luban"})
        if (fs::is_regular_file(candidate)) return candidate;
    return std::nullopt;
}

std::optional<fs::path> xdesk_bin_() {
    if (const char* forced = std::getenv("XDESK_BIN"); forced && *forced) return fs::path(forced);
    const auto xlings = tk::xlings_binary();
    if (xlings.empty()) return std::nullopt;
    for (const auto& candidate : {xlings.parent_path() / "xdesk", xlings.parent_path() / "xdesk-app" / "xdesk"})
        if (fs::is_regular_file(candidate)) return candidate;
    return std::nullopt;
}

// A Wayland client in one colour, as the xdesk tests use (xdg-shell over the
// plain wire, its pixels in shared memory).
constexpr std::string_view kClient = R"PY(import os, socket, struct, sys, mmap, tempfile
colour = int(sys.argv[1], 16)
sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
sock.connect(os.path.join(os.environ["XDG_RUNTIME_DIR"], os.environ["WAYLAND_DISPLAY"]))
nid = [2]
def new():
    i = nid[0]; nid[0] += 1; return i
def string(s):
    b = s.encode() + b"\0"
    return struct.pack("<I", len(b)) + b + b"\0" * (-len(b) % 4)
def send(obj, op, args=b"", fds=()):
    msg = struct.pack("<II", obj, ((8 + len(args)) << 16) | op) + args
    if fds: sock.sendmsg([msg], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, struct.pack("<%di" % len(fds), *fds))])
    else: sock.sendall(msg)
buf = b""
def events():
    global buf
    while True:
        while len(buf) >= 8:
            obj, word = struct.unpack("<II", buf[:8]); size, op = word >> 16, word & 0xffff
            if len(buf) < size: break
            body, buf = buf[8:size], buf[size:]
            yield obj, op, body
        data = sock.recv(65536)
        if not data: return
        buf += data
it = events()
registry = new(); send(1, 1, struct.pack("<I", registry))
sync = new(); send(1, 0, struct.pack("<I", sync))
g = {}
for obj, op, body in it:
    if obj == registry and op == 0:
        name, = struct.unpack("<I", body[:4]); n, = struct.unpack("<I", body[4:8])
        iface = body[8:8 + n - 1].decode(); ver, = struct.unpack("<I", body[8 + n + (-n % 4):][:4]); g[iface] = (name, ver)
    elif obj == sync: break
def bind(iface, ver):
    i = new(); name, _ = g[iface]
    send(registry, 0, struct.pack("<I", name) + string(iface) + struct.pack("<II", ver, i)); return i
comp = bind("wl_compositor", 4); shm = bind("wl_shm", 1); wm = bind("xdg_wm_base", 1)
surf = new(); send(comp, 0, struct.pack("<I", surf))
xs = new(); send(wm, 2, struct.pack("<II", xs, surf))
top = new(); send(xs, 1, struct.pack("<I", top))
send(top, 2, string("colour"))
w, h = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (400, 300)
fixed = len(sys.argv) > 4 and sys.argv[4] == "fixed"
if fixed:
    send(top, 7, struct.pack("<ii", w, h)); send(top, 8, struct.pack("<ii", w, h))
send(surf, 6)
for obj, op, body in it:
    if obj == top and op == 0:
        cw, ch = struct.unpack("<ii", body[:8])
        if cw > 0 and ch > 0: w, h = cw, ch
    elif obj == xs and op == 0:
        serial, = struct.unpack("<I", body[:4]); send(xs, 4, struct.pack("<I", serial))
        fd, path = tempfile.mkstemp(); os.unlink(path); size = w * h * 4; os.ftruncate(fd, size)
        m = mmap.mmap(fd, size); m.write(struct.pack("<I", 0xff000000 | colour) * (w * h))
        pool = new(); send(shm, 0, struct.pack("<Ii", pool, size), [fd])
        b = new(); send(pool, 0, struct.pack("<IiiiiI", b, 0, w, h, w * 4, 1))
        send(surf, 1, struct.pack("<Iii", b, 0, 0)); send(surf, 2, struct.pack("<iiii", 0, 0, w, h)); send(surf, 6)
    elif obj == top and op == 1: break
)PY";

}  // namespace

// A desktop of this test's on a virtual display (--here): xdesk with the
// colour clients asked for (colour, width, height, after how long), its
// workspaces as `wuxian` says; ended when it goes.
struct Client { std::string colour; int width { 400 }, height { 300 }; int after_ms { 0 }; bool fixed { false }; };
struct Desk {
    tk::Home home;
    fs::path h;
    std::map<std::string, std::string> env;
    std::future<tk::RunResult> supervisor;
    std::shared_ptr<luban::xbus::Node> node;
    std::string display;
    Desk(std::string tag, const fs::path& luban, const fs::path& xdesk, const std::vector<Client>& clients, std::string mode,
         std::string wuxian = {}, std::string ini = {})
        : home(tk::Home::isolated(tag)) {
        const auto root = home.root();
        tk::write_file(root / "client.py", std::string(kClient));
        std::string extra;
        for (const auto& c : clients)
            extra += std::format(" --autostart 'sh -c \"sleep {}; exec python3 {} {} {} {}{}\"'", c.after_ms / 1000.0, (root / "client.py").string(),
                                 c.colour, c.width, c.height, c.fixed ? " fixed" : "");
        fs::create_directories(root / "share" / "wayland-sessions");
        tk::write_file(root / "share" / "wayland-sessions" / "xdesk.desktop",
                       std::format("[Desktop Entry]\nName=xdesk\nExec={} --profile classic{}\nX-Opensal-Native=true\n", xdesk.string(), extra));
        fs::create_directories(root / ".config" / "xdesk");
        tk::write_file(root / ".config" / "xdesk" / "state.json", R"({"toured": true})");
        if (!wuxian.empty()) tk::write_file(root / ".config" / "xdesk" / "wuxian.json", wuxian);
        if (!ini.empty()) tk::write_file(root / ".config" / "xdesk" / "xdesk.ini", ini);
        fs::create_directories(root / "runtime");
        fs::permissions(root / "runtime", fs::perms::owner_all, fs::perm_options::replace);
        env = home.env();
        env["LUBAN_BIN"] = luban.string();
        env["LUBAN_XLINGS"] = tk::xlings_binary().string();
        env["XDG_DATA_DIRS"] = (root / "share").string();
        env["XDG_RUNTIME_DIR"] = (root / "runtime").string();
        h = home.dir();
        tk::RunOptions o{.argv = {luban.string(), "__desktop-session", h.string(), "box", "--here", "--mode", mode, "--session", "xdesk"},
                         .env = env, .timeout = 180s};
        supervisor = std::async(std::launch::async, [o] { return tk::run(o); });
        for (int k = 0; k < 100 && display.empty(); ++k) {
            std::this_thread::sleep_for(200ms);
            if (auto st = luban::vm::desktop(h, "box", {{"op", "status"}})) display = (*st)["virtual"].get<std::string>();
        }
        if (auto n = luban::xbus::Node::connect({.name = "test", .router = luban::xbus::Address{"unix", luban::vm::bus_socket(h).string()}, .telemetry = false}))
            node = *n;
        // The desktop has come when its shell serves, not only its display: xdesk
        // offers its services a moment after the display exists, and a call made
        // in between is told the service is not there (an agent's read of the
        // state, 2026-11-24 on main).
        for (int k = 0; k < 100 && node && !state().is_object(); ++k) std::this_thread::sleep_for(100ms);
    }
    ~Desk() {
        (void)luban::vm::desktop(h, "box", {{"op", "end"}});
        if (supervisor.valid()) (void)supervisor.get();
    }
    Json state() {
        if (!node) return Json{};
        auto got = node->call(luban::vm::system_bus_root("box") + "/service/xdesk/state", {}, 5s);
        return got && !got->empty() ? Json::parse(got->front(), nullptr, false) : Json{};
    }
    // Waits until `ok` holds of the desktop's state (or the time is up); the last state.
    Json until(const std::function<bool(const Json&)>& ok, int tenths = 100) {
        Json s;
        for (int k = 0; k < tenths; ++k) {
            s = state();
            if (s.is_object() && ok(s)) break;
            std::this_thread::sleep_for(100ms);
        }
        return s;
    }
    std::string capture() {
        if (!node) return {};
        auto png = node->call(openhal::display::control_path(display), R"({"op": "capture"})", 20s);
        std::string bytes;
        if (png) for (const auto& p : *png) bytes += p;
        return bytes;
    }
    bool input(std::string_view steps) {
        return node && node->call(openhal::display::control_path(display), std::format(R"({{"op": "input", "events": {}}})", steps), 5s).has_value();
    }
};

// A covered window's bookmark comes out from under the window over it, at
// its right edge -- a ribbon under a book's cover, in its own colour (design
// 2026-10-24 §9.4, S6): its root under the cover, the rest on the screen.
E2E LubanDesktopBus__ACoveredWindowsBookmarkComesOutFromUnderTheWindowOverIt{"LubanDesktopBus.ACoveredWindowsBookmarkComesOutFromUnderTheWindowOverIt", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-BOOKMARK-TABS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban || !xdesk) skip((std::ostringstream{} << "no luban or xdesk beside the xlings under test").str());
    // Two of a fixed size: they float, in the middle, the newest above -- the small one wholly under the big one.
    Desk d("luban-desktop-bookmark", *luban, *xdesk, {{"40c040", 200, 150, 0, true}, {"4040c0", 560, 380, 800, true}}, "1024x640",
           R"({"wuxian": 1, "workspaces": [{"id": 1, "rule": "stack"}]})");
    expect(fatal(!static_cast<bool>(d.display.empty()))) << "the desktop did not come";
    // Both there and one covered (a slow machine maps the second a moment after its bookmark).
    const auto s = d.until([](const Json& s) {
        return s.value("bookmarks", Json::array()).size() == 1 && s.value("windows", Json::array()).size() == 2;
    }, 150);
    expect(fatal(eq(s.value("bookmarks", Json::array()).size(), 1u))) << s.value("windows", Json::array()).dump();
    // The cover: the widest of the two (the other is wholly under it).
    Json cover;
    for (const auto& w : s["windows"])
        if (cover.is_null() || w["rect"][2].get<double>() > cover["rect"][2].get<double>()) cover = w;
    expect(fatal(!static_cast<bool>(cover.is_null()))) << s["windows"].dump();
    const auto tab = s["bookmarks"][0]["tab"];
    const double right = cover["rect"][0].get<double>() + cover["rect"][2].get<double>();
    // What shows of it begins at the cover's edge; its root is under the cover.
    expect(near(tab[0].get<double>(), right, 1.5)) << tab.dump() << " " << cover.dump();
    expect(gt(tab[2].get<double>(), 20));
    std::this_thread::sleep_for(500ms);
    const auto png = d.capture();
    expect(fatal(static_cast<bool>(png.starts_with("\x89PNG"))));
    tk::write_file(tk::artifacts_dir() / "desktop-bus-bookmark.png", png);
}};

// The settings are a window of their own (design 2026-10-24 §9.6, S7): opened
// at a page, it is laid out as any window, its page is clicked, its keys are
// its own, Esc closes it, and it comes back at the page asked.
E2E LubanDesktopBus__TheSettingsAreAWindowOfTheirOwn{"LubanDesktopBus.TheSettingsAreAWindowOfTheirOwn", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-SETTINGS-APP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban || !xdesk) skip((std::ostringstream{} << "no luban or xdesk beside the xlings under test").str());
    Desk d("luban-desktop-settings", *luban, *xdesk, {}, "1024x640");
    expect(fatal(!static_cast<bool>(d.display.empty()))) << "the desktop did not come";
    const auto control = luban::vm::system_bus_root("box") + "/service/xdesk/control";
    expect(fatal(static_cast<bool>(d.node->call(control, R"({"settings": "layout"})", 5s))));
    auto s = d.until([](const Json& s) { return s["overlays"].contains("settings"); });
    expect(fatal(static_cast<bool>(s["overlays"].contains("settings")))) << s["overlays"].dump();
    expect(eq(s["overlays"]["open"], "none")) << "not an overlay";
    expect(eq(s["overlays"]["settings"]["page"], "layout"));
    const auto id = s["overlays"]["settings"]["window"].get<double>();
    Json win;
    for (const auto& w : s["windows"])
        if (w["id"].get<double>() == id) win = w;
    expect(fatal(!static_cast<bool>(win.is_null()))) << s["windows"].dump();
    expect(eq(win["app_id"], "xdesk-settings"));
    expect(static_cast<bool>(win["focused"].get<bool>()));
    std::this_thread::sleep_for(500ms);
    tk::write_file(tk::artifacts_dir() / "desktop-bus-settings.png", d.capture());
    // Its pages are on its left: Tab goes to the next one (its keys are its own).
    expect(fatal(static_cast<bool>(d.input(R"([{"key": "Tab"}])"))));
    s = d.until([](const Json& s) { return s["overlays"].contains("settings") && s["overlays"]["settings"]["page"] == "appearance"; }, 30);
    expect(eq(s["overlays"]["settings"]["page"], "appearance"));
    // Esc: closed, the window gone; asked again, it comes at the page asked.
    expect(fatal(static_cast<bool>(d.input(R"([{"key": "Escape"}])"))));
    s = d.until([](const Json& s) { return !s["overlays"].contains("settings") && s["windows"].empty(); }, 50);
    expect(!static_cast<bool>(s["overlays"].contains("settings"))) << s["overlays"].dump();
    expect(fatal(static_cast<bool>(d.node->call(control, R"({"settings": "about"})", 5s))));
    s = d.until([](const Json& s) { return s["overlays"].contains("settings"); });
    expect(eq(s["overlays"]["settings"]["page"], "about"));
}};

// A pixel of a PNG of ours (stored rows, filter 0, RGB): its colour.
std::array<int, 3> png_at_(const std::string& png, int width, int x, int y) {
    // Past the signature (8), IHDR (25), IDAT's length and type (8), zlib's 2:
    // stored blocks of at most 65535 bytes, each after a 5-byte header.
    const std::size_t row = std::size_t(width) * 3 + 1;
    const std::size_t offset = std::size_t(y) * row + 1 + std::size_t(x) * 3;
    std::size_t at = 8 + 25 + 8 + 2, left = offset;
    for (;;) {
        const std::size_t len = std::uint8_t(png[at + 1]) | (std::size_t(std::uint8_t(png[at + 2])) << 8);
        if (left < len) { at += 5 + left; break; }
        left -= len;
        at += 5 + len;
    }
    auto byte = [&](std::size_t k) {
        // A pixel may straddle two blocks.
        std::size_t a = 8 + 25 + 8 + 2, l = offset + k;
        for (;;) {
            const std::size_t len = std::uint8_t(png[a + 1]) | (std::size_t(std::uint8_t(png[a + 2])) << 8);
            if (l < len) return int(std::uint8_t(png[a + 5 + l]));
            l -= len;
            a += 5 + len;
        }
    };
    (void)at;
    return {byte(0), byte(1), byte(2)};
}

// The wallpaper (design 2026-10-24 §9.7, S8): a colour of the settings', a
// workspace's own; the engine on the background layer, moving; paused while
// a window covers the screen.
E2E LubanDesktopBus__TheWallpaperIsAColourAPictureOrTheEngine{"LubanDesktopBus.TheWallpaperIsAColourAPictureOrTheEngine", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-WALLPAPER"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban || !xdesk) skip((std::ostringstream{} << "no luban or xdesk beside the xlings under test").str());
    {
        Desk d("luban-desktop-paper", *luban, *xdesk, {}, "800x500", {}, "[wallpaper]\nkind = solid\ncolour = #203826\n");
        expect(fatal(!static_cast<bool>(d.display.empty())));
        std::this_thread::sleep_for(1500ms);
        const auto png = d.capture();
        expect(fatal(static_cast<bool>(png.starts_with("\x89PNG"))));
        expect(eq(png_at_(png, 800, 400, 300), (std::array<int, 3>{0x20, 0x38, 0x26}))) << "the colour asked for, under nothing";
        tk::write_file(tk::artifacts_dir() / "desktop-bus-wallpaper-solid.png", png);
    }
    {
        // The engine: a background-layer client, its picture moving.
        Desk d("luban-desktop-engine", *luban, *xdesk, {}, "800x500", {}, "[wallpaper]\nkind = engine\nengine = life\nspeed = fast\n");
        expect(fatal(!static_cast<bool>(d.display.empty())));
        const auto apps = luban::vm::system_bus_root("box") + "/service/xdesk/apps";
        bool running = false;
        for (int k = 0; k < 50 && !running; ++k) {
            std::this_thread::sleep_for(200ms);
            if (auto got = d.node->call(apps, {}, 5s); got && !got->empty())
                for (const auto& a : Json::parse(got->front(), nullptr, false))
                    if (a.value("id", std::string{}) == "xdesk-wallpaper" && a.value("running", false)) running = true;
        }
        expect(fatal(static_cast<bool>(running))) << "the engine is one of the desktop's programs";
        std::this_thread::sleep_for(2000ms);
        const auto first = d.capture();
        std::this_thread::sleep_for(1500ms);
        const auto second = d.capture();
        tk::write_file(tk::artifacts_dir() / "desktop-bus-wallpaper-engine.png", second);
        expect(ne(first, second)) << "it moves";
        expect(ne(png_at_(second, 800, 400, 300), (std::array<int, 3>{0x16, 0x18, 0x1d}))) << "not the plain background";
    }
}};

E2E LubanDesktopBus__ADesktopRunsOnAVirtualDisplayAndEverythingOfItIsOnTheBus{"LubanDesktopBus.ADesktopRunsOnAVirtualDisplayAndEverythingOfItIsOnTheBus", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DISPLAY-VIRTUAL"}, clause{"LUBAN-BUS-DESKTOP"}, clause{"LUBAN-DISPLAY-HOTPLUG"}, clause{"LUBAN-DESKTOP-APP-LOGS"}, clause{"LUBAN-DESKTOP-SESSION-END"}, clause{"LUBAN-CLIPBOARD-SESSION"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    if (!xdesk) skip((std::ostringstream{} << "no xdesk beside the xlings under test (mcpp build -p xdesk-app, or XDESK_BIN)").str());
    auto home = tk::Home::isolated("luban-desktop-bus");
    const auto root = home.root();
    // A session the desktop runs in this host's environment: xdesk with one window.
    tk::write_file(root / "client.py", std::string(kClient));
    fs::create_directories(root / "share" / "wayland-sessions");
    tk::write_file(root / "share" / "wayland-sessions" / "xdesk.desktop",
                   std::format("[Desktop Entry]\nName=xdesk\nExec={} --profile classic --autostart 'python3 {} c04040'"
                               " --autostart 'sh -c \"echo hello-from-an-app; sleep 3; kill -SEGV $$\"'\n"
                               "X-Opensal-Native=true\nX-Opensal-Interfaces=surface,keyboard,pointer\n",
                               xdesk->string(), (root / "client.py").string()));
    // State it as already toured: no first-session tour over the window.
    fs::create_directories(root / ".config" / "xdesk");
    tk::write_file(root / ".config" / "xdesk" / "state.json", R"({"toured": true})");
    fs::create_directories(root / "runtime");
    fs::permissions(root / "runtime", fs::perms::owner_all, fs::perm_options::replace);
    auto env = home.env();
    env["LUBAN_BIN"] = luban->string();
    env["LUBAN_XLINGS"] = tk::xlings_binary().string();
    env["XDG_DATA_DIRS"] = (root / "share").string();
    env["XDG_RUNTIME_DIR"] = (root / "runtime").string();
    // This process's too (what it calls in-process reads them), as they were after.
    struct Restore {
        std::map<std::string, std::optional<std::string>> was;
        ~Restore() {
            for (const auto& [k, v] : was)
                if (v) xlings::platform::set_env_variable(k, *v);
                else xlings::platform::unset_env_variable(k);
        }
    } restore;
    for (const auto& [k, v] : env) {
        const char* before = std::getenv(k.c_str());
        restore.was[k] = before ? std::optional<std::string>(before) : std::nullopt;
        xlings::platform::set_env_variable(k, v);
    }
    const fs::path h = home.dir();

    tk::RunOptions o{.argv = {luban->string(), "__desktop-session", h.string(), "box", "--here", "--mode", "800x600", "--session", "xdesk"},
                     .env = env, .timeout = 120s};
    auto supervisor = std::async(std::launch::async, [o] { return tk::run(o); });
    struct End {
        fs::path h;
        ~End() { (void)luban::vm::desktop(h, "box", {{"op", "end"}}); }
    } end{h};
    std::expected<Json, std::string> st = std::unexpected(std::string("not yet"));
    for (int k = 0; k < 100 && !st; ++k) {
        std::this_thread::sleep_for(200ms);
        st = luban::vm::desktop(h, "box", {{"op", "status"}});
    }
    expect(fatal(static_cast<bool>(st))) << st.error();
    expect(static_cast<bool>((*st)["running"].get<bool>()));
    expect(eq((*st)["mode"], "800x600"));
    const auto display = (*st)["virtual"].get<std::string>();
    expect(fatal(eq((*st)["displays"].size(), 1u))) << st->dump();
    expect(eq((*st)["displays"][0]["kind"], "virtual"));

    auto node = luban::xbus::Node::connect({.name = "test", .router = luban::xbus::Address{"unix", luban::vm::bus_socket(h).string()}, .telemetry = false});
    expect(fatal(static_cast<bool>(node))) << node.error();
    const auto control = openhal::display::control_path(display);
    // The desktop drew: frames shown on the virtual display; xdesk's own state
    // is under the system's path, its window there, the display its primary.
    const auto xdesk_state = luban::vm::system_bus_root("box") + "/service/xdesk/state";
    Json state;
    for (int k = 0; k < 150; ++k) {
        std::this_thread::sleep_for(200ms);
        auto got = (*node)->call(xdesk_state, {}, 5s);
        if (!got || got->empty()) continue;
        state = Json::parse(got->front(), nullptr, false);
        if (state.is_object() && state.value("windows", Json::array()).size() == 1) break;
    }
    expect(fatal(static_cast<bool>(state.is_object()))) << "xdesk is not on the bus at " << xdesk_state;
    expect(eq(state["windows"].size(), 1u)) << state.dump();
    expect(eq(state["output"]["size"], Json::array({800, 600}))) << state["output"].dump();
    // Its frames by reference: rows in the region the virtual display maps too (opensal 0.7).
    expect(static_cast<bool>(state["output"].value("region", false))) << state["output"].dump();
    expect(fatal(eq(state["displays"].size(), 1u)));
    expect(eq(state["displays"][0]["role"], "primary"));
    auto described = (*node)->call(control, R"({"op": "describe"})", 5s);
    expect(fatal(static_cast<bool>(described && !described->empty())));
    const auto d = Json::parse(described->front());
    expect(gt(d["frames"].get<double>(), 0)) << d.dump();
    expect(eq(d["mode"], "800x600"));
    // A picture of it: a PNG of the display's size, with the window's colour in it.
    auto png = (*node)->call(control, R"({"op": "capture"})", 20s);
    expect(fatal(static_cast<bool>(png && !png->empty())));
    std::string bytes;
    for (const auto& p : *png) bytes += p;
    expect(fatal(static_cast<bool>(bytes.starts_with("\x89PNG\r\n\x1a\n"))));
    tk::write_file(tk::artifacts_dir() / "desktop-bus-virtual.png", bytes);
    const std::string red{"\xc0\x40\x40", 3};
    expect(ne(bytes.find(red + red), std::string::npos)) << "the window's colour is in the picture";
    // Input through the display (an agent's way, the same as a window's):
    // Super alone opens the launcher.
    auto given = (*node)->call(control, R"({"op": "input", "events": [{"move": [400, 300]}, {"key": "Super"}]})", 5s);
    expect(fatal(static_cast<bool>(given))) << given.error().message;
    bool open = false;
    for (int k = 0; k < 50 && !open; ++k) {
        std::this_thread::sleep_for(100ms);
        auto got = (*node)->call(xdesk_state, {}, 5s);
        if (!got || got->empty()) continue;
        const auto now = Json::parse(got->front(), nullptr, false);
        if (now.is_object()) open = now["overlays"].value("launcher", false);
    }
    expect(static_cast<bool>(open)) << "the key reached the desktop: its launcher is open";
    // A window comes (here: a display of this test's, asking to be the
    // primary, as the Luban OS window does): the desktop takes its size; it
    // goes, and the desktop goes on on its virtual display (hotplug, §4.3).
    auto window = std::make_shared<openhal::emu::VirtualDisplay>(openhal::display::Mode{1024, 640, 1.0}, "primary");
    const auto window_path = openhal::display::device_path((*node)->root(), 50);
    std::optional<luban::xbus::Stream> window_stream;
    std::mutex wm;
    expect(fatal(static_cast<bool>((*node)->offer_stream(window_path, {.kind = openbus::EndpointKind::stream, .interfaces = {std::string(openhal::display::kInterface)}},
                                      [&](luban::xbus::Stream st) {
                                          { std::lock_guard l(wm); window_stream = st; }
                                          std::thread([window, st]() mutable {
                                              while (auto chunk = st.read(5s)) {
                                                  const auto back = window->feed(chunk->bytes);
                                                  if (!back.empty() && !st.write(back)) break;
                                              }
                                          }).detach();
                                      }))));
    auto attached = luban::vm::desktop(h, "box", {{"op", "attach"}, {"path", window_path}, {"role", "primary"}, {"kind", "window"}});
    expect(fatal(static_cast<bool>(attached))) << attached.error();
    const auto output_of = [&](Json& now) {
        auto got = (*node)->call(xdesk_state, {}, 5s);
        if (!got || got->empty()) return false;
        now = Json::parse(got->front(), nullptr, false);
        return now.is_object();
    };
    Json now;
    bool primary = false;
    for (int k = 0; k < 100 && !primary; ++k) {
        std::this_thread::sleep_for(100ms);
        primary = output_of(now) && now["displays"].size() == 2 && now["output"]["size"] == Json::array({1024, 640});
    }
    expect(static_cast<bool>(primary)) << "the window is the primary, the desktop its size\n" << now["displays"].dump() << now["output"].dump();
    for (int k = 0; k < 50 && window->frames() == 0; ++k) std::this_thread::sleep_for(100ms);
    expect(gt(window->frames(), 0u)) << "the window is drawn on";
    expect(eq(luban::vm::desktop(h, "box", {{"op", "status"}})->value("displays", Json::array()).size(), 2u));
    // It goes.
    { std::lock_guard l(wm); if (window_stream) window_stream->close(); }
    bool back = false;
    for (int k = 0; k < 100 && !back; ++k) {
        std::this_thread::sleep_for(100ms);
        back = output_of(now) && now["displays"].size() == 1 && now["output"]["size"] == Json::array({800, 600});
    }
    expect(static_cast<bool>(back)) << "the desktop goes on on its virtual display\n" << now["displays"].dump() << now["output"].dump();
    expect(static_cast<bool>(luban::vm::desktop(h, "box", {{"op", "status"}})->value("running", false)));
    // What a program it started said is kept, and its end: the crash is on
    // the bus with its signal and its log (design 2026-10-24 §6.1, J71).
    const auto apps_path = luban::vm::system_bus_root("box") + "/service/xdesk/apps";
    Json crashed;
    for (int k = 0; k < 100 && crashed.is_null(); ++k) {
        std::this_thread::sleep_for(100ms);
        auto got = (*node)->call(apps_path, {}, 5s);
        if (!got || got->empty()) continue;
        for (const auto& a : Json::parse(got->front(), nullptr, false))
            if (a.value("id", std::string{}) == "sh" && !a.value("running", true)) crashed = a;
    }
    expect(fatal(!static_cast<bool>(crashed.is_null()))) << "the program that crashed is listed";
    expect(eq(crashed["code"], 128 + 11)) << crashed.dump();
    expect(ne(tk::read_file(crashed["log"].get<std::string>()).find("hello-from-an-app"), std::string::npos)) << crashed.dump();
    // The session's clipboard on the bus (design 2026-10-24 §8.1): written
    // (an agent's copy), read back; its command-line tools reach it through
    // data-control, which the desktop offers.
    const auto clipboard = luban::vm::system_bus_root("box") + "/service/clipboard";
    expect(fatal(static_cast<bool>((*node)->call(clipboard, R"({"op": "write", "text": "from the bus"})", 5s))));
    auto read = (*node)->call(clipboard, R"({"op": "read"})", 5s);
    expect(fatal(static_cast<bool>(read && !read->empty())));
    expect(eq(Json::parse(read->front())["text"], "from the bus"));
    {
        fs::path sock;
        for (const auto& e : fs::recursive_directory_iterator(root / "runtime"))
            if (e.path().filename() == "wayland-0") sock = e.path();
        expect(fatal(!static_cast<bool>(sock.empty())));
        tk::write_file(root / "globals.py", R"PY(import os, socket, struct, sys
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(sys.argv[1])
s.sendall(struct.pack("<III", 1, (12 << 16) | 1, 2) + struct.pack("<III", 1, (12 << 16) | 0, 3))
buf = b""; names = []
while True:
    data = s.recv(65536)
    if not data: break
    buf += data
    done = False
    while len(buf) >= 8:
        obj, word = struct.unpack("<II", buf[:8]); size = word >> 16
        if len(buf) < size: break
        body, buf = buf[8:size], buf[size:]
        if obj == 2 and (word & 0xffff) == 0:
            n, = struct.unpack("<I", body[4:8]); names.append(body[8:8 + n - 1].decode())
        if obj == 3: done = True
    if done: break
print(" ".join(names))
)PY");
        auto globals = tk::run({.argv = {"python3", (root / "globals.py").string(), sock.string()}, .timeout = 20s});
        expect(ne(globals.out.find("zwlr_data_control_manager_v1"), std::string::npos)) << globals.transcript();
        expect(ne(globals.out.find("ext_data_control_manager_v1"), std::string::npos)) << globals.transcript();
    }
    // Gathered without copying it out by hand: luban logs.
    {
        auto told = tk::run({.argv = {luban->string(), "logs", "box", "--app", "sh"}, .env = env, .timeout = 60s});
        expect(eq(told.exit_code, 0)) << told.transcript();
        expect(ne(told.out.find("hello-from-an-app"), std::string::npos)) << told.transcript();
        const auto bundle = root / "box-logs.tar";
        auto bundled = tk::run({.argv = {luban->string(), "logs", "box", "--bundle", bundle.string(), "--with-screenshot"}, .env = env, .timeout = 60s});
        expect(eq(bundled.exit_code, 0)) << bundled.transcript();
        const auto tar = tk::read_file(bundle);
        for (const auto* member : {"status.json", "desktop/session.log", "screenshot.png"})
            expect(ne(tar.find(member), std::string::npos)) << member << "\n" << bundled.transcript();
        expect(ne(tar.find("hello-from-an-app"), std::string::npos));
    }
    // Ended through its session: it says why.
    std::string events;
    auto sub = (*node)->subscribe(luban::vm::system_bus_root("box") + "/topic/desktop/events", [&](const luban::xbus::Message& m) { events += m.body + "\n"; });
    (void)sub;
    auto ended = luban::vm::desktop(h, "box", {{"op", "end"}, {"by", "the test"}});
    expect(fatal(static_cast<bool>(ended))) << ended.error();
    const auto r = supervisor.get();
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(events.find("\"ended\""), std::string::npos)) << events;
    expect(ne(events.find("the test"), std::string::npos)) << events;
    expect(!static_cast<bool>(luban::vm::desktop(h, "box", {{"op", "status"}}))) << "gone with it";
}};

// An agent drives a desktop only with the system's grant (design 2026-10-24
// §3.4, R7): its input, its displays and xdesk's control are refused without
// `desktop-control` -- reading its state is not -- the supervisor's own ops
// too but its status; with the grant they are done. Every decision on an
// agent is recorded; the owner needs no grant.
E2E LubanDesktopBus__AnAgentDrivesADesktopOnlyWithItsGrant{"LubanDesktopBus.AnAgentDrivesADesktopOnlyWithItsGrant", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-CONTROL-GRANT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban || !xdesk) skip((std::ostringstream{} << "no luban or xdesk beside the xlings under test").str());
    Desk d("luban-desktop-grant", *luban, *xdesk, {}, "1024x640");
    expect(fatal(!static_cast<bool>(d.display.empty()))) << "the desktop did not come";
    auto agent = luban::xbus::Node::connect({.name = "an-agent", .actor = "agent:test",
                                      .router = luban::xbus::Address{"unix", luban::vm::bus_socket(d.h).string()}, .telemetry = false});
    expect(fatal(static_cast<bool>(agent.has_value())));
    const auto control = openhal::display::control_path(d.display);
    const auto root = luban::vm::system_bus_root("box");
    const auto input = std::string(R"({"op": "input", "events": [{"move": [10, 10]}]})");
    auto refused = (*agent)->call(control, input, 5s);
    expect(fatal(!static_cast<bool>(refused.has_value())));
    expect(eq(refused.error().code, openbus::ErrorCode::denied)) << refused.error().message;
    expect(!static_cast<bool>((*agent)->call(root + "/service/xdesk/control", R"({"hud": "toggle"})", 5s).has_value()));
    auto ending = (*agent)->call(root + "/service/desktop", R"({"op": "end"})", 5s);
    expect(fatal(!static_cast<bool>(ending.has_value())));
    expect(ne(ending.error().message.find("--allow desktop-control"), std::string::npos)) << ending.error().message;
    // What it may: the desktop's state, the supervisor's status.
    expect(static_cast<bool>((*agent)->call(root + "/service/xdesk/state", {}, 5s).has_value()));
    expect(static_cast<bool>((*agent)->call(root + "/service/desktop", R"({"op": "status"})", 5s).has_value()));
    // The owner needs none.
    expect(static_cast<bool>(d.input(R"([{"move": [20, 20]}])")));
    // Granted: done.
    tk::write_file(d.h / "config" / "subos" / "box" / "policy.json", R"({"min_client": "2026.10.10.1", "isolation": {"grants": ["desktop-control"]}})");
    expect(static_cast<bool>((*agent)->call(control, input, 5s).has_value()));
    const auto record = tk::read_file(d.h / "logs" / "openbus" / "desktop-control.ndjson");
    expect(ne(record.find(R"("allowed":false)"), std::string::npos)) << record;
    expect(ne(record.find(R"("allowed":true)"), std::string::npos)) << record;
    expect(ne(record.find("agent:test"), std::string::npos)) << record;
}};

// A second virtual display extends the desktop (design 2026-10-24 §4.4,
// openwx 0.2 §2.6, S9): an output of its own right of the primary at its own
// size, showing a workspace nobody shows; its picture is that output's, its
// pointer lands there; a window carried across lands in its workspace; gone,
// its workspace is remembered and comes back with it.
E2E LubanDesktopBus__AVirtualDisplayExtendsTheDesktopWithAWorkspaceOfItsOwn{"LubanDesktopBus.AVirtualDisplayExtendsTheDesktopWithAWorkspaceOfItsOwn", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-MULTI-OUTPUT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban || !xdesk) skip((std::ostringstream{} << "no luban or xdesk beside the xlings under test").str());
    Desk d("luban-desktop-extend", *luban, *xdesk, {{"c04040", 300, 200, 0, true}}, "1024x640",
           R"({"wuxian": 1, "workspaces": [{"id": 1, "rule": "stack"}, {"id": 2, "rule": "stack"}]})");
    expect(fatal(!static_cast<bool>(d.display.empty()))) << "the desktop did not come";
    auto s = d.until([](const Json& s) { return s.value("windows", Json::array()).size() == 1; }, 150);
    expect(fatal(eq(s.value("windows", Json::array()).size(), 1u)));
    auto st = luban::vm::desktop(d.h, "box", {{"op", "attach"}, {"kind", "virtual"}, {"mode", "800x600"}, {"role", "extend"}});
    expect(fatal(static_cast<bool>(st.has_value()))) << st.error();
    const auto extra = (*st)["displays"].back().value("path", std::string{});
    expect(fatal(ne(extra, d.display)));
    s = d.until([](const Json& s) { return s.value("outputs", Json::array()).size() == 1; }, 150);
    expect(fatal(eq(s.value("outputs", Json::array()).size(), 1u))) << s.dump();
    const auto out = s["outputs"][0];
    expect(eq(out["rect"], Json::parse("[1024, 0, 800, 600]"))) << out.dump();
    expect(eq(out["workspace"], 2)) << out.dump();
    // Its picture: its own output, at its size.
    const auto control = openhal::display::control_path(extra);
    std::string png;
    for (int k = 0; k < 50; ++k) {
        auto got = d.node->call(control, R"({"op": "capture"})", 20s);
        png.clear();
        if (got) for (const auto& p : *got) png += p;
        if (png.size() > 24) break;
        std::this_thread::sleep_for(100ms);
    }
    expect(fatal(static_cast<bool>(png.starts_with("\x89PNG")))) << png.size();
    const auto be32 = [&](std::size_t at) {
        return (std::uint32_t(std::uint8_t(png[at])) << 24) | (std::uint32_t(std::uint8_t(png[at + 1])) << 16) |
               (std::uint32_t(std::uint8_t(png[at + 2])) << 8) | std::uint8_t(png[at + 3]);
    };
    expect(eq(be32(16), 800u));
    expect(eq(be32(20), 600u));
    tk::write_file(tk::artifacts_dir() / "desktop-bus-extend.png", png);
    // Its pointer lands right of the primary.
    expect(fatal(static_cast<bool>(d.node->call(control, R"({"op": "input", "events": [{"move": [100, 100]}]})", 5s))));
    s = d.until([](const Json& s) { return s.contains("pointer") && s["pointer"][0].get<double>() > 1100; });
    expect(near(s["pointer"][0].get<double>(), 1124, 2)) << s["pointer"].dump();
    // The window carried by its title bar from the primary onto it: in its workspace.
    const auto r = s["windows"][0]["rect"];
    const double tx = r[0].get<double>() + 40, ty = r[1].get<double>() + 10;
    expect(fatal(static_cast<bool>(d.input(std::format(R"([{{"move": [{}, {}]}}, {{"button": "left", "down": true}}, {{"move": [{}, {}]}}])", tx, ty, tx + 200, ty)))));
    std::this_thread::sleep_for(200ms);
    expect(fatal(static_cast<bool>(d.node->call(control, R"({"op": "input", "events": [{"move": [200, 150]}, {"move": [210, 160]}, {"button": "left", "down": false}]})", 5s))));
    s = d.until([](const Json& s) { return !s["windows"].empty() && s["windows"][0].value("workspace", 0.0) == 2; });
    expect(fatal(eq(s["windows"][0].value("workspace", 0.0), 2))) << s["windows"].dump();
    expect(ge(s["windows"][0]["rect"][0].get<double>(), 1024)) << s["windows"].dump();
    // Gone: the window stays in its workspace; back, the output shows it again.
    expect(fatal(static_cast<bool>(luban::vm::desktop(d.h, "box", {{"op", "detach"}, {"path", extra}}).has_value())));
    s = d.until([](const Json& s) { return s.value("outputs", Json::array()).empty(); }, 150);
    expect(fatal(static_cast<bool>(s.value("outputs", Json::array()).empty()))) << s["outputs"].dump();
    st = luban::vm::desktop(d.h, "box", {{"op", "attach"}, {"kind", "virtual"}, {"mode", "800x600"}, {"role", "extend"}});
    expect(fatal(static_cast<bool>(st.has_value()))) << st.error();
    s = d.until([](const Json& s) { return s.value("outputs", Json::array()).size() == 1; }, 150);
    expect(fatal(eq(s.value("outputs", Json::array()).size(), 1u)));
    expect(eq(s["outputs"][0]["workspace"], 2));
    s = d.until([](const Json& s) { return !s["windows"].empty() && s["windows"][0]["rect"][0].get<double>() >= 1024; });
    expect(fatal(!static_cast<bool>(s["windows"].empty())));
    expect(eq(s["windows"][0].value("workspace", 0.0), 2)) << s["windows"].dump();
    expect(ge(s["windows"][0]["rect"][0].get<double>(), 1024)) << s["windows"].dump();
}};

// An image crosses the clipboard both ways (design 2026-10-24 §8.2; opensal
// 0.7 ClipboardData): the host's image, given as a window gives it, is the
// session's selection as image/png; a program in the session copying an
// image (data-control, as wl-copy does) gives it to the display -- its type
// and size said, never its content.
E2E LubanDesktopBus__AnImageCrossesTheClipboardBothWays{"LubanDesktopBus.AnImageCrossesTheClipboardBothWays", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CLIPBOARD-IMAGE"}, clause{"LUBAN-CLIPBOARD-FILES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto luban = luban_bin_();
    const auto xdesk = xdesk_bin_();
    if (!luban || !xdesk) skip((std::ostringstream{} << "no luban or xdesk beside the xlings under test").str());
    Desk d("luban-desktop-clip-image", *luban, *xdesk, {}, "800x600");
    expect(fatal(!static_cast<bool>(d.display.empty()))) << "the desktop did not come";
    // A picture of one pixel (a call carries at most a mebibyte).
    const std::string png("\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52\x00\x00\x00\x01\x00\x00\x00\x01\x08\x04"
                          "\x00\x00\x00\xb5\x1c\x0c\x02\x00\x00\x00\x0b\x49\x44\x41\x54\x78\xda\x63\x64\x60\x00\x00\x00\x06\x00\x02"
                          "\x30\x81\xd0\x2f\x00\x00\x00\x00\x49\x45\x4e\x44\xae\x42\x60\x82", 68);
    const auto b64 = [](std::string_view in) {
        static constexpr char kA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for (std::size_t k = 0; k < in.size(); k += 3) {
            const std::uint32_t n = (std::uint32_t(std::uint8_t(in[k])) << 16) | (k + 1 < in.size() ? std::uint32_t(std::uint8_t(in[k + 1])) << 8 : 0)
                                    | (k + 2 < in.size() ? std::uint8_t(in[k + 2]) : 0);
            out += kA[(n >> 18) & 63];
            out += kA[(n >> 12) & 63];
            out += k + 1 < in.size() ? kA[(n >> 6) & 63] : '=';
            out += k + 2 < in.size() ? kA[n & 63] : '=';
        }
        return out;
    };
    // The host's image into the session.
    const auto control = openhal::display::control_path(d.display);
    auto given = d.node->call(control, Json{{"op", "clipboard"}, {"mime", "image/png"}, {"base64", b64(png)}}.dump(), 10s);
    expect(fatal(static_cast<bool>(given.has_value()))) << given.error().message;
    const auto clipboard = luban::vm::system_bus_root("box") + "/service/clipboard";
    std::string back;
    for (int k = 0; k < 50 && back.empty(); ++k) {
        std::this_thread::sleep_for(100ms);
        auto got = d.node->call(clipboard, R"({"op": "read", "mime": "image/png"})", 5s);
        if (got && !got->empty()) back = Json::parse(got->front(), nullptr, false).value("base64", std::string{});
    }
    expect(eq(back, b64(png))) << "the session's selection is the host's image";
    // A program in the session copies an image: the display is given it.
    fs::path sock;
    for (const auto& e : fs::recursive_directory_iterator(d.home.root() / "runtime"))
        if (e.path().filename() == "wayland-0") sock = e.path();
    expect(fatal(!static_cast<bool>(sock.empty())));
    tk::write_file(d.home.root() / "copy.py", R"PY(import os, socket, struct, sys, array, time
data = open(sys.argv[2], "rb").read()
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(sys.argv[1])
nid = [2]
def new():
    i = nid[0]; nid[0] += 1; return i
def string(t):
    b = t.encode() + b"\0"
    return struct.pack("<I", len(b)) + b + b"\0" * (-len(b) % 4)
def send(obj, op, args=b""):
    s.sendall(struct.pack("<II", obj, ((8 + len(args)) << 16) | op) + args)
buf = b""; fds = []
def events():
    global buf
    while True:
        while len(buf) >= 8:
            obj, word = struct.unpack("<II", buf[:8]); size, op = word >> 16, word & 0xffff
            if len(buf) < size: break
            body, buf = buf[8:size], buf[size:]
            yield obj, op, body
        msg, anc, _, _ = s.recvmsg(65536, socket.CMSG_LEN(16 * 4))
        for level, kind, payload in anc:
            if level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS:
                a = array.array("i"); a.frombytes(payload[:len(payload) - len(payload) % 4]); fds.extend(a)
        if not msg: return
        buf += msg
it = events()
registry = new(); send(1, 1, struct.pack("<I", registry))
sync = new(); send(1, 0, struct.pack("<I", sync))
g = {}
for obj, op, body in it:
    if obj == registry and op == 0:
        name, = struct.unpack("<I", body[:4]); n, = struct.unpack("<I", body[4:8])
        g[body[8:8 + n - 1].decode()] = name
    elif obj == sync: break
def bind(iface, ver):
    i = new(); send(registry, 0, struct.pack("<I", g[iface]) + string(iface) + struct.pack("<II", ver, i)); return i
seat = bind("wl_seat", 1); mgr = bind("zwlr_data_control_manager_v1", 1)
src = new(); send(mgr, 0, struct.pack("<I", src)); send(src, 0, string(sys.argv[3] if len(sys.argv) > 3 else "image/png"))
dev = new(); send(mgr, 1, struct.pack("<II", dev, seat)); send(dev, 0, struct.pack("<I", src))
end = time.time() + 15
for obj, op, body in it:
    if obj == src and op == 0 and fds:
        fd = fds.pop(0); os.write(fd, data); os.close(fd)
    if obj == src and op == 1 or time.time() > end: break
)PY");
    const auto image = d.home.root() / "copied.png";
    tk::write_file(image, png);
    auto copier = std::async(std::launch::async, [&] {
        return tk::run({.argv = {"python3", (d.home.root() / "copy.py").string(), sock.string(), image.string()}, .timeout = 30s});
    });
    Json described;
    for (int k = 0; k < 100; ++k) {
        std::this_thread::sleep_for(100ms);
        auto got = d.node->call(control, R"({"op": "describe"})", 5s);
        if (!got || got->empty()) continue;
        described = Json::parse(got->front(), nullptr, false);
        if (described.contains("clipboard") && described["clipboard"].value("type", std::string{}) == "image/png") break;
    }
    expect(eq(described["clipboard"].value("type", std::string{}), "image/png")) << described.dump();
    expect(eq(described["clipboard"].value("bytes", std::size_t{0}), png.size())) << described.dump();
    // Its content is not in the session's log.
    expect(eq(tk::read_file(d.h / "logs" / "desktops" / "box" / "session.log").find(png.substr(0, 16)), std::string::npos));
    // Files cross by their content: the host's, written where the session's
    // pasted files go and offered by their new paths ...
    const std::string note = "a note copied on the host\n";
    const auto packed = std::format("{} note.txt\n{}", note.size(), note);
    expect(fatal(static_cast<bool>(d.node->call(control, Json{{"op", "clipboard"}, {"mime", "application/vnd.opensal.files"}, {"base64", b64(packed)}}.dump(), 10s))));
    const auto landed = fs::path(d.env.at("HOME")) / "Downloads" / "Clipboard" / "note.txt";
    for (int k = 0; k < 50 && !fs::exists(landed); ++k) std::this_thread::sleep_for(100ms);
    expect(fatal(static_cast<bool>(fs::exists(landed)))) << landed;
    expect(eq(tk::read_file(landed), note));
    (void)copier.get();   // its copy replaced: it ends
    auto list = d.node->call(clipboard, R"({"op": "read", "mime": "text/uri-list"})", 5s);
    expect(fatal(static_cast<bool>(list && !list->empty())));
    expect(eq(Json::parse(list->front()).value("base64", std::string{}), b64("file://" + landed.string() + "\r\n")));
    // ... and the session's, given to the display as their content.
    const auto mine = d.home.root() / "report.txt";
    tk::write_file(mine, "made in the session");
    tk::write_file(d.home.root() / "list.txt", "file://" + mine.string() + "\r\n");
    auto copier2 = std::async(std::launch::async, [&] {
        return tk::run({.argv = {"python3", (d.home.root() / "copy.py").string(), sock.string(), (d.home.root() / "list.txt").string(), "text/uri-list"},
                        .timeout = 30s});
    });
    for (int k = 0; k < 100; ++k) {
        std::this_thread::sleep_for(100ms);
        auto got = d.node->call(control, R"({"op": "describe"})", 5s);
        if (!got || got->empty()) continue;
        described = Json::parse(got->front(), nullptr, false);
        if (described.contains("clipboard") && described["clipboard"].value("type", std::string{}) == "application/vnd.opensal.files") break;
    }
    expect(eq(described["clipboard"].value("type", std::string{}), "application/vnd.opensal.files")) << described.dump();
    expect(eq(described["clipboard"].value("bytes", std::size_t{0}), std::string_view("19 report.txt\nmade in the session").size())) << described.dump();
    (void)luban::vm::desktop(d.h, "box", {{"op", "end"}});
    (void)copier2.get();
}};
