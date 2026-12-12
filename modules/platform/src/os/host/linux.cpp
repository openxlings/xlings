// xlings.platform on Linux: what Linux answers apart from macOS (host/posix.cpp has the rest).
module;

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/uio.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

module xlings.platform;

import std;

namespace xlings::platform_impl {

// RENAME_EXCHANGE of <linux/fs.h>, whose other declarations clash with the C library's.
constexpr unsigned int rename_exchange = 1u << 1;

// The newer system calls by number: the C library may predate their names (musl's headers do), and
// the numbers are the same on every architecture (the unified table from 424 on).
constexpr long kPidfdSendSignal = 424, kPidfdOpen = 434, kCloseRange = 436;

// renameat2(RENAME_EXCHANGE): the kernel swaps the two names in one step.
bool atomic_swap_paths(const std::filesystem::path& a, const std::filesystem::path& b) {
    long rc = ::syscall(SYS_renameat2, AT_FDCWD, a.c_str(), AT_FDCWD, b.c_str(),
                        rename_exchange);
    return rc == 0;
}

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::optional<ChangeStamp> change_stamp(const std::filesystem::path& path) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) return std::nullopt;
    return ChangeStamp{static_cast<std::uint64_t>(st.st_ino), static_cast<std::int64_t>(st.st_ctim.tv_sec),
                       static_cast<std::int64_t>(st.st_ctim.tv_nsec)};
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

bool clone_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    const int in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) return false;
    const int out = ::open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out < 0) { ::close(in); return false; }
    const bool cloned = ::ioctl(out, FICLONE, in) == 0;
    ::close(out);
    ::close(in);
    if (!cloned) { std::error_code ec; std::filesystem::remove(to, ec); }
    return cloned;
}

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

void close_descriptors_from(int first, long limit) {
    if (::syscall(kCloseRange, static_cast<unsigned>(first), ~0u, 0) == 0) return;
    for (int fd = first; fd < limit; ++fd) ::close(fd);
}

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

bool socket_without_sigpipe(int) { return true; }   // a send says so instead (MSG_NOSIGNAL)
int send_without_sigpipe() { return MSG_NOSIGNAL; }

}  // namespace xlings::platform_impl

// ── xlings.platform:process, what this system answers apart (host/process_posix.cpp has the rest) ──

namespace xlings::platform {

bool send_message(int sock, std::string_view data, std::span<const int> fds) {
    iovec iov{ const_cast<char*>(data.data()), data.size() };
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    std::vector<char> control;
    if (!fds.empty()) {
        control.resize(CMSG_SPACE(sizeof(int) * fds.size()));
        msg.msg_control = control.data();
        msg.msg_controllen = static_cast<decltype(msg.msg_controllen)>(control.size());
        cmsghdr* cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
        std::memcpy(CMSG_DATA(cm), fds.data(), sizeof(int) * fds.size());
    }
    constexpr int flags = 0;    // macOS: SIGPIPE is ignored by the callers
    while (true) {
        const auto n = ::sendmsg(sock, &msg, flags);
        if (n >= 0) return static_cast<std::size_t>(n) == data.size();
        if (errno != EINTR) return false;
    }
}

std::optional<Message> receive_message(int sock, std::size_t max) {
    constexpr int kMaxFds = 8;
    std::size_t capacity = max;
    ssize_t pending;
    do { pending = ::recv(sock, nullptr, 0, MSG_PEEK | MSG_TRUNC); }
    while (pending < 0 && errno == EINTR);
    if (pending < 0) return std::nullopt;
    capacity = std::min(max, static_cast<std::size_t>(pending));
    std::vector<char> buf(capacity);
    iovec iov{ buf.data(), buf.size() };
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxFds)];
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    constexpr int flags = 0;
    ssize_t n;
    do { n = ::recvmsg(sock, &msg, flags); } while (n < 0 && errno == EINTR);
    if (n < 0) return std::nullopt;
    Message out;
    for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS) continue;
        const auto count = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (std::size_t i = 0; i < count; ++i) {
            int fd;
            std::memcpy(&fd, CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
            if constexpr (flags == 0) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            out.fds.push_back(fd);
        }
    }
    if (n == 0 || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
        close_fds(out.fds);
        return std::nullopt;
    }
    out.data.assign(buf.data(), static_cast<std::size_t>(n));
    return out;
}

std::optional<SharedMemory> create_shared_memory(std::size_t size) {
    const int fd = ::memfd_create("xlings-shm", MFD_CLOEXEC);
    if (fd < 0) return std::nullopt;
    if (::ftruncate(fd, static_cast<off_t>(size)) != 0) { ::close(fd); return std::nullopt; }
    void* at = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (at == MAP_FAILED) { ::close(fd); return std::nullopt; }
    return SharedMemory{fd, static_cast<std::byte*>(at), size};
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

bool die_with_parent(int parent) {
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    return ::getppid() == parent;
}

bool short_socket_name(const std::filesystem::path& path, std::string& s, int& dirfd) {
    dirfd = ::open(path.parent_path().c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (dirfd < 0) return false;
    s = std::format("/proc/self/fd/{}/{}", dirfd, path.filename().string());
    return true;
}

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

bool close_ranges_except(const std::vector<int>& keep) {
    unsigned next = 3;
    bool supported = true;
    for (int fd : keep) {
        if (fd < 3)
            continue;
        if (next < static_cast<unsigned>(fd) &&
            ::syscall(kCloseRange, next, static_cast<unsigned>(fd) - 1, 0) != 0)
            supported = false;
        next = static_cast<unsigned>(fd) + 1;
    }
    if (::syscall(kCloseRange, next, std::numeric_limits<unsigned>::max(), 0) != 0)
        supported = false;
    return supported;
}

int open_pidfd(int pid) { return static_cast<int>(::syscall(kPidfdOpen, pid, 0)); }

bool signal_pidfd(int pidfd, int signal) { return ::syscall(kPidfdSendSignal, pidfd, signal, nullptr, 0) == 0; }

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

// glibc and musl declare environ in <unistd.h> under _GNU_SOURCE.
std::vector<std::string> live_environment() {
    std::vector<std::string> out;
    for (char** e = environ; e && *e; ++e) out.emplace_back(*e);
    return out;
}

}  // namespace xlings::platform_impl
