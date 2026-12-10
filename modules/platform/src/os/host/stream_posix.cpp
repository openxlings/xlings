// xlings.platform.stream on Linux and macOS (the manifest selects this unit): the child in a session
// of its own, without a controlling terminal.
module;
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

module xlings.platform.stream;
import std;
import xlings.platform;

namespace xlings::platform::stream {
namespace {
struct Descriptor {
    int value{-1};
    ~Descriptor() { close(); }
    void close() { if (value >= 0) ::close(value); value = -1; }
};
}

int run(const std::vector<std::string>& argv,
        const std::function<void(std::string_view, std::string_view)>& output,
        const std::function<bool()>& cancelled) {
    if (argv.empty() || argv.front().empty() || !output) return 125;
    for (const auto& word : argv) if (word.find('\0') != std::string::npos) return 125;
    std::array<char, 4096> buffer{};
    bool was_cancelled{};
    int out_pipe[2], err_pipe[2];
    if (::pipe(out_pipe) != 0) return 125;
    Descriptor out{out_pipe[0]}, out_write{out_pipe[1]};
    if (::pipe(err_pipe) != 0) return 125;
    Descriptor err{err_pipe[0]}, err_write{err_pipe[1]};
    Descriptor input{::open("/dev/null", O_RDONLY | O_CLOEXEC)};
    if (input.value < 0) return 125;
    for (const auto fd : {out.value, out_write.value, err.value, err_write.value})
        if (::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return 125;
    for (const auto fd : {out.value, err.value})
        if (::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK) < 0) return 125;
    std::vector<char*> arguments;
    for (const auto& word : argv) arguments.push_back(const_cast<char*>(word.c_str()));
    arguments.push_back(nullptr);
    const auto limit = ::sysconf(_SC_OPEN_MAX);
    if (limit < 0) return 125;
    const auto pid = ::fork();
    if (pid < 0) return 125;
    if (pid == 0) {
        // Its own session: nobody reads what it prints as it prints, so it
        // has no terminal to ask on -- a password prompt fails at once
        // instead of stopping a background group forever. The session's
        // leader leads its group, so kill(-pid) still ends all of it.
        if (::setsid() < 0) ::setpgid(0, 0);
        if (::dup2(input.value, 0) < 0 || ::dup2(out_write.value, 1) < 0 || ::dup2(err_write.value, 2) < 0)
            ::_exit(125);
        xlings::platform_impl::close_descriptors_from(3, limit);
        ::execvp(arguments.front(), arguments.data());
        ::_exit(errno == ENOENT ? 127 : 126);
    }
    out_write.close(); err_write.close(); input.close();
    struct Child {
        int pid;
        bool reaped{};
        ~Child() {
            if (!reaped) {
                ::kill(-pid, SIGKILL);
                int status{};
                while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            }
        }
    } child{pid};
    int status{};
    std::optional<std::chrono::steady_clock::time_point> drain_deadline;
    std::chrono::steady_clock::time_point term_sent{};
    constexpr auto kCancelGrace = std::chrono::seconds(10);
    for (;;) {
        for (auto [descriptor, name] : {std::pair{&out, "stdout"}, std::pair{&err, "stderr"}}) {
            for (int round = 0; descriptor->value >= 0 && round < 8; ++round) {
                const auto count = ::read(descriptor->value, buffer.data(), buffer.size());
                if (count > 0) output(name, {buffer.data(), static_cast<std::size_t>(count)});
                else if (count == 0) { descriptor->close(); break; }
                else if (errno == EINTR) continue;
                else if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                else return 125;
            }
        }
        // Cancelled: asked to end first (SIGTERM: it finishes the step it is
        // in and says so), killed only when it has not after a while (design
        // 2026-10-21 §7.3, J7: a SIGKILL left a half-made system and no end).
        if (!child.reaped && cancelled && cancelled()) {
            const auto now = std::chrono::steady_clock::now();
            if (!was_cancelled) {
                was_cancelled = true;
                term_sent = now;
                ::kill(-pid, SIGTERM);
            } else if (now - term_sent >= kCancelGrace) {
                ::kill(-pid, SIGKILL);
            }
        }
        if (!child.reaped) {
            const auto waited = ::waitpid(pid, &status, WNOHANG);
            if (waited < 0 && errno != EINTR) return 125;
            if (waited == pid) {
                child.reaped = true;
                ::kill(-pid, SIGKILL);
                drain_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            }
        }
        if (child.reaped && out.value < 0 && err.value < 0) break;
        if (drain_deadline && std::chrono::steady_clock::now() >= *drain_deadline) break;
        std::array<pollfd, 2> watched{{{out.value, POLLIN, 0}, {err.value, POLLIN, 0}}};
        if (::poll(watched.data(), watched.size(), 20) < 0 && errno != EINTR) return 125;
    }
    if (was_cancelled) return 130;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 125;
}
}
