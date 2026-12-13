module luban.vm;

import std;
import nlohmann.json;
import luban.platform;
import xlings.subos.door;
import xlings.subos.root_etc;
import xlings.subos.rootfs;
import xlings.subos.root_check;
import luban.vm.protocol;
import luban.xbus.router;
import luban.telemetry;
import opensal.wlr;
import luban.subos.home_view;

namespace luban::vm {

namespace {

using Json = nlohmann::json;
namespace platform = luban::platform;
namespace proto = luban::vm::protocol;

void console_(std::string_view line) {
    std::println(std::cerr, "luban init: {}", line);
}

std::map<std::string, std::string> cmdline_() {
    std::map<std::string, std::string> out;
    std::ifstream in("/proc/cmdline");
    std::string word;
    while (in >> word) {
        const auto eq = word.find('=');
        if (word.starts_with("luban.")) out[word.substr(0, eq)] = eq == std::string::npos ? "" : word.substr(eq + 1);
    }
    return out;
}

[[noreturn]] void give_up_(std::string_view why) {
    console_(why);
    console_("powering off in 10 seconds");
    std::this_thread::sleep_for(std::chrono::seconds(10));
    luban::platform::power_off();
}

// The virtio-serial port the host named luban.agent, as a device node.
std::optional<fs::path> port_() {
    std::error_code ec;
    for (fs::directory_iterator it("/sys/class/virtio-ports", ec), end; !ec && it != end; it.increment(ec)) {
        std::ifstream name(it->path() / "name");
        std::string n;
        std::getline(name, n);
        if (n == proto::kPort) return fs::path("/dev") / it->path().filename();
    }
    return std::nullopt;
}

// Why this system's sudo cannot be used, said at the start of every login
// (WuXian design §13.1): /run/luban/sudo.problem, written when a step fails.
constexpr std::string_view kSudoProblem = "/run/luban/sudo.problem";

// A session: a shell on a pty (`read` and `write` the master), or a desktop
// bridged on two pipes.
struct Session {
    int read { -1 };
    int write { -1 };
    int pid { -1 };
    bool desktop { false };
    int err { -1 };             // a command on pipes: its standard error, sent as E frames
};

void close_session_(Session& s) {
    std::vector<int> fds{s.read};
    if (s.write != s.read && s.write >= 0) fds.push_back(s.write);
    if (s.err >= 0) fds.push_back(s.err);
    luban::platform::close_fds(fds);
}


// Who a session logs in as (part 3 §6.1): the --user it was opened with,
// else the root's etc/luban/login, else root; its passwd says the rest.
xlings::subos::root_etc::User login_(const Json& open) {
    auto name = open.value("user", std::string{});
    if (name.empty()) name = xlings::subos::root_etc::login_user("/etc");
    if (auto u = xlings::subos::root_etc::find_user("/etc", name)) return *u;
    return {"root", 0, 0, "/root", xlings::subos::root_etc::login_shell("/")};
}

// In a session's child, before its program: that user, at its home.
void as_login_(const xlings::subos::root_etc::User& u) {
    if (u.uid != 0 && !luban::platform::become_user(u.uid, u.gid)) luban::platform::exit_now(126);
    std::error_code ec;
    fs::current_path(u.home, ec);
}

std::map<std::string, std::string> session_env_(const Json& open, const std::string& shell,
                                                const xlings::subos::root_etc::User& u) {
    std::map<std::string, std::string> env{
        {"HOME", u.home}, {"USER", u.name}, {"LOGNAME", u.name}, {"SHELL", shell},
        {"PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"},
        {"TERM", open.value("term", std::string("xterm-256color"))}, {"LANG", "C.UTF-8"}};
    // The system's bus, for its programs (xdesk): the agent's router (GuestBus).
    std::error_code ec;
    if (fs::exists(proto::kBusSocket, ec)) env["OPENBUS_ROUTER"] = "unix:" + std::string(proto::kBusSocket);
    if (auto e = open.find("env"); e != open.end() && e->is_object())
        for (auto it = e->begin(); it != e->end(); ++it)
            if (it.value().is_string()) env[it.key()] = it.value().get<std::string>();
    // A regular user's own packages before the system's, as their login
    // shell's profile has it (profile.d/xlings-user.sh): a command run for
    // them reads no profile (part 2 J33 -- what they install is theirs only).
    if (u.uid != 0) {
        const auto own = u.home + "/.xlings/subos/current/bin";
        if ((":" + env["PATH"] + ":").find(":" + own + ":") == std::string::npos) env["PATH"] = own + ":" + env["PATH"];
    }
    return env;
}

// A command on pipes, not a terminal (`"pipes": true` with its argv): what a
// program reads -- an NDJSON stream must not be echoed or have its line ends
// changed. Its output comes back as D frames, its standard error as E.
// The machine's frames region (design 2026-10-24 §5.4): the ivshmem device
// (Red Hat, 0x1af4:0x1110) its host gave it, BAR 2 as sysfs shows it -- a
// file the desktop maps; its size. Nothing when there is none.
std::optional<std::pair<fs::path, std::uintmax_t>> frames_region_() {
    std::error_code ec;
    for (fs::directory_iterator it("/sys/bus/pci/devices", ec), end; !ec && it != end; it.increment(ec)) {
        auto first = [](const fs::path& f) { std::ifstream in(f); std::string v; in >> v; return v; };
        if (first(it->path() / "vendor") != "0x1af4" || first(it->path() / "device") != "0x1110") continue;
        const auto bar = it->path() / "resource2";
        std::error_code e;
        const auto size = fs::file_size(bar, e);
        if (!e && size > 0) return std::pair{bar, size};
    }
    return std::nullopt;
}

std::optional<Session> piped_(const Json& open, const std::vector<int>& inherited) {
    auto in = luban::platform::make_pipe(), out = luban::platform::make_pipe(), err = luban::platform::make_pipe();
    if (!in || !out || !err) return std::nullopt;
    const auto who = login_(open);
    const auto shell = xlings::subos::root_etc::login_shell("/", who.name);
    // A desktop it may start (luban __desktop) writes its frames in the region: its user's.
    if (const auto region = frames_region_(); region && who.uid != 0) (void)luban::platform::give_to(region->first, who.uid, who.gid);
    std::vector<std::string> argv;
    for (const auto& w : open.value("argv", Json::array()))
        if (w.is_string()) argv.push_back(w.get<std::string>());
    if (argv.empty()) return std::nullopt;
    // `luban` is this program (the window's sound relay, design 2026-10-20 §20.1;
    // a desktop's display, 2026-10-24 §4.2) -- by a name that is luban's (run
    // as /init it would be the machine's init again), and a copy any user may
    // run: the initramfs it came from is gone after switch_root, and a root
    // process's /proc/<pid>/exe is not another user's to open.
    if (argv.front() == "luban")
        if (const auto self = luban::platform::get_executable_path(); !self.empty()) {
            argv.front() = self.string();
            if (!self.filename().string().starts_with("luban")) {
                const std::filesystem::path named = "/run/luban/bin/luban";
                std::error_code ec;
                std::filesystem::create_directories(named.parent_path(), ec);
                if (!std::filesystem::exists(named, ec)) {
                    const auto partial = named.string() + ".part";
                    if (std::filesystem::copy_file("/proc/self/exe", partial, std::filesystem::copy_options::overwrite_existing, ec)) {
                        std::filesystem::permissions(partial, std::filesystem::perms(0755), ec);
                        std::filesystem::rename(partial, named, ec);
                    }
                }
                if (std::filesystem::exists(named, ec)) argv.front() = named.string();
            }
        }
    const int pid = luban::platform::fork_process();
    if (pid == 0) {
        luban::platform::new_session();
        const std::array<int, 3> stdio{(*in)[0], (*out)[1], (*err)[1]};
        luban::platform::redirect_stdio(stdio);
        // Its standard streams are its own now: the agent's (0 and 1 on a
        // relay) are not closed under it.
        auto rest = inherited;
        rest.insert(rest.end(), {(*in)[1], (*out)[0], (*err)[0]});
        std::erase_if(rest, [](int fd) { return fd <= 2; });
        luban::platform::close_fds(rest);
        as_login_(who);
        luban::platform::exec_program(argv, session_env_(open, shell, who));
        luban::platform::exit_now(127);
    }
    std::vector<int> theirs{(*in)[0], (*out)[1], (*err)[1]};
    luban::platform::close_fds(theirs);
    if (pid < 0) {
        std::vector<int> mine{(*in)[1], (*out)[0], (*err)[0]};
        luban::platform::close_fds(mine);
        return std::nullopt;
    }
    return Session{.read = (*out)[0], .write = (*in)[1], .pid = pid, .err = (*err)[0]};
}

// A desktop for the Luban OS window: the session `display.session` names
// (or the first one declared), headless, bridged on two pipes (opensal-wlr).
std::expected<Session, std::string> desktop_(const Json& display, std::map<std::string, std::string> env,
                                         std::vector<int> inherited, const xlings::subos::root_etc::User& who) {
    namespace wlr = opensal::wlr;
    const auto dirs = wlr::session_dirs(env);
    const auto id = display.value("session", std::string{});
    std::optional<wlr::Session> session;
    if (!id.empty()) session = wlr::resolve_session(id, dirs);
    else if (auto all = wlr::sessions(dirs); !all.empty()) session = all.front();
    if (!session)
        return std::unexpected(id.empty() ? std::string("this environment declares no desktop session (share/wayland-sessions)")
                               : id.starts_with(wlr::kAppSession)
                                   ? std::string("nothing here runs one application in a window (luban:compositor does: "
                                                 "xlings install luban:compositor in it)")
                                   : std::format("this environment has no desktop session {}", id));
    auto to = luban::platform::make_pipe(), from = luban::platform::make_pipe();
    if (!to || !from) return std::unexpected("no pipe for the desktop");
    wlr::SessionOptions o;
    o.size = {display.value("width", 1280u), display.value("height", 800u)};
    o.env = std::move(env);
    std::error_code ec;
    fs::create_directories("/var/log/luban", ec);
    o.log = "/var/log/luban/desktop.log";
    // The user's own runtime directory and log: made here, as root, theirs
    // before the session drops to them.
    if (who.uid != 0) {
        o.runtime_root = fs::path("/run/user") / std::to_string(who.uid);
        fs::create_directories(o.runtime_root, ec);
        (void)luban::platform::give_to(o.runtime_root, who.uid, who.gid);
        { std::ofstream touch(o.log, std::ios::app); }
        (void)luban::platform::give_to(o.log, who.uid, who.gid);
    }
    // Its frames through the region the window maps too, not the serial port.
    if (const auto region = frames_region_()) {
        if (who.uid != 0) (void)luban::platform::give_to(region->first, who.uid, who.gid);
        o.region = wlr::Region{region->first, region->second};
    }
    const int pid = luban::platform::fork_process();
    if (pid == 0) {
        // Nothing of the agent's stays open in the bridge (a shell's pty, the port).
        inherited.insert(inherited.end(), {(*to)[1], (*from)[0]});
        std::erase_if(inherited, [](int fd) { return fd <= 2; });
        luban::platform::close_fds(inherited);
        // A desktop is its user's (part 3 §6.1): a browser or an Electron
        // application refuses root, or runs without its sandbox.
        as_login_(who);
        // The window's stream is the session's standard input and output.
        const std::array<int, 2> stdio{(*to)[0], (*from)[1]};
        luban::platform::redirect_stdio(stdio);
        luban::platform::exit_now(wlr::run_session(*session, o));
    }
    std::vector<int> mine{(*to)[0], (*from)[1]};
    luban::platform::close_fds(mine);
    if (pid < 0) {
        std::vector<int> rest{(*to)[1], (*from)[0]};
        luban::platform::close_fds(rest);
        return std::unexpected("cannot start the desktop");
    }
    console_(std::format("desktop {} ({})", session->id, session->exec));
    return Session{(*from)[0], (*to)[1], pid, true};
}

[[noreturn]] void serve_(int port, int out, bool init, bool machine);

// The system's openbus router (design 2026-10-22 §6.4): in the agent, on a
// thread of its own, at kBusSocket for the system's programs (a machine's);
// linked to the host's through the supervisor -- what it sends for the host
// is written by the agent's loop as L frames (one writer on the port), what
// comes in L frames is fed to it.
struct GuestBus {
    std::unique_ptr<luban::xbus::Router> router;
    std::atomic<bool> stop { false };
    std::jthread thread;
    std::shared_ptr<luban::xbus::PipeEnd> end;
    std::mutex m;
    std::string pending;                     // the router's bytes for the host
    std::array<int, 2> wake { -1, -1 };
    std::optional<std::chrono::steady_clock::time_point> relink_at;

    bool start(const std::string& root, bool listen) {
        auto w = luban::platform::make_pipe();
        if (!w) return false;
        wake = *w;
        luban::telemetry::identify("luban-agent");
        luban::xbus::RouterOptions o{.root = root, .shared = true, .log = "/run/openbus/router.ndjson"};
        if (listen) o.listen = {luban::xbus::Address{"unix", std::string(proto::kBusSocket)}};
        // Anyone in the system may use its bus; joining it to another is root's.
        o.allow = [](const luban::xbus::PeerInfo& peer, std::string_view op, std::string_view) {
            return (op != "link" && op != "unlink") || peer.identity.starts_with("uid 0,");
        };
        router = std::make_unique<luban::xbus::Router>(std::move(o));
        if (auto l = router->listen(); !l) console_("the system's bus could not listen: " + l.error());
        thread = std::jthread([this] { router->run(stop); });
        link();
        return true;
    }
    void link() {
        relink_at.reset();
        end = router->link(luban::xbus::Pipe{.send = [this](std::string_view b) {
            bool knock = false;
            {
                std::lock_guard l(m);
                knock = pending.empty();
                pending.append(b);
            }
            if (knock) (void)luban::platform::write_all(wake[1], "k");
            return true;
        }});
    }
    // The link ended (the host's side said so, or a new supervisor): again, now or a little later.
    void unlink(std::optional<std::chrono::seconds> again) {
        if (end) end->closed();
        end.reset();
        {
            std::lock_guard l(m);
            pending.clear();
        }
        if (again) relink_at = std::chrono::steady_clock::now() + *again;
        else link();
    }
    std::string take() {
        std::lock_guard l(m);
        return std::exchange(pending, {});
    }
};

// A request root made of xlings inside (`sudo xlings install ...`) that
// writes the shared store: relayed to the host's broker on a channel of its
// own (design 2026-10-21 §3.3). The caller's standard descriptors are here;
// its socket says when it hangs up.
struct BrokerCall {
    int sock { -1 };
    std::vector<int> io;            // stdin, stdout, stderr
    bool tty { false };
    bool input_open { true };
    std::pair<unsigned short, unsigned short> size { 0, 0 };
};

// After a brokered command that succeeded: this system's /usr follows its
// current generation, as a running sandbox's root view is refreshed (an
// install made a new one) -- mounted over the old, so what runs keeps its
// files and what starts sees the new.
void follow_generation_() {
    static const auto params = cmdline_();
    static std::optional<fs::path> mounted;
    if (!params.contains("luban.home") || !params.contains("luban.name")) return;
    const auto subos = luban::subos::HomeView{fs::path(params.at("luban.home"))}.instance(params.at("luban.name"));
    std::error_code ec;
    const auto now = fs::canonical(xlings::subos::rootfs::usr_of(subos), ec);
    if (ec) return;
    if (!mounted) mounted = now;   // the one booted with
    if (now == *mounted) return;
    if (auto done = xlings::subos::rootfs::mount_usr("/", subos); !done) console_("its /usr: " + done.error());
    else mounted = now;
}

void end_call_(BrokerCall& c, const Json& reply) {
    if (c.sock >= 0) (void)luban::platform::send_message(c.sock, reply.dump());
    std::vector<int> fds = c.io;
    fds.push_back(c.sock);
    luban::platform::close_fds(fds);
}

[[noreturn]] void agent_(bool init = false) {
    if (!init) luban::platform::new_session();
    std::optional<fs::path> dev;
    for (int i = 0; i < 300 && !dev; ++i) {
        dev = port_();
        if (!dev) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!dev) { console_("no luban.agent port: this machine has no sessions"); luban::platform::exit_now(1); }
    const int port = luban::platform::open_device(*dev);
    if (port < 0) { console_("cannot open " + dev->string()); luban::platform::exit_now(1); }
    serve_(port, port, init, true);
}

// What the agent says when it is up (design 2026-10-18 §9): that it is one,
// and what it provides (opencaps names: base/specs/opencaps/SPEC.md).
Json hello_() { return Json{{"agent", 1}, {"provides", Json{{"agent-display", 1}}}}; }

// The agent's loop on its port: sessions, commands, a desktop, power off.
[[noreturn]] void serve_(int port, int out, bool init, bool machine) {
    (void)luban::platform::write_all(out, proto::encode_json('H', 0, hello_()));
    std::map<std::uint32_t, Session> sessions;
    std::vector<int> ended;     // closed by the host, not yet reaped
    // The broker's socket: made once the host says it has one (its A frame);
    // a host before it gets no requests it would drop unanswered.
    int broker = -1;
    std::unique_ptr<GuestBus> bus;
    std::map<std::uint32_t, BrokerCall> calls;
    std::uint32_t next_call = 0;
    proto::Decoder d;
    std::array<char, 65536> buf{};
    std::optional<std::chrono::steady_clock::time_point> powering_off;
    for (;;) {
        if (powering_off && std::chrono::steady_clock::now() - *powering_off > std::chrono::seconds(10)) luban::platform::power_off();
        std::vector<luban::platform::PollFd> p{{.fd = port}};
        std::vector<std::uint32_t> order;
        for (const auto& [ch, s] : sessions) { p.push_back({.fd = s.read}); order.push_back(ch); }
        // A piped command's standard error, after every session's output.
        std::vector<std::uint32_t> errs;
        for (const auto& [ch, s] : sessions)
            if (s.err >= 0) { p.push_back({.fd = s.err}); errs.push_back(ch); }
        // The broker: its socket, each caller's socket and piped or terminal input.
        const std::size_t first_broker = p.size();
        if (broker >= 0) p.push_back({.fd = broker});
        std::vector<std::uint32_t> callers, inputs;
        for (const auto& [ch, c] : calls) { p.push_back({.fd = c.sock}); callers.push_back(ch); }
        for (const auto& [ch, c] : calls)
            if (c.input_open) { p.push_back({.fd = c.io[0]}); inputs.push_back(ch); }
        const std::size_t bus_at = p.size();
        if (bus) p.push_back({.fd = bus->wake[0]});
        if (bus && bus->relink_at && std::chrono::steady_clock::now() >= *bus->relink_at) bus->link();
        std::erase_if(ended, [](int pid) { return luban::platform::wait_process(pid, false).has_value(); });
        luban::platform::poll_fds(p, calls.empty() ? 500 : 200);
        if (p[0].readable) {
            auto n = luban::platform::read_some(port, buf);
            if (n && *n > 0) d.feed(std::string_view(buf.data(), *n));
            else std::this_thread::sleep_for(std::chrono::milliseconds(100));   // the host is not connected
            for (;;) {
                auto f = d.next();
                if (!f) { d = proto::Decoder{}; break; }
                if (!*f) break;
                const auto& frame = **f;
                if (frame.channel & proto::kGuestChannel) {
                    // The host's answer to a broker request: its output, its end.
                    auto c = calls.find(frame.channel);
                    if (c == calls.end()) continue;
                    if (frame.type == 'D') (void)luban::platform::write_all(c->second.io[1], frame.payload);
                    else if (frame.type == 'E') (void)luban::platform::write_all(c->second.io[2], frame.payload);
                    else if (frame.type == 'X') {
                        auto x = Json::parse(frame.payload, nullptr, false);
                        Json reply{{"exit", x.is_object() ? x.value("code", 13) : 13}};
                        if (reply["exit"] == 0) follow_generation_();
                        if (x.is_object() && x.contains("error")) reply["error"] = x["error"];
                        end_call_(c->second, reply);
                        calls.erase(c);
                    }
                    continue;
                }
                if (frame.type == 'L') {
                    // The host's router, through the supervisor; nothing: the link ended there.
                    if (!bus) continue;
                    if (frame.payload.empty()) bus->unlink(std::chrono::seconds(3));
                    else if (bus->end) bus->end->feed(frame.payload);
                    continue;
                }
                if (frame.type == 'A') {
                    // The host's side: a broker, offered to root inside from now on.
                    const auto a = Json::parse(frame.payload, nullptr, false);
                    // And its bus: this system's router, linked under the host's.
                    if (const auto ob = a.is_object() ? a.value("provides", Json::object()).value("openbus", Json()) : Json();
                        ob.is_object() && ob.contains("root") && ob["root"].is_string()) {
                        if (!bus) {
                            bus = std::make_unique<GuestBus>();
                            if (!bus->start(ob["root"].get<std::string>(), machine)) bus.reset();
                        } else {
                            bus->unlink(std::nullopt);   // a supervisor again: a link of its own
                        }
                    }
                    if (broker < 0 && machine && !init && a.is_object() && a.value("provides", Json::object()).contains("broker")) {
                        std::error_code ec;
                        fs::create_directories(fs::path(proto::kBrokerSocket).parent_path(), ec);
                        broker = luban::platform::unix_listen(proto::kBrokerSocket);   // owner-only: root's
                        follow_generation_();   // the generation booted with, before anything changes it
                        if (broker < 0) console_("the broker could not listen: sudo xlings cannot change the shared store");
                    }
                } else if (frame.type == 'Q') {
                    (void)luban::platform::write_all(out, proto::encode_json('H', 0, hello_()));
                } else if (frame.type == 'O') {
                    auto open = Json::parse(frame.payload, nullptr, false);
                    if (!open.is_object()) open = Json::object();
                    // A user asked for by name is that user or nobody: never root instead.
                    if (const auto asked = open.value("user", std::string{});
                        !asked.empty() && !xlings::subos::root_etc::find_user("/etc", asked)) {
                        (void)luban::platform::write_all(out, proto::encode_json('X', frame.channel,
                            Json{{"code", 126}, {"error", std::format("there is no user '{}' in this system", asked)}}));
                        continue;
                    }
                    if (auto display = open.find("display"); display != open.end() && display->is_object()) {
                        std::vector<int> inherited{port, out};
                        for (const auto& [ch, other] : sessions) {
                            inherited.push_back(other.read);
                            if (other.write != other.read) inherited.push_back(other.write);
                        }
                        // Its terminals open the root's login shell, as a session's does.
                        const auto who = login_(open);
                        auto s = desktop_(*display, session_env_(open, xlings::subos::root_etc::login_shell("/", who.name), who),
                                          std::move(inherited), who);
                        if (!s) {
                            (void)luban::platform::write_all(out, proto::encode_json('X', frame.channel, Json{{"code", 127}, {"error", s.error()}}));
                            continue;
                        }
                        sessions[frame.channel] = *s;
                        continue;
                    }
                    if (open.value("pipes", false)) {
                        std::vector<int> inherited{port, out};
                        for (const auto& [ch, other] : sessions) {
                            inherited.push_back(other.read);
                            if (other.write != other.read && other.write >= 0) inherited.push_back(other.write);
                            if (other.err >= 0) inherited.push_back(other.err);
                        }
                        if (auto piped = piped_(open, inherited)) sessions[frame.channel] = *piped;
                        else (void)luban::platform::write_all(out, proto::encode_json('X', frame.channel, Json{{"code", 125}, {"error", "the command could not start"}}));
                        continue;
                    }
                    auto pty = luban::platform::open_pty();
                    if (!pty) {
                        console_(std::format("no pty for a session: {}", luban::platform::error_text(luban::platform::last_error())));
                        (void)luban::platform::write_all(out, proto::encode_json('X', frame.channel, Json{{"code", 125}}));
                        continue;
                    }
                    luban::platform::set_terminal_size((*pty)[0], open.value("rows", 24), open.value("cols", 80));
                    const auto who = login_(open);
                    const auto shell = xlings::subos::root_etc::login_shell("/", who.name);
                    const int pid = luban::platform::fork_process();
                    if (pid == 0) {
                        luban::platform::new_session();
                        const std::array<int, 3> stdio{(*pty)[1], (*pty)[1], (*pty)[1]};
                        luban::platform::redirect_stdio(stdio);
                        luban::platform::take_controlling_terminal();
                        as_login_(who);
                        std::vector<std::string> argv{shell, "-l"};
                        if (auto a = open.find("argv"); a != open.end() && a->is_array() && !a->empty()) {
                            argv.clear();
                            for (const auto& w : *a) argv.push_back(w.get<std::string>());
                        } else if (std::ifstream problem{std::string(kSudoProblem)}; problem) {
                            // A login is told its sudo cannot be used, and why.
                            std::string why;
                            std::getline(problem, why);
                            (void)luban::platform::write_all(1, std::format("this system's sudo is not usable: {}\r\n", why));
                        }
                        luban::platform::exec_program(argv, session_env_(open, shell, who));
                        luban::platform::exit_now(127);
                    }
                    std::vector<int> slave{(*pty)[1]};
                    luban::platform::close_fds(slave);
                    sessions[frame.channel] = {(*pty)[0], (*pty)[0], pid};
                } else if (frame.type == 'D') {
                    if (auto s = sessions.find(frame.channel); s != sessions.end()) (void)luban::platform::write_all(s->second.write, frame.payload);
                } else if (frame.type == 'F') {
                    // The end of a piped command's input.
                    if (auto s = sessions.find(frame.channel); s != sessions.end() && s->second.err >= 0 && s->second.write >= 0) {
                        std::vector<int> in{s->second.write};
                        luban::platform::close_fds(in);
                        s->second.write = -1;
                    }
                } else if (frame.type == 'R') {
                    auto j = Json::parse(frame.payload, nullptr, false);
                    if (auto s = sessions.find(frame.channel); s != sessions.end() && j.is_object() && !s->second.desktop)
                        luban::platform::set_terminal_size(s->second.read, j.value("rows", 24), j.value("cols", 80));
                } else if (frame.type == 'C') {
                    if (auto s = sessions.find(frame.channel); s != sessions.end()) {
                        // A desktop ends on its stream's end (and stops its compositor); a shell is hung up on.
                        if (!s->second.desktop) luban::platform::send_signal(s->second.pid, luban::platform::sig::hangup);
                        close_session_(s->second);
                        ended.push_back(s->second.pid);
                        sessions.erase(s);
                    }
                } else if (frame.type == 'P') {
                    // A relay's agent (a PC's host machine, on stdio) powers nothing off.
                    if (!machine) continue;
                    // The agent as PID 1 (the host machine) powers off itself.
                    if (init) luban::platform::power_off();
                    // busybox init powers off on SIGUSR2; anything else in 10 s.
                    luban::platform::send_signal(1, luban::platform::sig::user2);
                    if (!powering_off) powering_off = std::chrono::steady_clock::now();
                }
            }
        }
        for (std::size_t k = 0; k < errs.size(); ++k) {
            const auto& pf = p[1 + order.size() + k];
            if (!pf.readable && !pf.closed) continue;
            auto s = sessions.find(errs[k]);
            if (s == sessions.end() || s->second.err < 0) continue;
            auto n = luban::platform::read_some(s->second.err, buf);
            if (n && *n > 0) (void)luban::platform::write_all(out, proto::encode('E', errs[k], std::string_view(buf.data(), *n)));
            else {
                std::vector<int> gone{s->second.err};
                luban::platform::close_fds(gone);
                s->second.err = -1;
            }
        }
        for (std::size_t k = 0; k < order.size(); ++k) {
            const auto& pf = p[1 + k];
            if (!pf.readable && !pf.closed) continue;
            auto s = sessions.find(order[k]);
            if (s == sessions.end()) continue;
            auto n = luban::platform::read_some(s->second.read, buf);
            if (n && *n > 0) {
                (void)luban::platform::write_all(out, proto::encode('D', order[k], std::string_view(buf.data(), *n)));
                continue;
            }
            Json ended{{"code", 0}};
            if (auto st = luban::platform::wait_process(s->second.pid, true)) {
                ended["code"] = luban::platform::exit_code(*st);
                // Ended by a signal (the system going down kills it): the
                // host waits for the machine to be off instead of asking.
                if (!st->exited) ended["signal"] = st->signal;
            }
            (void)luban::platform::write_all(out, proto::encode_json('X', order[k], ended));
            close_session_(s->second);
            sessions.erase(s);
        }
        if (broker >= 0 && p[first_broker].readable) {
            if (const int sock = luban::platform::unix_accept(broker); sock >= 0) {
                auto m = luban::platform::receive_message(sock, 1 << 16);
                const auto req = m ? Json::parse(m->data, nullptr, false) : Json();
                BrokerCall c{.sock = sock};
                if (m) c.io = m->fds;
                if (!req.is_object() || !req.value("argv", Json()).is_array() || c.io.size() != 3) {
                    end_call_(c, Json{{"exit", 13}, {"error", "malformed request"}});
                } else {
                    c.tty = req.value("tty", false);
                    if (c.tty)
                        if (auto size = luban::platform::terminal_size(c.io[0])) c.size = *size;
                    const auto channel = proto::kGuestChannel | (next_call++ & ~proto::kGuestChannel);
                    (void)luban::platform::write_all(out, proto::encode_json('B', channel,
                        Json{{"argv", req["argv"]}, {"tty", c.tty}, {"rows", c.size.first}, {"cols", c.size.second},
                             {"actor", req.value("actor", std::string{})}}));
                    calls[channel] = std::move(c);
                }
            }
        }
        const auto broker_base = first_broker + (broker >= 0 ? 1 : 0);
        for (std::size_t k = 0; k < callers.size(); ++k) {
            const auto& pf = p[broker_base + k];
            if (!pf.readable && !pf.closed) continue;
            auto c = calls.find(callers[k]);
            if (c == calls.end()) continue;
            if (auto m = luban::platform::receive_message(c->second.sock, 1 << 16)) { luban::platform::close_fds(m->fds); continue; }
            // The caller hung up (Ctrl-C at its terminal, its window closed):
            // the command on the host ends as a hung-up terminal's does.
            (void)luban::platform::write_all(out, proto::encode('C', callers[k]));
            c->second.sock = -1;
            end_call_(c->second, Json::object());
            calls.erase(c);
        }
        for (std::size_t k = 0; k < inputs.size(); ++k) {
            const auto& pf = p[broker_base + callers.size() + k];
            if (!pf.readable && !pf.closed) continue;
            auto c = calls.find(inputs[k]);
            if (c == calls.end()) continue;
            auto n = luban::platform::read_some(c->second.io[0], buf);
            if (n && *n > 0) (void)luban::platform::write_all(out, proto::encode('D', inputs[k], std::string_view(buf.data(), *n)));
            else {
                c->second.input_open = false;
                if (!c->second.tty) (void)luban::platform::write_all(out, proto::encode('F', inputs[k]));
            }
        }
        // A caller's terminal resized: the command's terminal on the host follows.
        for (auto& [ch, c] : calls)
            if (c.tty)
                if (auto size = luban::platform::terminal_size(c.io[0]); size && *size != c.size) {
                    c.size = *size;
                    (void)luban::platform::write_all(out, proto::encode_json('R', ch, Json{{"rows", size->first}, {"cols", size->second}}));
                }
        // The bus's bytes for the host, as L frames.
        if (bus && bus_at < p.size() && p[bus_at].readable) {
            std::array<char, 256> drain{};
            (void)luban::platform::read_some(bus->wake[0], drain);
            const auto bytes = bus->take();
            for (std::size_t at = 0; at < bytes.size(); at += 60000)
                (void)luban::platform::write_all(out, proto::encode('L', 0, std::string_view(bytes).substr(at, 60000)));
        }
    }
}

// The Luban host machine's first process, after /dev, /proc and /sys: its
// tree from the share, the granted directories at /grant, and the agent as
// PID 1 -- it runs what the host asks (`luban __vm exec`), nothing else.
[[noreturn]] void host_machine_(const std::function<bool(std::string_view, const fs::path&, bool)>& share) {
    if (!share("root", "/newroot", false)) give_up_("the host machine's tree (tag root) did not mount");
    if (!luban::platform::mount_tmpfs("/newroot/run", 0755)) console_("cannot mount /run");
    if (!luban::platform::mount_tmpfs("/newroot/tmp", 01777)) console_("cannot mount /tmp");
    for (const auto* at : {"/dev", "/proc", "/sys"})
        if (!luban::platform::move_mount(at, fs::path("/newroot") / fs::path(at).relative_path()))
            give_up_(std::format("cannot move {} into the host machine", at));
    if (!luban::platform::switch_root("/newroot")) give_up_("cannot make the host machine's tree /");
    if (!luban::platform::mount_kernel_fs("devpts", "/dev/pts")) console_("cannot mount devpts: sessions will fail");
    // What the host grants later appears under /grant (one share, a directory
    // per grant); a host that grants nothing has none.
    if (!share("grant", "/grant", false)) console_("no granted directories (tag grant)");
    (void)luban::platform::set_hostname("luban-host");
    agent_(true);
}


// The name servers of the kernel's lease (/proc/net/pnp: "nameserver a.b.c.d"
// lines), in /run/luban/resolv.conf, bound over /etc/resolv.conf. A link
// there (a distribution's /run/systemd/... one) is left alone.
void root_owned_sudo_() {
    std::error_code ec;
    if (!fs::exists("/usr/bin/sudo", ec)) return;
    const fs::path dir = "/run/luban/root";
    bool failed = false;
    const auto fail = [&](const std::string& why) {
        console_("sudo: " + why);
        if (!failed) luban::platform::write_file_atomic(std::string(kSudoProblem), why + "\n");
        failed = true;
    };
    // Its own tmpfs: /run is nosuid, and a bind keeps its source's nosuid --
    // a set-user-ID sudo there is not one (H24).
    if (!luban::platform::mount_tmpfs(dir, 0755, true)) return fail(std::format("cannot mount a tmpfs for it at {}", dir.string()));
    const auto place = [&](const fs::path& from, const fs::path& copy, unsigned mode) {
        std::error_code e;
        fs::copy(fs::canonical(from, e), copy, fs::copy_options::overwrite_existing | fs::copy_options::recursive, e);
        if (e) return fail(std::format("cannot copy {}: {}", from.string(), e.message()));
        if (fs::is_directory(copy, e)) {
            for (const auto& f : fs::recursive_directory_iterator(copy, e)) (void)luban::platform::own_by_root(f.path(), 0440);
            (void)luban::platform::own_by_root(copy, 0750);
        } else if (!luban::platform::own_by_root(copy, mode)) {
            return fail(std::format("cannot make {} root's", from.string()));
        }
        if (!luban::platform::bind_mount(copy, from)) fail(std::format("cannot place {}", from.string()));
    };
    // Only sudo itself: a program reached through a shim is not bound over
    // (that would replace the shim's program).
    if (std::error_code e; fs::canonical("/usr/bin/sudo", e).filename() != "sudo")
        return console_("sudo: /usr/bin/sudo is not the sudo program; left as it is");
    place("/usr/bin/sudo", dir / "sudo", 04755);
    if (fs::exists("/etc/sudoers", ec)) place("/etc/sudoers", dir / "sudoers", 0440);
    if (fs::is_directory("/etc/sudoers.d", ec)) place("/etc/sudoers.d", dir / "sudoers.d", 0750);
}

void homes_to_their_users_() {
    std::ifstream in("/etc/passwd");
    for (std::string line; std::getline(in, line);) {
        std::vector<std::string> f;
        for (std::size_t at = 0;;) {
            const auto colon = line.find(':', at);
            f.push_back(line.substr(at, colon == std::string::npos ? std::string::npos : colon - at));
            if (colon == std::string::npos) break;
            at = colon + 1;
        }
        unsigned uid = 0, gid = 0;
        if (f.size() < 7 || !f[5].starts_with("/home/")
            || std::from_chars(f[2].data(), f[2].data() + f[2].size(), uid).ec != std::errc{}
            || std::from_chars(f[3].data(), f[3].data() + f[3].size(), gid).ec != std::errc{} || uid < 1000 || uid >= 65534)
            continue;
        const auto owner = xlings::subos::door::owner(f[5]);
        if (owner && *owner != uid && !xlings::subos::door::own(f[5], uid, gid, true))
            console_(std::format("{}'s home could not be given to them", f[0]));
    }
}

void resolv_from_lease_() {
    std::ifstream pnp("/proc/net/pnp");
    std::string text, line;
    while (std::getline(pnp, line))
        if (line.starts_with("nameserver") || line.starts_with("domain") || line.starts_with("search")) text += line + "\n";
    if (text.find("nameserver") == std::string::npos) return;
    std::error_code ec;
    fs::create_directories("/run/luban", ec);
    {
        std::ofstream out("/run/luban/resolv.conf", std::ios::trunc);
        out << text;
        if (!out) { console_("cannot write /run/luban/resolv.conf"); return; }
    }
    const auto at = fs::symlink_status("/etc/resolv.conf", ec);
    if (at.type() == fs::file_type::symlink) {
        console_("/etc/resolv.conf is a link: the lease's name servers are in /run/luban/resolv.conf");
        return;
    }
    if (at.type() == fs::file_type::not_found) std::ofstream("/etc/resolv.conf");   // a mount point
    if (!luban::platform::bind_mount("/run/luban/resolv.conf", "/etc/resolv.conf"))
        console_("cannot place the lease's name servers at /etc/resolv.conf");
}


}  // namespace

void serve_agent(int fd) { serve_(fd, fd, false, true); }
void serve_stdio() { serve_(0, 1, false, false); }

int guest_init(int, char*[]) {
    if (!luban::platform::is_pid1()) {
        std::println(std::cerr, "luban init: a Luban machine's first process; this is not one");
        return 1;
    }
    // The initramfs has no /dev/console, so the kernel handed PID 1 no
    // standard streams: the console once /dev is there.
    if (luban::platform::mount_kernel_fs("devtmpfs", "/dev"))
        if (const int console = luban::platform::open_device("/dev/console"); console >= 0) {
            const std::array<int, 3> stdio{console, console, console};
            luban::platform::redirect_stdio(stdio);
        }
    for (const auto& [type, at] : {std::pair{"proc", "/proc"}, {"sysfs", "/sys"}})
        if (!luban::platform::mount_kernel_fs(type, at)) give_up_(std::format("cannot mount {} at {}", type, at));
    const auto params = cmdline_();
    // How the host shares a directory: 9p (qemu), or virtio-fs (a Mac's
    // Virtualization.framework, part 4 §6.6) -- the same tags either way.
    const bool virtiofs = params.contains("luban.fs") && params.at("luban.fs") == "virtiofs";
    const auto share = [&](std::string_view tag, const fs::path& at, bool ro) {
        return virtiofs ? luban::platform::mount_virtiofs(tag, at, ro) : luban::platform::mount_9p(tag, at, ro);
    };
    // The Luban host machine (part 4 §6.2): its whole tree is the share, its
    // home is /xlings in it, and the agent is all it runs.
    if (params.contains("luban.carrier")) host_machine_(share);
    const auto home = params.contains("luban.home") ? fs::path(params.at("luban.home")) : fs::path{};
    if (home.empty() || !home.is_absolute()) give_up_("no luban.home on the kernel's command line");
    if (!share("root", "/newroot", false)) give_up_("the environment's tree (tag root) did not mount");
    // A machine's /run and /tmp are its own and go with it, as on any system
    // (the tree would keep them: a desktop's sockets, owned by the host's user
    // there, refuse the next session). Before the home, which may be under one.
    if (!luban::platform::mount_tmpfs("/newroot/run", 0755)) console_("cannot mount /run");
    if (!luban::platform::mount_tmpfs("/newroot/tmp", 01777)) console_("cannot mount /tmp");
    // Its /home on its own: kept when the rest is a copy (persist home), or
    // over 9p with mapped-xattr for users of their own (part 2 J32). Before
    // the home: a system in this home's prefix has its home where the host
    // has it, under /home on most hosts, and mounted after it /home would hide
    // it -- no xlings in the machine (design 2026-10-23 part 3, J50).
    const bool home_9p = params.contains("luban.homefs") && params.at("luban.homefs") == "9p";
    if (params.contains("luban.userhome") && params.at("luban.userhome") == "1"
        && !(home_9p ? luban::platform::mount_9p("userhome", "/newroot/home", false) : share("userhome", "/newroot/home", false)))
        give_up_("its /home (tag userhome) did not mount");
    if (!share("home", fs::path("/newroot") / home.relative_path(), true))
        give_up_("the home (tag home) did not mount");
    for (const auto* at : {"/dev", "/proc", "/sys"})
        if (!luban::platform::move_mount(at, fs::path("/newroot") / fs::path(at).relative_path()))
            give_up_(std::format("cannot move {} into the environment", at));
    if (!luban::platform::switch_root("/newroot")) give_up_("cannot make the environment /");
    // Its /usr is the generation, mounted, not a link into the store (design
    // 2026-10-16 L §6.2): a root from before is laid out so once, here.
    if (!home.empty() && params.contains("luban.name")) {
        const auto subos = luban::subos::HomeView{home}.instance(params.at("luban.name"));
        if (auto laid = xlings::subos::rootfs::lay_out("/", xlings::subos::rootfs::usr_of(subos), home); !laid)
            console_("its /usr: " + laid.error());
        else if (auto mounted = xlings::subos::rootfs::mount_usr("/", subos); !mounted)
            console_("its /usr: " + mounted.error());
    }
    // Its own default runtime is the home's runtime indirection here (part 3
    // §4), read through the /usr just mounted: what a payload bound through <home>/abi runs on.
    if (std::error_code rec; fs::is_directory("/usr/lib/xlings-abi", rec) && fs::exists(home / "abi", rec)
        && !luban::platform::bind_mount("/usr/lib/xlings-abi", home / "abi"))
        console_("cannot place its runtime at " + (home / "abi").string());
    // The fast self-check (design 2026-10-16 L §11), said on the console: the
    // host chose this system, so it starts, and what is wrong is in the log.
    for (const auto& item : xlings::subos::root_check::check("/", xlings::subos::root_check::Depth::Fast, {.run = false}).items)
        if (item.critical && !item.ok) console_(std::format("not usable: {}: {}", item.what, item.detail));
    // The agent's sessions are ptys before the environment's own start mounts
    // anything (its rcS mounting devpts again is harmless: already mounted).
    if (!luban::platform::mount_kernel_fs("devpts", "/dev/pts")) console_("cannot mount devpts: sessions will fail");
    // Its GPU (virtio-gpu, WuXian §7.5): the render node is its users', as a
    // desktop's GPU is on any system -- there udev and logind give it to the
    // seat; here is neither, and devtmpfs makes it root's alone. Only render
    // nodes: nothing here sets a display mode.
    for (int n = 128; n < 192; ++n) {
        std::error_code ec;
        if (const fs::path node = std::format("/dev/dri/renderD{}", n); fs::exists(node, ec))
            fs::permissions(node, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::group_write
                                      | fs::perms::others_read | fs::perms::others_write, ec);
    }

    // sudo is root's (design 2026-10-20 §4.5): its program root-owned and
    // setuid, its rules root-owned -- a share shows the host's owner, which
    // sudo refuses. This boot's copies, on its /run, bound over them.
    root_owned_sudo_();
    // Its users' homes are theirs (part 2 J32): over mapped-xattr an owner
    // sticks, and one made before -- by adduser over a share that kept none --
    // shows the host's user; given back once.
    if (home_9p) homes_to_their_users_();

    // Its name servers: the kernel's lease (ip=dhcp, /proc/net/pnp), in this
    // boot's /run and bound over /etc/resolv.conf -- the host's NAT answers
    // them -- never written into the system's tree (design 2026-10-19 §27.2).
    // Without a lease (no network) nothing is bound and the system's own
    // stays.
    resolv_from_lease_();
    // The prompt's mark for every login shell, for a system made before a
    // shell's script existed (written when missing; design 2026-10-19 F26).
    (void)xlings::subos::root_etc::ensure_prompt_script("/etc");

    // Its name: the machine's own /etc/hostname, else the environment's.
    {
        std::ifstream in("/etc/hostname");
        std::string name;
        std::getline(in, name);
        // The edition's placeholder is no name: the system's own is (part 3 §6.2).
        // It is written into /etc/hostname too: the environment's own init
        // sets the name again from that file, and a placeholder left there
        // turned `pcore` into `luban` a moment after the first prompt.
        if ((name.empty() || name == "luban") && params.contains("luban.name")) {
            name = params.at("luban.name");
            // The placeholder is a link into the read-only factory /etc: a
            // write through it fails, and the system's own init later named
            // the machine `luban` from it (design 2026-10-19 F27). Its own
            // file instead, with its name.
            std::error_code ec;
            if (fs::is_symlink(fs::symlink_status("/etc/hostname", ec))) fs::remove("/etc/hostname", ec);
            std::ofstream out("/etc/hostname", std::ios::trunc);
            out << name << '\n';
            out.close();
            if (!out) console_("cannot write /etc/hostname: its name is the kernel's only");
        }
        if (!name.empty()) (void)luban::platform::set_hostname(name);
    }
    // The host's proxy for this boot (design 2026-10-19 §27.3): what the host
    // left under the home, in this boot's /run for login shells, and in the
    // environment of its init (its services, its desktop session).
    std::map<std::string, std::string> network_env;
    if (!home.empty() && params.contains("luban.name")) {
        std::ifstream in(home / "run" / "machines" / params.at("luban.name") / "network.env");
        std::string text, line;
        while (std::getline(in, line)) {
            const auto eq = line.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            network_env[line.substr(0, eq)] = line.substr(eq + 1);
            text += line + "\n";
        }
        if (!text.empty()) {
            std::error_code mk;
            fs::create_directories("/run/luban", mk);
            std::ofstream("/run/luban/network.env", std::ios::trunc) << text;
        }
    }
    if (luban::platform::fork_process() == 0) agent_();
    std::error_code ec;
    for (const auto* init : {"/sbin/init", "/usr/sbin/init", "/usr/bin/init", "/bin/init"}) {
        if (fs::symlink_status(init, ec).type() == fs::file_type::not_found) continue;
        // Every process of the machine -- its services, its desktop session --
        // knows which system it is (L §9), not only the agent's sessions.
        std::map<std::string, std::string> initEnv{{"PATH", "/usr/sbin:/usr/bin:/sbin:/bin"}, {"TERM", "linux"}};
        if (params.contains("luban.name")) initEnv["XLINGS_ROOT_INSTANCE"] = params.at("luban.name");
        initEnv.insert(network_env.begin(), network_env.end());
        luban::platform::exec_path({init}, initEnv);
    }
    console_("the environment has no init; a shell on the console instead");
    luban::platform::exec_path({"/bin/sh"}, {{"PATH", "/usr/sbin:/usr/bin:/sbin:/bin"}});
    give_up_("nothing to run");
}

}  // namespace luban::vm
