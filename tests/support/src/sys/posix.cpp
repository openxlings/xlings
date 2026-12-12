// xlings.test.support.sys on Linux and macOS: the POSIX calls, and what every system has written
// with them (the manifest selects this unit for both; src/sys.cppm says why).
module;

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

module xlings.test.support.sys;

import std;

namespace xlings::test::sys {

namespace posix {

const int o_rdonly = O_RDONLY, o_rdwr = O_RDWR, o_noctty = O_NOCTTY, o_nonblock = O_NONBLOCK;
const int f_getfl = F_GETFL, f_setfl = F_SETFL;
const int wnohang = WNOHANG;
const int sigint = SIGINT, sigkill = SIGKILL, sigterm = SIGTERM;
const int eperm = EPERM, eacces = EACCES, eintr = EINTR;
const int af_unix = AF_UNIX, af_inet = AF_INET, sock_stream = SOCK_STREAM, sock_dgram = SOCK_DGRAM;
const int msg_nosignal = MSG_NOSIGNAL;

bool exited(int status) { return WIFEXITED(status); }
int exit_status(int status) { return WEXITSTATUS(status); }
bool signaled(int status) { return WIFSIGNALED(status); }
int term_signal(int status) { return WTERMSIG(status); }

int fork() { return ::fork(); }
void exit_now(int code) { ::_exit(code); }
int waitpid(int pid, int* status, int options) { return ::waitpid(pid, status, options); }
int kill(int pid, int signal) { return ::kill(pid, signal); }
int default_signal(int signal) { return ::signal(signal, SIG_DFL) == SIG_ERR ? -1 : 0; }
int close(int fd) { return ::close(fd); }
long read(int fd, void* buffer, std::size_t size) { return ::read(fd, buffer, size); }
long write(int fd, const void* buffer, std::size_t size) { return ::write(fd, buffer, size); }
long pread(int fd, void* buffer, std::size_t size, std::int64_t offset) {
    return ::pread(fd, buffer, size, static_cast<off_t>(offset));
}
int open(const char* path, int flags) { return ::open(path, flags); }
int fcntl(int fd, int command, int argument) { return ::fcntl(fd, command, argument); }
int dup2(int from, int to) { return ::dup2(from, to); }
int pipe(int (&fds)[2]) { return ::pipe(fds); }
int setsid() { return ::setsid(); }
int getpgrp() { return ::getpgrp(); }
int tcgetpgrp(int fd) { return ::tcgetpgrp(fd); }
unsigned getuid() { return ::getuid(); }
bool can_read_write(const char* path) { return ::access(path, R_OK | W_OK) == 0; }

namespace {

std::vector<char*> c_argv(std::vector<std::string>& args) {
    std::vector<char*> out;
    for (auto& a : args) out.push_back(a.data());
    out.push_back(nullptr);
    return out;
}

}  // namespace

int exec(const std::string& path, const std::vector<std::string>& argv) {
    auto copy = argv;
    auto args = c_argv(copy);
    return ::execv(path.c_str(), args.data());
}

int exec_found(const std::string& name, const std::vector<std::string>& argv) {
    auto copy = argv;
    auto args = c_argv(copy);
    return ::execvp(name.c_str(), args.data());
}

int posix_openpt(int flags) { return ::posix_openpt(flags); }
int grantpt(int fd) { return ::grantpt(fd); }
int unlockpt(int fd) { return ::unlockpt(fd); }
std::string ptsname(int fd) {
    const char* name = ::ptsname(fd);
    return name ? name : "";
}
int make_controlling_terminal(int fd) { return ::ioctl(fd, TIOCSCTTY, 0); }
int set_window_size(int fd, unsigned short rows, unsigned short columns) {
    winsize ws{};
    ws.ws_row = rows;
    ws.ws_col = columns;
    return ::ioctl(fd, TIOCSWINSZ, &ws);
}
std::optional<std::pair<unsigned short, unsigned short>> window_size(int fd) {
    winsize ws{};
    if (::ioctl(fd, TIOCGWINSZ, &ws) != 0) return std::nullopt;
    return std::pair{ws.ws_row, ws.ws_col};
}

int poll_readable(int fd, int timeout_ms) {
    pollfd p{fd, POLLIN, 0};
    return ::poll(&p, 1, timeout_ms);
}

int socket(int domain, int type, int protocol) { return ::socket(domain, type, protocol); }
int socket_pair(int (&fds)[2]) { return ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds); }

int connect_local(int fd, std::string_view path) {
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    if (path.size() >= sizeof a.sun_path) return -1;
    std::memcpy(a.sun_path, path.data(), path.size());
    socklen_t length = sizeof a;
    if (path.starts_with('@')) {
        a.sun_path[0] = '\0';   // an abstract name: its length, not a terminating NUL, ends it
        length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size());
    }
    return ::connect(fd, reinterpret_cast<sockaddr*>(&a), length);
}

long send(int fd, const void* buffer, std::size_t size, int flags) { return ::send(fd, buffer, size, flags); }
long recv(int fd, void* buffer, std::size_t size, int flags) { return ::recv(fd, buffer, size, flags); }

long send_to_loopback(int fd, const void* buffer, std::size_t size, std::uint16_t port) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return ::sendto(fd, buffer, size, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}

long send_with_descriptors(int fd, std::string_view bytes, std::span<const int> descriptors, int flags) {
    iovec io{const_cast<char*>(bytes.data()), bytes.size()};
    msghdr msg{};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    std::vector<char> control;
    if (!descriptors.empty()) {
        control.resize(CMSG_SPACE(sizeof(int) * descriptors.size()));
        msg.msg_control = control.data();
        msg.msg_controllen = control.size();
        cmsghdr* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * descriptors.size());
        std::memcpy(CMSG_DATA(c), descriptors.data(), sizeof(int) * descriptors.size());
    }
    return ::sendmsg(fd, &msg, flags);
}

long receive_with_descriptors(int fd, void* buffer, std::size_t size, std::vector<int>& fds) {
    iovec io{buffer, size};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 16)];
    msghdr msg{};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    const auto n = ::recvmsg(fd, &msg, 0);
    if (n < 0) return n;
    for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        const auto count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (std::size_t i = 0; i < count; ++i) {
            int d = -1;
            std::memcpy(&d, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
            fds.push_back(d);
        }
    }
    return n;
}

void* map_shared(int fd, std::size_t size, bool writable) {
    void* p = ::mmap(nullptr, size, PROT_READ | (writable ? PROT_WRITE : 0), MAP_SHARED, fd, 0);
    return p == MAP_FAILED ? nullptr : p;
}
int unmap(void* address, std::size_t size) { return ::munmap(address, size); }

}  // namespace posix

// ── Every system, written with POSIX's calls ────────────────────────

void set_env(std::string_view name, std::string_view value) {
    ::setenv(std::string(name).c_str(), std::string(value).c_str(), 1);
}

void unset_env(std::string_view name) { ::unsetenv(std::string(name).c_str()); }

std::uint64_t volume_of(const std::filesystem::path& path) {
    struct ::stat st {};
    if (::stat(path.c_str(), &st) != 0) return 0;
    return static_cast<std::uint64_t>(st.st_dev);
}

std::string user_name() {
    if (const char* u = std::getenv("USER"); u && *u) return u;
    if (auto* pw = ::getpwuid(::getuid()); pw && pw->pw_name) return pw->pw_name;
    return {};
}

int system_exit_code(int raw) {
    if (raw == -1) return -1;
    if (WIFEXITED(raw)) return WEXITSTATUS(raw);
    return 128 + (WIFSIGNALED(raw) ? WTERMSIG(raw) : 0);
}

std::intptr_t hold_open(const std::filesystem::path& path, bool) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    return fd < 0 ? -1 : fd;
}

void hold_close(std::intptr_t handle) {
    if (handle >= 0) ::close(static_cast<int>(handle));
}

std::string hold_read(std::intptr_t handle) {
    std::string out;
    std::array<char, 8192> buf{};
    off_t at = 0;
    for (;;) {
        const auto n = ::pread(static_cast<int>(handle), buf.data(), buf.size(), at);
        if (n <= 0) break;
        out.append(buf.data(), static_cast<std::size_t>(n));
        at += n;
    }
    return out;
}

shell_reply shell_output(std::string_view command) {
    shell_reply reply;
    std::FILE* fp = ::popen(std::string(command).c_str(), "r");
    if (!fp) return reply;
    std::array<char, 4096> buf{};
    while (const auto n = std::fread(buf.data(), 1, buf.size(), fp)) reply.out.append(buf.data(), n);
    const int rc = ::pclose(fp);
    reply.code = WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
    return reply;
}

// ── A program run ───────────────────────────────────────────────────

namespace {

std::string resolve_program(const std::string& prog, const std::map<std::string, std::string>& env) {
    if (prog.find('/') != std::string::npos) return prog;
    std::string path = "/usr/bin:/bin";
    if (auto it = env.find("PATH"); it != env.end()) path = it->second;
    std::size_t start = 0;
    while (start <= path.size()) {
        auto end = path.find(':', start);
        if (end == std::string::npos) end = path.size();
        auto dir = path.substr(start, end - start);
        if (!dir.empty()) {
            auto candidate = dir + "/" + prog;
            if (::access(candidate.c_str(), X_OK) == 0) return candidate;
        }
        start = end + 1;
    }
    return prog;
}

void set_nonblock(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

}  // namespace

run_reply run(const run_request& o) {
    run_reply r;
    if (o.argv.empty()) { r.err = "testkit::run: empty argv"; return r; }

    auto program = resolve_program(o.argv[0], o.env);
    std::vector<std::string> env_strings;
    for (auto& [k, v] : o.env) env_strings.push_back(k + "=" + v);
    std::vector<char*> envp;
    for (auto& s : env_strings) envp.push_back(s.data());
    envp.push_back(nullptr);
    std::vector<std::string> argv_copy = o.argv;
    std::vector<char*> argv;
    for (auto& s : argv_copy) argv.push_back(s.data());
    argv.push_back(nullptr);
    auto cwd = o.cwd.empty() ? std::filesystem::temp_directory_path() : o.cwd;
    auto cwd_s = cwd.string();

    int in_pipe[2] = {-1, -1}, out_pipe[2] = {-1, -1}, err_pipe[2] = {-1, -1};
    int master = -1;
    std::string slave_name;
    if (o.pty) {
        master = ::posix_openpt(O_RDWR | O_NOCTTY);
        if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0) {
            r.err = std::format("testkit::run: no pty: {}", std::strerror(errno));
            if (master >= 0) ::close(master);
            return r;
        }
        slave_name = ::ptsname(master);
        ::fcntl(master, F_SETFD, FD_CLOEXEC);
    } else {
        if (::pipe(in_pipe) != 0 || ::pipe(out_pipe) != 0 || ::pipe(err_pipe) != 0) {
            r.err = std::format("testkit::run: pipe: {}", std::strerror(errno));
            return r;
        }
        for (int fd : {in_pipe[1], out_pipe[0], err_pipe[0]})
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }

    const auto started = std::chrono::steady_clock::now();
    pid_t pid = ::fork();
    if (pid < 0) {
        r.err = std::format("testkit::run: fork: {}", std::strerror(errno));
        return r;
    }
    if (pid == 0) {
        if (o.pty) {
            ::setsid();
            int slave = ::open(slave_name.c_str(), O_RDWR);
            if (slave < 0) ::_exit(126);
            ::ioctl(slave, TIOCSCTTY, 0);
            if (o.pty_columns > 0) {
                winsize ws{};
                ws.ws_row = 24;
                ws.ws_col = o.pty_columns;
                ::ioctl(slave, TIOCSWINSZ, &ws);
            }
            ::dup2(slave, 0); ::dup2(slave, 1); ::dup2(slave, 2);
            if (slave > 2) ::close(slave);
            if (o.pty_background) {
                // This process keeps the terminal's foreground; the program
                // runs in a group of its own, as a shell's background job.
                pid_t job = ::fork();
                if (job < 0) ::_exit(126);
                if (job == 0) {
                    ::setpgid(0, 0);
                    if (::chdir(cwd_s.c_str()) != 0) ::_exit(126);
                    ::execve(program.c_str(), argv.data(), envp.data());
                    ::_exit(127);
                }
                ::setpgid(job, job);
                int st = 0;
                while (::waitpid(job, &st, WUNTRACED) < 0 && errno == EINTR) {}
                if (WIFSTOPPED(st)) {
                    std::fprintf(stderr, "testkit: the job was stopped by signal %d\n", WSTOPSIG(st));
                    ::kill(-job, SIGKILL);
                    ::_exit(o.stopped_code);
                }
                ::_exit(WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
            }
        } else {
            ::setpgid(0, 0);
            ::dup2(in_pipe[0], 0);
            ::dup2(out_pipe[1], 1);
            ::dup2(err_pipe[1], 2);
            for (int fd : {in_pipe[0], out_pipe[1], err_pipe[1]}) if (fd > 2) ::close(fd);
        }
        if (::chdir(cwd_s.c_str()) != 0) ::_exit(126);
        ::execve(program.c_str(), argv.data(), envp.data());
        std::fprintf(stderr, "testkit: exec %s: %s\n", program.c_str(), std::strerror(errno));
        ::_exit(127);
    }

    std::vector<int> readers;
    if (o.pty) {
        if (!o.stdin_data.empty())
            (void)::write(master, o.stdin_data.data(), o.stdin_data.size());
        set_nonblock(master);
        readers = {master};
    } else {
        ::close(in_pipe[0]); ::close(out_pipe[1]); ::close(err_pipe[1]);
        if (!o.stdin_data.empty())
            (void)::write(in_pipe[1], o.stdin_data.data(), o.stdin_data.size());
        ::close(in_pipe[1]);
        set_nonblock(out_pipe[0]);
        set_nonblock(err_pipe[0]);
        readers = {out_pipe[0], err_pipe[0]};
    }

    const auto deadline = started + o.timeout;
    std::optional<std::chrono::steady_clock::time_point> drain_until;
    int status = 0;
    bool reaped = false;
    std::array<char, 8192> buf{};
    auto open_count = [&] {
        return std::ranges::count_if(readers, [](int fd) { return fd >= 0; });
    };

    while (true) {
        if (!reaped) {
            pid_t w = ::waitpid(pid, &status, WNOHANG);
            if (w == pid) {
                reaped = true;
                // Grandchildren may hold the pipes; read what is there, then stop.
                drain_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            }
        }
        auto now = std::chrono::steady_clock::now();
        if (!reaped && now >= deadline) {
            r.timed_out = true;
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
            reaped = true;
            drain_until = now + std::chrono::milliseconds(200);
        }
        if (open_count() == 0 && reaped) break;
        if (drain_until && now >= *drain_until) break;

        std::vector<pollfd> pfds;
        for (int fd : readers) if (fd >= 0) pfds.push_back({fd, POLLIN, 0});
        if (pfds.empty()) {
            ::usleep(10 * 1000);
            continue;
        }
        ::poll(pfds.data(), pfds.size(), 50);
        for (auto& p : pfds) {
            if (!(p.revents & (POLLIN | POLLHUP | POLLERR))) continue;
            ssize_t n = ::read(p.fd, buf.data(), buf.size());
            auto& sink = (o.pty || p.fd == out_pipe[0]) ? r.out : r.err;
            if (n > 0) {
                sink.append(buf.data(), static_cast<std::size_t>(n));
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                // EOF, or EIO on a pty whose last slave closed.
                for (auto& fd : readers) if (fd == p.fd) { ::close(fd); fd = -1; }
            }
        }
    }
    for (int fd : readers) if (fd >= 0) ::close(fd);

    r.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    if (!r.timed_out) {
        if (WIFEXITED(status)) r.exit_code = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) r.signal = WTERMSIG(status);
    }
    return r;
}

}  // namespace xlings::test::sys
