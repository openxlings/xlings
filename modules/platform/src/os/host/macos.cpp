// xlings.platform on macOS: what macOS answers apart from Linux (host/posix.cpp has the rest).
module;

#include <sys/stat.h>
#include <sys/utsname.h>
#include <cerrno>
#include <crt_externs.h>
#include <cstring>
#include <fcntl.h>
#include <sys/clonefile.h>
#include <sys/uio.h>
#include <sys/socket.h>
#include <unistd.h>

module xlings.platform;

import std;

namespace xlings::platform_impl {

// macOS has renamex_np(.., RENAME_SWAP) but it is not wired up yet; false keeps the caller's
// manual-swap fallback in charge.
bool atomic_swap_paths(const std::filesystem::path&, const std::filesystem::path&) { return false; }

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::optional<ChangeStamp> change_stamp(const std::filesystem::path& path) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) return std::nullopt;
    return ChangeStamp{static_cast<std::uint64_t>(st.st_ino), static_cast<std::int64_t>(st.st_ctimespec.tv_sec),
                       static_cast<std::int64_t>(st.st_ctimespec.tv_nsec)};
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

bool clone_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    return ::clonefile(from.c_str(), to.c_str(), CLONE_NOFOLLOW) == 0;
}

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

void close_descriptors_from(int first, long limit) {
    for (int fd = first; fd < limit; ++fd) ::close(fd);
}

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

bool socket_without_sigpipe(int socket) {
    const int enabled { 1 };
    return ::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == 0;
}
int send_without_sigpipe() { return 0; }   // the socket says so (SO_NOSIGPIPE)

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::optional<FileOwnership> file_ownership(const std::filesystem::path& path) {
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) return std::nullopt;
    return FileOwnership{ static_cast<unsigned>(st.st_uid), static_cast<unsigned>(st.st_mode) };
}

std::string kernel_release() {
    struct utsname u{};
    return ::uname(&u) == 0 ? std::string(u.release) : std::string{};
}

}  // namespace xlings::platform

// ── xlings.platform:process, what this system answers apart (host/process_posix.cpp has the rest) ──

namespace xlings::platform {

bool send_message(int sock, std::string_view data, std::span<const int> fds) {
    const auto size = static_cast<std::uint32_t>(data.size());
    unsigned char header[4] = {static_cast<unsigned char>(size >> 24), static_cast<unsigned char>(size >> 16),
                               static_cast<unsigned char>(size >> 8), static_cast<unsigned char>(size)};
    iovec iov{ header, sizeof(header) };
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
    // The header carries the descriptors; the rest follows on the stream.
    std::size_t sent = 0;
    while (sent < sizeof(header)) {
        const auto n = sent == 0 ? ::sendmsg(sock, &msg, flags) : ::send(sock, header + sent, sizeof(header) - sent, flags);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        sent += static_cast<std::size_t>(n);
    }
    for (std::size_t at = 0; at < data.size();) {
        const auto n = ::send(sock, data.data() + at, data.size() - at, flags);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        at += static_cast<std::size_t>(n);
    }
    return true;
}

std::optional<Message> receive_message(int sock, std::size_t max) {
    constexpr int kMaxFds = 8;
    // The frame's header, with whatever descriptors ride on it.
    unsigned char header[4];
    std::size_t got = 0;
    Message framed;
    while (got < sizeof(header)) {
        iovec hiov{ header + got, sizeof(header) - got };
        alignas(cmsghdr) char hcontrol[CMSG_SPACE(sizeof(int) * kMaxFds)];
        msghdr hmsg{};
        hmsg.msg_iov = &hiov;
        hmsg.msg_iovlen = 1;
        hmsg.msg_control = hcontrol;
        hmsg.msg_controllen = sizeof(hcontrol);
        const auto n = ::recvmsg(sock, &hmsg, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || (hmsg.msg_flags & MSG_CTRUNC)) { close_fds(framed.fds); return std::nullopt; }
        for (cmsghdr* cm = CMSG_FIRSTHDR(&hmsg); cm; cm = CMSG_NXTHDR(&hmsg, cm)) {
            if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS) continue;
            const auto count = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (std::size_t i = 0; i < count; ++i) {
                int fd;
                std::memcpy(&fd, CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
                ::fcntl(fd, F_SETFD, FD_CLOEXEC);
                framed.fds.push_back(fd);
            }
        }
        got += static_cast<std::size_t>(n);
    }
    const std::size_t size = (std::size_t{header[0]} << 24) | (std::size_t{header[1]} << 16)
                           | (std::size_t{header[2]} << 8) | std::size_t{header[3]};
    framed.data.resize(size);
    for (std::size_t at = 0; at < size;) {
        const auto n = ::recv(sock, framed.data.data() + at, size - at, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close_fds(framed.fds); return std::nullopt; }
        at += static_cast<std::size_t>(n);
    }
    if (size > max) { close_fds(framed.fds); return std::nullopt; }   // as a truncated datagram
    return framed;
    std::size_t capacity = max;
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
    (void)size;
    return std::nullopt;
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

bool die_with_parent(int) { return true; }

bool short_socket_name(const std::filesystem::path& path, std::string& s, int& dirfd) {
    // No /proc/self/fd here: a short link in /tmp to the socket's
    // directory, named for it (FNV-1a, the same in every xlings build) and
    // for this user. One that is someone else's, or points elsewhere and
    // cannot be replaced, is not used.
    const auto dir = path.parent_path().lexically_normal().string();
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : dir) { h ^= c; h *= 1099511628211ull; }
    const auto link = std::format("/tmp/.xlings-{}-{:016x}", ::getuid(), h);
    char target[1024];
    const auto n = ::readlink(link.c_str(), target, sizeof(target) - 1);
    if (n < 0 || std::string_view(target, static_cast<std::size_t>(n)) != dir) {
        struct stat st {};
        if (::lstat(link.c_str(), &st) == 0) {
            if (st.st_uid != ::getuid() || ::unlink(link.c_str()) != 0) return false;
        }
        if (::symlink(dir.c_str(), link.c_str()) != 0) return false;
    }
    s = link + "/" + path.filename().string();
    return true;
}

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

bool close_ranges_except(const std::vector<int>&) { return false; }
int open_pidfd(int) { return -1; }
bool signal_pidfd(int, int) { return false; }

}  // namespace xlings::platform_impl

namespace xlings::platform_impl {

std::vector<std::string> live_environment() {
    std::vector<std::string> out;
    for (char** e = *_NSGetEnviron(); e && *e; ++e) out.emplace_back(*e);
    return out;
}

}  // namespace xlings::platform_impl
