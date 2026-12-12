// xdesk.waywire: the Wayland wire spoken plainly -- what the desktop's own
// small clients need (its settings' window, its wallpaper engine): ids,
// messages, descriptors beside them, the arguments' encodings, messages read
// whole. No protocol code generated; a client names what it sends.
export module xdesk.waywire;

import std;
import mcpplibs.os;

export namespace xdesk::waywire {

namespace os = mcpplibs::os;

inline std::string u32(std::uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); }
inline std::string i32(std::int32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); }
inline std::string str(std::string_view s) {
    std::string out = u32(static_cast<std::uint32_t>(s.size() + 1));
    out.append(s);
    out.push_back('\0');
    out.append((4 - (s.size() + 1) % 4) % 4, '\0');
    return out;
}

struct Message {
    std::uint32_t object { 0 };
    std::uint32_t op { 0 };
    std::string body;
    std::uint32_t u32_at(std::size_t at) const {
        std::uint32_t v = 0;
        if (at + 4 <= body.size()) std::memcpy(&v, body.data() + at, 4);
        return v;
    }
    std::int32_t i32_at(std::size_t at) const { return static_cast<std::int32_t>(u32_at(at)); }
    // A wl_fixed_t (24.8) as a number.
    double fixed_at(std::size_t at) const { return i32_at(at) / 256.0; }
};

// Memory a buffer is drawn into and the desktop maps too: a file with no name, mapped here.
struct Memory {
    os::file file;
    os::mapping map;
    std::byte* data() const { return map.data(); }
    std::size_t size() const { return map.size(); }
    static std::optional<Memory> make(std::size_t size) {
        auto f = os::file::anonymous(size);
        if (!f) return std::nullopt;
        auto m = os::mapping::map(*f, size);
        if (!m) return std::nullopt;
        return Memory{std::move(*f), std::move(*m)};
    }
};

class Wire {
public:
    // Connected to the desktop of this environment ($WAYLAND_DISPLAY); why not. A connection that
    // carries handles beside its bytes (mcpplibs.os), read by a thread of its own into a queue that
    // `next' takes from, waiting as long as it is told.
    static std::expected<Wire, std::string> connect() {
        const auto runtime = os::env::get("XDG_RUNTIME_DIR");
        const auto display = os::env::get("WAYLAND_DISPLAY");
        if (!display || !runtime) return std::unexpected(std::string("no desktop here (WAYLAND_DISPLAY)"));
        const auto path = display->starts_with('/') ? std::filesystem::path(*display) : std::filesystem::path(*runtime) / *display;
        auto c = os::ipc::connection::connect(path.parent_path(), path.filename().string(), os::ipc::carrying::handles);
        if (!c) return std::unexpected("no desktop answers at " + path.string() + ": " + c.error().message());
        Wire w;
        w.s_ = std::make_shared<State>();
        w.s_->conn = std::move(*c);
        w.reader_ = std::thread([s = w.s_] {
            for (;;) {
                auto got = s->conn.read_with();
                std::lock_guard l(s->m);
                if (!got || got->bytes.empty()) { s->ended = true; s->cv.notify_all(); return; }
                s->in.append(got->bytes);
                s->cv.notify_all();
            }
        });
        return w;
    }
    Wire(Wire&&) noexcept = default;
    Wire& operator=(Wire&&) = delete;
    Wire(const Wire&) = delete;
    ~Wire() {
        if (!s_) return;
        s_->conn.shutdown();
        if (reader_.joinable()) reader_.join();
    }
    std::uint32_t id() { return next_++; }
    bool send(std::uint32_t obj, std::uint16_t op, std::string_view args = {}, std::span<const os::file* const> files = {}) {
        std::string msg(8, '\0');
        const std::uint32_t size = static_cast<std::uint32_t>(8 + args.size());
        const std::uint32_t word = (size << 16) | op;
        std::memcpy(msg.data(), &obj, 4);
        std::memcpy(msg.data() + 4, &word, 4);
        msg.append(args);
        return s_->conn.write(msg, files).has_value();
    }
    // The next whole message, waiting at most `timeout_ms` (-1: until one
    // comes); nullopt when nothing came in time; an error when the desktop went.
    std::expected<std::optional<Message>, std::string> next(int timeout_ms) {
        std::unique_lock l(s_->m);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeout_ms, 0));
        for (;;) {
            auto& in = s_->in;
            if (in.size() >= 8) {
                std::uint32_t obj = 0, word = 0;
                std::memcpy(&obj, in.data(), 4);
                std::memcpy(&word, in.data() + 4, 4);
                const std::uint32_t size = word >> 16;
                if (size < 8) return std::unexpected(std::string("not the Wayland wire"));
                if (in.size() >= size) {
                    Message m{obj, word & 0xffff, in.substr(8, size - 8)};
                    in.erase(0, size);
                    if (obj == 1 && m.op == 0) return std::unexpected(std::format("the desktop refused it ({})", m.u32_at(4)));
                    return m;
                }
            }
            if (s_->ended) return std::unexpected(std::string("the desktop went"));
            if (timeout_ms < 0) s_->cv.wait(l);
            else if (s_->cv.wait_until(l, deadline) == std::cv_status::timeout) return std::nullopt;
        }
    }
    // The globals there are, by interface: their names and versions (a round trip).
    std::expected<std::map<std::string, std::pair<std::uint32_t, std::uint32_t>>, std::string> globals() {
        registry_ = id();
        send(1, 1, u32(registry_));
        const auto sync = id();
        send(1, 0, u32(sync));
        std::map<std::string, std::pair<std::uint32_t, std::uint32_t>> out;
        for (;;) {
            auto m = next(5000);
            if (!m) return std::unexpected(m.error());
            if (!*m) return std::unexpected(std::string("the desktop did not answer"));
            if ((*m)->object == registry_ && (*m)->op == 0) {
                const auto len = (*m)->u32_at(4);
                if (len > 0 && 8 + len <= (*m)->body.size())
                    out[std::string((*m)->body.data() + 8, len - 1)] = {(*m)->u32_at(0), (*m)->u32_at(8 + ((len + 3) & ~3u))};
            } else if ((*m)->object == sync) {
                return out;
            }
        }
    }
    std::uint32_t bind(const std::map<std::string, std::pair<std::uint32_t, std::uint32_t>>& g, const std::string& iface, std::uint32_t version) {
        const auto it = g.find(iface);
        if (it == g.end()) return 0;
        const auto obj = id();
        send(registry_, 0, u32(it->second.first) + str(iface) + u32(std::min(version, it->second.second)) + u32(obj));
        return obj;
    }
private:
    Wire() = default;
    struct State {
        os::ipc::connection conn;
        std::mutex m;
        std::condition_variable cv;
        std::string in;
        bool ended { false };
    };
    std::shared_ptr<State> s_;
    std::thread reader_;
    std::uint32_t next_ { 2 };
    std::uint32_t registry_ { 0 };
};

}  // namespace xdesk::waywire
