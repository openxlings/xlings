// The host door (design 2026-12-12-host-door-design.md): what a program asks of the system it
// runs on that openkal does not define -- who it runs as, owners, rights asked of a person, the
// external programs it may run. A protocol of verbs, a client and providers. A provider declares
// each verb available, or unavailable with its reason; a caller is never left to infer a missing
// capability from a failure. One message is one request or one answer.
export module luban.hostdoor;

import std;
export import nlohmann.json;
export import mcpplibs.os;

export namespace luban::hostdoor {

using json = nlohmann::json;

// The protocol's version: a request names it, `hello` answers it.
inline constexpr int kProtocol = 1;

// What a verb's caller is told: the verb's value, the verb unavailable here and why, or the
// verb failed and why.
struct Answer {
    enum class Kind { Ok, Unavailable, Failed };
    Kind kind = Kind::Failed;
    json value = json::object();
    std::string reason;
    // Handles that come with a value (the channel to a worker the door started, a stream): carried
    // by the message, the receiver's own once it arrives.
    std::vector<mcpplibs::os::channel::endpoint> channels;
    std::vector<mcpplibs::os::channel::stream> streams;

    static Answer ok(json value = json::object());
    static Answer unavailable(std::string why);
    static Answer failed(std::string why);
    explicit operator bool() const noexcept { return kind == Kind::Ok; }
};

// One request: the verb, its arguments, and the streams it takes (a person's terminal for a
// question of rights), which a channel carries as handles.
struct Request {
    std::string verb;
    json args = json::object();
    std::vector<mcpplibs::os::channel::stream> streams;
};

// The bytes of a message. A request or answer that cannot be read is said as one: a request
// as nothing, an answer as Failed naming what was received.
std::string encode(const Request& request);
std::optional<Request> decode_request(std::string_view bytes);
std::string encode(const Answer& answer);
Answer decode_answer(std::string_view bytes);

// A provider: each verb offered with what does it, or declined with the reason. `hello` is the
// protocol's own: the version and every verb's availability.
class Provider {
public:
    using Handler = std::function<Answer(Request&)>;
    void offer(std::string verb, Handler handler);
    void decline(std::string verb, std::string reason);

    // The answer to one request; a verb nobody named is unavailable as unknown.
    Answer answer(Request& request) const;
    json hello() const;
    // Answers what arrives on `channel' until its other end has gone.
    void serve(mcpplibs::os::channel::endpoint& channel) const;

private:
    std::map<std::string, Handler, std::less<>> offered_;
    std::map<std::string, std::string, std::less<>> declined_;
};

// How a client reaches a provider.
class Transport {
public:
    virtual ~Transport() = default;
    virtual Answer call(Request request) = 0;
};

// The provider in this process: the verbs are calls.
std::unique_ptr<Transport> in_process(const Provider& provider);
// No provider: every verb unavailable for `reason'.
std::unique_ptr<Transport> unreachable(std::string reason);
// A provider at the other end of `channel'.
std::unique_ptr<Transport> over(mcpplibs::os::channel::endpoint channel);
// A provider started for this client: `program' with `args', one end of a channel at its
// input. `env', when given, is its whole environment: a caller that changed what its started
// programs receive states it (xlings gives the one its platform holds); without it the program
// receives the environment this one was started with. It ends when the client goes.
// Unreachable, with the reason, when it cannot start.
std::unique_ptr<Transport> start(const std::filesystem::path& program, std::vector<std::string> args,
                                 std::optional<std::vector<std::pair<std::string, std::string>>> env = std::nullopt);

// What a caller holds.
class Client {
public:
    explicit Client(std::unique_ptr<Transport> transport);
    Answer call(std::string verb, json args = json::object(),
                std::vector<mcpplibs::os::channel::stream> streams = {});
    // Nothing when `verb' is available, else the reason (from `hello', asked once).
    std::optional<std::string> unavailable(std::string_view verb);

private:
    std::unique_ptr<Transport> transport_;
    std::optional<json> hello_;
};

}  // namespace luban::hostdoor
