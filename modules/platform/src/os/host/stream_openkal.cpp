// xlings.platform.stream in an image, over mcpplibs.os' process (the manifest selects this unit for
// the openkal targets). The child is a unit of its own; a session without a controlling terminal is
// not one of openkal's guarantees.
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
    o.program = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = os::process::stdio::null;
    o.out = os::process::stdio::pipe;
    o.err = os::process::stdio::pipe;
    o.own_unit = true;
    xlings::platform_impl::with_live_environment(o);
    auto started = os::process::process::spawn(o);
    if (!started) return started.error().code == os::errc::not_found ? 127 : 125;
    auto& child = *started;
    std::mutex speaking;   // the callback hears one stream at a time, as on the other targets
    std::jthread errors([&child, &output, &speaking] {
        for (;;) {
            auto chunk = child.read_error();
            if (!chunk || chunk->empty()) break;
            std::lock_guard hold(speaking);
            output("stderr", *chunk);
        }
    });
    bool was_cancelled = false;
    std::chrono::steady_clock::time_point term_sent{};
    constexpr auto kCancelGrace = std::chrono::seconds(10);
    for (;;) {
        auto chunk = child.read_output_for(std::chrono::milliseconds{20});
        if (!chunk) break;
        if (*chunk) {
            if ((*chunk)->empty()) break;
            std::lock_guard hold(speaking);
            output("stdout", **chunk);
        }
        if (cancelled && cancelled()) {
            const auto now = std::chrono::steady_clock::now();
            if (!was_cancelled) { was_cancelled = true; term_sent = now; child.terminate(); }
            else if (now - term_sent >= kCancelGrace) child.kill();
        }
    }
    auto status = child.wait();
    child.end_unit();
    errors.join();
    if (was_cancelled) return 130;
    return status ? status->shell_code() : 125;
}

}  // namespace xlings::platform::stream
