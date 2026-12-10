// xlings.platform:os on Linux and macOS: what the host door will answer (os.cppm), over POSIX.
// The manifest selects this unit for those two targets; host/linux.cpp and host/macos.cpp hold the
// one verb they answer differently.
module;

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <pwd.h>
#include <sys/file.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

module xlings.platform;

import std;

namespace xlings {

namespace platform_impl {

void set_env_variable(const std::string& key, const std::string& value) {
        ::setenv(key.c_str(), value.c_str(), 1);
    }

std::string user_ui_language() { return {}; }

void init_console_output() {}

bool create_directory_link(const std::filesystem::path& link,
                                      const std::filesystem::path& target) {
        std::error_code ec;
        if (std::filesystem::is_symlink(link)) {
            std::filesystem::remove(link, ec);
        } else if (std::filesystem::exists(link)) {
            std::filesystem::remove_all(link, ec);
        }
        auto linkTarget = target;
        auto rel = std::filesystem::relative(target, link.parent_path(), ec);
        if (!ec && !rel.empty()) linkTarget = rel;
        ec.clear();
        std::filesystem::create_directory_symlink(linkTarget, link, ec);
        return !static_cast<bool>(ec);
    }

std::string read_terminal_query_reply(int fd,
                                                 std::chrono::milliseconds timeout) {
        std::string acc;
        acc.reserve(64);
        constexpr std::size_t kCap = 512;   // bounded buffer
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                          deadline - now).count();
            fd_set rfds; FD_ZERO(&rfds); FD_SET(fd, &rfds);
            struct timeval tv{
                static_cast<time_t>(us / 1000000),
                static_cast<suseconds_t>(us % 1000000)
            };
            int rv = ::select(fd + 1, &rfds, nullptr, nullptr, &tv);
            if (rv < 0) { if (errno == EINTR) continue; break; }
            if (rv == 0) break;                     // deadline reached
            char buf[256];
            auto n = ::read(fd, buf, sizeof(buf));
            if (n < 0) { if (errno == EINTR) continue; break; }
            if (n == 0) break;                      // EOF
            acc.append(buf, static_cast<std::size_t>(n));
            if (acc.find('R') != std::string::npos) break;   // CPR fence
            if (acc.size() >= kCap) break;
        }
        return acc;
    }

    // Overall deadline for the terminal background query. Default 500 ms,
    // overridable via XLINGS_TERM_QUERY_TIMEOUT_MS (clamped to [50, 5000]).
    // Responsive terminals hit the CPR fence in a few ms and return early;
    // the deadline only bites on a tty that answers neither OSC-11 nor DSR.
    
std::chrono::milliseconds term_query_timeout_() {
        long ms = 500;
        if (const char* v = std::getenv("XLINGS_TERM_QUERY_TIMEOUT_MS")) {
            char* end = nullptr;
            long parsed = std::strtol(v, &end, 10);
            if (end != v && parsed > 0) ms = parsed;
        }
        if (ms < 50)   ms = 50;
        if (ms > 5000) ms = 5000;
        return std::chrono::milliseconds{ms};
    }

std::optional<bool> query_terminal_is_light() {
        // If our own stdout AND stderr are not terminals, we're a child whose
        // output is captured by a parent (e.g. mcpp driving `xlings interface`
        // over a pipe). Do NOT poke /dev/tty then: the OSC-11 query races with
        // the parent's rendering and the raw reply (\e]11;rgb:...) leaks into
        // the visible terminal and desyncs its input on some terminals (Termux),
        // which is what makes the user have to press Enter. Fall back to
        // env/default detection in that case.
        if (!::isatty(STDOUT_FILENO) && !::isatty(STDERR_FILENO)) return std::nullopt;

        int fd = ::open("/dev/tty", O_RDWR | O_NOCTTY);
        if (fd < 0) return std::nullopt;
        struct CloseGuard { int fd; ~CloseGuard() { ::close(fd); } } _g{fd};
        // Not the terminal's foreground (a background job, or a command the
        // SubOS broker runs on a session's terminal): changing its modes
        // below would stop this whole process group with SIGTTOU -- and with
        // it whatever started it (`luban enter`).
        if (::tcgetpgrp(fd) != ::getpgrp()) return std::nullopt;

        struct termios saved{};
        if (::tcgetattr(fd, &saved) != 0) return std::nullopt;
        struct termios raw = saved;
        raw.c_lflag &= ~(static_cast<tcflag_t>(ICANON) | static_cast<tcflag_t>(ECHO));
        raw.c_cc[VMIN]  = 0;
        raw.c_cc[VTIME] = 0;
        if (::tcsetattr(fd, TCSANOW, &raw) != 0) return std::nullopt;
        struct RestoreGuard {
            int fd; struct termios s;
            ~RestoreGuard() { ::tcsetattr(fd, TCSANOW, &s); }
        } _r{fd, saved};

        // OSC-11 background query, immediately followed by a DSR cursor
        // position request. The CPR reply to the DSR is our fence (see
        // read_terminal_query_reply): once it arrives we know the OSC-11
        // reply, if any, has fully arrived and been consumed — so ECHO is
        // never restored with terminal bytes still pending in the input.
        static constexpr char query[] = "\033]11;?\033\\\033[6n";
        if (::write(fd, query, sizeof(query) - 1) < 0) return std::nullopt;

        std::string reply = read_terminal_query_reply(fd, term_query_timeout_());
        return parse_terminal_bg_is_light(reply);
    }

bool displace_locked_file(const std::filesystem::path& path) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(path, ec) && !fs::is_symlink(path, ec)) return true;
        ec.clear();
        fs::remove(path, ec);
        ec.clear();
        return !fs::exists(path, ec) && !fs::is_symlink(path, ec);
    }

bool atomic_replace_executable(const std::filesystem::path& src,
                                          const std::filesystem::path& dst) {
        namespace fs = std::filesystem;
        std::error_code ec;

        if (!fs::exists(src, ec) || ec) return false;

        fs::create_directories(dst.parent_path(), ec);
        ec.clear();

        auto tmp = dst;
        tmp += ".xlings.new";

        // Pre-clean any leftover from a previous interrupted run.
        if (fs::exists(tmp, ec)) {
            fs::remove(tmp, ec);
            ec.clear();
        }

        fs::copy_file(src, tmp, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            std::error_code rmec;
            fs::remove(tmp, rmec);
            return false;
        }

        fs::permissions(tmp,
            fs::perms::owner_all
          | fs::perms::group_read | fs::perms::group_exec
          | fs::perms::others_read | fs::perms::others_exec,
            fs::perm_options::replace, ec);
        ec.clear();

        fs::rename(tmp, dst, ec);
        if (!ec) return true;

        // Cross-filesystem fallback (rare: ec == EXDEV). copy + remove tmp.
        if (ec == std::errc::cross_device_link) {
            ec.clear();
            fs::copy_file(tmp, dst, fs::copy_options::overwrite_existing, ec);
            std::error_code rmec;
            fs::remove(tmp, rmec);
            return !ec;
        }

        std::error_code rmec;
        fs::remove(tmp, rmec);
        return false;
    }

bool is_root() {
        return ::geteuid() == 0;
    }

bool create_dir_link(const std::filesystem::path& target, const std::filesystem::path& link, std::string& error) {
        std::error_code ec;
        std::filesystem::create_directory_symlink(target, link, ec);
        if (ec) error = ec.message();
        return !ec;
    }

std::optional<std::filesystem::path> dir_link_target(const std::filesystem::path& p) {
        std::error_code ec;
        if (!std::filesystem::is_symlink(p, ec)) return std::nullopt;
        auto target = std::filesystem::read_symlink(p, ec);
        if (ec) return std::nullopt;
        if (target.is_relative()) target = p.parent_path() / target;
        return target.lexically_normal();
    }

void lchown_path_(const std::filesystem::path& p,
                             unsigned int uid, unsigned int gid) {
        ::lchown(p.c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid));
    }

std::optional<unsigned int> owner_uid(const std::filesystem::path& p) {
    struct stat st {};
    if (::lstat(p.c_str(), &st) != 0) return std::nullopt;
    return static_cast<unsigned int>(st.st_uid);
}

bool chown_tree(const std::filesystem::path& p, unsigned int uid, unsigned int gid) {
    bool all = ::lchown(p.c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) == 0;
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(p, ec))) return all;
    for (auto it = std::filesystem::recursive_directory_iterator(p, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        all = ::lchown(it->path().c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) == 0 && all;
    return all && !ec;
}

std::string home_for_user_(const std::string& name) {
        if (name.empty()) return {};
        if (struct passwd* pw = ::getpwnam(name.c_str()); pw && pw->pw_dir)
            return std::string{pw->pw_dir};
        return {};
    }

    std::optional<FileIdentity> file_identity(const std::filesystem::path& p) {
        struct stat st {};
        if (::stat(p.c_str(), &st) != 0) return std::nullopt;
        return FileIdentity{
            .device = static_cast<std::uint64_t>(st.st_dev),
            .index  = static_cast<std::uint64_t>(st.st_ino),
        };
    }

    std::optional<int> handoff_exec(const std::filesystem::path& target,
                                    int argc, char* argv[]) {
        if (argc < 1 || argv == nullptr) return std::nullopt;
        ::setenv("XLINGS_HANDOFF", "1", 1);
        ::execv(target.c_str(), argv);
        ::unsetenv("XLINGS_HANDOFF");
        return std::nullopt;
    }

}

}

 // namespace xlings

// ── out-of-line class members ──────────────────────────────────

namespace xlings::platform_impl {

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

FileLock::~FileLock() { release(); }

bool FileLock::try_acquire(const std::filesystem::path& path, std::string& error) {
    release();
    error.clear();
    handle_ = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (handle_ < 0) {
        error = std::format("failed to open lock {}: {}", path.string(), std::strerror(errno));
        return false;
    }
    if (::flock(static_cast<int>(handle_), LOCK_EX | LOCK_NB) == 0) return true;
    if (errno != EWOULDBLOCK && errno != EAGAIN)
        error = std::format("failed to lock {}: {}", path.string(), std::strerror(errno));
    release();
    return false;
}

bool FileLock::acquire(const std::filesystem::path& path,
                     std::chrono::milliseconds timeout,
                     const std::function<bool()>& cancelled,
                     std::string& error,
                     const std::function<void(std::chrono::milliseconds)>& onWait) {
    release();
    handle_ = ::open(path.c_str(), O_CREAT | O_RDWR, 0600);
    if (handle_ < 0) {
        error = std::format("failed to open lock {}: {}",
                            path.string(), std::strerror(errno));
        return false;
    }
    const auto started = std::chrono::steady_clock::now();
    const bool bounded = timeout.count() > 0;
    const auto deadline = started + timeout;
    bool announced = false;
    auto lastSpoke = started;
    while (::flock(static_cast<int>(handle_), LOCK_EX | LOCK_NB) != 0) {
        if (errno != EWOULDBLOCK && errno != EAGAIN) {
            error = std::format("failed to lock {}: {}",
                                path.string(), std::strerror(errno));
            release();
            return false;
        }
        if (cancelled && cancelled()) {
            error = "cancelled while waiting for cache lock";
            release();
            return false;
        }
        if (bounded && std::chrono::steady_clock::now() >= deadline) {
            error = std::format("timed out waiting for cache lock {}",
                                path.string());
            release();
            return false;
        }
        if (onWait) {
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - started);
            // The FIRST tick fires immediately rather than after an interval.
            // Waiting even one second before saying anything reproduces the
            // problem in miniature: the user's very first impression of a
            // contended command is silence.
            if (!announced || now - lastSpoke >= std::chrono::seconds{1}) {
                announced = true;
                lastSpoke = now;
                onWait(elapsed);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    return true;
}

void FileLock::release() {
    if (handle_ < 0) return;
    ::flock(static_cast<int>(handle_), LOCK_UN);
    ::close(static_cast<int>(handle_));
    handle_ = -1;
}

} // namespace xlings::platform_impl

// ── xlings.platform: what platform.cpp asks of the system (descriptors, programs, files, time) ──

namespace xlings::platform {

bool is_quota_exceeded(std::error_code ec) {
    return ec.category() == std::generic_category() && ec.value() == EDQUOT;
}

int dup_stdout_fd() {
        return ::dup(1);
    }

bool write_fd(int fd, std::string_view data) {
        if (fd < 0) return false;
        const char* p = data.data();
        std::size_t remaining = data.size();
        while (remaining > 0) {
            ssize_t n = ::write(fd, p, remaining);
            if (n < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (n == 0) return false;
            p += n;
            remaining -= static_cast<std::size_t>(n);
        }
        return true;
    }

void close_fd(int fd) {
        if (fd < 0) return;
        ::close(fd);
    }

void divert_stderr_lines(std::function<bool(std::string_view)> divert, std::function<void(std::string_view)> sink) {
        std::fflush(stderr);
        // Close-on-exec, both: a program started after this (a machine's
        // supervisor, detached) must not hold the original stderr -- whoever
        // reads it would wait for it after this process is gone.
        const int saved = ::fcntl(2, F_DUPFD_CLOEXEC, 3);
        if (saved < 0) return;
        int fds[2];
        if (::pipe(fds) != 0) { ::close(saved); return; }
        (void)::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
        (void)::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
        if (::dup2(fds[1], 2) < 0) { ::close(fds[0]); ::close(fds[1]); ::close(saved); return; }
        ::close(fds[1]);
        std::thread([read_end = fds[0], saved, divert = std::move(divert), sink = std::move(sink)] {
            std::string pending;
            char buf[4096];
            for (;;) {
                const auto n = ::read(read_end, buf, sizeof buf);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) break;
                pending.append(buf, static_cast<std::size_t>(n));
                for (auto nl = pending.find('\n'); nl != std::string::npos; nl = pending.find('\n')) {
                    const std::string line = pending.substr(0, nl + 1);
                    pending.erase(0, nl + 1);
                    if (divert(line)) sink(line);
                    else (void)write_fd(saved, line);
                }
                // A line not yet ended and long: as it is.
                if (pending.size() > 65536) { (void)write_fd(saved, pending); pending.clear(); }
            }
            if (!pending.empty()) (void)write_fd(saved, pending);
        }).detach();
    }

StdoutCapture::StdoutCapture(std::function<void(std::string_view)> onLine) {
        std::fflush(stdout);
        savedFd_ = dup_stdout_fd();
        if (savedFd_ < 0) return;  // best-effort: leave fd 1 untouched

        int fds[2];
        if (::pipe(fds) != 0) {
            close_fd(savedFd_);
            savedFd_ = -1;
            return;
        }
        if (::dup2(fds[1], 1) < 0) {
            ::close(fds[0]);
            ::close(fds[1]);
            close_fd(savedFd_);
            savedFd_ = -1;
            return;
        }
        ::close(fds[1]);
        pipeRead_ = fds[0];

        // EOF on pipeRead_ (a zero-length read) is the signal that fd 1 was
        // handed back to the real terminal in the destructor -- that closes
        // the pipe's last write-end reference, which is what unblocks this
        // read() without any cooperative cancellation.
        reader_ = std::thread([this, onLine = std::move(onLine)]() {
            std::string buf;
            char chunk[4096];
            for (;;) {
                ssize_t n = ::read(pipeRead_, chunk, sizeof(chunk));
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) break;
                for (int i = 0; i < n; ++i) {
                    char c = chunk[i];
                    if (c == '\n' || c == '\r') {
                        if (!buf.empty()) { onLine(buf); buf.clear(); }
                    } else {
                        buf.push_back(c);
                    }
                }
            }
            if (!buf.empty()) onLine(buf);
        });
    }

StdoutCapture::~StdoutCapture() {
        if (savedFd_ < 0) return;
        std::fflush(stdout);
        ::dup2(savedFd_, 1);
        close_fd(savedFd_);
        if (reader_.joinable()) reader_.join();
        if (pipeRead_ >= 0) close_fd(pipeRead_);
    }

int exec_replace_interactive_shell() {
        std::cout.flush();
        std::cerr.flush();
        for (const auto& shell : shell_candidates()) {
            ::execl(shell.c_str(), shell.c_str(), "-i",
                    static_cast<char*>(nullptr));
        }
        return 127;  // only reached when every candidate failed to exec
    }

int run_shell_command(std::string_view command, bool interactive) {
        std::cout.flush();
        std::cerr.flush();
        const auto candidates = shell_candidates();
        const auto pid = ::fork();
        if (pid < 0) return 127;
        if (pid == 0) {
            for (const auto& shell : candidates) {
                // Built through the same helper the unit test pins, so what is
                // asserted about the argv is what the child actually execs.
                const auto argv = shell_command_argv(shell, command, interactive);
                std::vector<char*> raw;
                raw.reserve(argv.size() + 1);
                for (const auto& arg : argv) {
                    raw.push_back(const_cast<char*>(arg.c_str()));
                }
                raw.push_back(nullptr);
                ::execv(shell.c_str(), raw.data());
            }
            ::_exit(127);
        }
        int status = 0;
        if (::waitpid(pid, &status, 0) < 0) return 127;
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
        return 127;
    }

bool is_elevated() {
    return platform_impl::is_root();
}

int run_elevated(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    if (is_elevated()) return run_argv(argv);
    std::vector<std::string> withSudo{"sudo", "--"};
    withSudo.insert(withSudo.end(), argv.begin(), argv.end());
    return run_argv(withSudo);
}

int run_argv(const std::vector<std::string>& argv) {
        if (argv.empty()) return 127;
        std::cout.flush();
        std::cerr.flush();
        std::vector<char*> raw;
        for (const auto& a : argv) raw.push_back(const_cast<char*>(a.c_str()));
        raw.push_back(nullptr);
        const auto pid = ::fork();
        if (pid < 0) return 126;
        if (pid == 0) {
            ::execvp(raw[0], raw.data());
            ::_exit(errno == ENOENT ? 127 : 126);
        }
        int status = 0;
        if (::waitpid(pid, &status, 0) < 0) return 126;
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
        return 126;
    }

std::expected<std::string, std::error_code> read_file(const std::filesystem::path& path, std::size_t limit) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return std::unexpected(std::error_code(errno, std::generic_category()));
    std::string content;
    std::array<char, 65536> buffer{};
    for (;;) {
        const auto want = std::min<std::size_t>(buffer.size(), limit - content.size());
        if (want == 0) break;
        const auto got = ::read(fd, buffer.data(), want);
        if (got < 0) {
            if (errno == EINTR) continue;
            const int err = errno;
            ::close(fd);
            return std::unexpected(std::error_code(err, std::generic_category()));
        }
        if (got == 0) break;
        content.append(buffer.data(), static_cast<std::size_t>(got));
    }
    ::close(fd);
    return content;
}

bool sync_file(const std::filesystem::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
}

void sync_directory(const std::filesystem::path& dir) {
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return;
    ::fsync(fd);
    ::close(fd);
}

std::tm local_time(std::time_t t) {
    std::tm tm{};
    ::localtime_r(&t, &tm);
    return tm;
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

int system_status_code(int raw) {
    if (WIFEXITED(raw)) return WEXITSTATUS(raw);
    if (WIFSIGNALED(raw)) return 128 + WTERMSIG(raw);
    return raw;
}

std::FILE* create_new_file(const std::filesystem::path& path, bool& taken) {
    taken = false;
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) {
        taken = errno == EEXIST;
        return nullptr;
    }
    std::FILE* fp = ::fdopen(fd, "wb");
    if (!fp) {
        ::close(fd);
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    return fp;
}

bool flush_to_disk(std::FILE* fp) { return ::fsync(::fileno(fp)) == 0; }

std::error_code replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return ec;
}

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::expected<bool, std::string> read_only_mount(const std::filesystem::path& path) {
    struct statvfs status {};
    if (::statvfs(path.c_str(), &status) != 0)
        return std::unexpected(path.string() + ": cannot observe mount flags: " + std::strerror(errno));
    return (status.f_flag & ST_RDONLY) != 0;
}

}  // namespace xlings::platform
