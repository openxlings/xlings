// What one route may take (design 2026-12-31 D336 to D338). A route is a source by way of one host; an index, an archive
// and a file a hook asks for go by the same bounds: ten seconds for the host to answer, whatever the number of its
// addresses and attempts, and twenty without a byte. A host that did not answer is not asked again in this command.
export module xlings.core.xim.route;

import std;
import luban.http;

export namespace xlings::xim::route {

using Clock = std::chrono::steady_clock;

inline constexpr std::chrono::seconds kConnect{10}, kIdle{20};
inline constexpr std::chrono::seconds kSaid{2};      // a wait is said from here on

// A person waits for `url`'s host: from `kSaid` on a line says which host and for how long, until something comes.
class Wait {
public:
    explicit Wait(std::string_view url, Clock::time_point begun = Clock::now());
    Wait(const Wait&) = delete;
    Wait& operator=(const Wait&) = delete;
    void came();                                     // the first byte; the rest is told by whoever shows a progress
    // `bytes` are here, and nobody shows a progress: from `kSaid` on a line says how much, and again whenever the
    // transfer has lasted twice as long.
    void had(double bytes);

private:
    bool arrived_();                                 // whether this is the first, after a wait that was said

    std::string host_;
    Clock::time_point begun_, next_ { begun_ + kSaid };
    std::mutex mutex_;
    std::condition_variable_any changed_;
    bool over_ { false }, said_ { false };
    std::jthread thread_;                            // the last member: it ends before what it uses
};

// The clock of a command that has less time than its routes may take: while it lives, no transfer goes on after `end`.
class Until {
public:
    explicit Until(Clock::time_point end);
    ~Until();
    Until(const Until&) = delete;
    Until& operator=(const Until&) = delete;

private:
    std::optional<Clock::time_point> before_;
};
std::optional<Clock::time_point> end();
// What `bound` leaves of the time there is: nothing where there is none left.
std::chrono::milliseconds within(std::chrono::milliseconds bound);

// Holds `opts`, whose callbacks are set, to one route's bounds, and leaves out its sources whose host gave no answer
// before; what is said of them where none is left. `say`: a wait is said (`Wait`), which a download with a row of its
// own does itself. `came` becomes true with the first byte.
std::expected<void, std::string> take(luban::http::DownloadOptions& opts, bool say, std::atomic<bool>* came = nullptr);

// The same for a transfer that is not one of HTTP files (git): whether the host of `url` takes a connection.
std::expected<void, std::string> reach(const std::string& url);

// What a source gave: `error` is empty where its file is here. `local`: this machine is the cause, and no other source helps.
struct Given {
    std::string error;
    bool local { false };
};
// A transfer of `first_of`. It says when something has come, and ends when another was taken.
struct Transfer {
    std::atomic<bool> came { false };
    const std::atomic<bool>& over;
};
// The first of `sources`, which are of one file, that gives it: asked in turn, one of another host as well where those
// asked have said nothing for `next`. The others are ended, and a host that said nothing until then is a silent one.
// Its place in `sources`; else why the last one asked did not give it.
std::expected<std::size_t, std::string> first_of(std::span<const std::string> sources, const std::function<Given(std::size_t, Transfer&)>& ask,
                                                 std::chrono::milliseconds next = std::chrono::seconds(3));

}  // namespace xlings::xim::route
