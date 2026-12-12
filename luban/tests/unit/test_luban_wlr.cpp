// opensal-wlr (Luban OS architecture design §9.3): a wlroots compositor's
// output as an opensal surface. The bridge is tested against a compositor
// this test plays -- the Wayland wire as the protocols' XML defines it, the
// shared memory as the kernel gives it -- so what is checked is the bridge's
// side of each protocol, not a particular compositor.
// The compositor this test plays needs POSIX's descriptor passing and shared
// memory; the bridge runs in a Linux guest. The encoding tests run everywhere.

import xlings.test.support;
import std;
import opensal;
import opensal.wire;
import opensal.keys;
import xlings.platform;
import opensal.wlr.wayland;
import opensal.wlr;

import xlings.test.support.sys;
import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace px = xlings::test::sys::posix;
namespace os = mcpplibs::os;
namespace cap = xlings::test::cap;
namespace wl = opensal::wlr::wayland;
namespace wlr = opensal::wlr;
namespace wire = opensal::wire;
namespace fs = std::filesystem;

namespace {
fs::path temp_dir_(std::string_view what) {
    static int n = 0;
    auto d = fs::temp_directory_path() / std::format("{}-{}-{}", what, xlings::platform::current_pid(), ++n);
    fs::create_directories(d);
    return d;
}
}  // namespace

UTest LubanWlr__TheWaylandWireIsWordsAndPaddedStrings{"LubanWlr.TheWaylandWireIsWordsAndPaddedStrings", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, [] {
    const auto m = wl::message(7, 3, wl::Args{}.u(42).i(-1).fixed(1.5).str("wl_shm"));
    // header 8 + u 4 + i 4 + fixed 4 + string (4 + "wl_shm\0" padded to 8)
    expect(fatal(eq(m.size(), 32u)));
    wl::Decoder d;
    d.feed(m.substr(0, 10));
    expect(fatal(static_cast<bool>(d.next().has_value())));
    expect(!static_cast<bool>(d.next()->has_value()));           // half a message is nothing yet
    d.feed(m.substr(10));
    auto e = d.next();
    expect(fatal(static_cast<bool>(e && *e)));
    expect(eq((*e)->object, 7u));
    expect(eq((*e)->opcode, 3));
    wl::Reader r((*e)->body);
    expect(eq(r.u(), 42u));
    expect(eq(r.i(), -1));
    expect(near(r.fixed(), 1.5, 1e-9));
    expect(eq(r.str(), "wl_shm"));
    expect(static_cast<bool>(r.ok()));
    r.u();
    expect(!static_cast<bool>(r.ok()));                          // past the end
    // A size that is not words is not Wayland.
    wl::Decoder bad;
    bad.feed(std::string("\x01\x00\x00\x00\x00\x00\x05\x00", 8));
    expect(!static_cast<bool>(bad.next().has_value()));
}};

UTest LubanWlr__ASessionIsAFreedesktopSessionFile{"LubanWlr.ASessionIsAFreedesktopSessionFile", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, [] {
    auto s = wlr::parse_session("[Desktop Entry]\nName=Luban Desktop (labwc)\nExec=labwc\n"
                                "X-Opensal-Interfaces=surface pointer keyboard mode\n[Other]\nExec=nope\n", "labwc-desktop");
    expect(fatal(static_cast<bool>(s)));
    expect(eq(s->exec, "labwc"));
    expect(eq(s->name, "Luban Desktop (labwc)"));
    using I = opensal::Interface;
    expect(eq(s->interfaces, I::Surface | I::Pointer | I::Keyboard | I::Mode));
    expect(!static_cast<bool>(s->native));
    // A session that speaks opensal.wire itself is given the stream.
    auto native = wlr::parse_session("[Desktop Entry]\nExec=xdesk --profile classic\nX-Opensal-Native=true\n", "xdesk-classic");
    expect(fatal(static_cast<bool>(native)));
    expect(static_cast<bool>(native->native));
    expect(!static_cast<bool>(wlr::parse_session("[Desktop Entry]\nName=x\n", "x")));                  // no Exec
    expect(!static_cast<bool>(wlr::parse_session("[Desktop Entry]\nExec=x\nHidden=true\n", "x")));      // hidden
    // The more specific directory's file of a name wins; the list is by name.
    const auto root = temp_dir_("luban-wlr-sessions");
    fs::create_directories(root / "a" / "wayland-sessions");
    fs::create_directories(root / "b" / "wayland-sessions");
    std::ofstream(root / "a" / "wayland-sessions" / "one.desktop") << "[Desktop Entry]\nExec=first\n";
    std::ofstream(root / "b" / "wayland-sessions" / "one.desktop") << "[Desktop Entry]\nExec=second\n";
    std::ofstream(root / "b" / "wayland-sessions" / "two.desktop") << "[Desktop Entry]\nExec=two\n";
    const std::vector<fs::path> dirs{root / "a" / "wayland-sessions", root / "b" / "wayland-sessions"};
    // $XDG_DATA_DIRS: absolute POSIX paths, `:` between them (a freedesktop list).
    if constexpr (!mcpplibs::os::is_windows) {
        const auto from_env = wlr::session_dirs({{"XDG_DATA_DIRS", (root / "a").string() + ":" + (root / "b").string()}});
        expect(fatal(ge(from_env.size(), 2u)));
        expect(eq(from_env[0], dirs[0]));
        expect(eq(from_env[1], dirs[1]));
    }
    const auto all = wlr::sessions({dirs[0], dirs[1]});
    expect(fatal(eq(all.size(), 2u)));
    expect(eq(all[0].exec, "first"));
    expect(eq(all[1].id, "two"));
    expect(eq(wlr::find_session("two", {dirs[0], dirs[1]})->exec, "two"));
    std::error_code ec;
    fs::remove_all(root, ec);
}};

UTest LubanWlr__ASessionsApplicationsAreItsDesktopEntries{"LubanWlr.ASessionsApplicationsAreItsDesktopEntries", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-SHELL"}, [] {
    // A session without a shell of its own uses the window's.
    using I = opensal::Interface;
    auto bare = wlr::parse_session("[Desktop Entry]\nExec=labwc\nX-Luban-Shell=none\nX-Opensal-Interfaces=surface\n", "compositor");
    expect(fatal(static_cast<bool>(bare)));
    expect(eq(bare->interfaces, I::Surface | I::Shell));
    auto own = wlr::parse_session("[Desktop Entry]\nExec=labwc\nX-Luban-Shell=own\n", "labwc");
    expect(fatal(static_cast<bool>(own)));
    expect(!static_cast<bool>(opensal::has(own->interfaces, I::Shell)));
    // Exec's words: quoted ones whole, field codes dropped, %% a percent.
    expect(eq(wlr::exec_argv(R"(foot --title "a \"b\" c" %U 100%%)"), (std::vector<std::string>{"foot", "--title", "a \"b\" c", "100%"})));
    auto app = wlr::parse_application("[Desktop Entry]\nType=Application\nName=Htop\nExec=htop\nTerminal=true\n", "htop");
    expect(fatal(static_cast<bool>(app)));
    expect(static_cast<bool>(app->terminal));
    expect(eq(app->argv, std::vector<std::string>{"htop"}));
    expect(!static_cast<bool>(wlr::parse_application("[Desktop Entry]\nType=Application\nExec=x\nNoDisplay=true\n", "x")));
    expect(!static_cast<bool>(wlr::parse_application("[Desktop Entry]\nType=Link\nExec=x\n", "x")));
    // The user's own first, then the session's data dirs.
    if constexpr (!mcpplibs::os::is_windows) {
        const auto dirs = wlr::application_dirs({{"HOME", "/home/u"}, {"XDG_DATA_DIRS", "/opt/share"}});
        expect(fatal(ge(dirs.size(), 2u)));
        expect(eq(dirs[0], fs::path("/home/u/.local/share/applications")));
        expect(eq(dirs[1], fs::path("/opt/share/applications")));
        expect(eq(dirs.size(), 2u)) << "the data dirs it names, without the defaults";
    }
}};

UTest LubanWlr__OneApplicationAloneIsRunByASessionThatSaysHow{"LubanWlr.OneApplicationAloneIsRunByASessionThatSaysHow", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-APP-WINDOW"}, [] {
    // `luban run --display window` (T0): the command, one word, given to the
    // first session that runs one application alone; no shell of the window's.
    const auto root = temp_dir_("luban-wlr-app");
    fs::create_directories(root / "wayland-sessions");
    std::ofstream(root / "wayland-sessions" / "a-xdesk.desktop")
        << "[Desktop Entry]\nExec=xdesk\nX-Opensal-Native=true\nX-Luban-App-Exec=xdesk --app\n";
    std::ofstream(root / "wayland-sessions" / "b-plain.desktop") << "[Desktop Entry]\nExec=labwc\n";
    std::ofstream(root / "wayland-sessions" / "compositor.desktop")
        << "[Desktop Entry]\nExec=luban-compositor\nX-Luban-Shell=none\nX-Luban-App-Exec=luban-compositor -S\n"
           "X-Opensal-Interfaces=surface pointer keyboard mode\n";
    const std::vector<fs::path> dirs{root / "wayland-sessions"};
    auto app = wlr::resolve_session("app:/usr/bin/gimp --new 'a b'", dirs);
    expect(fatal(static_cast<bool>(app)));
    expect(eq(app->exec, R"(luban-compositor -S '/usr/bin/gimp --new '\''a b'\''')"));
    expect(eq(app->name, "gimp")) << "the window is titled by the program";
    expect(!static_cast<bool>(opensal::has(app->interfaces, opensal::Interface::Shell)));
    expect(eq(wlr::resolve_session("compositor", dirs)->exec, "luban-compositor")) << "a session by its id, as before";
    expect(!static_cast<bool>(wlr::resolve_session("app:", dirs)));
    std::filesystem::remove(root / "wayland-sessions" / "compositor.desktop");
    expect(!static_cast<bool>(wlr::resolve_session("app:gimp", dirs))) << "nothing here runs one application";
    std::error_code ec;
    fs::remove_all(root, ec);
}};

UTest LubanWlr__AKeysymIsTheEvdevKeyThatTypesIt{"LubanWlr.AKeysymIsTheEvdevKeyThatTypesIt", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, [] {
    expect(eq(opensal::keys::evdev_key('a')->code, 30u));
    expect(!static_cast<bool>(opensal::keys::evdev_key('a')->shift));
    expect(eq(opensal::keys::evdev_key('A')->code, 30u));
    expect(static_cast<bool>(opensal::keys::evdev_key('A')->shift));
    expect(eq(opensal::keys::evdev_key('1')->code, 2u));
    expect(eq(opensal::keys::evdev_key('0')->code, 11u));
    expect(eq(opensal::keys::evdev_key('!')->code, 2u));
    expect(static_cast<bool>(opensal::keys::evdev_key('!')->shift));
    expect(eq(opensal::keys::evdev_key(0xff0d)->code, 28u));   // Return
    expect(eq(opensal::keys::evdev_key(0xffbe)->code, 59u));   // F1
    expect(eq(opensal::keys::evdev_key(0xffc9)->code, 88u));   // F12
    expect(eq(opensal::keys::evdev_key(0xffe3)->code, 29u));   // Control_L
    expect(!static_cast<bool>(opensal::keys::evdev_key(0x01000123)));       // nothing the keymap has
    expect(eq(opensal::keys::modifier_of(0xffe1), static_cast<std::uint32_t>(opensal::Shift)));
    expect(eq(opensal::keys::xkb_mods(opensal::Shift | opensal::Ctrl | opensal::Alt | opensal::Super), 1u | 4u | 8u | 64u));
    expect(eq(opensal::keys::evdev_button(opensal::Button::Right), 0x111u));
}};

namespace {

// The compositor's side: a socket, the globals, one output of 64x32, a
// frame painted with a known pattern, and every input the bridge sends.
struct Compositor {
    static constexpr std::uint32_t W = 64, H = 32, Stride = W * 4;
    int fd { -1 };
    wl::Decoder decoder;
    std::vector<int> fds;                          // descriptors that came with the bytes
    std::map<std::uint32_t, std::string> objects;  // id -> interface
    std::uint32_t registry { 0 };
    std::vector<std::uint32_t> keys;               // evdev code << 1 | pressed
    std::vector<std::uint32_t> mods;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> motions;
    std::string keymap;
    int pool_fd { -1 };
    std::uint32_t buffer { 0 };
    std::map<std::uint32_t, int> pools;              // pool -> its memory
    std::map<std::uint32_t, std::uint32_t> buffers;  // buffer -> its pool
    std::vector<int> overlays;                       // each capture_output's overlay_cursor
    // Its pointer captured apart (ext-image-copy-capture's cursor session)
    // when `cursor`: a 4x4 image, its hotspot (2, 3).
    bool cursor { false };
    std::uint32_t cursor_buffer { 0 };
    std::uint32_t cursor_session { 0 };
    int frames { 0 };
    // Its windows, listed (wlr foreign-toplevel) when `toplevels`: one, minimized.
    bool toplevels { false };
    static constexpr std::uint32_t kWindow = 0xff000001;
    std::vector<std::uint32_t> activated, unminimized;
    // The clipboard (wlr-data-control) when `clipboard`: the bridge's device,
    // the sources it made and what each offers, the one it selected.
    bool clipboard { false };
    std::uint32_t dc_device { 0 }, selected { 0 };
    std::map<std::uint32_t, std::vector<std::string>> source_mimes;
    std::string desktop_text { "from the desktop" };

    // An event with a descriptor beside it.
    void send_fd(std::uint32_t object, std::uint16_t opcode, const wl::Args& a, int descriptor) {
        const auto m = wl::message(object, opcode, a);
        (void)px::send_with_descriptors(fd, m, std::span(&descriptor, 1), px::msg_nosignal);
    }

    // The bridge may be gone (the end of a test): no SIGPIPE, nothing asserted.
    void send(std::uint32_t object, std::uint16_t opcode, const wl::Args& a) {
        const auto m = wl::message(object, opcode, a);
        (void)px::send(fd, m.data(), m.size(), px::msg_nosignal);
    }

    // Reads what is there (bytes and descriptors), handles every whole message.
    bool pump(int timeout_ms) {
        std::array<xlings::platform::PollFd, 1> p{{{.fd = fd}}};
        xlings::platform::poll_fds(p, timeout_ms);
        if (!p[0].readable && !p[0].closed) return true;
        char buf[65536];
        const auto n = px::receive_with_descriptors(fd, buf, sizeof buf, fds);
        if (n <= 0) return false;
        decoder.feed(std::string_view(buf, static_cast<std::size_t>(n)));
        for (;;) {
            auto e = decoder.next();
            if (!e || !*e) break;
            handle(**e);
        }
        return true;
    }

    int take_fd() {
        if (fds.empty()) return -1;
        const int f = fds.front();
        fds.erase(fds.begin());
        return f;
    }

    void handle(const wl::Event& e) {
        wl::Reader r(e.body);
        const auto iface = e.object == 1 ? std::string("wl_display") : objects[e.object];
        if (iface == "wl_display" && e.opcode == 1) {            // get_registry
            registry = r.u();
            objects[registry] = "wl_registry";
            const std::array<std::tuple<std::uint32_t, const char*, std::uint32_t>, 6> globals{{
                {1, "wl_shm", 1}, {2, "wl_seat", 7}, {3, "wl_output", 4}, {4, "zwlr_screencopy_manager_v1", 3},
                {5, "zwp_virtual_keyboard_manager_v1", 1}, {6, "zwlr_virtual_pointer_manager_v1", 2}}};
            for (const auto& [name, i, v] : globals) send(registry, 0, wl::Args{}.u(name).str(i).u(v));
            if (toplevels) send(registry, 0, wl::Args{}.u(7).str("zwlr_foreign_toplevel_manager_v1").u(3));
            if (clipboard) send(registry, 0, wl::Args{}.u(10).str("zwlr_data_control_manager_v1").u(2));
            if (cursor) {
                send(registry, 0, wl::Args{}.u(8).str("ext_output_image_capture_source_manager_v1").u(1));
                send(registry, 0, wl::Args{}.u(9).str("ext_image_copy_capture_manager_v1").u(1));
            }
        } else if (iface == "wl_display" && e.opcode == 0) {     // sync
            const auto cb = r.u();
            send(cb, 0, wl::Args{}.u(1));
            send(1, 1, wl::Args{}.u(cb));                         // delete_id
        } else if (iface == "wl_registry" && e.opcode == 0) {    // bind
            r.u();
            const auto name = r.str();
            r.u();
            const auto id = r.u();
            objects[id] = name;
            if (name == "wl_output") send(id, 1, wl::Args{}.u(1).i(W).i(H).i(60000));
            if (name == "zwlr_foreign_toplevel_manager_v1") {
                objects[kWindow] = "zwlr_foreign_toplevel_handle_v1";
                send(id, 0, wl::Args{}.u(kWindow));                              // toplevel
                send(kWindow, 0, wl::Args{}.str("~ shell"));                      // title
                send(kWindow, 1, wl::Args{}.str("foot"));                         // app_id
                const std::array<std::uint32_t, 1> minimized{1};
                send(kWindow, 4, wl::Args{}.words(minimized));                    // state
                send(kWindow, 5, wl::Args{});                                     // done
            }
        } else if (iface == "zwlr_data_control_manager_v1" && e.opcode == 1) {  // get_data_device
            dc_device = r.u();
            objects[dc_device] = "zwlr_data_control_device_v1";
        } else if (iface == "zwlr_data_control_manager_v1" && e.opcode == 0) {  // create_data_source
            const auto id = r.u();
            objects[id] = "zwlr_data_control_source_v1";
            source_mimes[id];
        } else if (iface == "zwlr_data_control_source_v1" && e.opcode == 0) {   // offer
            source_mimes[e.object].push_back(r.str());
        } else if (iface == "zwlr_data_control_device_v1" && e.opcode == 0) {   // set_selection
            selected = r.u();
        } else if (iface == "zwlr_data_control_offer_v1" && e.opcode == 0) {    // receive: the desktop's text
            (void)r.str();
            if (const int out = take_fd(); out >= 0) {
                (void)xlings::platform::write_all(out, desktop_text);
                std::vector<int> done{out};
                xlings::platform::close_fds(done);
            }
        } else if (iface == "zwlr_screencopy_manager_v1" && e.opcode == 0) {   // capture_output
            const auto frame = r.u();
            overlays.push_back(r.i());
            objects[frame] = "zwlr_screencopy_frame_v1";
            send(frame, 0, wl::Args{}.u(1).u(W).u(H).u(Stride));   // xrgb8888
            send(frame, 6, wl::Args{});                            // buffer_done
        } else if (iface == "wl_shm" && e.opcode == 0) {          // create_pool
            const auto pool = r.u();
            objects[pool] = "wl_shm_pool";
            pools[pool] = take_fd();
        } else if (iface == "wl_shm_pool" && e.opcode == 0) {     // create_buffer
            const auto b = r.u();
            objects[b] = "wl_buffer";
            buffers[b] = e.object;
        } else if (iface == "wl_seat" && e.opcode == 0) {         // get_pointer
            objects[r.u()] = "wl_pointer";
        } else if (iface == "ext_output_image_capture_source_manager_v1" && e.opcode == 0) {
            objects[r.u()] = "ext_image_capture_source_v1";
        } else if (iface == "ext_image_copy_capture_manager_v1" && e.opcode == 1) {    // create_pointer_cursor_session
            const auto session = r.u();
            const auto source = r.u(), pointer = r.u();
            expect(eq(objects[source], "ext_image_capture_source_v1"));
            expect(eq(objects[pointer], "wl_pointer"));
            objects[session] = "ext_image_copy_capture_cursor_session_v1";
            cursor_session = session;
            send(session, 0, wl::Args{});                          // enter
            send(session, 3, wl::Args{}.i(2).i(3));                // hotspot
        } else if (iface == "ext_image_copy_capture_cursor_session_v1" && e.opcode == 1) {   // get_capture_session
            const auto session = r.u();
            objects[session] = "ext_image_copy_capture_session_v1";
            send(session, 0, wl::Args{}.u(4).u(4));                // buffer_size
            send(session, 1, wl::Args{}.u(0));                     // shm_format: argb8888
            send(session, 4, wl::Args{});                          // done
        } else if (iface == "ext_image_copy_capture_session_v1" && e.opcode == 0) {    // create_frame
            objects[r.u()] = "ext_image_copy_capture_frame_v1";
        } else if (iface == "ext_image_copy_capture_frame_v1" && e.opcode == 1) {      // attach_buffer
            cursor_buffer = r.u();
        } else if (iface == "ext_image_copy_capture_frame_v1" && e.opcode == 3 && cursor_buffer) {   // capture
            // Once: a second capture waits for the image to change, which it does not.
            auto* p = static_cast<std::uint8_t*>(px::map_shared(pools[buffers[cursor_buffer]], 64, true));
            expect(fatal(ne(p, nullptr)));
            for (int i = 0; i < 64; ++i) p[i] = static_cast<std::uint8_t>(i);
            px::unmap(p, 64);
            cursor_buffer = 0;
            send(e.object, 3, wl::Args{});                         // ready
        } else if (iface == "zwlr_screencopy_frame_v1" && (e.opcode == 0 || e.opcode == 2)) {   // copy
            pool_fd = pools[buffers[r.u()]];
            // The pattern: each pixel's blue is its column, green its row; the
            // fourth byte left 0, as XRGB allows.
            auto* p = static_cast<std::uint8_t*>(px::map_shared(pool_fd, Stride * H, true));
            expect(fatal(ne(p, nullptr)));
            for (std::uint32_t y = 0; y < H; ++y)
                for (std::uint32_t x = 0; x < W; ++x) {
                    p[y * Stride + x * 4 + 0] = static_cast<std::uint8_t>(x);
                    p[y * Stride + x * 4 + 1] = static_cast<std::uint8_t>(y + frames);
                    p[y * Stride + x * 4 + 2] = 7;
                    p[y * Stride + x * 4 + 3] = 0;
                }
            px::unmap(p, Stride * H);
            ++frames;
            if (e.opcode == 2) send(e.object, 4, wl::Args{}.u(0).u(4).u(W).u(2));   // damage: rows 4-5
            send(e.object, 1, wl::Args{}.u(0));
            send(e.object, 2, wl::Args{}.u(0).u(0).u(0));                           // ready
        } else if (iface == "zwp_virtual_keyboard_manager_v1" && e.opcode == 0) {
            r.u();
            objects[r.u()] = "zwp_virtual_keyboard_v1";
        } else if (iface == "zwp_virtual_keyboard_v1" && e.opcode == 0) {          // keymap
            r.u();
            const int f = take_fd();
            const auto size = r.u();
            if (f >= 0) {
                keymap.resize(size);
                px::pread(f, keymap.data(), size, 0);
                px::close(f);
            }
        } else if (iface == "zwp_virtual_keyboard_v1" && e.opcode == 1) {          // key
            r.u();
            const auto code = r.u();
            keys.push_back(code << 1 | r.u());
        } else if (iface == "zwp_virtual_keyboard_v1" && e.opcode == 2) {
            mods.push_back(r.u());
        } else if (iface == "zwlr_virtual_pointer_manager_v1" && e.opcode == 2) {
            r.u();
            r.u();
            objects[r.u()] = "zwlr_virtual_pointer_v1";
        } else if (iface == "zwlr_foreign_toplevel_handle_v1" && e.opcode == 4) {  // activate
            activated.push_back(e.object);
        } else if (iface == "zwlr_foreign_toplevel_handle_v1" && e.opcode == 3) {  // unset_minimized
            unminimized.push_back(e.object);
        } else if (iface == "zwlr_virtual_pointer_v1" && e.opcode == 1) {          // motion_absolute
            r.u();
            const auto x = r.u(), y = r.u();
            motions.emplace_back(x, y);
        }
    }
};

// The provider's side of the stream: messages as they come.
// The window's stream to the bridge and back: two pipes of mcpplibs.os, the
// bridge's ends given to it (so its end is the stream's end) and the provider's
// kept here.
struct Streams {
    std::shared_ptr<os::channel::stream> bridge_in, bridge_out, provider_in, provider_out;
    static std::optional<Streams> make() {
        auto to = os::channel::stream::pipe(), from = os::channel::stream::pipe();
        if (!to || !from) return std::nullopt;
        auto own = [](os::channel::stream& s) { return std::make_shared<os::channel::stream>(std::move(s)); };
        return Streams{own(to->first), own(from->second), own(from->first), own(to->second)};
    }
};

// The window: what the bridge writes, read by a thread of its own and decoded
// as the test pumps its compositor.
struct Provider {
    struct Box {
        std::mutex m;
        std::string bytes;
        bool ended { false };
    };
    std::shared_ptr<os::channel::stream> out;
    std::shared_ptr<Box> box { std::make_shared<Box>() };
    wire::Decoder d;
    std::vector<wire::Message> got;
    Provider(std::shared_ptr<os::channel::stream> in, std::shared_ptr<os::channel::stream> to) : out(std::move(to)) {
        std::thread([in = std::move(in), b = box] {
            for (;;) {
                auto r = in->read();
                std::lock_guard g(b->m);
                if (!r || r->empty()) { b->ended = true; return; }
                b->bytes += *r;
            }
        }).detach();
    }
    bool write(std::string_view bytes) { return out && out->write(bytes).has_value(); }
    // The provider closes the stream: the bridge's input ends.
    void close() { out.reset(); }
    bool until(const std::function<bool()>& done, Compositor& c, int ms = 5000) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!done()) {
            if (std::chrono::steady_clock::now() > end) return false;
            c.pump(10);
            std::string bytes;
            bool ended = false;
            {
                std::lock_guard g(box->m);
                bytes = std::exchange(box->bytes, {});
                ended = box->ended;
            }
            d.feed(bytes);
            for (;;) {
                auto m = d.next();
                if (!m || !*m) break;
                got.push_back(**m);
            }
            if (ended && bytes.empty()) return done();
        }
        return true;
    }
    std::size_t count(char kind) const { return std::ranges::count(got, kind, &wire::Message::kind); }
};

}  // namespace

UTest LubanWlr__TheBridgeShowsTheCompositorsOutputAndGivesItTheInput{"LubanWlr.TheBridgeShowsTheCompositorsOutputAndGivesItTheInput", except{mcpplibs::mtest::platform::windows}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, [] {
    if constexpr (os::is_posix) {
        if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "wl_shm needs memfd (Linux)").str());
        const auto dir = temp_dir_("luban-wlr");
        const auto socket = dir / "wayland-0";
        const int listener = xlings::platform::unix_listen_stream(socket);
        expect(fatal(ge(listener, 0)));
        auto w = Streams::make();
        expect(fatal(static_cast<bool>(w)));
        std::vector<std::string> log;
        std::atomic<int> code { -1 };
        std::thread bridge([&] {
            code = wlr::bridge({.in = std::move(w->bridge_in), .out = std::move(w->bridge_out), .socket = socket, .max_fps = 100,
                                .log = [&](std::string_view s) { log.emplace_back(s); }});
        });
        Compositor c;
        c.fd = xlings::platform::unix_accept(listener);
        expect(fatal(ge(c.fd, 0)));
        Provider p{std::move(w->provider_in), std::move(w->provider_out)};

        // It asks for what it can use, says its size, then sends the whole output once.
        const bool shown = p.until([&] { return p.count('f') >= 1; }, c);
        if (!shown) {
            for (const auto& l : log) std::println(std::cerr, "bridge: {}", l);
            for (const auto& m : p.got) std::println(std::cerr, "got {}", m.kind);
            for (const auto& [id, i] : c.objects) std::println(std::cerr, "object {} {}", id, i);
            p.close();
            bridge.join();
            fail((std::ostringstream{} << "no frame").str());
        }
        expect(fatal(eq(p.got[0].kind, 'h')));
        using I = opensal::Interface;
        expect(eq(p.got[0].payload, std::to_string(I::Surface | I::Mode | I::Keyboard | I::Pointer)));
        const auto size = std::ranges::find(p.got, 's', &wire::Message::kind);
        expect(fatal(ne(size, p.got.end())));
        expect(eq(size->payload, "64 32"));
        const auto first = std::ranges::find(p.got, 'f', &wire::Message::kind);
        auto frame = wire::decode_frame(first->payload);
        expect(fatal(static_cast<bool>(frame)));
        expect(eq(frame->first.rect.width, 64u));
        expect(eq(frame->first.rect.height, 32u));
        // Pixel (5, 3): blue 5, green 3, red 7, and opaque.
        const auto at = (3 * 64 + 5) * 4;
        expect(eq(static_cast<unsigned char>(frame->second[at + 0]), 5));
        expect(eq(static_cast<unsigned char>(frame->second[at + 1]), 3));
        expect(eq(static_cast<unsigned char>(frame->second[at + 2]), 7));
        expect(eq(static_cast<unsigned char>(frame->second[at + 3]), 0xff));
        // After it, only what the compositor says changed.
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('f') >= 2; }, c))));
        auto second = wire::decode_frame(std::ranges::find_last(p.got, 'f', &wire::Message::kind).begin()->payload);
        expect(fatal(static_cast<bool>(second)));
        expect(eq(second->first.rect.y, 4));
        expect(eq(second->first.rect.height, 2u));
        // The keyboard is an evdev keymap; keys are evdev codes with the modifiers beside them.
        expect(fatal(static_cast<bool>(p.until([&] { return !c.keymap.empty(); }, c))));
        expect(ne(c.keymap.find("evdev"), std::string::npos));
        auto event = [&](const opensal::Event& e) { expect(fatal(static_cast<bool>(p.write(wire::encode('E', wire::encode_event(e)))))); };
        event(opensal::Key{true, 0xffe1, opensal::Shift});     // Shift down
        event(opensal::Key{true, 'a', opensal::Shift});
        event(opensal::Key{true, 'a', opensal::Shift, true});  // a repeat: the compositor's own
        event(opensal::Key{false, 'a', opensal::Shift});
        event(opensal::Key{false, 0xffe1, 0});
        event(opensal::PointerMotion{10.4, 20.6});
        expect(fatal(static_cast<bool>(p.until([&] { return c.keys.size() >= 4 && !c.motions.empty(); }, c))));
        expect(eq(c.keys, (std::vector<std::uint32_t>{42u << 1 | 1, 30u << 1 | 1, 30u << 1, 42u << 1})));
        expect(fatal(ge(c.mods.size(), 2u)));
        expect(eq(c.mods.front(), 1u));                         // Shift
        expect(eq(c.mods.back(), 0u));
        expect(eq(c.motions.back(), (std::pair<std::uint32_t, std::uint32_t>{10, 20})));
        // The provider closing the stream ends it.
        p.close();
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (code == -1 && std::chrono::steady_clock::now() < end) c.pump(10);
        bridge.join();
        expect(eq(code, 0));
        std::vector<int> rest{c.fd, listener};
        xlings::platform::close_fds(rest);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}};

// A bridged compositor's frames by reference too (opensal 0.7 Region, design
// 2026-10-24 §5.4): where both sides map a region (the session's), the rows
// are written there and only where they are crosses the stream.
UTest LubanWlr__ABridgedCompositorsFramesGoThroughTheRegion{"LubanWlr.ABridgedCompositorsFramesGoThroughTheRegion", except{mcpplibs::mtest::platform::windows}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-SHARED-FRAMES"}, [] {
    if constexpr (os::is_posix) {
        if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "wl_shm needs memfd (Linux)").str());
        const auto dir = temp_dir_("luban-wlr-region");
        const auto socket = dir / "wayland-0";
        const auto frames = dir / "frames";
        constexpr std::size_t kSize = 2u << 20;
        {
            std::ofstream f(frames, std::ios::binary);
            f.seekp(kSize - 1);
            f.put('\0');
        }
        const int listener = xlings::platform::unix_listen_stream(socket);
        expect(fatal(ge(listener, 0)));
        auto w = Streams::make();
        expect(fatal(static_cast<bool>(w)));
        std::atomic<int> code { -1 };
        std::thread bridge([&] {
            code = wlr::bridge({.in = std::move(w->bridge_in), .out = std::move(w->bridge_out), .socket = socket, .max_fps = 100,
                                .region = wlr::Region{frames, kSize}});
        });
        Compositor c;
        c.fd = xlings::platform::unix_accept(listener);
        expect(fatal(ge(c.fd, 0)));
        Provider p{std::move(w->provider_in), std::move(w->provider_out)};
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('h') >= 1; }, c))));
        using I = opensal::Interface;
        expect(static_cast<bool>(opensal::has(static_cast<opensal::Interfaces>(std::stoul(p.got[0].payload)), I::Region))) << "it says it writes a region";
        // The window takes the region: the rows go there.
        expect(fatal(static_cast<bool>(p.write(wire::encode('H', std::format("{} 64 32 1 1", I::Surface | I::Mode | I::Region))))));
        // A frame the bridge took before the window's hello reached it goes on the stream (the window
        // and the compositor are read apart, so which comes first is theirs); from the first row in
        // the region, none does.
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('r') >= 2; }, c))));
        const auto first_r = std::ranges::find(p.got, 'r', &wire::Message::kind);
        expect(eq(std::ranges::count(first_r, p.got.end(), 'f', &wire::Message::kind), 0)) << "no pixels on the stream once the rows go to the region";
        const auto r = wire::decode_region_frame(std::ranges::find(p.got, 'r', &wire::Message::kind)->payload);
        expect(fatal(static_cast<bool>(r)));
        auto mapped = xlings::platform::map_shared_file(frames, kSize);
        expect(fatal(static_cast<bool>(mapped)));
        // Pixel (5, 3) of the compositor's picture: blue 5, green 3, red 7.
        if (r->rect.x == 0 && r->rect.y == 0 && r->rect.width == 64) {
            const auto* px = reinterpret_cast<const unsigned char*>(mapped->data) + r->offset + 3 * r->stride + 5 * 4;
            expect(eq(px[0], 5));
            expect(eq(px[1], 3));
            expect(eq(px[2], 7));
        }
        xlings::platform::release_shared_memory(*mapped);
        p.close();
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (code == -1 && std::chrono::steady_clock::now() < end) c.pump(10);
        bridge.join();
        std::vector<int> rest{c.fd, listener};
        xlings::platform::close_fds(rest);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}};

UTest LubanWlr__ACompositorsPointerCapturedApartIsTheWindowsToDraw{"LubanWlr.ACompositorsPointerCapturedApartIsTheWindowsToDraw", except{mcpplibs::mtest::platform::windows}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, clause{"LUBAN-OS-POINTER"}, [] {
    if constexpr (os::is_posix) {
        if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "wl_shm needs memfd (Linux)").str());
        // A compositor that captures its pointer apart: the bridge asks the
        // window to draw it, sends its image ('C'), and captures frames without it.
        const auto dir = temp_dir_("luban-wlr-cursor");
        const auto socket = dir / "wayland-0";
        const int listener = xlings::platform::unix_listen_stream(socket);
        expect(fatal(ge(listener, 0)));
        auto w = Streams::make();
        expect(fatal(static_cast<bool>(w)));
        std::atomic<int> code { -1 };
        std::thread bridge([&] {
            code = wlr::bridge({.in = std::move(w->bridge_in), .out = std::move(w->bridge_out), .socket = socket, .max_fps = 100});
        });
        Compositor c;
        c.cursor = true;
        c.fd = xlings::platform::unix_accept(listener);
        expect(fatal(ge(c.fd, 0)));
        Provider p{std::move(w->provider_in), std::move(w->provider_out)};
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('f') >= 1; }, c))));
        using I = opensal::Interface;
        expect(fatal(eq(p.got[0].kind, 'h')));
        const auto wanted = static_cast<opensal::Interfaces>(std::stoul(p.got[0].payload));
        expect(static_cast<bool>(opensal::has(wanted, I::Cursor) && opensal::has(wanted, I::CursorImage)));
        expect(eq(c.overlays.front(), 1)) << "the pointer in the frames until the window says it draws it";
        // The window draws pointers, images too.
        const auto provided = I::Surface | I::Mode | I::Pointer | I::Keyboard | I::Cursor | I::CursorImage;
        expect(fatal(static_cast<bool>(p.write(wire::encode('H', std::format("{} 64 32 1 0", provided))))));
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('C') >= 1 && p.count('f') >= 3; }, c))));
        const auto image = wire::decode_cursor_image(std::ranges::find(p.got, 'C', &wire::Message::kind)->payload);
        expect(fatal(static_cast<bool>(image)));
        expect(eq(image->size, (opensal::Size{4, 4})));
        expect(eq(image->hotspot_x, 2u));
        expect(eq(image->hotspot_y, 3u));
        expect(eq(static_cast<unsigned char>(image->bytes[5]), 5));
        expect(eq(c.overlays.back(), 0)) << "frames without the pointer once the window draws it";
        // The pointer leaves the output and comes back, its image unchanged: the
        // window draws none, then the same image again (design 2026-10-20 G29: a
        // nested KWin's pointer stayed hidden after leaving once).
        const auto images = p.count('C');
        c.send(c.cursor_session, 1, wl::Args{});                       // leave
        expect(fatal(static_cast<bool>(p.until([&] {
            return std::ranges::any_of(p.got, [](const wire::Message& m) { return m.kind == 'c' && m.payload == "none"; });
        }, c))));
        c.send(c.cursor_session, 0, wl::Args{});                       // enter
        expect(static_cast<bool>(p.until([&] { return p.count('C') > images; }, c))) << "the image again after it came back";
        p.close();
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (code == -1 && std::chrono::steady_clock::now() < end) c.pump(10);
        bridge.join();
        expect(eq(code, 0));
        std::vector<int> rest{c.fd, listener};
        xlings::platform::close_fds(rest);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}};

UTest LubanWlr__TheWindowIsTheShellOfASessionWithoutOne{"LubanWlr.TheWindowIsTheShellOfASessionWithoutOne", except{mcpplibs::mtest::platform::windows}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-SHELL"}, [] {
    if constexpr (os::is_posix) {
        if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "wl_shm needs memfd (Linux)").str());
        const auto dir = temp_dir_("luban-wlr-shell");
        const auto socket = dir / "wayland-0";
        const int listener = xlings::platform::unix_listen_stream(socket);
        expect(fatal(ge(listener, 0)));
        // Its applications: one plain, one in a terminal (the default terminal a
        // script that says what it was asked to run).
        fs::create_directories(dir / "share" / "applications");
        fs::create_directories(dir / "bin");
        std::ofstream(dir / "share" / "applications" / "marker.desktop")
            << "[Desktop Entry]\nType=Application\nName=Marker\nExec=touch " << (dir / "marked").string() << " %F\n";
        std::ofstream(dir / "share" / "applications" / "top.desktop")
            << "[Desktop Entry]\nType=Application\nName=Top\nExec=top -d 1\nTerminal=true\n";
        std::ofstream(dir / "bin" / "xdg-terminal-exec") << "#!/bin/sh\necho \"$@\" > " << (dir / "terminal").string() << "\n";
        fs::permissions(dir / "bin" / "xdg-terminal-exec", fs::perms::owner_all);
        const std::map<std::string, std::string> env{{"PATH", (dir / "bin").string() + ":/usr/bin:/bin"}, {"HOME", dir.string()},
                                                     {"XDG_DATA_DIRS", (dir / "share").string()}};
        auto w = Streams::make();
        expect(fatal(static_cast<bool>(w)));
        std::vector<std::string> log;
        std::atomic<int> code { -1 };
        std::thread bridge([&] {
            code = wlr::bridge({.in = std::move(w->bridge_in), .out = std::move(w->bridge_out), .socket = socket, .max_fps = 100,
                                .log = [&](std::string_view s) { log.emplace_back(s); }, .shell = true, .env = env});
        });
        Compositor c;
        c.toplevels = true;
        c.fd = xlings::platform::unix_accept(listener);
        expect(fatal(ge(c.fd, 0)));
        Provider p{std::move(w->provider_in), std::move(w->provider_out)};
        using I = opensal::Interface;
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('h') >= 1; }, c))));
        expect(static_cast<bool>(opensal::has(std::stoul(p.got[0].payload), I::Shell))) << "it asks the window to be its shell";
        expect(fatal(static_cast<bool>(p.write(wire::encode('H', std::format("{} 64 32 1 1", I::Surface | I::Shell))))));
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('a') >= 1 && p.count('w') >= 1; }, c)))) << "its lists, once the window is its shell";
        auto apps = wire::decode_applications(std::ranges::find(p.got, 'a', &wire::Message::kind)->payload);
        expect(fatal(static_cast<bool>(apps)));
        expect(eq(*apps, (std::vector<opensal::Application>{{"marker", "Marker"}, {"top", "Top"}})));
        auto windows = wire::decode_windows(std::ranges::find_last(p.got, 'w', &wire::Message::kind).begin()->payload);
        expect(fatal(static_cast<bool>(windows)));
        expect(fatal(eq(windows->size(), 1u)));
        expect(eq((*windows)[0].title, "~ shell"));
        expect(eq((*windows)[0].app_id, "foot"));
        expect(static_cast<bool>((*windows)[0].minimized));
        // Started by its id, with the session's environment; a terminal's through the default terminal.
        auto event = [&](const opensal::Event& e) { expect(fatal(static_cast<bool>(p.write(wire::encode('E', wire::encode_event(e)))))); };
        event(opensal::Launch{"marker"});
        event(opensal::Launch{"top"});
        event(opensal::Activate{(*windows)[0].id});
        std::error_code ec;
        // The terminal's file is made before the script writes into it: its line is what is waited for.
        const auto said_all = [&] { return fs::exists(dir / "terminal", ec) && fs::file_size(dir / "terminal", ec) >= std::string_view("top -d 1\n").size(); };
        expect(fatal(static_cast<bool>(p.until([&] { return fs::exists(dir / "marked", ec) && said_all() && !c.activated.empty(); }, c))));
        std::ifstream said(dir / "terminal");
        std::string line;
        std::getline(said, line);
        expect(eq(line, "top -d 1"));
        expect(eq(c.unminimized, std::vector<std::uint32_t>{Compositor::kWindow})) << "a minimized window is shown again";
        expect(eq(c.activated, std::vector<std::uint32_t>{Compositor::kWindow}));
        p.close();
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (code == -1 && std::chrono::steady_clock::now() < end) c.pump(10);
        bridge.join();
        expect(eq(code, 0));
        std::vector<int> rest{c.fd, listener};
        xlings::platform::close_fds(rest);
        fs::remove_all(dir, ec);
    }
}};

UTest LubanWlr__ACompositorWithoutScreencopyIsSaidSo{"LubanWlr.ACompositorWithoutScreencopyIsSaidSo", except{mcpplibs::mtest::platform::windows}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, [] {
    if constexpr (os::is_posix) {
        if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "Linux").str());
        const auto dir = temp_dir_("luban-wlr");
        const auto socket = dir / "wayland-0";
        const int listener = xlings::platform::unix_listen_stream(socket);
        expect(fatal(ge(listener, 0)));
        auto w = Streams::make();
        expect(fatal(static_cast<bool>(w)));
        std::vector<std::string> log;
        std::atomic<int> code { -1 };
        std::thread bridge([&] {
            code = wlr::bridge({.in = std::move(w->bridge_in), .out = std::move(w->bridge_out), .socket = socket,
                                .log = [&](std::string_view s) { log.emplace_back(s); }});
        });
        const int fd = xlings::platform::unix_accept(listener);
        // Only a shm and an output: nothing to take the picture with.
        wl::Decoder d;
        for (int i = 0; i < 500 && code == -1; ++i) {
            std::array<xlings::platform::PollFd, 1> pf{{{.fd = fd}}};
            xlings::platform::poll_fds(pf, 10);
            if (!pf[0].readable) continue;
            std::array<char, 4096> buf{};
            auto n = xlings::platform::read_some(fd, buf);
            if (!n || !*n) break;
            d.feed(std::string_view(buf.data(), *n));
            while (auto e = d.next()) {
                if (!*e) break;
                wl::Reader r((*e)->body);
                if ((*e)->object == 1 && (*e)->opcode == 1) {
                    const auto reg = r.u();
                    xlings::platform::write_all(fd, wl::message(reg, 0, wl::Args{}.u(1).str("wl_shm").u(1)));
                    xlings::platform::write_all(fd, wl::message(reg, 0, wl::Args{}.u(2).str("wl_output").u(4)));
                } else if ((*e)->object == 1 && (*e)->opcode == 0) {
                    xlings::platform::write_all(fd, wl::message(r.u(), 0, wl::Args{}.u(1)));
                }
            }
        }
        bridge.join();
        expect(eq(code, 1));
        expect(fatal(!static_cast<bool>(log.empty())));
        expect(ne(log.back().find("screencopy"), std::string::npos));
        std::vector<int> rest{fd, listener};
        xlings::platform::close_fds(rest);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}};

UTest LubanWlr__ANativeSessionIsGivenTheStream{"LubanWlr.ANativeSessionIsGivenTheStream", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, clause{"XDESK-COMPOSITOR"}, [] {
    if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "Linux").str());
    // A session that speaks opensal.wire itself (xdesk) is the stream's other
    // end: what the provider sends reaches it, what it writes reaches the
    // provider, and nothing stands between.
    const auto dir = temp_dir_("luban-wlr-native");
    auto to = os::channel::stream::pipe(), from = os::channel::stream::pipe();
    expect(fatal(static_cast<bool>(to && from)));
    const wlr::Session s{.id = "echo", .name = "echo", .exec = "cat", .native = true};
    std::atomic<int> code { -1 };
    auto session_in = std::make_shared<os::channel::stream>(std::move(to->first));
    auto session_out = std::make_shared<os::channel::stream>(std::move(from->second));
    std::thread session([&] {
        code = wlr::run_session(s, {.in = std::move(session_in), .out = std::move(session_out),
                                    .env = {{"PATH", "/usr/bin:/bin"}}, .runtime_root = dir});
    });
    const std::string hello("h\0\0\0\x02" "15", 7);
    expect(fatal(static_cast<bool>(to->second.write(hello))));
    to->second.close();
    session.join();
    expect(eq(code, 0));
    std::string got;
    for (;;) {
        auto r = from->first.read();
        if (!r || r->empty()) break;
        got += *r;
    }
    expect(eq(got, hello));
    std::error_code ec;
    fs::remove_all(dir, ec);
}};


// The frames' region is a parameter of the session, and a native session's
// compositor -- which writes the rows itself -- is told it at its start, in
// its environment (OPENSAL_REGION, OPENSAL_REGION_SIZE).
UTest LubanWlr__ANativeSessionIsToldTheFramesRegion{"LubanWlr.ANativeSessionIsToldTheFramesRegion", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-SHARED-FRAMES"}, [] {
    if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "Linux").str());
    const auto dir = temp_dir_("luban-wlr-native-region");
    auto to = os::channel::stream::pipe(), from = os::channel::stream::pipe();
    expect(fatal(static_cast<bool>(to && from)));
    const wlr::Session s{.id = "told", .name = "told", .exec = "printf %s \"$OPENSAL_REGION:$OPENSAL_REGION_SIZE\"", .native = true};
    std::atomic<int> code { -1 };
    auto session_in = std::make_shared<os::channel::stream>(std::move(to->first));
    auto session_out = std::make_shared<os::channel::stream>(std::move(from->second));
    std::thread session([&] {
        code = wlr::run_session(s, {.in = std::move(session_in), .out = std::move(session_out),
                                    .env = {{"PATH", "/usr/bin:/bin"}}, .runtime_root = dir,
                                    .region = wlr::Region{"/dev/shm/frames", 2u << 20}});
    });
    to->second.close();
    session.join();
    expect(eq(code, 0));
    std::string got;
    for (;;) {
        auto r = from->first.read();
        if (!r || r->empty()) break;
        got += *r;
    }
    expect(eq(got, std::format("/dev/shm/frames:{}", 2u << 20)));
    std::error_code ec;
    fs::remove_all(dir, ec);
}};

// The clipboard between a bridged desktop and the window (design 2026-10-20
// §20 G27, wlr-data-control): text the desktop selects is the window's
// ('b'), the window's is the desktop's selection -- and a selection that
// came from the window is not sent back to it.
UTest LubanWlr__TheDesktopsClipboardAndTheWindowsAreOne{"LubanWlr.TheDesktopsClipboardAndTheWindowsAreOne", except{mcpplibs::mtest::platform::windows}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WLR"}, [] {
    if constexpr (os::is_posix) {
        if constexpr (!mcpplibs::os::is_linux) skip((std::ostringstream{} << "wl_shm needs memfd (Linux)").str());
        const auto dir = temp_dir_("luban-wlr-clipboard");
        const auto socket = dir / "wayland-0";
        const int listener = xlings::platform::unix_listen_stream(socket);
        expect(fatal(ge(listener, 0)));
        auto w = Streams::make();
        expect(fatal(static_cast<bool>(w)));
        std::atomic<int> code { -1 };
        std::thread bridge([&] {
            code = wlr::bridge({.in = std::move(w->bridge_in), .out = std::move(w->bridge_out), .socket = socket, .max_fps = 100});
        });
        Compositor c;
        c.clipboard = true;
        c.fd = xlings::platform::unix_accept(listener);
        expect(fatal(ge(c.fd, 0)));
        Provider p{std::move(w->provider_in), std::move(w->provider_out)};
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('f') >= 1 && c.dc_device != 0; }, c))));
        using I = opensal::Interface;
        expect(static_cast<bool>(opensal::has(static_cast<opensal::Interfaces>(std::stoul(p.got[0].payload)), I::Clipboard))) << "it asks for the clipboard";
        // The desktop selects text: the window gets it.
        constexpr std::uint32_t kOffer = 0xff000010;
        c.objects[kOffer] = "zwlr_data_control_offer_v1";
        c.send(c.dc_device, 0, wl::Args{}.u(kOffer));                              // data_offer
        c.send(kOffer, 0, wl::Args{}.str("text/plain;charset=utf-8"));              // offer
        c.send(c.dc_device, 1, wl::Args{}.u(kOffer));                              // selection
        expect(fatal(static_cast<bool>(p.until([&] { return p.count('b') >= 1; }, c))));
        expect(eq(std::ranges::find(p.got, 'b', &wire::Message::kind)->payload, "from the desktop"));
        // The window's clipboard: the desktop's selection, offered as text.
        expect(fatal(static_cast<bool>(p.write(wire::encode('E', wire::encode_event(opensal::ClipboardText{"from the window"}))))));
        expect(fatal(static_cast<bool>(p.until([&] { return c.selected != 0; }, c))));
        const auto& mimes = c.source_mimes[c.selected];
        expect(ne(std::ranges::find(mimes, std::string("text/plain;charset=utf-8")), mimes.end()));
        // A program pastes: the source is asked, and writes the window's text.
        auto pipe = xlings::platform::make_pipe();
        expect(fatal(static_cast<bool>(pipe)));
        c.send_fd(c.selected, 0, wl::Args{}.str("text/plain;charset=utf-8"), (*pipe)[1]);
        std::vector<int> mine{(*pipe)[1]};
        xlings::platform::close_fds(mine);
        std::string pasted;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < end) {
            c.pump(10);
            std::array<xlings::platform::PollFd, 1> rp{{{.fd = (*pipe)[0]}}};
            xlings::platform::poll_fds(rp, 10);
            if (!rp[0].readable && !rp[0].closed) continue;
            std::array<char, 256> buf{};
            auto n = xlings::platform::read_some((*pipe)[0], buf);
            if (!n || *n == 0) break;
            pasted.append(buf.data(), *n);
        }
        expect(eq(pasted, "from the window"));
        p.close();
        std::vector<int> close{(*pipe)[0]};
        xlings::platform::close_fds(close);
        const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (code == -1 && std::chrono::steady_clock::now() < stop) c.pump(10);
        bridge.join();
        std::vector<int> rest{c.fd, listener};
        xlings::platform::close_fds(rest);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}};
