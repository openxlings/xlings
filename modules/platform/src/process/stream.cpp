// xlings.platform.stream over mcpplibs.os' start, one implementation for every target (session
// family design S3): the child in a unit of its own and, on a POSIX system that can start one so,
// without a controlling terminal -- what it would ask a person fails at once instead of waiting.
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
    // Not on Windows: a program started detached from the console (its "no terminal") gives every
    // console program it starts a console of its own -- a window on a desktop, and streams that never
    // reached this side's pipes (`interface subos_exec`, whose `subos exec` starts the command). There
    // the child shares this program's console, its input the null device, as before the os start.
    o.no_terminal = !xlings::platform::is_windows;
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
    // Each stream is read by a thread of its own, as it arrives: where the system cannot bound a
    // read of a pipe (Windows) a read waits for its stream alone, and one stream waited on in turn
    // with the other would hold back what the other already said. The callback hears one stream
    // at a time, in chunks of at most 4096 bytes (stream.cppm).
    std::mutex speaking;
    std::atomic<bool> stop{false};
    std::atomic<int> finished{0};   // readers that met their stream's end
    const auto reader = [&](bool error) {
        struct Done { std::atomic<int>& n; ~Done() { ++n; } } done{finished};
        while (!stop.load()) {
            auto chunk = error ? child.read_error_for(std::chrono::milliseconds{50})
                               : child.read_output_for(std::chrono::milliseconds{50});
            if (!chunk) return;
            if (!*chunk) continue;
            if ((*chunk)->empty()) return;
            std::lock_guard hold(speaking);
            const std::string_view all = **chunk;
            for (std::size_t at = 0; at < all.size(); at += 4096)
                output(error ? "stderr" : "stdout", all.substr(at, 4096));
        }
    };
    std::jthread out_reader(reader, false), err_reader(reader, true);
    bool was_cancelled = false;
    std::chrono::steady_clock::time_point term_sent{};
    constexpr auto kCancelGrace = std::chrono::seconds(10);
    std::optional<os::process::exit_status> status;
    while (!status) {
        if (cancelled && cancelled()) {
            // Asked to end first (it finishes the step it is in and says so), ended by force only
            // when it has not after a while (design 2026-10-21 §7.3, J7).
            const auto now = std::chrono::steady_clock::now();
            if (!was_cancelled) { was_cancelled = true; term_sent = now; child.terminate(); }
            else if (now - term_sent >= kCancelGrace) child.kill();
        }
        auto ended = child.wait_for(std::chrono::milliseconds{20});
        if (!ended) { child.end_unit(); stop.store(true); return 125; }   // the readers meet their ends
        if (*ended) status = **ended;
    }
    // What it left running ends with it, and what is still in the pipes is read for a second at
    // most: a descendant that kept a stream open does not hold the caller.
    child.end_unit();
    const auto drained_by = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (finished.load() < 2 && std::chrono::steady_clock::now() < drained_by)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    stop.store(true);
    out_reader.join();
    err_reader.join();
    if (was_cancelled) return 130;
    return status->shell_code();
}

}  // namespace xlings::platform::stream
