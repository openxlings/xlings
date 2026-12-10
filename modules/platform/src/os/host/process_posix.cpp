// xlings.platform:process on Linux and macOS (the manifest selects this unit); what the two answer
// apart is in host/linux.cpp and host/macos.cpp.
module;

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

module xlings.platform;

import std;
import mcpplibs.os;

namespace xlings::platform {

namespace sig {
extern const int interrupt = SIGINT, quit = SIGQUIT, terminate = SIGTERM, hangup = SIGHUP,
          pipe = SIGPIPE, kill = SIGKILL, child = SIGCHLD, user2 = SIGUSR2;
}  // namespace sig

int exit_code(const ExitStatus& s) {
    return s.exited ? s.code : 128 + s.signal;
}

int last_error() { return errno; }
std::string error_text(int error) { return std::strerror(error); }
bool is_not_found(int error) { return error == ENOENT; }
bool is_not_executable(int error) { return error == EACCES || error == ENOEXEC || error == EISDIR; }

void close_fds(std::vector<int>& fds) {
    for (int fd : fds) close_fd(fd);
    fds.clear();
}

namespace {

// The descriptor flags Linux sets atomically; macOS sets them after the fact
// (nothing here is threaded between the two calls).
void cloexec(int fd) { if (fd >= 0) ::fcntl(fd, F_SETFD, FD_CLOEXEC); }

std::vector<std::string> env_strings(const std::map<std::string, std::string>& env) {
    std::vector<std::string> out;
    out.reserve(env.size());
    for (const auto& [k, v] : env) out.push_back(k + "=" + v);
    return out;
}

std::vector<char*> c_array(std::vector<std::string>& v) {
    std::vector<char*> out;
    for (auto& s : v) out.push_back(s.data());
    out.push_back(nullptr);
    return out;
}

ExitStatus decode(int status) {
    if (WIFEXITED(status)) return {true, WEXITSTATUS(status), 0};
    if (WIFSIGNALED(status)) return {false, 0, WTERMSIG(status)};
    return {false, 0, 0};
}

int g_signal_pipe[2] = {-1, -1};

extern "C" void on_routed_signal(int s) {
    const int saved = errno;
    const unsigned char b = static_cast<unsigned char>(s);
    (void)::write(g_signal_pipe[1], &b, 1);
    errno = saved;
}

// sockaddr_un holds ~108 bytes; a longer path goes through its directory
// (/proc/self/fd/<n>/name on Linux).
struct UnixAddr {
    sockaddr_un addr{};
    socklen_t len{};
    int dirfd { -1 };
    ~UnixAddr() { if (dirfd >= 0) ::close(dirfd); }
};

bool make_addr(const std::filesystem::path& path, UnixAddr& a) {
    a.addr.sun_family = AF_UNIX;
    auto s = path.string();
    if (s.size() >= sizeof(a.addr.sun_path)) {
        if (!xlings::platform_impl::short_socket_name(path, s, a.dirfd)) return false;
        if (s.size() >= sizeof(a.addr.sun_path)) return false;
    }
    std::memcpy(a.addr.sun_path, s.c_str(), s.size() + 1);
    a.len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + s.size() + 1);
    return true;
}

// One message per datagram. Linux: SOCK_SEQPACKET keeps the boundary. macOS
// has no SEQPACKET for AF_UNIX: a stream, each message framed by a 4-byte
// big-endian length, its descriptors riding on the frame's header.
constexpr int kMessageSocket = mcpplibs::os::is_macos ? SOCK_STREAM : SOCK_SEQPACKET;

int seqpacket_socket() {
    const int fd = ::socket(AF_UNIX, kMessageSocket, 0);
    cloexec(fd);
    return fd;
}

}  // namespace

bool send_signal(int pid, int signal) { return pid > 0 && ::kill(pid, signal) == 0; }
bool send_signal_group(int pgid, int signal) { return pgid > 0 && ::kill(-pgid, signal) == 0; }

int route_signals(std::initializer_list<int> forward, std::initializer_list<int> ignore) {
    if (g_signal_pipe[0] < 0) {
        if (::pipe(g_signal_pipe) != 0) return -1;
        for (int fd : g_signal_pipe) {
            cloexec(fd);
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        }
    }
    struct sigaction sa{};
    sa.sa_handler = on_routed_signal;
    sigemptyset(&sa.sa_mask);
    for (int s : forward) ::sigaction(s, &sa, nullptr);
    ignore_signals(ignore);
    return g_signal_pipe[0];
}

std::vector<int> pending_signals() {
    std::vector<int> out;
    unsigned char b;
    while (g_signal_pipe[0] >= 0 && ::read(g_signal_pipe[0], &b, 1) == 1) out.push_back(b);
    return out;
}

void ignore_signals(std::initializer_list<int> signals) {
    struct sigaction ign{};
    ign.sa_handler = SIG_IGN;
    for (int s : signals) ::sigaction(s, &ign, nullptr);
}

void reset_signals() {
    for (int s : {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGPIPE, SIGCHLD}) ::signal(s, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    ::sigprocmask(SIG_SETMASK, &none, nullptr);
}

int fork_process() {
    std::fflush(nullptr);
    return static_cast<int>(::fork());
}

void exit_now(int code) { ::_exit(code); }

int exec_path(const std::vector<std::string>& argv, const std::map<std::string, std::string>& env) {
    if (argv.empty()) return EINVAL;
    auto args = argv;
    auto envs = env_strings(env);
    auto av = c_array(args);
    auto ev = c_array(envs);
    ::execve(av[0], av.data(), ev.data());
    return errno;
}

int exec_program(const std::vector<std::string>& argv, const std::map<std::string, std::string>& env) {
    if (argv.empty()) return EINVAL;
    if (argv[0].find('/') != std::string::npos) return exec_path(argv, env);
    auto args = argv;
    auto envs = env_strings(env);
    auto av = c_array(args);
    auto ev = c_array(envs);
    std::string path = "/usr/local/bin:/usr/bin:/bin";
    if (auto it = env.find("PATH"); it != env.end()) path = it->second;
    int saved = ENOENT;
    std::size_t start = 0;
    while (start <= path.size()) {
        auto end = path.find(':', start);
        if (end == std::string::npos) end = path.size();
        auto dir = path.substr(start, end - start);
        if (dir.empty()) dir = ".";
        const auto candidate = dir + "/" + argv[0];
        ::execve(candidate.c_str(), av.data(), ev.data());
        if (errno == EACCES) saved = EACCES;
        else if (errno != ENOENT && errno != ENOTDIR) saved = errno;
        start = end + 1;
    }
    return saved;
}

std::optional<ExitStatus> wait_process(int pid, bool block) {
    int status = 0;
    pid_t r;
    do { r = ::waitpid(pid, &status, block ? 0 : WNOHANG); } while (r < 0 && errno == EINTR);
    if (r != pid) return std::nullopt;
    return decode(status);
}

std::optional<std::pair<int, ExitStatus>> reap_child() {
    int status = 0;
    const pid_t r = ::waitpid(-1, &status, WNOHANG);
    if (r <= 0) return std::nullopt;
    return std::pair{static_cast<int>(r), decode(status)};
}

bool new_session() { return ::setsid() >= 0; }
bool give_to(const std::filesystem::path& path, unsigned uid, unsigned gid) {
    return ::lchown(path.c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) == 0;
}

bool become_user(unsigned uid, unsigned gid) {
    if (::setgroups(0, nullptr) != 0 && ::getuid() == 0) return false;
    return ::setgid(static_cast<gid_t>(gid)) == 0 && ::setuid(static_cast<uid_t>(uid)) == 0;
}
bool take_controlling_terminal() { return ::ioctl(0, TIOCSCTTY, 0) == 0; }

void redirect_stdio(std::span<const int> fds) {
    for (std::size_t i = 0; i < 3 && i < fds.size(); ++i) ::dup2(fds[i], static_cast<int>(i));
    for (int fd : fds) if (fd > 2) ::close(fd);
}

namespace {
// The terminal this process group holds in the foreground, if any.
int foreground_terminal_() {
    for (int fd = 0; fd != 3; ++fd)
        if (::isatty(fd) && ::tcgetpgrp(fd) == ::getpgrp()) return fd;
    return -1;
}
// tcsetpgrp from a background group raises SIGTTOU; a blocked one does not.
void give_terminal_(int fd, int pgid) {
    sigset_t ttou, saved;
    sigemptyset(&ttou);   // unqualified: a macro on macOS
    sigaddset(&ttou, SIGTTOU);
    ::sigprocmask(SIG_BLOCK, &ttou, &saved);
    (void)::tcsetpgrp(fd, pgid);
    ::sigprocmask(SIG_SETMASK, &saved, nullptr);
}
}

int run_argv_with_timeout(const std::vector<std::string>& argv, std::chrono::milliseconds limit) {
    if (argv.empty()) return 127;
    // The child gets its own process group so a late one is killed whole. A
    // group that is not the terminal's foreground is stopped by the kernel
    // the moment it touches the terminal (SIGTTOU/SIGTTIN) -- an install's
    // progress, an editor -- and the deadline is all that ends it. So, as a
    // shell does for a job: the terminal goes to the child's group while it
    // runs (Ctrl-C reaches it) and comes back after.
    const int terminal = foreground_terminal_();
    const int pid = fork_process();
    if (pid < 0) return 126;
    if (pid == 0) {
        ::setpgid(0, 0);
        if (terminal >= 0) give_terminal_(terminal, ::getpgrp());
        const int e = exec_program(argv, environment());
        ::_exit(e == ENOENT ? 127 : 126);
    }
    ::setpgid(pid, pid);
    if (terminal >= 0) give_terminal_(terminal, pid);
    struct Reclaim {
        int fd;
        ~Reclaim() { if (fd >= 0) give_terminal_(fd, ::getpgrp()); }
    } reclaim{terminal};
    // No limit (a year or more, milliseconds::max()): never late -- the sum
    // in the clock's nanoseconds would overflow into the past.
    const bool limited = limit < std::chrono::hours(24 * 365);
    const auto deadline = limited ? std::chrono::steady_clock::now() + limit : std::chrono::steady_clock::time_point::max();
    while (true) {
        if (auto s = wait_process(pid, false)) return exit_code(*s);
        if (limited && std::chrono::steady_clock::now() >= deadline) {
            send_signal_group(pid, SIGTERM);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            send_signal_group(pid, SIGKILL);
            (void)wait_process(pid, true);
            return 124;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

namespace {
volatile std::sig_atomic_t g_unattended_stop = 0;
void note_unattended_stop_(int signal) { g_unattended_stop = signal; }
}

int run_shell_unattended(const std::string& command, std::optional<std::chrono::milliseconds> limit) {
    // Held, not blocked: another thread of this process may take the signal,
    // and a handler sees it whichever thread does.
    constexpr int stops[] = {SIGINT, SIGQUIT, SIGTERM, SIGHUP};
    struct sigaction note{}, saved[std::size(stops)]{};
    note.sa_handler = note_unattended_stop_;
    sigemptyset(&note.sa_mask);
    g_unattended_stop = 0;
    for (std::size_t i = 0; i != std::size(stops); ++i) ::sigaction(stops[i], &note, &saved[i]);
    const auto restore = [&] {
        for (std::size_t i = 0; i != std::size(stops); ++i) ::sigaction(stops[i], &saved[i], nullptr);
    };
    const int parent = ::getpid();
    const int pid = fork_process();
    if (pid < 0) { restore(); return 126; }
    if (pid == 0) {
        ::setsid();
        // A child of nobody's must not outlive the one who started it (Linux; nothing elsewhere).
        if (!xlings::platform_impl::die_with_parent(parent)) ::_exit(130);
        reset_signals();
        if (const int null = ::open("/dev/null", O_RDONLY); null >= 0) {
            ::dup2(null, 0);
            if (null != 0) ::close(null);
        }
        ::execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }
    // The session's leader leads its first group: the shell and what it
    // runs. Asked first, then made to.
    const auto end_it = [pid] {
        send_signal_group(pid, SIGTERM);
        std::optional<ExitStatus> ended;
        for (int i = 0; i != 100 && !(ended = wait_process(pid, false)); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (!ended) {
            send_signal_group(pid, SIGKILL);
            (void)wait_process(pid, true);
        }
    };
    const auto deadline = limit ? std::optional(std::chrono::steady_clock::now() + *limit) : std::nullopt;
    int rc = 0;
    while (true) {
        if (auto s = wait_process(pid, false)) { rc = exit_code(*s); break; }
        if (const int stop = g_unattended_stop) { end_it(); rc = 128 + stop; break; }
        if (deadline && std::chrono::steady_clock::now() >= *deadline) { end_it(); rc = 124; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    restore();
    if (const int stop = g_unattended_stop) ::raise(stop);  // as if it had come now
    return rc;
}

UserIds user_ids() {
    return {static_cast<unsigned>(::getuid()), static_cast<unsigned>(::getgid()),
            static_cast<unsigned>(::geteuid())};
}

bool stdout_is_terminal() { return ::isatty(1) == 1; }

bool in_terminal_foreground() {
    // Only the CONTROLLING terminal stops a background group (SIGTTOU /
    // SIGTTIN); tcgetpgrp fails on any other, and there is nothing to fear.
    for (int fd = 0; fd != 3; ++fd) {
        if (!::isatty(fd)) continue;
        const auto foreground = ::tcgetpgrp(fd);
        if (foreground < 0) continue;
        return foreground == ::getpgrp();
    }
    return true;
}

std::map<std::string, std::string> environment() {
    std::map<std::string, std::string> env;
    // The C library's live block: what setenv changed since the start is in it (mcpplibs.os' view
    // is the one the program started with).
    for (const auto& entry : xlings::platform_impl::live_environment()) {
        std::string_view kv(entry);
        if (auto eq = kv.find('='); eq != std::string_view::npos)
            env[std::string(kv.substr(0, eq))] = std::string(kv.substr(eq + 1));
    }
    return env;
}

void unset_env_variable(const std::string& name) { ::unsetenv(name.c_str()); }

bool set_inheritable(int fd, bool inheritable) {
    return fd >= 0 && ::fcntl(fd, F_SETFD, inheritable ? 0 : FD_CLOEXEC) == 0;
}

std::optional<std::array<int, 2>> make_pipe(bool close_on_exec) {
    int p[2];
    if (::pipe(p) != 0) return std::nullopt;
    if (close_on_exec) { cloexec(p[0]); cloexec(p[1]); }
    return std::array<int, 2>{p[0], p[1]};
}

std::optional<std::array<int, 2>> make_socket_pair() {
    int p[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) return std::nullopt;
    cloexec(p[0]);   // macOS has no SOCK_CLOEXEC
    cloexec(p[1]);
    return std::array<int, 2>{p[0], p[1]};
}

bool read_exact(int fd, void* buf, std::size_t size) {
    auto* p = static_cast<char*>(buf);
    while (size > 0) {
        const auto n = ::read(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

std::optional<std::array<int, 2>> open_pty(int size_from) {
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) return std::nullopt;
    const char* name = (::grantpt(master) == 0 && ::unlockpt(master) == 0) ? ::ptsname(master) : nullptr;
    const int slave = name ? ::open(name, O_RDWR | O_NOCTTY) : -1;
    if (slave < 0) { ::close(master); return std::nullopt; }
    cloexec(master);
    cloexec(slave);
    if (size_from >= 0) (void)copy_window_size(size_from, master);
    return std::array<int, 2>{master, slave};
}

bool copy_window_size(int from, int to) {
    struct winsize have{}, want{};
    if (::ioctl(from, TIOCGWINSZ, &want) != 0) return false;
    if (::ioctl(to, TIOCGWINSZ, &have) == 0 && have.ws_row == want.ws_row
        && have.ws_col == want.ws_col && have.ws_xpixel == want.ws_xpixel
        && have.ws_ypixel == want.ws_ypixel)
        return false;
    // Setting it on the master signals SIGWINCH to the terminal's foreground
    // process group, which is what a resize means to the program there.
    return ::ioctl(to, TIOCSWINSZ, &want) == 0;
}

std::optional<std::string> make_terminal_raw(int fd) {
    if (!::isatty(fd)) return std::nullopt;
    struct termios saved{};
    if (::tcgetattr(fd, &saved) != 0) return std::nullopt;
    struct termios raw = saved;
    ::cfmakeraw(&raw);
    if (::tcsetattr(fd, TCSANOW, &raw) != 0) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(&saved), sizeof(saved));
}

bool is_terminal(int fd) { return fd >= 0 && ::isatty(fd) == 1; }

std::optional<std::string> terminal_state(int fd) {
    if (!::isatty(fd)) return std::nullopt;
    struct termios saved{};
    if (::tcgetattr(fd, &saved) != 0) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(&saved), sizeof(saved));
}

void restore_terminal(int fd, const std::string& saved) {
    if (saved.size() != sizeof(struct termios)) return;
    struct termios t{};
    std::memcpy(&t, saved.data(), sizeof(t));
    (void)::tcsetattr(fd, TCSADRAIN, &t);
}

void relay_terminal(int master, int in, int out) {
    // No allocation in this loop: it runs as a thread of a process that
    // forks, and a child forked while this thread held the allocator's lock
    // would deadlock before it reached exec.
    char buf[16384];
    bool input_open = in >= 0;
    auto write_all = [](int fd, const char* p, ::ssize_t n) {
        while (n > 0) {
            const auto w = ::write(fd, p, static_cast<std::size_t>(n));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) return false;
            p += w;
            n -= w;
        }
        return true;
    };
    // The window size is the caller's terminal's, read again every 100 ms:
    // a resize signals the caller's foreground group (the joining xlings),
    // not this process, so it is followed here -- also after the caller's
    // input has ended (a pane resized while output still runs).
    while (true) {
        struct pollfd p[2] = {{master, POLLIN, 0}, {input_open ? in : -1, POLLIN, 0}};
        const int r = ::poll(p, 2, 100);
        if (r < 0 && errno != EINTR) return;
        if (in >= 0) (void)copy_window_size(in, master);
        if (r <= 0) continue;
        if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            const auto n = ::read(master, buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            // EIO: every descriptor of the terminal's other side is closed,
            // which is the end of what ran on it.
            if (n <= 0) return;
            if (!write_all(out, buf, n)) return;
        }
        if (input_open && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            const auto n = ::read(in, buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0 || !write_all(master, buf, n)) input_open = false;
        }
    }
}

int open_null() {
    const int fd = ::open("/dev/null", O_RDWR);
    cloexec(fd);
    return fd;
}

int open_for_append(const std::filesystem::path& path) {
    return ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
}

int open_for_read(const std::filesystem::path& path) {
    return ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
}

int poll_fds(std::span<PollFd> fds, int timeout_ms) {
    std::vector<pollfd> p;
    p.reserve(fds.size());
    for (auto& f : fds) p.push_back({f.fd, POLLIN, 0});
    int n;
    do { n = ::poll(p.data(), p.size(), timeout_ms); } while (n < 0 && errno == EINTR);
    for (std::size_t i = 0; i < fds.size(); ++i) {
        fds[i].readable = (p[i].revents & POLLIN) != 0;
        fds[i].closed = (p[i].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0;
    }
    return n < 0 ? 0 : n;
}

int unix_listen(const std::filesystem::path& path) {
    const int fd = seqpacket_socket();
    if (fd < 0) return -1;
    UnixAddr a;
    if (!make_addr(path, a)) { ::close(fd); return -1; }
    ::unlink(path.c_str());
    const auto old = ::umask(0077);
    const int rc = ::bind(fd, reinterpret_cast<sockaddr*>(&a.addr), a.len);
    ::umask(old);
    if (rc != 0 || ::listen(fd, 16) != 0) { ::close(fd); return -1; }
    return fd;
}

int unix_connect(const std::filesystem::path& path) {
    const int fd = seqpacket_socket();
    if (fd < 0) return -1;
    UnixAddr a;
    if (!make_addr(path, a) || ::connect(fd, reinterpret_cast<sockaddr*>(&a.addr), a.len) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

int unix_accept(int listen_fd) {
    const int fd = ::accept(listen_fd, nullptr, nullptr);
    cloexec(fd);
    return fd;
}

int unix_connect_stream(const std::filesystem::path& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    cloexec(fd);
    UnixAddr a;
    if (!make_addr(path, a) || ::connect(fd, reinterpret_cast<sockaddr*>(&a.addr), a.len) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

int unix_listen_stream(const std::filesystem::path& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    cloexec(fd);
    UnixAddr a;
    if (!make_addr(path, a)) { ::close(fd); return -1; }
    ::unlink(path.c_str());
    const auto old = ::umask(0077);
    const int rc = ::bind(fd, reinterpret_cast<sockaddr*>(&a.addr), a.len);
    ::umask(old);
    if (rc != 0 || ::listen(fd, 16) != 0) { ::close(fd); return -1; }
    return fd;
}

std::optional<std::size_t> read_some(int fd, std::span<char> buf) {
    for (;;) {
        const auto n = ::read(fd, buf.data(), buf.size());
        if (n >= 0) return static_cast<std::size_t>(n);
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return std::optional<std::size_t>(std::nullopt);
        return std::nullopt;
    }
}

bool write_all(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto n = ::write(fd, data.data(), data.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                pollfd p{fd, POLLOUT, 0};
                ::poll(&p, 1, 1000);
                continue;
            }
            return false;
        }
        data.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

int open_device(const std::filesystem::path& path) {
    return ::open(path.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
}

bool make_fifo(const std::filesystem::path& path, unsigned mode) {
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0) return S_ISFIFO(st.st_mode);
    if (::mkfifo(path.c_str(), static_cast<mode_t>(mode)) != 0) return false;
    // Whatever the umask was: who may write is the mode's to say.
    return ::chmod(path.c_str(), static_cast<mode_t>(mode)) == 0;
}

std::optional<std::pair<unsigned short, unsigned short>> terminal_size(int fd) {
    winsize w{};
    if (::ioctl(fd, TIOCGWINSZ, &w) != 0) return std::nullopt;
    return std::pair<unsigned short, unsigned short>{w.ws_row, w.ws_col};
}

bool set_terminal_size(int fd, unsigned short rows, unsigned short cols) {
    winsize w{};
    w.ws_row = rows;
    w.ws_col = cols;
    return ::ioctl(fd, TIOCSWINSZ, &w) == 0;
}

bool process_alive(int pid) { return pid > 0 && (::kill(pid, 0) == 0 || errno == EPERM); }

bool can_list_processes() {
    std::error_code ec;
    return std::filesystem::is_directory("/proc/self", ec);
}

std::vector<OwnProcess> own_processes() {
    std::vector<OwnProcess> out;
    if (!can_list_processes()) return out;
    const auto uid = ::getuid();
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.empty() || !std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; })) continue;
        struct stat st {};
        if (::stat(it->path().c_str(), &st) != 0 || st.st_uid != uid) continue;
        OwnProcess p;
        p.pid = std::stoi(name);
        std::error_code lec;
        p.exe = std::filesystem::read_symlink(it->path() / "exe", lec);
        std::ifstream in(it->path() / "cmdline", std::ios::binary);
        std::string arg;
        while (std::getline(in, arg, '\0')) p.argv.push_back(arg);
        out.push_back(std::move(p));
    }
    return out;
}

std::optional<int> spawn_detached(const std::vector<std::string>& argv, const std::filesystem::path& log) {
    if (argv.empty()) return std::nullopt;
    int report[2];
    if (::pipe(report) != 0) return std::nullopt;
    const pid_t first = ::fork();
    if (first < 0) { ::close(report[0]); ::close(report[1]); return std::nullopt; }
    if (first == 0) {
        ::close(report[0]);
        ::setsid();
        const pid_t second = ::fork();
        if (second != 0) {
            int pid = second;
            (void)!::write(report[1], &pid, sizeof pid);
            ::_exit(second < 0 ? 1 : 0);
        }
        ::close(report[1]);
        const int in = ::open("/dev/null", O_RDONLY);
        const int out = ::open(log.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (in >= 0) ::dup2(in, 0);
        if (out >= 0) { ::dup2(out, 1); ::dup2(out, 2); }
        // Detached: nothing of whoever started it beyond its own streams (a
        // descriptor left open would keep a pipe its starter's reader waits on).
        const long limit = std::min<long>(::sysconf(_SC_OPEN_MAX) > 0 ? ::sysconf(_SC_OPEN_MAX) : 1024, 65536);
        for (int fd = 3; fd < limit; ++fd) ::close(fd);
        std::vector<char*> args;
        for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
        args.push_back(nullptr);
        ::execv(args[0], args.data());
        ::_exit(127);
    }
    ::close(report[1]);
    int pid = -1;
    const bool got = ::read(report[0], &pid, sizeof pid) == static_cast<ssize_t>(sizeof pid);
    ::close(report[0]);
    int status = 0;
    ::waitpid(first, &status, 0);
    if (!got || pid <= 0) return std::nullopt;
    return pid;
}

std::optional<std::array<int, 2>> unix_pair() {
    int p[2];
    if (::socketpair(AF_UNIX, kMessageSocket, 0, p) != 0) return std::nullopt;
    cloexec(p[0]);
    cloexec(p[1]);
    return std::array<int, 2>{p[0], p[1]};
}

std::optional<std::array<int, 2>> unix_stream_pair() {
    int p[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) return std::nullopt;
    cloexec(p[0]);
    cloexec(p[1]);
    return std::array<int, 2>{p[0], p[1]};
}

int current_pid() { return static_cast<int>(::getpid()); }

std::optional<SharedMemory> map_shared_file(const std::filesystem::path& path, std::size_t size) {
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return std::nullopt;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || (static_cast<std::size_t>(st.st_size) < size && ::ftruncate(fd, static_cast<off_t>(size)) != 0)) {
        ::close(fd);
        return std::nullopt;
    }
    void* at = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (at == MAP_FAILED) { ::close(fd); return std::nullopt; }
    return SharedMemory{fd, static_cast<std::byte*>(at), size};
}

void release_shared_memory(SharedMemory& m) {
    if (m.data) ::munmap(m.data, m.size);
    if (m.fd >= 0) ::close(m.fd);
    m = SharedMemory{};
}

}  // namespace xlings::platform
