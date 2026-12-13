// A session seen from outside it: whether one runs, a command joining it, a request to end it
// (session family design §2a, S4). The supervisor (supervisor.cpp) and session-init (init.cpp)
// are the other two programs; they speak over mcpplibs.os channels (xlings.subos.session.wire).
module xlings.subos.session;

import std;
import mcpplibs.os;
import nlohmann.json;
import luban.journal;
import luban.platform;
import luban.subos.door;
import luban.subos.home_view;
import luban.subos.policy;
import xlings.subos.session.wire;

namespace xlings::subos::session {

namespace {

namespace os = mcpplibs::os;
namespace ch = mcpplibs::os::channel;
namespace sig = luban::platform::sig;

constexpr bool kSessions = luban::platform::is_linux || luban::platform::is_macos;

bool env_allowed(std::string_view name, const std::vector<std::string>& pass) {
    for (const auto& p : pass) {
        if (!p.empty() && p.back() == '*') {
            if (name.starts_with(std::string_view(p).substr(0, p.size() - 1))) return true;
        } else if (name == p) {
            return true;
        }
    }
    return false;
}

// The supervisor of a live session, at the name it listens at; errc::not_found where nobody listens
// there (none runs, or one started by an xlings before 2026.12: `compat`).
std::expected<ch::endpoint, os::errc> reach(const luban::subos::HomeView& home, std::string_view instance) {
    auto peer = ch::endpoint::connect(home.run_dir(instance), wire::kSessionName);
    if (!peer) return std::unexpected(peer.error().code);
    return std::move(*peer);
}

// ── COMPAT: 2027.4 -- a supervisor started by an xlings before 2026.12 ─────────
//
// A session outlives an update of the xlings that started it (`self update` while it runs): its
// supervisor listens on a local socket (exec.sock) and takes one JSON object a datagram with
// descriptors attached. A client that finds nobody at the new name speaks that way. Native builds
// only: an image never meets such a supervisor.
namespace compat {

struct Msg {
    nlohmann::json json;
    std::vector<int> fds;
};

bool send_msg(int sock, const nlohmann::json& j, std::span<const int> fds = {}) {
    return luban::platform::send_message(sock, j.dump(), fds);
}

std::optional<Msg> recv_msg(int sock) {
    auto m = luban::platform::receive_message(sock);
    if (!m) return std::nullopt;
    Msg out{nlohmann::json::parse(m->data, nullptr, false), std::move(m->fds)};
    if (out.json.is_discarded() || !out.json.is_object()) {
        luban::platform::close_fds(out.fds);
        out.json = nlohmann::json::object();
    }
    return out;
}

bool answers(const luban::subos::HomeView& home, std::string_view instance) {
    if constexpr (os::is_openkal) return false;
    const int fd = luban::platform::unix_connect(wire::compat_socket(home, instance));
    if (fd < 0) return false;
    luban::platform::close_fd(fd);
    return true;
}

ExecResult join(const luban::subos::HomeView& home, std::string_view instance, const ExecRequest& r) {
    if constexpr (os::is_openkal) return {kExitSetup, "setup", "no running session for '" + std::string(instance) + "'"};
    const int fd = luban::platform::unix_connect(wire::compat_socket(home, instance));
    if (fd < 0) return {kExitSetup, "setup", "no running session for '" + std::string(instance) + "'"};
    std::optional<os::terminal::raw_mode> raw;
    if (r.tty)
        if (auto entered = os::terminal::raw_mode::enter({.pass_output = true})) raw.emplace(std::move(*entered));
    nlohmann::json req{{"op", "exec"}, {"argv", r.argv}, {"env", r.env}, {"cwd", r.cwd}, {"tty", r.tty}};
    if (!r.shell.empty()) req["shell"] = r.shell;
    if (r.timeout) req["timeout_ms"] = r.timeout->count();
    const int stdio[3] = {0, 1, 2};
    if (!send_msg(fd, req, stdio)) {
        luban::platform::close_fd(fd);
        return {kExitSetup, "setup", "could not reach the session"};
    }
    // Ctrl-C and friends belong to the command, not to this client.
    const int signal_fd = luban::platform::route_signals({sig::interrupt, sig::terminate, sig::hangup, sig::quit}, {sig::pipe});
    ExecResult result{kExitSetup, "setup", "the session ended"};
    while (true) {
        luban::platform::PollFd p[2] = {{fd}, {signal_fd}};
        luban::platform::poll_fds(p, -1);
        for (int s : luban::platform::pending_signals()) send_msg(fd, {{"op", "signal"}, {"sig", s}});
        if (!p[0].readable && !p[0].closed) continue;
        auto m = recv_msg(fd);
        if (!m) break;
        luban::platform::close_fds(m->fds);
        const auto& j = m->json;
        if (j.contains("started")) continue;
        if (j.contains("exit")) {
            result = {j["exit"].get<int>(), "", ""};
        } else if (j.contains("signal")) {
            result = {128 + j["signal"].get<int>(), "", ""};
        } else if (j.contains("error")) {
            const int e = j.value("errno", 0);
            const int code = luban::platform::is_not_found(e) ? kExitNotFound
                           : luban::platform::is_not_executable(e) ? kExitCannotRun : kExitSetup;
            result = {code, code == kExitSetup ? "setup" : "exec", j.value("error", "")};
        }
        break;
    }
    luban::platform::close_fd(fd);
    return result;
}

void stop(const luban::subos::HomeView& home, std::string_view instance) {
    if constexpr (os::is_openkal) return;
    if (const int fd = luban::platform::unix_connect(wire::compat_socket(home, instance)); fd >= 0) {
        send_msg(fd, {{"op", "stop"}});
        luban::platform::PollFd p{fd};
        luban::platform::poll_fds(std::span(&p, 1), 5000);
        luban::platform::close_fd(fd);
    }
}

}  // namespace compat

}  // namespace

nlohmann::json to_json(const Info& i) {
    return {{"instance", i.instance}, {"id", i.id}, {"supervisor_pid", i.supervisor_pid},
            {"sandbox_pid", i.sandbox_pid}, {"started", i.started}, {"backend", i.backend},
            {"digest", i.digest}, {"ttl", i.ttl}, {"detached", i.detached}, {"persist", i.persist}};
}

Info info_from_json(const nlohmann::json& j) {
    Info i;
    i.instance = j.value("instance", "");
    i.id = j.value("id", "");
    i.supervisor_pid = j.value("supervisor_pid", 0);
    i.sandbox_pid = j.value("sandbox_pid", 0);
    i.started = j.value("started", "");
    i.backend = j.value("backend", "");
    i.digest = j.value("digest", "");
    i.ttl = j.value("ttl", 0);
    i.detached = j.value("detached", false);
    i.persist = j.value("persist", std::string("all"));
    return i;
}

nlohmann::json to_json(const Launch& l) {
    nlohmann::json j = {{"instance", l.instance}, {"argv", l.argv}, {"env", l.env},
                        {"backend", l.backend}, {"digest", l.digest}, {"spec", l.spec},
                        {"audit_required", l.audit_required}, {"exec_env", l.exec_env},
                        {"env_pass", l.env_pass}, {"default_cwd", l.default_cwd}, {"ttl", l.ttl},
                        {"detached", l.detached}, {"persist", l.persist},
                        {"pasta", l.pasta},  // tool-ok: the Launch field's name
                        {"proxy_url", l.proxy_url}, {"trace_net", l.trace_net},
                        {"broker_exe", l.broker_exe}, {"broker_env", l.broker_env},
                        {"trace_exec", l.trace_exec}, {"rw_paths", l.rw_paths},
                        {"root_view", l.root_view}};
    if (l.timeout) j["timeout_ms"] = l.timeout->count();
    if (l.broker_policy) j["broker_policy"] = luban::subos::policy::to_handed(*l.broker_policy);
    return j;
}

std::expected<Launch, std::string> launch_from_json(const nlohmann::json& j) {
    if (!j.is_object()) return std::unexpected("the launch is not an object");
    try {
        Launch l;
        l.instance = j.at("instance").get<std::string>();
        l.argv = j.at("argv").get<std::vector<std::string>>();
        l.env = j.at("env").get<std::map<std::string, std::string>>();
        l.backend = j.at("backend").get<std::string>();
        l.digest = j.at("digest").get<std::string>();
        l.spec = j.at("spec");
        l.audit_required = j.at("audit_required").get<bool>();
        l.exec_env = j.at("exec_env").get<std::map<std::string, std::string>>();
        l.env_pass = j.at("env_pass").get<std::vector<std::string>>();
        l.default_cwd = j.at("default_cwd").get<std::string>();
        l.ttl = j.at("ttl").get<int>();
        l.detached = j.at("detached").get<bool>();
        l.persist = j.at("persist").get<std::string>();
        l.pasta = j.at("pasta").get<std::vector<std::string>>();  // tool-ok: the Launch field's name
        l.proxy_url = j.at("proxy_url").get<std::string>();
        l.trace_net = j.at("trace_net").get<bool>();
        l.broker_exe = j.at("broker_exe").get<std::vector<std::string>>();
        l.broker_env = j.at("broker_env").get<std::map<std::string, std::string>>();
        l.trace_exec = j.at("trace_exec").get<bool>();
        l.rw_paths = j.at("rw_paths").get<std::vector<std::string>>();
        l.root_view = j.value("root_view", nlohmann::json());
        if (auto t = j.find("timeout_ms"); t != j.end())
            l.timeout = std::chrono::milliseconds(t->get<std::int64_t>());
        if (auto p = j.find("broker_policy"); p != j.end()) {
            auto pol = luban::subos::policy::from_handed(*p);
            if (!pol) return std::unexpected("the broker's policy: " + pol.error());
            l.broker_policy = std::move(*pol);
        }
        return l;
    } catch (const std::exception& e) {
        return std::unexpected(std::string("the launch: ") + e.what());
    }
}

// ── discovery ────────────────────────────────────────────────────────

std::optional<Info> find(const luban::subos::HomeView& home, std::string_view instance) {
    if constexpr (!kSessions) return std::nullopt;
    auto ip = wire::info_path(home, instance);
    std::error_code ec;
    if (!fs::exists(ip, ec)) return std::nullopt;
    std::ifstream in(ip);
    auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    auto info = info_from_json(j);
    if (luban::platform::is_process_alive(info.supervisor_pid)) {
        // The pid could have been reused; the supervisor answering at its name is the proof.
        if (reach(home, instance) || compat::answers(home, instance)) return info;
    } else {
        fs::remove(ip, ec);
        fs::remove(wire::compat_socket(home, instance), ec);
    }
    return std::nullopt;
}

std::vector<Info> list(const luban::subos::HomeView& home) {
    std::vector<Info> out;
    auto root = home.run_root();
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return out;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != std::default_sentinel;
         it.increment(ec)) {
        if (auto i = find(home, it->path().filename().string())) out.push_back(*i);
    }
    std::ranges::sort(out, {}, &Info::instance);
    return out;
}

// ── joining ──────────────────────────────────────────────────────────

std::map<std::string, std::string> joined_env(const std::map<std::string, std::string>& session_env,
                                              const nlohmann::json& request, const std::vector<std::string>& pass) {
    auto env = session_env;
    const auto asked = request.value("env", nlohmann::json::object());
    for (auto e = asked.begin(); e != asked.end(); ++e)
        if (e.value().is_string() && env_allowed(e.key(), pass)) env[e.key()] = e.value().get<std::string>();
    // The joiner read the root's passwd now; the session's SHELL is the one it started with, and
    // the host's is not the root's.
    if (const auto shell = request.value("shell", std::string{}); shell.starts_with('/')) env["SHELL"] = shell;
    return env;
}

ExecResult join(const luban::subos::HomeView& home, std::string_view instance, const ExecRequest& r) {
    if constexpr (!kSessions)
        return {kExitSetup, "setup", "sessions are not implemented on this platform yet"};
    if (r.argv.empty()) return {kExitSetup, "setup", "no command"};
    auto reached = reach(home, instance);
    if (!reached) {
        if (reached.error() == os::errc::not_found) return compat::join(home, instance, r);
        return {kExitSetup, "setup", "no running session for '" + std::string(instance) + "'"};
    }
    auto peer = std::make_shared<ch::endpoint>(std::move(*reached));

    // An interactive command runs on a terminal the session makes for it (session-init); this
    // terminal only carries keystrokes to it, so it passes every byte as typed -- Ctrl-C included
    // -- until the command ends, and shows what comes back as written.
    std::optional<os::terminal::raw_mode> raw;
    if (r.tty)
        if (auto entered = os::terminal::raw_mode::enter({.pass_output = true})) raw.emplace(std::move(*entered));
    nlohmann::json req{{"op", "exec"}, {"argv", r.argv}, {"env", r.env}, {"cwd", r.cwd}, {"tty", r.tty}};
    if (!r.shell.empty()) req["shell"] = r.shell;
    if (r.timeout) req["timeout_ms"] = r.timeout->count();
    const auto in = ch::stream::standard(0), out = ch::stream::standard(1), err = ch::stream::standard(2);
    const ch::stream* handed[] = {&in, &out, &err};
    // A request to end this client (Ctrl-C where its input is no terminal, a closed window) is the
    // command's: it is asked to end, and this client waits for what that ends with (D36).
    if (!wire::send(*peer, req, handed)) return {kExitSetup, "setup", "could not reach the session"};
    std::stop_callback ask_to_end(os::interrupt::token(), [peer] { (void)wire::send(*peer, {{"op", "end"}}); });
    ExecResult result{kExitSetup, "setup", "the session ended"};
    while (auto m = wire::receive(*peer)) {
        const auto& j = m->json;
        if (j.contains("started")) continue;
        if (j.contains("exit")) {
            result = {j["exit"].get<int>(), "", ""};
        } else if (j.contains("signal")) {
            result = {128 + j["signal"].get<int>(), "", ""};
        } else if (j.contains("error")) {
            const int code = j.value("code", kExitSetup);
            result = {code, code == kExitSetup ? "setup" : "exec", j.value("error", "")};
        }
        break;
    }
    return result;
}

std::vector<std::string> in_private_network(const std::vector<std::string>& argv) {
    const auto ids = luban::subos::door::user_ids();
    std::vector<std::string> out{luban::platform::get_executable_path().string(), "__netns", std::to_string(ids.uid),
                                 std::to_string(ids.gid), "--"};
    out.insert(out.end(), argv.begin(), argv.end());
    return out;
}

bool stop(const luban::subos::HomeView& home, std::string_view instance) {
    auto info = find(home, instance);
    if (!info) return false;
    if (auto reached = reach(home, instance)) {
        // Asked, and the answer waited for a while: the supervisor answers at once, and one that
        // hangs is left to the end below.
        auto peer = std::make_shared<ch::endpoint>(std::move(*reached));
        if (wire::send(*peer, {{"op", "stop"}})) {
            auto answered = std::make_shared<std::promise<void>>();
            auto heard = answered->get_future();
            std::thread([peer, answered] { (void)wire::receive(*peer); answered->set_value(); }).detach();
            (void)heard.wait_for(std::chrono::seconds(5));
        }
    } else {
        compat::stop(home, instance);
    }
    using namespace std::chrono_literals;
    for (int i = 0; i < 100 && find(home, instance); ++i) std::this_thread::sleep_for(50ms);
    // Its sandbox ended outright, through the host door, when the supervisor did not end it.
    if (find(home, instance)) {
        (void)luban::subos::door::end_program(static_cast<std::uint64_t>(info->sandbox_pid), std::chrono::milliseconds(0));
        for (int i = 0; i < 40 && find(home, instance); ++i) std::this_thread::sleep_for(50ms);
    }
    return !find(home, instance);
}

}  // namespace xlings::subos::session
