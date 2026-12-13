// The supervisor (session family design §2a, S3b, S4): it starts the sandbox through luban.subos.confine
// -- session-init at the far end of the channel placed at its input, the caller's input and the
// proxy gateway's bridge handed over as handles, no descriptor given by its number -- and then
// owns the session. Every endpoint (the sandbox's control channel, each joiner, each broker's
// caller) is read by a thread of its own, which puts what it hears into one queue; the sandbox's
// end, a brokered command's end and the audit listener's notices are threads of their own too.
// This thread alone changes the session's state, in the order the queue holds.
module xlings.subos.session;

import std;
import mcpplibs.os;
import luban.subos.confine;
import nlohmann.json;
import luban.journal;
import luban.platform;
import luban.platform.root_mount;
import luban.subos.home_view;
import luban.subos.policy;
import xlings.subos.broker;
import luban.subos.network;
import xlings.subos.session.wire;

namespace xlings::subos::session {

namespace {

namespace os = mcpplibs::os;
namespace ch = mcpplibs::os::channel;
namespace sig = luban::platform::sig;

// Sessions need a SessionHost (design §17): a process that outlives its parent and channels that
// carry handles. Linux and macOS; Windows has none yet.
constexpr bool kSessions = luban::platform::is_linux || luban::platform::is_macos;

void report(std::string_view what) {
    std::println(std::cerr, "[xlings:subos] {}", what);
}

std::string new_id() {
    std::random_device rd;
    return std::format("{:08x}{:04x}", rd(), rd() & 0xffff);
}

bool write_atomic(const fs::path& path, const std::string& text) {
    auto tmp = fs::path(path.string() + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.flush();
        if (!out) return false;
        out.close();
        if (out.fail()) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

// Files changed under `root` since `since`, relative, at most `limit`.
std::pair<std::vector<std::string>, bool> changed_since(const fs::path& root, fs::file_time_type since,
                                                        std::size_t limit) {
    std::vector<std::string> out;
    bool truncated = false;
    std::error_code ec;
    std::size_t visited = 0;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != std::default_sentinel; it.increment(ec)) {
        if (++visited > 200000) { truncated = true; break; }
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        if (it->last_write_time(e2) < since) continue;
        if (out.size() >= limit) { truncated = true; break; }
        out.push_back(it->path().lexically_relative(root).generic_string());
    }
    return {out, truncated};
}

// How a program ended, as the wire and the audit say it.
nlohmann::json ending(const os::process::exit_status& st) {
    if (st.by_environment) return {{"signal", st.code}};
    return {{"exit", st.code}};
}

// ── the queue ────────────────────────────────────────────────────────

enum class Kind {
    Arrived,        // a joiner or a broker's caller connected
    Said,           // ... and said something
    Gone,           // ... and went
    Control,        // session-init said something
    ControlGone,    // session-init's channel closed
    SandboxEnded,   // the backend (and so the sandbox) ended
    BrokeredEnded,  // a brokered command ended
    GatewayLost,    // the proxy gateway's bridge closed
};
enum class From { Joiner, Caller };

struct Event {
    Kind kind{};
    From from{};
    std::uint64_t who{0};
    wire::Message message;
    std::shared_ptr<ch::endpoint> peer;
    os::process::exit_status status{};
};

struct Shared {
    wire::Queue<Event> queue;
    std::atomic<bool> closing{false};
    std::atomic<std::uint64_t> next{1};
};

void read_peer(const std::shared_ptr<Shared>& shared, From from, std::uint64_t who,
               std::shared_ptr<ch::endpoint> peer) {
    std::thread([shared, from, who, peer] {
        while (auto m = wire::receive(*peer))
            shared->queue.push({.kind = Kind::Said, .from = from, .who = who, .message = std::move(*m)});
        shared->queue.push({.kind = Kind::Gone, .from = from, .who = who});
    }).detach();
}

// Accepts at `listener` until the session ends; the end connects to the name once to wake it.
void accept_at(const std::shared_ptr<Shared>& shared, From from, std::shared_ptr<ch::listener> listener) {
    std::thread([shared, from, listener] {
        for (;;) {
            auto peer = listener->accept();
            if (shared->closing.load()) return;
            if (!peer) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            auto held = std::make_shared<ch::endpoint>(std::move(*peer));
            const auto who = shared->next++;
            shared->queue.push({.kind = Kind::Arrived, .from = from, .who = who, .peer = held});
            read_peer(shared, from, who, held);
        }
    }).detach();
}

void wake(const std::shared_ptr<ch::listener>& listener) {
    if (!listener || !*listener) return;
    (void)ch::endpoint::connect(listener->where().parent_path(), listener->where().filename().string());
}

struct Joiner {
    std::uint64_t who{0};
    std::shared_ptr<ch::endpoint> peer;
    std::optional<std::int64_t> exec_id;
    std::optional<std::chrono::steady_clock::time_point> deadline;
    bool timed_out{false};
    std::string argv0;
    std::chrono::steady_clock::time_point started{};
};

struct Brokered {
    std::uint64_t who{0};
    std::shared_ptr<ch::endpoint> peer;
    std::string program;
    std::shared_ptr<os::process::process> command;   // started without a terminal
    int pty_pid{-1};                                 // started on a terminal of its own
    std::shared_ptr<std::atomic<bool>> relay;        // its terminal's relay, done when the command's side closed
    bool running{false};
    bool caller_gone{false};
};

}  // namespace

int supervise(const luban::subos::HomeView& home, Launch& L, Info& info, const std::function<void(bool)>& ready) {
    auto shared = std::make_shared<Shared>();
    // The name joiners reach, before anything is started: a second session of the instance is
    // refused here.
    auto sessions = ch::listener::listen(home.run_dir(L.instance), wire::kSessionName);
    if (!sessions) {
        report(std::format("cannot listen in {}: {}", home.run_dir(L.instance).string(), sessions.error().message()));
        ready(false);
        return kExitSetup;
    }
    auto sessions_held = std::make_shared<ch::listener>(std::move(*sessions));

    struct RootContext {
        Launch& launch;
        std::vector<ch::stream> held;
        std::array<int, 3> descriptors{-1, -1, -1};
        ~RootContext() {
            if (launch.finalize_root) {
                try { launch.finalize_root(); }
                catch (...) { report("private root view cleanup failed"); }
            }
        }
    } rootContext{L};

    // The audit, from this thread and from the audit listener's and the relay's: one at a time.
    std::mutex auditing;
    std::atomic<bool> audit_failed{false};
    bool audit_warned = false;
    auto audit = [&](nlohmann::json fields, luban::journal::Kind kind = luban::journal::Kind::Lifecycle) {
        std::lock_guard hold(auditing);
        if (audit_failed.load()) return false;
        fields["instance"] = L.instance;
        luban::journal::trace(kind == luban::journal::Kind::Perm ? "broker" : "session", fields.dump());
        const auto file = home.logs_dir(L.instance) / "events.ndjson";
        const luban::journal::Event event{.kind = kind, .ts = luban::journal::utc_now(), .fields = std::move(fields)};
        auto failed_file = file;
        bool written = luban::journal::append_checked(file, event);
        if (written) {
            failed_file = home.logs_dir(L.instance) / "sessions" / (info.id + ".ndjson");
            written = luban::journal::append_checked(failed_file, event);
        }
        if (!written) {
            if (!audit_warned)
                report(std::format("E_AUDIT_WRITE: cannot write {}; {}", failed_file.string(),
                    L.audit_required ? "locked session refused or terminated"
                                     : "continuing without a complete audit"));
            audit_warned = true;
            if (L.audit_required) audit_failed.store(true);
        }
        return written || !L.audit_required;
    };
    auto audit_spec = L.spec;
    if (audit_spec.is_object() && audit_spec.contains("argv")) {
        const auto& argv = audit_spec["argv"];
        audit_spec["argc"] = argv.is_array() ? argv.size() : 0;
        if (argv.is_array() && !argv.empty() && argv[0].is_string())
            audit_spec["program"] = argv[0];
        audit_spec.erase("argv");
    }
    if (!audit({{"event", "session-start"}, {"session", info.id},
                {"backend", L.backend}, {"detached", L.detached}, {"ttl", L.ttl},
                {"exec_trace", L.trace_exec}, {"spec", audit_spec}})) {
        ready(false);
        return kExitSetup;
    }

    std::optional<luban::subos::network::Relay> proxyRelay;
    std::optional<std::array<int, 2>> proxyBridge;
    if (!L.proxy_url.empty()) {
        const auto resolved = luban::subos::network::resolve_proxy(L.proxy_url);
        if (!resolved || !(proxyBridge = luban::platform::unix_pair())) {
            report(resolved ? "cannot create the private proxy bridge" : resolved.error());
            (void)audit({{"event", "session-setup-failed"}, {"session", info.id}, {"reason", "proxy"}});
            ready(false);
            return kExitSetup;
        }
        // Only this declared endpoint is resolved on the host. Sandbox target
        // domain names remain SOCKS wire bytes and go to the remote proxy.
        if (!audit({{"event", "proxy-endpoint-resolved"}, {"session", info.id},
                    {"proxy_host", resolved->declared.host}, {"proxy_port", resolved->declared.port},
                    {"resolution", "host-proxy-endpoint-only"}}, luban::journal::Kind::Net)) {
            ready(false);
            return kExitSetup;
        }
        proxyRelay.emplace(*resolved);
    }

    // Like system(): while the sandbox runs, Ctrl-C is the command's. SIGTERM and SIGHUP end the
    // session (asked of the sandbox); they are drained at every turn of the queue. The others are
    // caught and let go, never ignored: an ignored signal stays ignored in every program started
    // from here (the backend, a brokered command), a caught one does not.
    (void)luban::platform::route_signals({sig::terminate, sig::hangup, sig::interrupt, sig::quit, sig::pipe}, {});

    // The broker's name exists before the backend starts: bwrap binds it into the sandbox.
    std::shared_ptr<ch::listener> brokers;
    if (L.broker_policy) {
        if (auto b = ch::listener::listen(home.run_dir(L.instance), wire::kBrokerName))
            brokers = std::make_shared<ch::listener>(std::move(*b));
        else
            report(std::format("the broker could not listen ({}); changes from inside will be refused",
                               b.error().message()));
    }

    // The main command at a terminal runs on a terminal session-init makes for it; this one is raw
    // meanwhile, and what that one shows reaches this one as written.
    const bool tty = !L.detached && os::terminal::interactive(os::terminal::stream::in);
    if (tty) L.env[std::string(wire::kTtyEnv)] = "1";
    else L.env.erase(std::string(wire::kTtyEnv));
    if (proxyBridge) L.env[std::string(wire::kProxyEnv)] = "1";
    else L.env.erase(std::string(wire::kProxyEnv));

    // What the read-write mounts held before: taken before the start, since the main command may
    // write the moment the sandbox is let go on.
    const auto fs_since = fs::file_time_type::clock::now();
    luban::subos::confine::Start start;
    // net=nat: the backend runs in the namespace the holder makes, which pasta joins.
    start.argv = L.pasta.empty() ? L.argv : in_private_network(L.argv);
    for (const auto& [k, v] : L.env) start.env.emplace_back(k, v);
    if (!L.pasta.empty()) start.nat = luban::subos::confine::Nat{L.pasta};
    // The caller's input, which session-init's own input (the channel) no longer is; the null
    // device where there is none to hand.
    if (auto input = ch::stream::standard(0)) start.carry_streams.push_back(std::move(input));
    else start.carry_streams.push_back(luban::platform::stream_of_descriptor(luban::platform::open_null()));
    if (proxyBridge) start.carry_streams.push_back(luban::platform::stream_of_descriptor((*proxyBridge)[1]));
    auto launched = luban::subos::confine::start(std::move(start));
    if (!launched) {
        const bool network = !L.pasta.empty() && launched.error().find("pasta") != std::string::npos;
        report(network ? std::format("net=nat: pasta could not set up the network ({})", launched.error())
                       : std::format("cannot start the sandbox: {}", launched.error()));
        (void)audit({{"event", "session-setup-failed"}, {"session", info.id},
                     {"reason", network ? "pasta" : "start"}, {"detail", launched.error()}});
        if (proxyBridge) luban::platform::close_fd((*proxyBridge)[0]);
        ready(false);
        return kExitSetup;
    }
    auto sandbox = std::make_shared<luban::subos::confine::Started>(std::move(*launched));
    const auto sandbox_id = sandbox->backend().id();
    // The caller's terminal while the main command runs on its own (restored when session-init
    // says it ended, and by the caller's kept modes however the session ends).
    std::optional<os::terminal::raw_mode> raw;
    if (tty)
        if (auto entered = os::terminal::raw_mode::enter({.pass_output = true})) raw.emplace(std::move(*entered));


    auto give_up = [&](std::string_view reason) {
        sandbox->backend().kill();
        if (proxyRelay) proxyRelay->stop();
        if (proxyBridge) luban::platform::close_fd((*proxyBridge)[0]);
        report(reason);
        ready(false);
        return kExitSetup;
    };

    if (L.refresh_root) {
        // session-init captures its mount namespace first, before anything else is said (or its
        // channel closes: the sandbox ended).
        auto message = wire::receive(sandbox->channel());
        const bool valid = message && message->json.value("op", "") == "root-mount-context" &&
                           message->streams.size() == 3;
        std::string namespaceFailure;
        if (valid) {
            rootContext.held = std::move(message->streams);
            for (std::size_t i = 0; i < 3; ++i) rootContext.descriptors[i] = luban::platform::descriptor_of(rootContext.held[i]);
            if (auto normalized = luban::platform::root_mount::normalize(rootContext.descriptors); !normalized)
                namespaceFailure = normalized.error();
        }
        if (!valid || !namespaceFailure.empty()) {
            const auto reason = !namespaceFailure.empty() ? namespaceFailure :
                message ? message->json.value("error", "invalid namespace descriptors")
                        : "trusted init did not supply namespace descriptors";
            (void)audit({{"event", "root-refresh-unavailable"}, {"reason", reason}, {"session", info.id}});
            return give_up("cannot supervise root mount refresh: " + reason);
        }
    }

    const auto started = std::chrono::steady_clock::now();
    info.sandbox_pid = static_cast<int>(sandbox_id);
    write_atomic(wire::info_path(home, L.instance), to_json(info).dump(2));

    // The threads that wait: the sandbox's end, its channel, the names, the relay.
    std::thread([shared, sandbox] {
        auto st = sandbox->backend().wait();
        shared->queue.push({.kind = Kind::SandboxEnded,
                            .status = st ? *st : os::process::exit_status{.code = kExitSetup}});
    }).detach();
    std::thread([shared, sandbox] {
        while (auto m = wire::receive(sandbox->channel()))
            shared->queue.push({.kind = Kind::Control, .message = std::move(*m)});
        shared->queue.push({.kind = Kind::ControlGone});
    }).detach();
    accept_at(shared, From::Joiner, sessions_held);
    if (brokers) accept_at(shared, From::Caller, brokers);
    std::jthread relayer;
    if (proxyRelay) {
        relayer = std::jthread([&, bridge = (*proxyBridge)[0]](std::stop_token stop) {
            int open_bridge = bridge;
            while (!stop.stop_requested()) {
                proxyRelay->tick([&](const luban::subos::network::Event& event) {
                    return audit({{"event", event.event}, {"session", info.id}, {"connection", event.connection},
                        {"target", event.target}, {"port", event.port}, {"remote_dns", event.remote_dns},
                        {"reason", event.reason}, {"mode", "proxy"}}, luban::journal::Kind::Net);
                });
                std::vector<luban::platform::PollFd> watched;
                if (open_bridge >= 0) watched.push_back({open_bridge});
                const auto relayed = proxyRelay->fds();
                watched.insert(watched.end(), relayed.begin(), relayed.end());
                luban::platform::poll_fds(watched, 200);
                if (open_bridge >= 0 && (watched.front().readable || watched.front().closed)) {
                    const auto client = luban::platform::receive_message(open_bridge, 128);
                    if (!client) {
                        // The bridge closes when session-init exits -- the end of every proxy
                        // session -- and bwrap, the sandbox's backend, outlives it by a moment.
                        shared->queue.push({.kind = Kind::GatewayLost});
                        luban::platform::close_fd(open_bridge);
                        open_bridge = -1;
                    } else {
                        auto descriptors = client->fds;
                        if (client->data == "proxy-client" && descriptors.size() == 1) {
                            if (!proxyRelay->add(descriptors.front()))
                                audit({{"event", "denied"}, {"session", info.id}, {"mode", "proxy"},
                                       {"reason", "gateway connection limit"}}, luban::journal::Kind::Net);
                            descriptors.clear();
                        }
                        luban::platform::close_fds(descriptors);
                    }
                }
            }
            if (open_bridge >= 0) luban::platform::close_fd(open_bridge);
        });
    }
    std::jthread notices;
    auto start_notices = [&](ch::stream listener) {
        notices = std::jthread([&, held = std::move(listener)](std::stop_token stop) {
            const int fd = luban::platform::descriptor_of(held);
            while (!stop.stop_requested()) {
                luban::platform::PollFd watched{fd};
                luban::platform::poll_fds(std::span(&watched, 1), 200);
                if (watched.closed && !watched.readable) return;
                if (!watched.readable) continue;
                const auto request = luban::platform::net_notify::next(fd);
                if (!request) continue;
                bool allowed{};
                if (request->kind == luban::platform::net_notify::Kind::Exec) {
                    allowed = audit({{"event", "exec"}, {"session", info.id},
                        {"path", request->execPath.empty() ? std::string("?") : request->execPath},
                        {"pid", request->pid}}, luban::journal::Kind::Exec);
                } else {
                    // A destination-less sendmsg may be control traffic; it remains attempted I/O,
                    // never a connection success.
                    allowed = audit({{"event", "net-attempt"}, {"session", info.id},
                        {"mode", proxyRelay ? "proxy" : "nat"}, {"syscall", request->syscall}, {"pid", request->pid},
                        {"address", request->address}, {"port", request->port},
                        {"address_readable", request->address_readable}, {"result", "unknown"}}, luban::journal::Kind::Net);
                }
                (void)luban::platform::net_notify::complete(fd, request->id, allowed);
            }
        });
    };
    ready(true);

    std::vector<Joiner> joiners;
    std::vector<Brokered> brokered;
    std::int64_t next_id = 1;
    std::optional<os::process::exit_status> status;
    bool control_open = true;
    bool timed_out = false;
    bool root_failed = false;
    bool notices_given = false;
    std::optional<std::chrono::steady_clock::time_point> kill_at;
    std::optional<std::chrono::steady_clock::time_point> gateway_lost_at;
    std::optional<std::chrono::steady_clock::time_point> drained_by;
    const auto deadline = L.timeout ? std::optional(started + *L.timeout) : std::nullopt;

    auto tell_init = [&](const nlohmann::json& j, std::span<const ch::stream* const> streams = {}) {
        return control_open && wire::send(sandbox->channel(), j, streams);
    };
    auto finish_joiner = [&](Joiner& c, nlohmann::json reply) {
        if (c.timed_out) reply = {{"exit", kExitTimeout}, {"timeout", true}};
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - c.started).count();
        nlohmann::json ev{{"event", "exec-end"}, {"session", info.id}, {"exec", *c.exec_id},
                          {"program", c.argv0}, {"ms", ms}};
        for (auto k : {"exit", "signal", "error", "timeout"})
            if (reply.contains(k)) ev[k] = reply[k];
        if (!audit(ev, luban::journal::Kind::Ops))
            reply = {{"error", "E_AUDIT_WRITE: session ended"}, {"phase", "setup"}};
        wire::send(*c.peer, reply);
        c.peer.reset();   // the joiner's reader ends when the joiner closes its end
    };
    auto end_brokered = [&](Brokered& b, bool outright) {
        if (!b.running) return;
        if (b.command) { if (outright) b.command->kill(); else b.command->terminate(); }
        else if (b.pty_pid > 0) luban::platform::send_signal_group(b.pty_pid, outright ? sig::kill : sig::hangup);
    };

    auto start_brokered = [&](Brokered& b, wire::Message& m) {
        std::vector<std::string> argv;
        for (auto& a : m.json.value("argv", nlohmann::json::array()))
            if (a.is_string()) argv.push_back(a.get<std::string>());
        if (argv.empty() || m.streams.size() != 3) {
            wire::send(*b.peer, {{"exit", broker::kExitPermission}, {"error", "malformed request"}});
            b.peer.reset();
            return;
        }
        // The decision that counts (broker::judge): the same function the client ran, with the
        // policy as the supervisor read it at start.
        auto verdict = broker::judge(home, *L.broker_policy, L.instance, argv, "outside the sandbox");
        auto ev = verdict.event;
        ev["session"] = info.id;
        if (!verdict.run) {
            audit(ev, luban::journal::Kind::Perm);
            nlohmann::json reply{{"exit", verdict.exit}, {"error", verdict.error}, {"hint", verdict.hint}};
            if (!verdict.request.empty()) reply["request"] = verdict.request;
            wire::send(*b.peer, reply);
            b.peer.reset();
            return;
        }
        if (!audit(ev, luban::journal::Kind::Perm)) {
            wire::send(*b.peer, {{"exit", kExitSetup}, {"error", "E_AUDIT_WRITE: session ended"}});
            b.peer.reset();
            return;
        }
        auto full = L.broker_exe;
        full.insert(full.end(), argv.begin(), argv.end());
        auto env = L.broker_env;
        env.erase("XLINGS_NON_INTERACTIVE");
        // From the home: a directory that is a home ends the project search, so the session
        // owner's cwd (a project, perhaps) never becomes the scope this runs in.
        const auto cwd = env.contains("XLINGS_HOME") ? fs::path(env["XLINGS_HOME"]) : fs::path{};
        b.program = argv[0];
        // At a terminal the command asks as it would on the host -- the plan, then "Proceed?" --
        // and Ctrl-C ends it: it runs on a terminal made here, relayed to the caller's (design
        // 2026-10-16 L §4). Without one it is non-interactive, and a command that would ask says
        // which flag answers it.
        if (m.json.value("tty", false)) {
            const int in = luban::platform::descriptor_of(m.streams[0]);
            const int out = luban::platform::descriptor_of(m.streams[1]);
            auto pty = luban::platform::open_pty(in);
            const int bp = pty ? luban::platform::fork_process() : -1;
            if (bp == 0) {
                luban::platform::reset_signals();
                // A session of its own, on its own terminal, never on the caller's (whose
                // foreground is the caller's job inside).
                luban::platform::new_session();
                std::error_code cec;
                if (!cwd.empty()) fs::current_path(cwd, cec);
                luban::platform::close_fd((*pty)[0]);
                const int slave[3] = {(*pty)[1], (*pty)[1], (*pty)[1]};
                luban::platform::redirect_stdio(slave);
                (void)luban::platform::take_controlling_terminal();
                (void)luban::platform::exec_path(full, env);
                luban::platform::exit_now(kExitCannotRun);
            }
            if (pty) luban::platform::close_fd((*pty)[1]);
            if (bp <= 0) {
                if (pty) luban::platform::close_fd((*pty)[0]);
                wire::send(*b.peer, {{"exit", kExitSetup}, {"error", "the broker could not start it"}});
                b.peer.reset();
                return;
            }
            b.pty_pid = bp;
            b.relay = std::make_shared<std::atomic<bool>>(false);
            auto streams = std::make_shared<std::vector<ch::stream>>(std::move(m.streams));
            std::thread([master = (*pty)[0], in, out, streams, done = b.relay] {
                luban::platform::relay_terminal(master, in, out);
                luban::platform::close_fd(master);
                done->store(true);
            }).detach();
            std::thread([shared, who = b.who, bp] {
                const auto st = luban::platform::wait_process(bp, true);
                os::process::exit_status s{};
                if (st) s = st->exited ? os::process::exit_status{.code = st->code}
                                       : os::process::exit_status{.code = st->signal, .by_environment = true};
                shared->queue.push({.kind = Kind::BrokeredEnded, .who = who, .status = s});
            }).detach();
        } else {
            os::process::spawn_options o;
            o.program = full.front();
            o.args.assign(full.begin() + 1, full.end());
            o.clear_env = true;
            for (const auto& [k, v] : env) o.env.emplace_back(k, v);
            o.cwd = cwd;
            o.in_stream = &m.streams[0];
            o.out_stream = &m.streams[1];
            o.err_stream = &m.streams[2];
            o.own_unit = true;
            // Without a controlling terminal, unless one is among the caller's streams (refused
            // so): then in its own unit.
            o.no_terminal = true;
            auto command = os::process::process::spawn(o);
            if (!command && command.error().code == os::errc::invalid) {
                o.no_terminal = false;
                command = os::process::process::spawn(o);
            }
            if (!command) {
                wire::send(*b.peer, {{"exit", kExitSetup}, {"error", "the broker could not start it: " + command.error().message()}});
                b.peer.reset();
                return;
            }
            b.command = std::make_shared<os::process::process>(std::move(*command));
            std::thread([shared, who = b.who, command = b.command] {
                const auto st = command->wait();
                shared->queue.push({.kind = Kind::BrokeredEnded, .who = who,
                                    .status = st ? *st : os::process::exit_status{.code = kExitSetup}});
            }).detach();
        }
        b.running = true;
        wire::send(*b.peer, {{"started", true}});
    };

    while (true) {
        if (audit_failed.load() || root_failed) break;
        if (status && (!control_open || (drained_by && std::chrono::steady_clock::now() >= *drained_by))) break;
        for (int s : luban::platform::pending_signals())
            if ((s == sig::terminate || s == sig::hangup) && !status) sandbox->backend().terminate();

        const auto now = std::chrono::steady_clock::now();
        if (deadline && !timed_out && !status && now >= *deadline) {
            timed_out = true;
            sandbox->backend().terminate();
            kill_at = now + std::chrono::seconds(2);
            audit({{"event", "session-timeout"}, {"session", info.id}});
        }
        if (kill_at && !status && now >= *kill_at) {
            sandbox->backend().kill();
            kill_at.reset();
        }
        if (gateway_lost_at && !status && now >= *gateway_lost_at + std::chrono::seconds(1)) {
            audit({{"event", "proxy-gateway-lost"}, {"session", info.id}}, luban::journal::Kind::Net);
            sandbox->backend().kill();
            gateway_lost_at.reset();
        }
        for (auto& c : joiners) {
            if (c.peer && c.exec_id && c.deadline && !c.timed_out && now >= *c.deadline) {
                c.timed_out = true;
                tell_init({{"op", "kill"}, {"id", *c.exec_id}});
            }
        }

        auto event = shared->queue.pop(std::chrono::milliseconds(200));
        if (!event) continue;
        switch (event->kind) {
        case Kind::SandboxEnded:
            status = event->status;
            // What session-init said before it went is drained, for a second at most.
            drained_by = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            break;
        case Kind::GatewayLost:
            if (!status) gateway_lost_at = std::chrono::steady_clock::now();
            break;
        case Kind::ControlGone:
            control_open = false;
            break;
        case Kind::Control: {
            auto& m = event->message;
            const auto op = m.json.value("op", "");
            if (op == "root-mount-context") {
                report("duplicate root namespace context refused");
                root_failed = true;
                break;
            }
            if (op == "net-listener" || op == "exec-listener") {
                if (m.streams.size() == 1 && !notices_given) {
                    notices_given = true;
                    start_notices(std::move(m.streams.front()));
                } else {
                    (void)audit({{"event", "audit-trace-unavailable"}, {"session", info.id},
                        {"reason", m.json.value("reason", "invalid notification listener handoff")}});
                    report("required syscall audit listener is unavailable");
                    sandbox->backend().kill();
                }
                break;
            }
            if (op == "main-ended") {
                raw.reset();   // the mode this terminal had comes back
                break;
            }
            const auto id = m.json.value("id", std::int64_t{0});
            auto it = std::ranges::find_if(joiners, [&](const Joiner& c) { return c.peer && c.exec_id == id; });
            if (it == joiners.end()) break;
            if (m.json.contains("started")) wire::send(*it->peer, {{"started", true}});
            else finish_joiner(*it, m.json);
            break;
        }
        case Kind::Arrived:
            if (event->from == From::Joiner) joiners.push_back({.who = event->who, .peer = event->peer});
            else brokered.push_back({.who = event->who, .peer = event->peer});
            break;
        case Kind::Gone:
            if (event->from == From::Joiner) {
                auto it = std::ranges::find(joiners, event->who, &Joiner::who);
                if (it == joiners.end()) break;
                // The joiner went away: what it started goes too.
                if (it->peer && it->exec_id) tell_init({{"op", "kill"}, {"id", *it->exec_id}});
                joiners.erase(it);
            } else {
                auto it = std::ranges::find(brokered, event->who, &Brokered::who);
                if (it == brokered.end()) break;
                // Nothing more is expected from a caller whose command runs: this is its hang-up,
                // and the command ends with it.
                if (it->running && !it->caller_gone) {
                    it->caller_gone = true;
                    end_brokered(*it, false);
                    audit({{"event", "broker-caller-gone"}, {"session", info.id}, {"program", it->program}},
                          luban::journal::Kind::Perm);
                } else if (!it->running) {
                    brokered.erase(it);
                }
            }
            break;
        case Kind::BrokeredEnded: {
            auto it = std::ranges::find(brokered, event->who, &Brokered::who);
            if (it == brokered.end()) break;
            it->running = false;
            int code = event->status.shell_code();
            if (it->relay) {
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                while (!it->relay->load() && std::chrono::steady_clock::now() < until)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            std::string refreshError;
            if (code == 0 && L.refresh_root) {
                try {
                    if (auto refreshed = L.refresh_root(rootContext.descriptors); !refreshed)
                        refreshError = refreshed.error();
                } catch (const std::exception& error) {
                    refreshError = error.what();
                } catch (...) {
                    refreshError = "owner root refresh failed";
                }
                if (!refreshError.empty()) {
                    code = kExitSetup;
                    root_failed = true;
                    report("root refresh refused: " + refreshError);
                    (void)audit({{"event", "root-refresh-failed"}, {"session", info.id},
                                 {"reason", refreshError}}, luban::journal::Kind::Ops);
                } else {
                    (void)audit({{"event", "root-refresh-done"}, {"session", info.id}}, luban::journal::Kind::Ops);
                }
            }
            const bool recorded = audit({{"event", "broker-done"}, {"session", info.id},
                                         {"program", it->program}, {"exit", code}}, luban::journal::Kind::Perm);
            auto reply = recorded ? nlohmann::json{{"exit", code}}
                                  : nlohmann::json{{"exit", kExitSetup}, {"error", "E_AUDIT_WRITE: session ended"}};
            if (!refreshError.empty()) reply["error"] = refreshError;
            if (!it->caller_gone && it->peer) wire::send(*it->peer, reply);
            brokered.erase(it);
            break;
        }
        case Kind::Said: {
            if (event->from == From::Caller) {
                auto it = std::ranges::find(brokered, event->who, &Brokered::who);
                if (it == brokered.end() || it->running || !it->peer) break;   // one request a caller
                start_brokered(*it, event->message);
                break;
            }
            auto it = std::ranges::find(joiners, event->who, &Joiner::who);
            if (it == joiners.end() || !it->peer) break;
            auto& m = event->message;
            const auto op = m.json.value("op", "");
            if (op == "ping") {
                wire::send(*it->peer, to_json(info));
            } else if (op == "stop") {
                audit({{"event", "session-stop-requested"}, {"session", info.id}});
                if (!status) sandbox->backend().terminate();
                wire::send(*it->peer, {{"ok", true}});
            } else if (op == "end" && it->exec_id) {
                tell_init({{"op", "end"}, {"id", *it->exec_id}});
            } else if (op == "exec" && !it->exec_id && control_open) {
                auto argv_j = m.json.value("argv", nlohmann::json::array());
                if (!argv_j.is_array() || argv_j.empty() || m.streams.size() != 3) {
                    wire::send(*it->peer, {{"error", "malformed exec request"}, {"phase", "setup"}});
                    break;
                }
                auto env = joined_env(L.exec_env, m.json, L.env_pass);
                std::string cwd = m.json.value("cwd", "");
                if (cwd.empty()) cwd = L.default_cwd;
                const auto id = next_id++;
                it->exec_id = id;
                it->started = std::chrono::steady_clock::now();
                it->argv0 = argv_j[0].is_string() ? argv_j[0].get<std::string>() : "";
                if (auto t = m.json.value("timeout_ms", 0LL); t > 0)
                    it->deadline = it->started + std::chrono::milliseconds(t);
                nlohmann::json ev{{"event", "exec"}, {"session", info.id}, {"exec", id},
                                  {"program", it->argv0}, {"argc", argv_j.size()}, {"cwd", cwd},
                                  {"tty", m.json.value("tty", false)}};
                ev["env"] = nlohmann::json::array();
                for (auto& [k, v] : env) ev["env"].push_back(k);   // names, never values
                if (!audit(ev, luban::journal::Kind::Ops)) {
                    wire::send(*it->peer, {{"error", "E_AUDIT_WRITE: session ended"}, {"phase", "setup"}});
                    it->peer.reset();
                    break;
                }
                const ch::stream* streams[] = {&m.streams[0], &m.streams[1], &m.streams[2]};
                tell_init({{"op", "exec"}, {"id", id}, {"argv", argv_j}, {"env", env},
                           {"cwd", cwd}, {"tty", m.json.value("tty", false)}}, streams);
            } else {
                wire::send(*it->peer, {{"error", "unsupported request"}, {"phase", "setup"}});
            }
            break;
        }
        }
    }

    // The end: nobody is admitted any more, what runs is told, the names go.
    shared->closing.store(true);
    wake(sessions_held);
    wake(brokers);
    for (auto& c : joiners)
        if (c.peer && c.exec_id) wire::send(*c.peer, {{"error", "the session ended"}, {"phase", "setup"}});
    joiners.clear();
    relayer = {};
    notices = {};
    if (proxyRelay) proxyRelay->stop();
    // What changed in the host paths mapped read-write (design §22, fs).
    for (const auto& root : L.rw_paths) {
        auto [files, truncated] = changed_since(root, fs_since, 200);
        if (files.empty()) continue;
        audit({{"event", "changed"}, {"session", info.id}, {"mount", root},
               {"count", files.size()}, {"truncated", truncated}, {"files", files}}, luban::journal::Kind::Fs);
    }
    std::error_code ec;
    fs::remove(wire::info_path(home, L.instance), ec);
    const bool failed = audit_failed.load() || root_failed;
    for (auto& b : brokered) {
        if (failed) end_brokered(b, true);
        if (b.command) (void)b.command->wait();
        else if (b.pty_pid > 0 && b.running) (void)luban::platform::wait_process(b.pty_pid, true);
    }
    brokered.clear();
    if (!status) {
        sandbox->backend().kill();
        if (auto st = sandbox->backend().wait()) status = *st;
    }
    raw.reset();
    const int code = failed ? kExitSetup : timed_out ? kExitTimeout : status ? status->shell_code() : kExitSetup;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - started).count();
    audit({{"event", "session-end"}, {"session", info.id}, {"exit", code}, {"ms", ms}});
    return code;
}

namespace {

// The instance's run directory, the session-init's environment and the session's Info; nothing
// when the instance has a session already.
std::optional<Info> prepared_(const luban::subos::HomeView& home, Launch& L) {
    std::error_code ec;
    fs::create_directories(home.run_dir(L.instance), ec);
    fs::permissions(home.run_dir(L.instance), fs::perms::owner_all, fs::perm_options::replace, ec);
    if (find(home, L.instance)) {
        report(std::format("'{}' already has a session", L.instance));
        return std::nullopt;
    }
    L.env[std::string(kTtlEnv)] = std::to_string(L.ttl);
    if (L.refresh_root) L.env[std::string(kRootViewEnv)] = "1";
    else L.env.erase(std::string(kRootViewEnv));
    if (L.trace_exec) L.env["XLINGS_SESSION_TRACE"] = "1";
    if (L.trace_net) L.env["XLINGS_SESSION_NET_TRACE"] = "1";
    return Info{ .instance = L.instance, .id = new_id(), .supervisor_pid = luban::platform::get_pid(),
                 .started = luban::journal::utc_now(), .backend = L.backend, .digest = L.digest,
                 .ttl = L.ttl, .detached = L.detached, .persist = L.persist.empty() ? std::string("all") : L.persist };
}

}  // namespace

int supervise_here(const luban::subos::HomeView& home, Launch L, std::function<void(bool)> ready) {
    if constexpr (!kSessions) return kExitSetup;
    auto info = prepared_(home, L);
    if (!info) {
        ready(false);
        return kExitSetup;
    }
    return supervise(home, L, *info, ready);
}

int host(const luban::subos::HomeView& home, Launch L) {
    if constexpr (!kSessions) return kExitSetup;
    std::error_code ec;
    auto prepared = prepared_(home, L);
    if (!prepared) return kExitSetup;
    auto& info = *prepared;

    if (!L.detached) {
        // Whatever ends the session -- a killed sandbox included -- the caller's terminal is left
        // as it was found.
        auto kept = os::terminal::kept_mode::keep();   // nothing to keep off a terminal
        return supervise(home, L, info, [](bool) {});
    }

    // Detached: a supervisor that outlives this command, a program of its own (S3c): no terminal,
    // nothing to read but the channel at its input, which hands it the Launch; its output is the
    // instance's session log. It says once whether the session started; a channel closed without
    // the word, or no word in time, means it never did.
    auto ends = ch::endpoint::pair();
    if (!ends) {
        report(std::format("cannot reach a supervisor: {}", ends.error().message()));
        return kExitSetup;
    }
    auto& [mine, theirs] = *ends;
    const auto log = home.logs_dir(L.instance) / "session.log";
    fs::create_directories(log.parent_path(), ec);
    const auto output = luban::platform::stream_of_descriptor(luban::platform::open_for_append(log));
    os::process::spawn_options o;
    o.program = luban::platform::get_executable_path();
    o.args = {"__session-supervise"};
    luban::platform_impl::with_live_environment(o);
    o.input_channel = &theirs;
    if (output) o.out_stream = o.err_stream = &output;
    else o.out = o.err = os::process::stdio::null;
    o.no_terminal = true;
    auto started = os::process::process::spawn(o);
    if (!started && (started.error().code == os::errc::invalid || started.error().code == os::errc::not_supported)) {
        o.no_terminal = false;
        started = os::process::process::spawn(o);
    }
    theirs.close();
    if (!started) {
        report(std::format("cannot start the session's supervisor: {}", started.error().message()));
        return kExitSetup;
    }
    auto supervisor = std::move(*started);
    nlohmann::json handed = {{"launch", to_json(L)}, {"info", to_json(info)}};
    if (!wire::send_whole(mine, handed)) {
        supervisor.kill();
        (void)supervisor.wait();
        return kExitSetup;
    }
    auto word = std::async(std::launch::async, [&mine] { return wire::receive(mine); });
    if (word.wait_for(std::chrono::seconds(15)) != std::future_status::ready) {
        supervisor.kill();
        (void)supervisor.wait();
        (void)word.get();
        return kExitSetup;
    }
    const auto said = word.get();
    if (!said || !said->json.value("ready", false)) {
        (void)supervisor.wait_for(std::chrono::seconds(5));
        return kExitSetup;
    }
    supervisor.detach();
    return 0;
}

int supervise_started(const luban::subos::HomeView& home,
                      const std::function<std::expected<void, std::string>(Launch&)>& take_over) {
    if constexpr (!kSessions) return kExitSetup;
    auto in = ch::endpoint::from_input();
    if (!in) {
        report(std::format("__session-supervise: no channel at its input ({})", in.error().message()));
        return kExitSetup;
    }
    auto caller = std::make_shared<ch::endpoint>(std::move(*in));
    auto handed = wire::receive_whole(*caller);
    if (!handed) return kExitSetup;
    auto L = launch_from_json(handed->value("launch", nlohmann::json()));
    if (!L) {
        report(L.error());
        return kExitSetup;
    }
    if (auto taken = take_over(*L); !taken) {
        report(taken.error());
        return kExitSetup;
    }
    auto info = info_from_json(handed->value("info", nlohmann::json::object()));
    info.supervisor_pid = luban::platform::get_pid();
    return supervise(home, *L, info, [caller](bool ok) {
        (void)wire::send(*caller, {{"ready", ok}});
        caller->close();
    });
}

}  // namespace xlings::subos::session
