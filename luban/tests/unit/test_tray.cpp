// The status icon (design 2026-10-16 L §13.12): the D-Bus wire format it
// speaks, and -- on Linux, with a session bus of the test's own and a
// StatusNotifierWatcher and notification server played by the test -- that
// a host sees its icon, its tooltip and its menu, and that what a person does
// to them reaches the application.


import std;
import xlings.test.support;
import tray;
import tray.dbus;

import xlings.test.support.sys;
import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace px = xlings::test::sys::posix;
namespace os = mcpplibs::os;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace dbus = tray::dbus;

Suite Tray__AMessageIsTheSameAfterTheWire{"Tray.AMessageIsTheSameAfterTheWire", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-OS-TRAY"}, [] {
    using V = dbus::Value;
    dbus::Message m{.type = dbus::Type::Call, .serial = 7, .path = "/MenuBar", .interface = "com.canonical.dbusmenu",
                    .member = "Event", .destination = ":1.2",
                    .body = {V::i32(-3), V::str("clicked"), V::variant(V::str("中文")), V::u32(42),
                             V::array("{sv}", {V::entry(V::str("label"), V::variant(V::str("Open"))),
                                               V::entry(V::str("enabled"), V::variant(V::boolean(true)))}),
                             V::array("(iiay)", {V::structure({V::i32(2), V::i32(1), V::bytes(std::string("\x01\x02\x03\x04\x05\x06\x07\x08", 8))})})}};
    const auto bytes = dbus::encode(m);
    // A part of it is not a message yet.
    auto partial = dbus::decode(std::string_view(bytes).substr(0, bytes.size() - 1));
    expect(fatal(static_cast<bool>(partial)));
    expect(!static_cast<bool>(*partial));
    auto got = dbus::decode(bytes);
    expect(fatal(static_cast<bool>(got && *got))) << (got ? "" : got.error());
    const auto& [back, used] = **got;
    expect(eq(used, bytes.size()));
    expect(eq(back.member, "Event"));
    expect(eq(back.path, "/MenuBar"));
    expect(eq(back.signature(), "isvua{sv}a(iiay)"));
    expect(eq(back.body[0].integer(), -3));
    expect(eq(back.body[2].items()[0].text(), "中文"));
    expect(eq(back.body[3].unsigned_(), 42u));
    expect(eq(back.body[4].items()[1].items()[1].items()[0].truth(), true));
    expect(eq(back.body[5].items()[0].items()[2].items().size(), 8u));
    // The address of a session bus.
    expect(eq(dbus::session_socket("unix:path=/run/user/1000/bus,guid=abc"), "/run/user/1000/bus"));
    expect(eq(dbus::session_socket("tcp:host=x;unix:abstract=/tmp/dbus-XYZ,guid=1"), "@/tmp/dbus-XYZ"));
}};

Suite Tray__APictureIsItsPixelMapScaledByWholeSteps{"Tray.APictureIsItsPixelMapScaledByWholeSteps", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-OS-TRAY"}, [] {
    const std::array<std::string_view, 2> map{"X.", ".X"};
    const auto img = tray::rasterize(map, [](char c) -> std::uint32_t { return c == 'X' ? 0xff112233u : 0; }, 8);
    expect(fatal(eq(img.argb.size(), 64u)));
    expect(eq(img.argb[0], 0xff112233u));
    expect(eq(img.argb[3 * 8 + 3], 0xff112233u));
    expect(eq(img.argb[4], 0u));
    expect(eq(img.argb[7 * 8 + 7], 0xff112233u));
}};

// The bus is a Linux one: the case runs on Linux (`only{}`), and what it does compiles everywhere.
namespace {

inline int connect_(const std::string& path) {
    const int fd = px::socket(px::af_unix, px::sock_stream | px::sock_cloexec, 0);
    if (fd < 0) return -1;
    if (px::connect_local(fd, path) != 0) { px::close(fd); return -1; }
    return fd;
}

inline dbus::Transport transport_(int fd) {
    return {.write = [fd](std::string_view b) { return px::send(fd, b.data(), b.size(), px::msg_nosignal) == static_cast<long>(b.size()); },
            .read = [fd](int ms) -> std::optional<std::string> {
                if (px::poll_readable(fd, ms) == 0) return std::string{};
                char buf[65536];
                const auto n = px::recv(fd, buf, sizeof buf, 0);
                if (n <= 0) return std::nullopt;
                return std::string(buf, static_cast<std::size_t>(n));
            }};
}

std::filesystem::path on_path_(std::string_view name) {
    const char* path = std::getenv("PATH");
    for (std::string_view rest = path ? path : ""; !rest.empty();) {
        const auto colon = rest.find(':');
        const auto dir = rest.substr(0, colon);
        rest = colon == std::string_view::npos ? std::string_view{} : rest.substr(colon + 1);
        std::error_code ec;
        if (const auto p = std::filesystem::path(dir) / name; !dir.empty() && std::filesystem::exists(p, ec)) return p;
    }
    return {};
}

// A session bus of the test's own: dbus-daemon, which says its address on its output and is
// ended with the case (mcpplibs.os ends a started program when its handle goes).
struct Bus {
    os::process::process daemon;
    std::string address;
    Bus() {
        auto started = os::process::process::spawn({.program = "dbus-daemon",
                                                    .args = {"--session", "--nofork", "--print-address=1"},
                                                    .err = os::process::stdio::null});
        if (!started) return;
        daemon = std::move(*started);
        if (auto out = daemon.read_output_for(std::chrono::seconds(5)); out && *out) address = **out;
        while (!address.empty() && (address.back() == '\n')) address.pop_back();
    }
};

}  // namespace

Suite Tray__AHostSeesTheIconAndItsMenuAndWhatIsChosenComesBack{"Tray.AHostSeesTheIconAndItsMenuAndWhatIsChosenComesBack", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-OS-TRAY"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (os::is_linux) {
        Bus bus;
        if (bus.address.empty()) skip((std::ostringstream{} << "no dbus-daemon here").str());
        const auto where = dbus::session_socket(bus.address);
        expect(fatal(static_cast<bool>(where)));
        // The desktop's side: a watcher and a notification server, one connection.
        const int fd = connect_(*where);
        expect(fatal(ge(fd, 0)));
        dbus::Connection host(transport_(fd));
        expect(fatal(static_cast<bool>(host.start(std::to_string(px::getuid())))));
        using V = dbus::Value;
        for (const auto* name : {"org.kde.StatusNotifierWatcher", "org.freedesktop.Notifications"})
            expect(fatal(static_cast<bool>(host.call({.type = dbus::Type::Call, .path = "/org/freedesktop/DBus", .interface = "org.freedesktop.DBus",
                                   .member = "RequestName", .destination = "org.freedesktop.DBus", .body = {V::str(name), V::u32(0)}}))));
        std::atomic<bool> stop{false};
        std::mutex m;
        std::string registered, notified_title;
        std::uint32_t notification_id = 0;
        std::condition_variable cv;
        std::thread desktop([&] {
            while (!stop) {
                auto msg = host.next(50);
                if (!msg || msg->type != dbus::Type::Call) continue;
                std::lock_guard l(m);
                if (msg->member == "RegisterStatusNotifierItem") {
                    registered = msg->body.empty() ? "" : msg->body[0].text();
                    host.reply(*msg, {});
                } else if (msg->member == "Notify") {
                    notified_title = msg->body.size() > 3 ? msg->body[3].text() : "";
                    notification_id = 17;
                    host.reply(*msg, {V::u32(notification_id)});
                }
                cv.notify_all();
            }
        });
        tk::set_env("DBUS_SESSION_BUS_ADDRESS", bus.address);
        auto icon = tray::Icon::create("luban-os", "Luban OS");
        expect(fatal(static_cast<bool>(icon))) << icon.error();
        expect(eq((*icon)->backend(), "status-notifier"));
        // Registered with its first picture and menu, not before: a host reads
        // the menu as the icon registers.
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        { std::lock_guard l(m); expect(static_cast<bool>(registered.empty())) << "registered before it had a menu"; }
        const std::array<std::string_view, 2> pic{"XX", "XX"};
        tray::Status status{.title = "Luban OS", .body = "2 systems running",
                            .icons = {tray::rasterize(pic, [](char) { return 0xff38b764u; }, 22)},
                            .menu = {{.id = "sys:box", .label = "box", .children = {{.id = "sys:box:open", .label = "Open"}}},
                                     {.separator = true}, {.id = "quit", .label = "Quit"}}};
        (*icon)->update(status);
        {
            std::unique_lock l(m);
            expect(fatal(static_cast<bool>(cv.wait_for(l, std::chrono::seconds(5), [&] { return !registered.empty(); }))));
        }
        // What a host asks of it, from another connection (a host is a client).
        const int fd2 = connect_(*where);
        dbus::Connection viewer(transport_(fd2));
        expect(fatal(static_cast<bool>(viewer.start(std::to_string(px::getuid())))));
        std::string item;
        { std::lock_guard l(m); item = registered; }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // the update reaches its thread
        auto tip = viewer.call({.type = dbus::Type::Call, .path = "/StatusNotifierItem", .interface = "org.freedesktop.DBus.Properties",
                                .member = "Get", .destination = item, .body = {V::str("org.kde.StatusNotifierItem"), V::str("ToolTip")}});
        expect(fatal(static_cast<bool>(tip))) << tip.error();
        expect(eq(tip->body[0].items()[0].items()[2].text(), "Luban OS"));
        expect(eq(tip->body[0].items()[0].items()[3].text(), "2 systems running"));
        auto pixmap = viewer.call({.type = dbus::Type::Call, .path = "/StatusNotifierItem", .interface = "org.freedesktop.DBus.Properties",
                                   .member = "Get", .destination = item, .body = {V::str("org.kde.StatusNotifierItem"), V::str("IconPixmap")}});
        expect(fatal(static_cast<bool>(pixmap))) << pixmap.error();
        expect(fatal(eq(pixmap->body[0].items()[0].items().size(), 1u)));
        expect(eq(pixmap->body[0].items()[0].items()[0].items()[0].integer(), 22));
        // GLib's own reading of it -- the one GNOME's AppIndicator extension makes
        // (G20: the extension's menu stayed empty): the menu as it asks for it,
        // a submenu by its parent, the properties of the ids it asks.
        if (const auto gdbus = on_path_("gdbus"); !gdbus.empty()) {
            auto gcall = [&](std::vector<std::string> args) {
                tk::RunOptions o;
                o.argv = {gdbus.string(), "call", "--address", bus.address, "--dest", item};
                o.argv.insert(o.argv.end(), args.begin(), args.end());
                for (const char* k : {"PATH", "HOME", "XLINGS_HOME", "XLINGS_ACTIVE_SUBOS", "LD_LIBRARY_PATH"})
                    if (const char* v = std::getenv(k)) o.env[k] = v;
                o.timeout = std::chrono::seconds(10);
                return tk::run(o);
            };
            auto all = gcall({"--object-path", "/MenuBar", "--method", "com.canonical.dbusmenu.GetLayout", "--", "0", "-1",
                              "['type', 'children-display']"});
            expect(eq(all.exit_code, 0)) << all.transcript();
            expect(ne(all.out.find("'Quit'"), std::string::npos)) << all.out;
            expect(ne(all.out.find("(0, {'children-display': <'submenu'>}"), std::string::npos)) << all.out;
            auto sub = gcall({"--object-path", "/MenuBar", "--method", "com.canonical.dbusmenu.GetLayout", "--", "1", "1", "[]"});
            expect(eq(sub.exit_code, 0)) << sub.transcript();
            expect(ne(sub.out.find("'Open'"), std::string::npos)) << sub.out;
            expect(eq(sub.out.find("'Quit'"), std::string::npos)) << "a submenu is its own items\n" << sub.out;
            auto props = gcall({"--object-path", "/MenuBar", "--method", "com.canonical.dbusmenu.GetGroupProperties", "[0, 4]", "[]"});
            expect(eq(props.exit_code, 0)) << props.transcript();
            expect(ne(props.out.find("(4, {'label': <'Quit'>"), std::string::npos)) << props.out;
            expect(eq(props.out.find("'box'"), std::string::npos)) << "only the ids asked for\n" << props.out;
            auto ping = gcall({"--object-path", "/StatusNotifierItem", "--method", "org.freedesktop.DBus.Peer.Ping"});
            expect(eq(ping.exit_code, 0)) << ping.transcript();
            auto menu = gcall({"--object-path", "/StatusNotifierItem", "--method", "org.freedesktop.DBus.Properties.Get",
                               "org.kde.StatusNotifierItem", "Menu"});
            expect(ne(menu.out.find("objectpath '/MenuBar'"), std::string::npos)) << menu.transcript();
        }
        auto layout = viewer.call({.type = dbus::Type::Call, .path = "/MenuBar", .interface = "com.canonical.dbusmenu", .member = "GetLayout",
                                   .destination = item, .body = {V::i32(0), V::i32(-1), V::array("s", {})}});
        expect(fatal(static_cast<bool>(layout))) << layout.error();
        const auto& root = layout->body[1];
        const auto& top = root.items()[2].items();
        expect(fatal(eq(top.size(), 3u)));
        auto label_of = [](const V& node) {
            for (const auto& p : node.items()[1].items())
                if (p.items()[0].text() == "label") return p.items()[1].items()[0].text();
            return std::string{};
        };
        expect(eq(label_of(top[0].items()[0]), "box"));
        expect(eq(label_of(top[2].items()[0]), "Quit"));
        const auto open_id = top[0].items()[0].items()[2].items()[0].items()[0].items()[0].integer();
        const auto quit_id = top[2].items()[0].items()[0].integer();
        // A click on "Open" and on "Quit", and on the icon itself.
        for (const auto id : {open_id, quit_id})
            expect(fatal(static_cast<bool>(viewer.call({.type = dbus::Type::Call, .path = "/MenuBar", .interface = "com.canonical.dbusmenu", .member = "Event",
                                     .destination = item, .body = {V::i32(static_cast<std::int32_t>(id)), V::str("clicked"),
                                                                   V::variant(V::str("")), V::u32(0)}}))));
        expect(fatal(static_cast<bool>(viewer.call({.type = dbus::Type::Call, .path = "/StatusNotifierItem", .interface = "org.kde.StatusNotifierItem",
                                 .member = "Activate", .destination = item, .body = {V::i32(0), V::i32(0)}}))));
        std::vector<std::string> taken;
        for (int i = 0; i < 50 && taken.size() < 3; ++i) {
            for (auto& t : (*icon)->take()) taken.push_back(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        expect(eq(taken, (std::vector<std::string>{"sys:box:open", "quit", "activate"})));
        // A notification, and its click.
        (*icon)->notify("box is made", "Go in from the tray", "made:box");
        {
            std::unique_lock l(m);
            expect(fatal(static_cast<bool>(cv.wait_for(l, std::chrono::seconds(5), [&] { return !notified_title.empty(); }))));
        }
        expect(eq(notified_title, "box is made"));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        viewer.signal("/org/freedesktop/Notifications", "org.freedesktop.Notifications", "ActionInvoked", {V::u32(17), V::str("default")});
        taken.clear();
        for (int i = 0; i < 50 && taken.empty(); ++i) {
            taken = (*icon)->take();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        expect(eq(taken, (std::vector<std::string>{"notification:made:box"})));
        icon->reset();
        stop = true;
        desktop.join();
        px::close(fd);
        px::close(fd2);
    }
}};
