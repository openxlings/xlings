// luban.subos.confine: one start into a sandbox (session family design, SF7, SF8, C1).
//
// The caller has a sandbox backend's command (xlings' providers compile a sandbox to one; with no
// backend it is the program's own). The kit starts it with a channel at the confined program's
// input, the backend and everything it starts one unit, and holds the program at a handshake on that
// channel until it may run: the program says it arrived, the starter joins the network of the
// namespace the backend made (pasta, for net=nat) and lets it go on, handing it what it needs as
// handles. No program is ever given a descriptor by its number.
export module luban.subos.confine;

import std;
export import mcpplibs.os;

export namespace luban::subos::confine {

namespace os = mcpplibs::os;

// The handshake's words, the first two messages on the confined program's channel.
inline constexpr std::string_view kArrived = "luban.subos.confine: arrived";
inline constexpr std::string_view kGo = "luban.subos.confine: go";

// The network of the namespace the backend made, joined before the program runs (Linux): pasta's
// command without its target, which the kit appends (the namespace's first process). pasta leaves
// once the namespace has no process left.
struct Nat {
    std::vector<std::string> pasta;
};

struct Start {
    // The backend's command, the confined program last; or the program itself.
    std::vector<std::string> argv;
    // The environment the backend is started with, whole.
    std::vector<std::pair<std::string, std::string>> env;
    std::optional<Nat> nat;
    // Handles the program receives with the word that lets it go on, in this order (an exchange's
    // two pipes, a gateway's bridge).
    std::vector<os::channel::endpoint> carry_channels;
    std::vector<os::channel::stream> carry_streams;
    // The backend's output and error streams (the program's, unless the backend redirects them).
    os::process::stdio out = os::process::stdio::inherit;
    os::process::stdio err = os::process::stdio::inherit;
    // The unit ends when the starter ends, however it ends.
    bool bound = true;
    // How long the program may take to arrive and its network to be joined.
    std::chrono::milliseconds setup{10000};
};

// A confined program that was let go on: its channel and its unit (the backend and all it started).
// Dropping it ends the unit.
class Started {
  public:
    Started(os::channel::endpoint channel, os::process::process backend);
    Started(Started&&) noexcept = default;
    Started& operator=(Started&&) noexcept = default;
    ~Started();

    os::channel::endpoint& channel() { return channel_; }
    os::process::process& backend() { return backend_; }

  private:
    os::channel::endpoint channel_;
    os::process::process backend_;
};

std::expected<Started, std::string> start(Start s);

// The confined program's side: its channel once its starter let it go on, and what it carried.
struct Arrived {
    os::channel::endpoint channel;
    std::vector<os::channel::endpoint> channels;
    std::vector<os::channel::stream> streams;
};
std::expected<Arrived, std::string> arrive();

}  // namespace luban::subos::confine
