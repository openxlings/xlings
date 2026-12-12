module opensal.wlr.wayland;

import std;
import mcpplibs.os;

namespace opensal::wlr::wayland {

namespace os = mcpplibs::os;
namespace fs = std::filesystem;

namespace {

void word_(std::string& out, std::uint32_t v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}

std::uint32_t read_word_(std::string_view s, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, s.data() + at, 4);
    return v;
}

}  // namespace

Args& Args::u(std::uint32_t v) { word_(bytes_, v); return *this; }
Args& Args::i(std::int32_t v) { word_(bytes_, static_cast<std::uint32_t>(v)); return *this; }
Args& Args::fixed(double v) { return i(static_cast<std::int32_t>(std::lround(v * 256.0))); }
Args& Args::str(std::string_view s) {
    word_(bytes_, static_cast<std::uint32_t>(s.size() + 1));
    bytes_.append(s);
    bytes_.push_back('\0');
    while (bytes_.size() % 4) bytes_.push_back('\0');
    return *this;
}
Args& Args::words(std::span<const std::uint32_t> v) {
    word_(bytes_, static_cast<std::uint32_t>(v.size() * 4));
    for (auto w : v) word_(bytes_, w);
    return *this;
}

std::string message(std::uint32_t object, std::uint16_t opcode, const Args& a) {
    std::string out;
    out.reserve(8 + a.bytes().size());
    word_(out, object);
    word_(out, static_cast<std::uint32_t>((8 + a.bytes().size()) << 16) | opcode);
    out.append(a.bytes());
    return out;
}

std::uint32_t Reader::u() {
    if (at_ + 4 > body_.size()) { ok_ = false; return 0; }
    const auto v = read_word_(body_, at_);
    at_ += 4;
    return v;
}
std::int32_t Reader::i() { return static_cast<std::int32_t>(u()); }
double Reader::fixed() { return i() / 256.0; }
std::string Reader::str() {
    const auto n = u();
    if (!ok_ || n == 0) return {};
    const std::size_t padded = (n + 3) & ~std::size_t{3};
    if (at_ + padded > body_.size()) { ok_ = false; return {}; }
    std::string s(body_.substr(at_, n - 1));
    at_ += padded;
    return s;
}

std::vector<std::uint32_t> Reader::words() {
    const auto n = u();
    if (!ok_) return {};
    const std::size_t padded = (n + 3) & ~std::size_t{3};
    if (at_ + padded > body_.size()) { ok_ = false; return {}; }
    std::vector<std::uint32_t> out(n / 4);
    std::memcpy(out.data(), body_.data() + at_, out.size() * 4);
    at_ += padded;
    return out;
}

std::expected<std::optional<Event>, std::string> Decoder::next() {
    if (buffer_.size() < 8) return std::optional<Event>{};
    const auto object = read_word_(buffer_, 0);
    const auto second = read_word_(buffer_, 4);
    const std::size_t size = second >> 16;
    if (size < 8 || size % 4 || size > kMaxMessage) return std::unexpected(std::format("a message of {} bytes", size));
    if (buffer_.size() < size) return std::optional<Event>{};
    Event e{object, static_cast<std::uint16_t>(second & 0xffff), buffer_.substr(8, size - 8)};
    buffer_.erase(0, size);
    return std::optional<Event>{std::move(e)};
}

// What the reading thread brings: the bytes and files read, until the end.
struct Connection::Reading {
    os::ipc::connection conn;
    std::mutex m;
    std::condition_variable cv;
    std::string bytes;
    std::deque<os::file> files;
    bool ended { false };
    std::function<void()> wake;
    std::thread reader;

    void read() {
        for (;;) {
            auto got = conn.read_with();
            std::function<void()> w;
            {
                std::lock_guard g(m);
                if (!got || (got->bytes.empty() && got->files.empty())) ended = true;
                else {
                    bytes.append(got->bytes);
                    for (auto& f : got->files) files.push_back(std::move(f));
                }
                w = wake;
            }
            cv.notify_all();
            if (w) w();
            if (!got || (got->bytes.empty() && got->files.empty())) return;
        }
    }
};

std::expected<Connection, std::string> Connection::connect(const fs::path& socket) {
    auto c = os::ipc::connection::connect(socket.parent_path(), socket.filename().string(), os::ipc::carrying::handles);
    if (!c) return std::unexpected(std::format("nothing listens at {} ({})", socket.string(), c.error().message()));
    auto r = std::make_unique<Reading>();
    r->conn = std::move(*c);
    r->reader = std::thread([p = r.get()] { p->read(); });
    return Connection(std::move(r));
}

Connection::Connection(std::unique_ptr<Reading> r) : r_(std::move(r)) {}

Connection::Connection(Connection&& o) noexcept
    : r_(std::move(o.r_)), next_id_(o.next_id_), free_(std::move(o.free_)), decoder_(std::move(o.decoder_)),
      files_(std::move(o.files_)) {}

Connection::~Connection() {
    if (!r_) return;
    r_->conn.shutdown();
    if (r_->reader.joinable()) r_->reader.join();
}

void Connection::on_arrival(std::function<void()> wake) {
    std::lock_guard g(r_->m);
    r_->wake = std::move(wake);
}

std::optional<os::file> Connection::take_file() {
    if (files_.empty()) return std::nullopt;
    auto f = std::move(files_.front());
    files_.pop_front();
    return f;
}

std::uint32_t Connection::new_id() {
    if (!free_.empty()) {
        const auto id = free_.back();
        free_.pop_back();
        return id;
    }
    return next_id_++;
}

bool Connection::send(std::uint32_t object, std::uint16_t opcode, const Args& a) {
    const auto m = message(object, opcode, a);
    if (!a.streams().empty()) return r_->conn.write(m, a.streams()).has_value();
    if (!a.files().empty()) return r_->conn.write(m, a.files()).has_value();
    return r_->conn.write(m).has_value();
}

std::optional<std::vector<Event>> Connection::poll(int timeout_ms) {
    std::string bytes;
    bool ended = false;
    {
        std::unique_lock g(r_->m);
        r_->cv.wait_for(g, std::chrono::milliseconds(std::max(0, timeout_ms)),
                        [&] { return r_->ended || !r_->bytes.empty() || !r_->files.empty(); });
        bytes = std::exchange(r_->bytes, {});
        for (auto& f : r_->files) files_.push_back(std::move(f));
        r_->files.clear();
        ended = r_->ended;
    }
    std::vector<Event> out;
    decoder_.feed(bytes);
    for (;;) {
        auto e = decoder_.next();
        if (!e) return std::nullopt;
        if (!*e) break;
        // wl_display.delete_id: the id is free again.
        if ((*e)->object == kDisplay && (*e)->opcode == 1) {
            Reader r((*e)->body);
            const auto id = r.u();
            if (r.ok() && id > 1 && id < 0xff000000u) free_.push_back(id);
            continue;
        }
        out.push_back(std::move(**e));
    }
    if (ended && out.empty()) return std::nullopt;
    return out;
}

std::optional<fs::path> find_socket(const fs::path& runtime_dir, std::string_view display) {
    std::error_code ec;
    if (!display.empty()) {
        fs::path p(display);
        if (p.is_relative()) p = runtime_dir / p;
        if (fs::status(p, ec).type() == fs::file_type::socket) return p;
        return std::nullopt;
    }
    std::vector<fs::path> found;
    for (fs::directory_iterator it(runtime_dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.starts_with("wayland-") && !name.ends_with(".lock") && it->symlink_status(ec).type() == fs::file_type::socket)
            found.push_back(it->path());
    }
    if (found.empty()) return std::nullopt;
    std::ranges::sort(found);
    return found.front();
}

}  // namespace opensal::wlr::wayland
