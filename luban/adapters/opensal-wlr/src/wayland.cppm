// The Wayland wire, as much of it as a client needs (wayland.freedesktop.org,
// "Wire Format"): messages of 32-bit words on a local stream socket, file
// descriptors beside them. Native byte order; a string is its length
// (with the NUL) and its bytes, padded to a word; a fixed is 24.8.
//
//   [object id: 4][size << 16 | opcode: 4][arguments]
//
// What is here is the encoding and the connection; which interfaces exist
// and what their opcodes mean is the caller's (opensal.wlr). The connection is
// mcpplibs.os' local connection carrying handles (openkal.conn's
// KAL_CONN_HANDLES): a descriptor travels as a file, or a pipe's end as a
// stream, and one the server sends arrives as a file.
export module opensal.wlr.wayland;

import std;
import mcpplibs.os;

export namespace opensal::wlr::wayland {

inline constexpr std::uint32_t kDisplay = 1;   // wl_display: always object 1
inline constexpr std::size_t kMaxMessage = 4096;

// A request's arguments, in order.
class Args {
public:
    Args& u(std::uint32_t v);
    Args& i(std::int32_t v);
    Args& fixed(double v);
    Args& str(std::string_view s);
    Args& words(std::span<const std::uint32_t> v);   // an array of 32-bit values
    // A descriptor argument, carried beside the bytes: a file (shared memory, a
    // keymap), or a pipe's end for the server to write into. One request carries
    // files or a stream, as Wayland's do; the caller keeps it open until sent.
    Args& fd(const mcpplibs::os::file& f) { files_.push_back(&f); return *this; }
    Args& fd(const mcpplibs::os::channel::stream& s) { streams_.push_back(&s); return *this; }
    const std::string& bytes() const { return bytes_; }
    std::span<const mcpplibs::os::file* const> files() const { return files_; }
    std::span<const mcpplibs::os::channel::stream* const> streams() const { return streams_; }
private:
    std::string bytes_;
    std::vector<const mcpplibs::os::file*> files_;
    std::vector<const mcpplibs::os::channel::stream*> streams_;
};

// One message, header and arguments.
std::string message(std::uint32_t object, std::uint16_t opcode, const Args& a);

struct Event {
    std::uint32_t object { 0 };
    std::uint16_t opcode { 0 };
    std::string body;
};

// An event's arguments, read in order; a read past the end leaves ok() false.
class Reader {
public:
    explicit Reader(std::string_view body) : body_(body) {}
    std::uint32_t u();
    std::int32_t i();
    double fixed();
    std::string str();
    std::vector<std::uint32_t> words();    // an array of 32-bit values
    bool ok() const { return ok_; }
private:
    std::string_view body_;
    std::size_t at_ { 0 };
    bool ok_ { true };
};

// Splits a byte stream into messages. A message whose size is not a whole
// header and words is an error: the stream is not Wayland.
class Decoder {
public:
    void feed(std::string_view bytes) { buffer_.append(bytes); }
    std::expected<std::optional<Event>, std::string> next();
private:
    std::string buffer_;
};

// A client's connection: the socket, the ids it hands out (a deleted one is
// used again, as the server expects), and its events. A thread of its own reads
// the socket, so a caller waits on it with others (`on_arrival`).
class Connection {
public:
    static std::expected<Connection, std::string> connect(const std::filesystem::path& socket);
    Connection(Connection&&) noexcept;
    Connection& operator=(Connection&&) = delete;
    ~Connection();

    // The queue the server's events arrive through (mcpplibs.os.event): the connection reads
    // while it is attached, its receive one of the queue's operations, and nothing else of the
    // program waits on it. The queue outlives the connection.
    void attach(mcpplibs::os::event::queue& q);
    std::uint32_t new_id();
    bool send(std::uint32_t object, std::uint16_t opcode, const Args& a);
    // The events that arrived (wl_display.delete_id taken here), running the queue up to
    // `timeout_ms` for the first when none has (0: what has arrived); nullopt once the server is
    // gone or sent what is not Wayland. Another source's function may run in that time.
    std::optional<std::vector<Event>> poll(int timeout_ms);
    // A file the server sent beside its events, in order (an event with an fd
    // argument -- a data source asked to send -- takes the next); none when
    // none came.
    std::optional<mcpplibs::os::file> take_file();

    struct Reading;
private:
    explicit Connection(std::shared_ptr<Reading> r);
    void receive_();
    std::shared_ptr<Reading> r_;
    mcpplibs::os::event::queue* q_ { nullptr };
    std::uint32_t next_id_ { 2 };
    std::vector<std::uint32_t> free_;
    Decoder decoder_;
    std::deque<mcpplibs::os::file> files_;
};

std::optional<std::filesystem::path> find_socket(const std::filesystem::path& runtime_dir, std::string_view display = {});

}  // namespace opensal::wlr::wayland
