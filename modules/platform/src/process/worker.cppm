// The hook worker: a program started confined (luban.subos.confine, session family design C1, S2b), spoken
// to over two pipes its starter hands it as handles -- a request, then its answer, each framed by its
// length. No descriptor is given to it by its number.
export module xlings.platform.worker;
import std;
import mcpplibs.os;
import xlings.platform;
export namespace xlings::platform::worker {

// The worker's command-line word that asks it to put up the exec and network trace (Linux).
inline constexpr std::string_view kTraceFlag = "--trace";

struct Network {
    // net=nat: pasta's command without its target (the kit appends the namespace's process).
    std::vector<std::string> pasta;
    // net=proxy: the worker runs the loopback gateway in its namespace and hands each client it
    // accepts to this side over a bridge (Linux), which relays it.
    bool proxy{false};
    std::function<bool(int)> accept_client;
    std::function<std::vector<xlings::platform::PollFd>()> relay_fds;
    std::function<void()> relay_tick;
};
struct Trace {
    bool enabled{false};
    std::function<bool(int, std::string_view)> audit;
    std::function<bool(const xlings::platform::net_notify::Notice&)> net_audit;
};

// The worker's side of the exchange, once its starter let it go on: the pipe requests come on and
// the one answers go back on, and the gateway's bridge under net=proxy.
struct Exchange {
    mcpplibs::os::channel::endpoint channel;
    mcpplibs::os::channel::stream requests, answers;
    std::optional<mcpplibs::os::channel::stream> bridge;
};
std::expected<Exchange, std::string> arrive();
std::expected<std::string, std::string> receive(Exchange& exchange);
bool send(Exchange& exchange, std::string_view message);

// The exec and network trace, put up in this program (the worker) and handed to its starter on the
// worker's channel (Linux; false elsewhere).
bool install_trace(mcpplibs::os::channel::endpoint& channel);
class OutputCapture {
    struct State;
    std::unique_ptr<State> state_;

  public:
    explicit OutputCapture(const std::filesystem::path& path);
    ~OutputCapture();
};
std::expected<std::string, std::string> read_log(const std::filesystem::path& root,
                                                 std::string_view name);
bool prepare_log(const std::filesystem::path& path);

class Process {
    struct State;
    std::unique_ptr<State> state_;
    explicit Process(std::unique_ptr<State> state);

  public:
    Process(Process&&) noexcept;
    Process& operator=(Process&&) noexcept;
    ~Process();
    static std::expected<Process, std::string> launch(const std::vector<std::string>& argv,
                                                      const std::map<std::string, std::string>& env,
                                                      const Network& network = {},
                                                      const Trace& trace = {});
    std::expected<std::string, std::string> exchange(std::string_view message);
    // The exchange's two pipes taken out (this side's: requests written, answers read): the host
    // door hands them to the image that asked for the worker and keeps the worker's unit (S2c).
    std::pair<mcpplibs::os::channel::stream, mcpplibs::os::channel::stream> release_exchange();
    // A worker the host door started for this program: its exchange alone.
    static Process adopt(mcpplibs::os::channel::stream requests, mcpplibs::os::channel::stream answers);
    // Whether the worker has ended (nothing of its unit runs).
    bool ended();
};
} // namespace xlings::platform::worker
