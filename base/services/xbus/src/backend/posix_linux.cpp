// xbus.detail.backend on Linux: what it answers apart from macOS (posix.cpp has the rest).
module;

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

module luban.xbus.detail.backend;

import std;

namespace luban::xbus::detail::backend::sys {

void no_sigpipe(int) {}
int send_flags() { return MSG_NOSIGNAL; }

bool short_name(const std::filesystem::path& path, std::string& name, int& dirfd) {
    dirfd = ::open(path.parent_path().c_str(), O_PATH | O_CLOEXEC);
    if (dirfd < 0) return false;
    name = std::format("/proc/self/fd/{}/{}", dirfd, path.filename().string());
    return true;
}

std::string peer(int fd) {
    ucred c{};
    socklen_t len = sizeof c;
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &len) != 0) return {};
    return std::format("uid {}, pid {}", c.uid, c.pid);
}

int anonymous_file(std::string_view name) { return ::memfd_create(std::string(name).c_str(), MFD_CLOEXEC); }

}  // namespace luban::xbus::detail::backend::sys
