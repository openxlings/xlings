// xlings.platform:os, what mcpplibs.os answers: one implementation for every target (os.cppm says
// which names are the host units').
module xlings.platform;

import std;
import mcpplibs.os;
import xlings.runtime.cancellation;

namespace os = mcpplibs::os;

namespace xlings::platform {

// argv with a deadline, in a unit of its own that holds the terminal's foreground while it runs
// (openkal 0.26.3, clause 7.20; mcpplibs.os spawn_options::foreground), so an editor or an installer
// drawing progress is not stopped the first time it touches the terminal. Late, the program is asked
// to end, given two seconds, and its unit is then ended whole (124); a unit cannot be asked politely
// (openkal), its program can. The foreground is taken back once it has ended. The program is found
// on this process's PATH as it is now, as the environment it receives is (with_live_environment).
// One implementation for every target.
int run_argv_with_timeout(const std::vector<std::string>& argv, std::chrono::milliseconds limit) {
    if (argv.empty()) return 127;
    os::process::spawn_options o;
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = o.out = o.err = os::process::stdio::inherit;
    o.own_unit = true;
    o.foreground = true;
    platform_impl::with_live_environment(o);
    o.program = argv.front();
    if (!os::fs::names_a_place(argv.front())) {
        // Windows' names have no case: its PATH is spelled `Path'.
        const auto is_path = [](std::string_view name) {
            if (os::host() != os::platform::windows) return name == "PATH";
            return name.size() == 4 && std::ranges::equal(name, std::string_view("PATH"), [](char a, char b) {
                return (a >= 'a' && a <= 'z' ? static_cast<char>(a - 'a' + 'A') : a) == b;
            });
        };
        std::string path;
        for (const auto& [name, value] : o.env)
            if (is_path(name) && value) path = *value;
        auto found = os::env::find_executable(argv.front(), path);
        if (!found) return 127;
        o.program = *found;
    }
    // The program's handle is released before the foreground is taken back: an ended program the
    // system keeps until it is collected is still a member of its unit (openkal 0.26.3, clause 7.20).
    int code = 126;
    {
        auto p = os::process::process::spawn(o);
        if (!p) return p.error().code == os::errc::not_found ? 127 : 126;
        // No limit (a year or more, milliseconds::max()): never late.
        const bool limited = limit < std::chrono::hours(24 * 365);
        std::optional<os::process::exit_status> ended;
        if (!limited) {
            if (auto st = p->wait()) ended = *st;
        } else if (auto st = p->wait_for(limit); st && *st) {
            ended = **st;
        }
        if (!ended && limited) {
            p->terminate();
            if (auto st = p->wait_for(std::chrono::seconds(2)); !st || !*st) {
                p->kill();
                (void)p->wait();
            }
            code = 124;
        } else if (ended) {
            code = ended->shell_code();
        }
    }
    (void)os::process::take_foreground();
    return code;
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

// What a program xlings starts inherits: this process's environment now, set_env_variable's
// changes included (os.cppm, live_environment).
void with_live_environment(os::process::spawn_options& o) {
    o.clear_env = true;
    for (const auto& entry : live_environment()) {
        const auto eq = entry.find('=', 1);   // Windows' "=C:=C:\\dir" names begin with '='
        if (eq == std::string::npos) continue;
        o.env.emplace_back(entry.substr(0, eq), entry.substr(eq + 1));
    }
}

namespace {

// The system's shell running one command line: `/bin/sh -c <cmd>`, or `cmd.exe /c <cmd>` handed the
// line as it is (cmd's own grammar, not the C runtime's quoting).
os::process::spawn_options shell_(const std::string& cmd) {
    os::process::spawn_options o;
    if (os::host() == os::platform::windows) {
        auto comspec = os::env::get("ComSpec");
        o.program = comspec && !comspec->empty() ? std::filesystem::path(*comspec)
                                                 : std::filesystem::path("cmd.exe");
        o.one_string = true;
        o.args = {"/c", cmd};
    } else {
        o.program = "/bin/sh";
        o.args = {"-c", cmd};
    }
    o.in = os::process::stdio::inherit;
    o.out = os::process::stdio::pipe;
    o.err = os::process::stdio::output;
    with_live_environment(o);
    return o;
}

int code_of_(const os::process::exit_status& s) { return s.by_environment ? -1 : s.code; }

}  // namespace

std::filesystem::path get_executable_path() {
    auto image = os::env::image();
    if (!image) return {};
    std::error_code ec;
    auto real = std::filesystem::canonical(*image, ec);
    return ec ? *image : real;
}

int get_pid() {
    auto self = os::process::self();
    return self ? static_cast<int>(self->id) : -1;
}

bool is_process_alive(int pid) {
    if (pid <= 0) return false;
    return os::process::describe(static_cast<std::uint64_t>(pid)).has_value();
}

std::string get_home_dir() {
    if (auto home = os::dirs::home(); home && !home->empty()) return home->string();
    return ".";
}

std::pair<int, std::string> run_command_capture(const std::string& cmd) {
    // Spawned here rather than by os::process::run, which reads the two streams apart.
    auto child = os::process::process::spawn(shell_(cmd));
    if (!child) return {-1, std::string{}};
    std::string output;
    for (;;) {
        auto chunk = child->read_output();
        if (!chunk || chunk->empty()) break;
        output += *chunk;
    }
    auto status = child->wait();
    if (!status) return {-1, output};
    return {status->shell_code(), output};
}

auto spawn_command(const std::string& cmd) -> ProcessHandle {
    auto options = shell_(cmd);
    options.own_unit = true;
    auto started = os::process::process::spawn(options);
    if (!started) return {};
    auto child = std::make_shared<os::process::process>(std::move(*started));
    return ProcessHandle{.pid = static_cast<int>(child->id()), .child = child};
}

auto wait_or_kill(const ProcessHandle& h,
                  CancellationToken* cancel,
                  std::chrono::milliseconds timeout) -> std::pair<int, std::string> {
    auto* child = static_cast<os::process::process*>(h.child.get());
    if (!child || !child->valid()) return {-1, ""};

    std::string output;
    bool ended_output = false;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    // What is left once it has ended; a descendant still holding the pipe ends the read at once.
    auto drain = [&] {
        while (!ended_output) {
            auto chunk = child->read_output_for(std::chrono::milliseconds{0});
            if (!chunk || !*chunk || (*chunk)->empty()) break;
            output += **chunk;
        }
    };

    while (true) {
        if (!ended_output) {
            auto chunk = child->read_output_for(std::chrono::milliseconds{100});
            if (!chunk) ended_output = true;
            else if (*chunk) {
                if ((*chunk)->empty()) ended_output = true;
                else output += **chunk;
            }
        }
        auto status = ended_output ? child->wait_for(std::chrono::milliseconds{100}) : child->try_wait();
        if (status && *status) {
            drain();
            child->end_unit();
            return {code_of_(**status), output};
        }
        if (!status) return {-1, output};
        if (cancel && cancel->is_cancelled()) break;
        if (std::chrono::steady_clock::now() >= deadline) break;
    }

    // A request first, then by force after a grace period of two seconds.
    child->terminate();
    auto ended = child->wait_for(std::chrono::seconds{2});
    if (!ended || !*ended) {
        child->kill();
        (void)child->wait();
    }
    child->end_unit();
    drain();
    return {-1, output};
}

bool supports_rewrite_output() { return os::terminal::sequences(os::terminal::stream::out); }

bool stderr_is_terminal() { return os::terminal::sequences(os::terminal::stream::err); }

bool stdin_is_terminal() { return os::terminal::interactive(os::terminal::stream::in); }

std::optional<bool> parse_terminal_bg_is_light(std::string_view s) {
    auto p = s.find("rgb:");
    if (p == std::string_view::npos || p + 4 + 14 > s.size()) return std::nullopt;
    auto hex4 = [&](std::size_t off) -> int {
        int v = 0;
        for (int i = 0; i < 4 && off + i < s.size(); ++i) {
            char c = s[off + i];
            int d = (c >= '0' && c <= '9') ? c - '0'
                  : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (d < 0) return -1;
            v = v * 16 + d;
        }
        return v;  // 16-bit channel, 0..65535
    };
    int r = hex4(p + 4), g = hex4(p + 9), b = hex4(p + 14);
    if (r < 0 || g < 0 || b < 0) return std::nullopt;
    // Rec. 601 luma; threshold at half-bright.
    return (0.299 * r + 0.587 * g + 0.114 * b) > 32768.0;
}

void make_files_executable(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return;
    for (auto it = std::filesystem::directory_iterator(dir, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec)) (void)os::fs::set_executable(it->path(), true);
    }
}

bool can_write(const std::filesystem::path& p) { return os::fs::writable(p); }

}  // namespace xlings::platform_impl
