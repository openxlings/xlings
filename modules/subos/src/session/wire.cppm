// What the session's programs say to one another (session family design §2a, S4): one JSON object
// a message, on mcpplibs.os channels, with the streams and channels it hands over. The supervisor
// listens at a name in the instance's run directory; a joiner and a broker's caller reach it there,
// session-init on the channel its start placed at its input (luban.subos.confine). Before 2026.12 the
// same conversations went over local sockets with descriptors attached; a supervisor started by
// an older xlings still speaks that way, and a client that finds nobody at the new name speaks it
// too (`compat`, COMPAT: 2027.4).
export module xlings.subos.session.wire;

import std;
import mcpplibs.os;
import nlohmann.json;
import luban.subos.home_view;

export namespace xlings::subos::session::wire {

namespace fs = std::filesystem;
namespace ch = mcpplibs::os::channel;

// The names a supervisor listens at, in the instance's run directory.
inline constexpr std::string_view kSessionName = "session";
inline constexpr std::string_view kBrokerName = "broker";
// Where a sandbox with a view of its own finds the broker's name (a bind of the run directory's).
inline constexpr std::string_view kBrokerDirInside = "/run/xlings";

// What session-init is told about its start, in its environment (none of them a number).
inline constexpr std::string_view kTtyEnv = "XLINGS_SESSION_TTY";            // the caller's input is a terminal
inline constexpr std::string_view kProxyEnv = "XLINGS_SESSION_PROXY";        // a gateway's bridge was carried

// The streams carried with the word that lets session-init go on, in this order: the caller's
// input, then (net=proxy) the gateway's bridge.
inline constexpr std::size_t kCarriedInput = 0;
inline constexpr std::size_t kCarriedBridge = 1;

struct Message {
    nlohmann::json json = nlohmann::json::object();
    std::vector<ch::stream> streams;
    std::vector<ch::endpoint> channels;
};

inline bool send(ch::endpoint& to, const nlohmann::json& j, std::span<const ch::stream* const> streams = {}) {
    return static_cast<bool>(to.send(j.dump(), {}, streams));
}

// The next message, or nullopt once the other end has gone. A message that is not a JSON object is
// taken as an empty one, and what came with it is let go.
inline std::optional<Message> receive(ch::endpoint& from) {
    auto m = from.receive();
    if (!m) return std::nullopt;
    Message out;
    auto j = nlohmann::json::parse(m->bytes, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return out;
    out.json = std::move(j);
    out.streams = std::move(m->streams);
    out.channels = std::move(m->channels);
    return out;
}

// A document larger than one message may be (a Launch with a root's view: `limits()` promises
// 4096 bytes): a first message says how many parts follow, each part a message of the text.
inline bool send_whole(ch::endpoint& to, const nlohmann::json& j) {
    const auto text = j.dump();
    std::size_t part = 4096;
    if (auto l = ch::limits(); l && l->bytes > part) part = std::min<std::size_t>(l->bytes / 2, 64 * 1024);
    const auto parts = (text.size() + part - 1) / part;
    if (!send(to, nlohmann::json{{"parts", parts}})) return false;
    for (std::size_t at = 0; at < text.size(); at += part)
        if (!to.send(std::string_view(text).substr(at, part))) return false;
    return true;
}

// The document `send_whole` sent, or nullopt once the other end has gone or it was not one.
inline std::optional<nlohmann::json> receive_whole(ch::endpoint& from) {
    auto head = receive(from);
    if (!head || !head->json.contains("parts")) return std::nullopt;
    const auto parts = head->json.value("parts", std::size_t{0});
    std::string text;
    for (std::size_t i = 0; i < parts; ++i) {
        auto m = from.receive();
        if (!m) return std::nullopt;
        text += m->bytes;
    }
    auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    return j;
}

inline fs::path info_path(const luban::subos::HomeView& home, std::string_view instance) {
    return home.run_dir(instance) / "session.json";
}
// The local socket a supervisor before 2026.12 listens on (COMPAT: 2027.4).
inline fs::path compat_socket(const luban::subos::HomeView& home, std::string_view instance) {
    return home.run_dir(instance) / "exec.sock";
}

// One queue of events, filled by the threads that wait on each endpoint, emptied in order by the
// one thread that owns the state (§2a).
template <class Event>
class Queue {
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Event> q_;

  public:
    void push(Event e) {
        {
            std::lock_guard g(m_);
            q_.push_back(std::move(e));
        }
        cv_.notify_one();
    }
    std::optional<Event> pop(std::chrono::milliseconds most) {
        std::unique_lock g(m_);
        if (!cv_.wait_for(g, most, [&] { return !q_.empty(); })) return std::nullopt;
        auto e = std::move(q_.front());
        q_.pop_front();
        return e;
    }
};

}  // namespace xlings::subos::session::wire
