// session-init, the sandbox's first program (session family design §2a, S3b, S4). It arrives on
// the channel its start placed at its input (luban.subos.confine) and is handed the caller's input and,
// under net=proxy, the gateway's bridge. It runs the main command and the commands that join,
// each in a unit of its own on the streams it was handed; a command on a terminal runs on one
// made here (the pseudo-terminal, until openhal's terminal device, H1). The channel's messages,
// the main command's end and each joined command's end come into one queue.
module xlings.subos.session;

import std;
import mcpplibs.os;
import luban.subos.confine;
import nlohmann.json;
import luban.platform;
import luban.platform.root_mount;
import luban.subos.policy;
import luban.subos.network;
import luban.subos.root_check;
import xlings.subos.session.wire;

namespace xlings::subos::session {

namespace {

namespace os = mcpplibs::os;
namespace ch = mcpplibs::os::channel;
namespace sig = luban::platform::sig;

constexpr bool kInitSessions = luban::platform::is_linux || luban::platform::is_macos;

enum class InitKind { Control, ControlGone, Ended };

struct InitEvent {
    InitKind kind{};
    wire::Message message;
    std::int64_t id{0};   // Ended: the joined command's id; 0 for the main command
    os::process::exit_status status{};
};

std::string env_value(std::string_view name) {
    const auto v = luban::platform::environment();
    auto it = v.find(std::string(name));
    return it == v.end() ? std::string{} : it->second;
}
int env_int(std::string_view name, int fallback) {
    const auto v = env_value(name);
    return v.empty() ? fallback : std::atoi(v.c_str());
}

os::process::exit_status status_of(const std::optional<luban::platform::ExitStatus>& st) {
    if (!st) return {.code = kExitSetup};
    if (st->exited) return {.code = st->code};
    return {.code = st->signal, .by_environment = true};
}

// A command that runs here: started without a terminal (an os unit), or on one made here (a
// process of its own session, its terminal relayed to the streams it was given).
struct Running {
    std::shared_ptr<os::process::process> unit;
    int pty_pid{-1};
    std::shared_ptr<std::atomic<bool>> relay;
    void end(bool outright) const {
        if (unit) { if (outright) unit->kill(); else unit->terminate(); }
        else if (pty_pid > 0) luban::platform::send_signal_group(pty_pid, outright ? sig::kill : sig::terminate);
    }
    // Its last output reaches the caller's terminal before the caller hears that it ended --
    // bounded: a background job of the command may hold the terminal open for longer.
    void drained() const {
        if (!relay) return;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (!relay->load() && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
};

// Starts argv on `streams` (input, output, error): on a terminal made here when `tty`, else in a
// unit without one. Its end is put into `queue` under `id`.
// The program a command names, found as execvp finds it -- against the command's own PATH, a name
// with a slash taken where it says -- and then as the file it is: a start resolves the name beneath a
// directory it was given and follows no link outside it, where a root's /bin/sh may be one.
std::optional<fs::path> program_for(const std::string& name, const std::map<std::string, std::string>& env,
                                    const fs::path& cwd) {
    fs::path found;
    if (name.find('/') != std::string::npos) {
        found = fs::path(name).is_absolute() ? fs::path(name) : cwd / name;
    } else {
        const auto path = env.contains("PATH") ? env.at("PATH") : std::string("/usr/local/bin:/usr/bin:/bin");
        auto located = os::env::find_executable(name, path);
        if (!located) return std::nullopt;
        found = *located;
    }
    std::error_code ec;
    auto real = fs::canonical(found, ec);
    if (ec) return fs::exists(found, ec) ? std::optional(found) : std::nullopt;
    return real;
}

// The directories of a Landlock fence, held open by everything started under it (J1): a
// filesystem that keeps no inodes would forget a rule's directory otherwise.
std::vector<fs::path> g_fenced;

std::expected<Running, nlohmann::json> run_here(const std::vector<std::string>& argv,
                                                const std::map<std::string, std::string>& env,
                                                const fs::path& cwd, bool tty,
                                                std::vector<ch::stream> streams, std::int64_t id,
                                                const std::shared_ptr<wire::Queue<InitEvent>>& queue) {
    Running r;
    if (tty) {
        const int in = luban::platform::descriptor_of(streams.at(0));
        const int out = luban::platform::descriptor_of(streams.size() > 1 ? streams[1] : streams[0]);
        auto pty = luban::platform::open_pty(in);
        if (!pty) return std::unexpected(nlohmann::json{{"error", "no terminal could be made"}, {"code", kExitSetup}});
        auto report = luban::platform::make_pipe();
        if (!report) {
            luban::platform::close_fd((*pty)[0]);
            luban::platform::close_fd((*pty)[1]);
            return std::unexpected(nlohmann::json{{"error", "pipe failed"}, {"code", kExitSetup}});
        }
        const int pid = luban::platform::fork_process();
        if (pid == 0) {
            luban::platform::close_fd((*report)[0]);
            luban::platform::reset_signals();
            // A session of its own: no controlling terminal to inject into, until the new terminal
            // becomes its controlling one.
            luban::platform::new_session();
            luban::platform::close_fd((*pty)[0]);
            const int slave[3] = {(*pty)[1], (*pty)[1], (*pty)[1]};
            luban::platform::redirect_stdio(slave);
            (void)luban::platform::take_controlling_terminal();
            std::error_code cec;
            fs::current_path(cwd, cec);
            if (cec) fs::current_path("/", cec);
            int e = luban::platform::exec_program(argv, env);
            (void)luban::platform::write_fd((*report)[1], std::string_view(reinterpret_cast<const char*>(&e), sizeof(e)));
            luban::platform::exit_now(luban::platform::is_not_found(e) ? kExitNotFound : kExitCannotRun);
        }
        luban::platform::close_fd((*report)[1]);
        luban::platform::close_fd((*pty)[1]);
        if (pid < 0) {
            luban::platform::close_fd((*pty)[0]);
            luban::platform::close_fd((*report)[0]);
            return std::unexpected(nlohmann::json{{"error", "fork failed"}, {"code", kExitSetup}});
        }
        int e = 0;
        if (luban::platform::read_exact((*report)[0], &e, sizeof(e))) {
            luban::platform::close_fd((*report)[0]);
            luban::platform::close_fd((*pty)[0]);
            (void)luban::platform::wait_process(pid, true);
            const int code = luban::platform::is_not_found(e) ? kExitNotFound
                           : luban::platform::is_not_executable(e) ? kExitCannotRun : kExitSetup;
            return std::unexpected(nlohmann::json{{"error", luban::platform::error_text(e)}, {"code", code}});
        }
        luban::platform::close_fd((*report)[0]);
        r.pty_pid = pid;
        r.relay = std::make_shared<std::atomic<bool>>(false);
        // The caller's streams stay held while the relay runs; it ends when the command's side of
        // the terminal is closed.
        auto held = std::make_shared<std::vector<ch::stream>>(std::move(streams));
        std::thread([master = (*pty)[0], in, out, held, done = r.relay] {
            luban::platform::relay_terminal(master, in, out);
            luban::platform::close_fd(master);
            done->store(true);
        }).detach();
        std::thread([queue, pid, id] {
            queue->push({.kind = InitKind::Ended, .id = id, .status = status_of(luban::platform::wait_process(pid, true))});
        }).detach();
        return r;
    }
    os::process::spawn_options o;
    std::error_code ec;
    o.cwd = fs::is_directory(cwd, ec) ? cwd : fs::path("/");
    const auto program = program_for(argv.front(), env, o.cwd);
    if (!program)
        return std::unexpected(nlohmann::json{{"error", std::format("{}: not found", argv.front())},
                                              {"code", kExitNotFound}});
    o.program = *program;
    o.argv0 = argv.front();   // as given: a multicall program reads its name there
    o.args.assign(argv.begin() + 1, argv.end());
    o.clear_env = true;
    for (const auto& [k, v] : env) o.env.emplace_back(k, v);
    if (!streams.empty()) o.in_stream = &streams[0];
    else o.in = os::process::stdio::null;
    if (streams.size() > 1) o.out_stream = &streams[1];
    else o.out = os::process::stdio::inherit;
    if (streams.size() > 2) o.err_stream = &streams[2];
    else o.err = os::process::stdio::inherit;
    // A copy of this program holds them across the start (the terminal's path above inherits
    // them); a start passes on only what it grants.
    if (!g_fenced.empty()) {
        o.grants.emplace();
        for (const auto& dir : g_fenced) o.grants->push_back({.name = dir.string(), .path = dir});
    }
    o.own_unit = true;
    // Without a controlling terminal; a terminal among its streams (output to the caller's
    // terminal, its input elsewhere) is refused so, and it then starts in its own unit within this
    // session -- which under bwrap's new session has no controlling terminal either.
    o.no_terminal = true;
    auto started = os::process::process::spawn(o);
    if (!started && started.error().code == os::errc::invalid) {
        o.no_terminal = false;
        started = os::process::process::spawn(o);
    }
    if (!started) {
        const auto c = started.error().code;
        const int code = c == os::errc::not_found ? kExitNotFound
                       : (c == os::errc::permission || c == os::errc::not_program || c == os::errc::is_directory)
                           ? kExitCannotRun : kExitSetup;
        return std::unexpected(nlohmann::json{{"error", std::format("{}: {}", argv.front(), started.error().message())},
                                              {"code", code}});
    }
    r.unit = std::make_shared<os::process::process>(std::move(*started));
    std::thread([queue, unit = r.unit, id] {
        auto st = unit->wait();
        queue->push({.kind = InitKind::Ended, .id = id, .status = st ? *st : os::process::exit_status{.code = kExitSetup}});
    }).detach();
    return r;
}

}  // namespace

int network_holder(std::span<const std::string> args) {
    if constexpr (!luban::platform::is_linux) return kExitSetup;
    const auto dash = std::ranges::find(args, std::string("--"));
    if (dash == args.end() || dash - args.begin() != 2 || std::next(dash) == args.end()) {
        std::println(std::cerr, "usage: xlings __netns <uid> <gid> -- <argv...>");
        return kExitSetup;
    }
    const auto uid = static_cast<unsigned>(std::strtoul(args[0].c_str(), nullptr, 10));
    const auto gid = static_cast<unsigned>(std::strtoul(args[1].c_str(), nullptr, 10));
    // Before anything here starts a thread: a program with more than one cannot enter a new user
    // namespace.
    if (!luban::platform::enter_private_network(uid, gid)) {
        std::println(std::cerr, "xlings: net=nat: the private network namespace could not be made");
        return kExitSetup;
    }
    os::process::spawn_options o;
    o.program = *std::next(dash);
    o.args.assign(std::next(dash, 2), args.end());
    luban::platform_impl::with_live_environment(o);
    o.in = o.out = o.err = os::process::stdio::inherit;   // its input is the start's channel
    o.bound_lifetime = true;
    auto backend = os::process::process::spawn(o);
    if (!backend) {
        std::println(std::cerr, "xlings: net=nat: {}", backend.error().message());
        return kExitSetup;
    }
    // A request to end this program is the backend's.
    std::stop_callback ask(os::interrupt::token(), [&] { backend->terminate(); });
    const auto st = backend->wait();
    return st ? st->shell_code() : kExitSetup;
}

int session_init(std::span<const std::string> args) {
    if constexpr (!kInitSessions) return kExitSetup;
    auto arrived = luban::subos::confine::arrive();
    if (!arrived) {
        std::println(std::cerr, "xlings: {}", arrived.error());
        return kExitSetup;
    }
    // The channel is read by a thread of its own and written by this one; both hold it.
    auto held_control = std::make_shared<ch::endpoint>(std::move(arrived->channel));
    auto& control = *held_control;
    const int ttl = env_int(kTtlEnv, 0);
    const bool tty = env_value(wire::kTtyEnv) == "1";
    const bool proxy = env_value(wire::kProxyEnv) == "1";
    const bool blockInjection = env_value(kBlockInjectionEnv) == "1";
    // None of these means anything to the commands that run here.
    for (auto name : {kTtlEnv, wire::kTtyEnv, wire::kProxyEnv, kBlockInjectionEnv})
        luban::platform::unset_env_variable(std::string(name));
    ch::stream input = arrived->streams.size() > wire::kCarriedInput
        ? std::move(arrived->streams[wire::kCarriedInput]) : ch::stream{};

    // net=proxy: the loopback gateway, here, in bwrap's network namespace -- for this session's
    // whole life (a thread: what is started here is started as a program, never a copy of this).
    if (proxy) {
        if (arrived->streams.size() <= wire::kCarriedBridge) {
            (void)wire::send(control, {{"op", "proxy-gateway"}, {"error", "no bridge was handed over"}});
            return kExitSetup;
        }
        (void)luban::platform::network::enable_loopback();
        const auto listener = luban::platform::network::listen_loopback(luban::subos::network::GATEWAY_PORT);
        if (!listener) {
            (void)wire::send(control, {{"op", "proxy-gateway"}, {"error", listener.error()}});
            return kExitSetup;
        }
        auto bridge = std::make_shared<ch::stream>(std::move(arrived->streams[wire::kCarriedBridge]));
        std::thread([bridge, fd = *listener] { (void)luban::subos::network::gateway_run(luban::platform::descriptor_of(*bridge), fd); }).detach();
    }

    // The clipboard grants: the tools' names, linked to this binary (the session's xlings), where
    // PATH looks first. Nothing when not granted.
    if (const char* bridge = std::getenv("XLINGS_CLIPBOARD_BRIDGE"); bridge && *bridge) {
        std::error_code bec;
        const fs::path dir(bridge);
        fs::create_directories(dir, bec);
        const auto self = luban::platform::get_executable_path();
        for (const auto tool : luban::subos::policy::kClipboardTools) {
            fs::remove(dir / tool, bec);
            fs::create_symlink(self, dir / tool, bec);
        }
    }

    const bool rootView = env_int(kRootViewEnv, 0) == 1;
    luban::platform::unset_env_variable(std::string(kRootViewEnv));
    if (rootView) {
        auto captured = luban::platform::root_mount::capture();
        if (!captured) {
            (void)wire::send(control, {{"op", "root-mount-context"}, {"error", captured.error()}});
            return kExitSetup;
        }
        std::array<ch::stream, 3> held{luban::platform::stream_of_descriptor((*captured)[0]),
                                       luban::platform::stream_of_descriptor((*captured)[1]),
                                       luban::platform::stream_of_descriptor((*captured)[2])};
        const ch::stream* handed[] = {&held[0], &held[1], &held[2]};
        if (!wire::send(control, {{"op", "root-mount-context"}}, handed)) return kExitSetup;
    }

    // --sandbox landlock: the write fence, before anything is started, so everything here and
    // everything that joins later is inside it. Failing to put it up is a failure to set up, never
    // a run without it.
    {
        const auto env = luban::platform::environment();
        if (auto rw = env.find(std::string(kLandlockRwEnv)); rw != env.end()) {
            std::vector<fs::path> paths;
            std::istringstream in{rw->second};
            for (std::string line; std::getline(in, line);) if (!line.empty()) paths.emplace_back(line);
            luban::platform::unset_env_variable(std::string(kLandlockRwEnv));
            if (auto r = luban::platform::landlock::restrict_writes(paths); !r) {
                std::println(std::cerr, "xlings: {}", r.error());
                return kExitSetup;
            }
            for (const auto& dir : paths) {
                std::error_code dec;
                if (fs::is_directory(dir, dec)) g_fenced.push_back(dir);
            }
        }
        // The terminal-injection filter (TIOCSTI, TIOCLINUX), put up here for everything this
        // starts: a program in the sandbox cannot push input into the terminal it was given.
        if (blockInjection) {
            const auto program = luban::platform::seccomp::block_terminal_injection();
            if (program.empty() || !luban::platform::seccomp::install(program)) {
                std::println(std::cerr, "xlings: the terminal-injection filter could not be put up");
                return kExitSetup;
            }
        }
        const bool traceNet = env_int("XLINGS_SESSION_NET_TRACE", 0) == 1;
        const bool traceExec = env_int("XLINGS_SESSION_TRACE", 0) == 1;
        luban::platform::unset_env_variable("XLINGS_SESSION_NET_TRACE");
        luban::platform::unset_env_variable("XLINGS_SESSION_TRACE");
        if (traceNet || traceExec) {
            // One filter/listener carries both classes. The pre-filter helper makes its sole
            // handoff without auditing its own sendmsg.
            std::promise<std::pair<int, std::string>> handoff;
            auto pending = handoff.get_future();
            bool transferred { false };
            std::jthread helper([&, result = std::move(pending)] () mutable {
                const auto [listener, reason] = result.get();
                if (listener >= 0) {
                    auto held = luban::platform::stream_of_descriptor(listener);
                    const ch::stream* handed[] = {&held};
                    transferred = wire::send(control, {{"op", "net-listener"}}, handed);
                } else {
                    transferred = wire::send(control, {{"op", "net-listener"}, {"reason", reason}});
                }
            });
            const int listener = luban::platform::net_notify::listener({.network = traceNet, .exec = traceExec});
            handoff.set_value({listener, listener < 0 ? luban::platform::error_text(luban::platform::last_error()) : std::string{}});
            helper.join();
            if (listener < 0 || !transferred) return kExitSetup;
        }
    }

    // A Luban system, as it is entered: the fast self-check (design 2026-10-16 L §11). A critical
    // failure is said with the way back and nothing starts; a terminal it has no description of
    // is replaced by one it has.
    if (rootView) {
        const auto report = luban::subos::root_check::check("/", luban::subos::root_check::Depth::Fast, {.term = env_value("TERM"), .run = false});
        if (!report.ok()) {
            for (const auto& item : report.items)
                if (item.critical && !item.ok) std::println(std::cerr, "luban: {}: no -- {}", item.what, item.detail);
            std::println(std::cerr, "luban: this generation is not usable; its previous one: luban rollback {}",
                         env_value("XLINGS_ROOT_INSTANCE"));
            return kExitSetup;
        }
        const auto terminfo = std::ranges::find(report.items, std::string("terminfo"), &luban::subos::root_check::Item::id);
        if (terminfo != report.items.end() && !terminfo->ok) {
            const auto fallback = luban::subos::root_check::check("/", luban::subos::root_check::Depth::Fast, {.term = "xterm-256color", .run = false});
            const auto there = std::ranges::find(fallback.items, std::string("terminfo"), &luban::subos::root_check::Item::id);
            if (there != fallback.items.end() && there->ok) {
                std::println(std::cerr, "luban: no description of the terminal {} here; using xterm-256color", env_value("TERM"));
                luban::platform::set_env_variable("TERM", "xterm-256color");
            }
        }
    }

    // While the main command owns the terminal, Ctrl-C is its business: this program takes the
    // request over and lets it go (caught, never ignored -- an ignored signal would stay ignored in
    // every command started here).
    (void)os::interrupt::requested();

    auto queue = std::make_shared<wire::Queue<InitEvent>>();
    std::thread([queue, held_control] {
        while (auto m = wire::receive(*held_control)) queue->push({.kind = InitKind::Control, .message = std::move(*m)});
        queue->push({.kind = InitKind::ControlGone});
    }).detach();

    std::vector<std::string> main_argv;
    if (auto it = std::ranges::find(args, std::string("--")); it != args.end())
        main_argv.assign(std::next(it), args.end());

    // The main command, on the caller's input (and this program's output and error). At a
    // terminal it runs on a terminal made here, exactly as a joined interactive command does
    // (design 2026-10-16 L §4): handed the caller's terminal it was in the caller's session, whose
    // foreground group is not visible in this PID namespace. The caller's terminal is raw while it
    // runs (the supervisor's); its bytes, Ctrl-C included, reach the command through the new
    // terminal's line discipline, and its window size follows.
    std::optional<Running> main_command;
    std::optional<os::process::exit_status> main_status;
    if (!main_argv.empty()) {
        std::vector<ch::stream> streams;
        streams.push_back(std::move(input));
        if (tty) {
            streams.push_back(ch::stream::standard(1));
        }
        auto started = run_here(main_argv, luban::platform::environment(), fs::current_path(), tty,
                                std::move(streams), 0, queue);
        if (!started) {
            std::println(std::cerr, "xlings: {}", started.error().value("error", ""));
            return started.error().value("code", kExitSetup);
        }
        main_command = std::move(*started);
    }

    std::map<std::int64_t, Running> joined;
    auto last_activity = std::chrono::steady_clock::now();
    bool control_open = true;

    auto end_all = [&](bool outright) {
        for (auto& [id, r] : joined) r.end(outright);
        if (main_command && !main_status) main_command->end(outright);
    };

    while (true) {
        if ((main_argv.empty() || main_status) && joined.empty()) {
            if (!main_argv.empty()) return main_status->shell_code();
            if (!control_open) return 0;
            if (ttl > 0 && std::chrono::steady_clock::now() - last_activity >= std::chrono::seconds(ttl))
                return 0;
        }
        auto event = queue->pop(std::chrono::milliseconds(200));
        if (!event) continue;
        if (event->kind == InitKind::Ended) {
            if (event->id == 0) {
                main_command->drained();
                main_status = event->status;
                (void)wire::send(control, {{"op", "main-ended"}});
                continue;
            }
            auto it = joined.find(event->id);
            if (it == joined.end()) continue;
            it->second.drained();
            auto reply = nlohmann::json{{"id", event->id}};
            if (event->status.by_environment) reply["signal"] = event->status.code;
            else reply["exit"] = event->status.code;
            if (control_open) (void)wire::send(control, reply);
            joined.erase(it);
            last_activity = std::chrono::steady_clock::now();
            continue;
        }
        if (event->kind == InitKind::ControlGone) {
            // The supervisor is gone: nothing outside watches any more.
            control_open = false;
            end_all(false);
            continue;
        }
        auto& m = event->message;
        const auto op = m.json.value("op", "");
        const auto id = m.json.value("id", std::int64_t{0});
        if (op == "exec" && m.streams.size() == 3 && id > 0) {
            std::vector<std::string> argv;
            for (auto& a : m.json.value("argv", nlohmann::json::array())) if (a.is_string()) argv.push_back(a.get<std::string>());
            std::map<std::string, std::string> env;
            const auto req_env = m.json.value("env", nlohmann::json::object());
            for (auto e = req_env.begin(); e != req_env.end(); ++e)
                if (e.value().is_string()) env[e.key()] = e.value().get<std::string>();
            if (argv.empty()) {
                (void)wire::send(control, {{"id", id}, {"error", "no command"}, {"code", kExitSetup}});
                continue;
            }
            // An interactive command gets a terminal of its own, made here, inside the sandbox.
            // The caller's terminal is the controlling terminal of the caller's session and cannot
            // be another's, so a shell handed it ran with no job control -- and fish, which needs
            // it, exited at once ("tcgetpgrp failed"). The caller's terminal stays outside: what
            // runs here can neither take it nor push input into it.
            auto started = run_here(argv, env, m.json.value("cwd", std::string("/")), m.json.value("tty", false),
                                    std::move(m.streams), id, queue);
            if (!started) {
                auto reply = started.error();
                reply["id"] = id;
                (void)wire::send(control, reply);
                continue;
            }
            joined.emplace(id, std::move(*started));
            last_activity = std::chrono::steady_clock::now();
            (void)wire::send(control, {{"id", id}, {"started", true}});
        } else if (op == "kill" || op == "end") {
            if (auto it = joined.find(id); it != joined.end()) it->second.end(op == "kill");
        } else if (op == "stop") {
            end_all(false);
            return 0;
        }
    }
}

}  // namespace xlings::subos::session
