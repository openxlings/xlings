// xlings.platform.worker, what every target shares: the start through luban.subos.confine and the framed
// exchange over the two pipes the worker is handed (session family design C1, S2b). What a system
// alone does (the trace, the captured output, the recipe logs) is in its host unit.
module xlings.platform.worker;
import std;
import mcpplibs.os;
import luban.subos.confine;
import xlings.platform;

namespace xlings::platform::worker {

namespace os = mcpplibs::os;

namespace {

constexpr std::size_t kMessageLimit = std::size_t{64} << 20;

bool read_exact(os::channel::stream& from, std::string& into, std::size_t size) {
    into.clear();
    while (into.size() < size) {
        auto got = from.read(size - into.size());
        if (!got || got->empty()) return false;
        into += *got;
    }
    return true;
}

std::expected<std::string, std::string> read_frame(os::channel::stream& from) {
    std::string header;
    if (!read_exact(from, header, 4)) return std::unexpected("Lua worker control channel closed");
    std::size_t size = 0;
    for (int i = 0; i < 4; ++i) size |= static_cast<std::size_t>(static_cast<unsigned char>(header[i])) << (i * 8);
    if (size > kMessageLimit) return std::unexpected("Lua worker message exceeds limit");
    std::string message;
    if (!read_exact(from, message, size)) return std::unexpected("Lua worker response truncated");
    return message;
}

bool write_frame(os::channel::stream& to, std::string_view message) {
    if (message.size() > kMessageLimit) return false;
    std::string framed(4, '\0');
    for (int i = 0; i < 4; ++i) framed[i] = static_cast<char>(message.size() >> (i * 8));
    framed += message;
    return static_cast<bool>(to.write(framed));
}

}  // namespace

std::expected<Exchange, std::string> arrive() {
    auto arrived = luban::subos::confine::arrive();
    if (!arrived) return std::unexpected(arrived.error());
    if (arrived->streams.size() < 2) return std::unexpected("the worker was not handed its exchange");
    Exchange e{std::move(arrived->channel), std::move(arrived->streams[0]), std::move(arrived->streams[1]), std::nullopt};
    if (arrived->streams.size() > 2) e.bridge = std::move(arrived->streams[2]);
    return e;
}

std::expected<std::string, std::string> receive(Exchange& e) { return read_frame(e.requests); }

bool send(Exchange& e, std::string_view message) { return write_frame(e.answers, message); }

struct Process::State {
    std::optional<luban::subos::confine::Started> started;
    os::channel::stream requests, answers;   // this side's ends: written, read
    std::optional<os::channel::stream> listener;   // the trace the worker handed back
    int proxy_bridge{-1};
    std::atomic<bool> stopping{false};
    std::thread observer;
    ~State() {
        stopping.store(true);
        if (observer.joinable()) observer.join();
        requests.close();
        answers.close();
        platform::close_fd(proxy_bridge);
        started.reset();   // the worker's unit ends
    }
};

Process::Process(std::unique_ptr<State> s) : state_(std::move(s)) {}
Process::Process(Process&&) noexcept = default;
Process& Process::operator=(Process&&) noexcept = default;
Process::~Process() = default;

std::expected<Process, std::string> Process::launch(const std::vector<std::string>& argv,
                                                    const std::map<std::string, std::string>& env,
                                                    const Network& network, const Trace& trace) {
    if (argv.empty()) return std::unexpected("empty Lua worker command");
    auto state = std::make_unique<State>();
    auto request = os::channel::stream::pipe(), answer = os::channel::stream::pipe();
    if (!request || !answer) return std::unexpected("cannot create the Lua worker's exchange");
    luban::subos::confine::Start s;
    s.argv = argv;
    for (const auto& [k, v] : env) s.env.emplace_back(k, v);
    if (!network.pasta.empty()) s.nat = luban::subos::confine::Nat{network.pasta};
    s.carry_streams.push_back(std::move(request->first));    // the worker reads requests here
    s.carry_streams.push_back(std::move(answer->second));    // and writes its answers here
    state->requests = std::move(request->second);
    state->answers = std::move(answer->first);
    if constexpr (platform::is_linux) {
        if (network.proxy) {
            if (!network.accept_client || !network.relay_tick || !network.relay_fds)
                return std::unexpected("proxy worker relay is unavailable");
            auto bridge = platform::unix_pair();
            if (!bridge) return std::unexpected("proxy worker relay is unavailable");
            state->proxy_bridge = (*bridge)[0];
            s.carry_streams.push_back(os::channel::stream::adopt(static_cast<std::uintptr_t>((*bridge)[1])));
        }
    } else if (network.proxy) {
        return std::unexpected("proxy worker relay is unavailable");
    }
    auto started = luban::subos::confine::start(std::move(s));
    if (!started) return std::unexpected("cannot start the Lua worker: " + started.error());
    state->started.emplace(std::move(*started));
    if constexpr (platform::is_linux) {
        if (trace.enabled) {
            // The worker hands its trace back first, or ends (its channel closes).
            auto handed = state->started->channel().receive();
            if (!handed || handed->bytes != "trace-listeners" || handed->streams.size() != 1)
                return std::unexpected("Lua worker could not install its required exec audit filter");
            state->listener = std::move(handed->streams.front());
        }
        if (state->listener || state->proxy_bridge >= 0) {
            auto* owned = state.get();
            owned->observer = std::thread([owned, audit = trace.audit, net_audit = trace.net_audit, network] {
                const int listener = owned->listener ? static_cast<int>(owned->listener->handle()) : -1;
                while (!owned->stopping.load()) {
                    std::vector<platform::PollFd> pending;
                    if (listener >= 0) pending.push_back({listener});
                    if (owned->proxy_bridge >= 0) pending.push_back({owned->proxy_bridge});
                    if (network.proxy) {
                        auto relay = network.relay_fds();
                        pending.insert(pending.end(), relay.begin(), relay.end());
                    }
                    platform::poll_fds(pending, 100);
                    for (const auto& event : pending) {
                        if (!event.readable) continue;
                        if (event.fd == listener) {
                            auto notification = platform::net_notify::next(listener);
                            if (!notification) continue;
                            bool allowed = false;
                            try {
                                if (notification->kind == platform::net_notify::Kind::Exec)
                                    allowed = audit && audit(notification->pid, notification->execPath);
                                else
                                    allowed = net_audit && net_audit(*notification);
                            } catch (...) {
                            }
                            (void)platform::net_notify::complete(listener, notification->id, allowed);
                            if (!allowed) {
                                // A refused step ends the worker whole (its unit).
                                owned->started->backend().end_unit();
                                owned->stopping.store(true);
                                break;
                            }
                        } else if (event.fd == owned->proxy_bridge) {
                            auto client = platform::receive_message(owned->proxy_bridge);
                            if (!client) continue;
                            if (client->data == "proxy-client" && client->fds.size() == 1)
                                (void)network.accept_client(client->fds.front());
                            else
                                for (int fd : client->fds) platform::close_fd(fd);
                        }
                    }
                    if (network.proxy) network.relay_tick();
                }
            });
        }
    }
    return Process(std::move(state));
}

std::pair<os::channel::stream, os::channel::stream> Process::release_exchange() {
    return {std::move(state_->requests), std::move(state_->answers)};
}

Process Process::adopt(os::channel::stream requests, os::channel::stream answers) {
    auto state = std::make_unique<State>();
    state->requests = std::move(requests);
    state->answers = std::move(answers);
    return Process(std::move(state));
}

bool Process::ended() {
    if (!state_ || !state_->started) return true;
    auto status = state_->started->backend().try_wait();
    return !status || status->has_value();
}

std::expected<std::string, std::string> Process::exchange(std::string_view message) {
    if (!state_) return std::unexpected("Lua worker process unavailable");
    if (!write_frame(state_->requests, message)) return std::unexpected("cannot write Lua worker request");
    return read_frame(state_->answers);
}

}  // namespace xlings::platform::worker
