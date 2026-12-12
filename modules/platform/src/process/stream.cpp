// xlings.platform.stream over mcpplibs.os' start, one implementation for every target (session
// family design S3): the child in a unit of its own and, where the system can start one so, without
// a controlling terminal -- what it would ask a person fails at once instead of waiting.
module xlings.platform.stream;
import std;
import mcpplibs.os;
import xlings.platform;

namespace xlings::platform::stream {

namespace os = mcpplibs::os;

int run(const std::vector<std::string>& argv,
        const std::function<void(std::string_view, std::string_view)>& output,
        const std::function<bool()>& cancelled) {
    if (argv.empty() || argv.front().empty() || !output) return 125;
    for (const auto& word : argv) if (word.find('\0') != std::string::npos) return 125;
    os::process::spawn_options o;
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = os::process::stdio::null;
    o.out = os::process::stdio::pipe;
    o.err = os::process::stdio::pipe;
    o.own_unit = true;
    o.no_terminal = true;
    xlings::platform_impl::with_live_environment(o);
    const auto program = xlings::platform_impl::program_on_path(o, argv.front());
    if (!program) return 127;
    o.program = *program;
    auto started = os::process::process::spawn(o);
    if (!started && started.error().code == os::errc::not_supported) {
        o.no_terminal = false;   // a system that cannot start one so (an older loader under an image)
        started = os::process::process::spawn(o);
    }
    if (!started) {
        switch (started.error().code) {
            case os::errc::not_found: return 127;
            case os::errc::permission:
            case os::errc::not_program:
            case os::errc::is_directory: return 126;
            default: return 125;
        }
    }
    auto& child = *started;
    bool was_cancelled = false;
    std::chrono::steady_clock::time_point term_sent{};
    constexpr auto kCancelGrace = std::chrono::seconds(10);
    // Both streams read in turn, each for a moment, the callback hearing one at a time; once the
    // program ended its unit is ended too, and what is still in the pipes is read for a second at
    // most: a descendant that kept a stream open does not hold the caller.
    bool out_open = true, err_open = true;
    std::optional<os::process::exit_status> status;
    std::optional<std::chrono::steady_clock::time_point> drain_deadline;
    const auto read_one = [&](bool& open, bool error) {
        if (!open) return;
        auto chunk = error ? child.read_error_for(std::chrono::milliseconds{10})
                           : child.read_output_for(std::chrono::milliseconds{10});
        if (!chunk) { open = false; return; }
        if (!*chunk) return;
        if ((*chunk)->empty()) { open = false; return; }
        // The callers' bound: a chunk of at most 4096 bytes (stream.cppm).
        const std::string_view all = **chunk;
        for (std::size_t at = 0; at < all.size(); at += 4096)
            output(error ? "stderr" : "stdout", all.substr(at, 4096));
    };
    for (;;) {
        read_one(out_open, false);
        read_one(err_open, true);
        if (!status && cancelled && cancelled()) {
            // Asked to end first (it finishes the step it is in and says so), ended by force only
            // when it has not after a while (design 2026-10-21 §7.3, J7).
            const auto now = std::chrono::steady_clock::now();
            if (!was_cancelled) { was_cancelled = true; term_sent = now; child.terminate(); }
            else if (now - term_sent >= kCancelGrace) child.kill();
        }
        if (!status) {
            // Both streams closed while it runs: wait for its end a moment at a time instead.
            auto ended = out_open || err_open ? child.try_wait() : child.wait_for(std::chrono::milliseconds{20});
            if (!ended) return 125;
            if (*ended) {
                status = **ended;
                child.end_unit();
                drain_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            }
        }
        if (status && !out_open && !err_open) break;
        if (drain_deadline && std::chrono::steady_clock::now() >= *drain_deadline) break;
    }
    if (was_cancelled) return 130;
    return status->shell_code();
}

}  // namespace xlings::platform::stream
