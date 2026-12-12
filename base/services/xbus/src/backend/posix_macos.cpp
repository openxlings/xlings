// xbus.detail.backend on macOS: what it answers apart from Linux (posix.cpp has the rest).
module;

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/ucred.h>
#include <sys/un.h>
#include <unistd.h>

module luban.xbus.detail.backend;

import std;

namespace luban::xbus::detail::backend::sys {

void no_sigpipe(int fd) {
    if (fd >= 0) { int one = 1; ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
}
int send_flags() { return 0; }

bool short_name(const std::filesystem::path&, std::string&, int&) { return false; }

std::string peer(int fd) {
    xucred c{};
    socklen_t len = sizeof c;
    if (::getsockopt(fd, SOL_LOCAL, LOCAL_PEERCRED, &c, &len) != 0) return {};
    pid_t pid = -1;
    socklen_t plen = sizeof pid;
    ::getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &plen);
    return std::format("uid {}, pid {}", c.cr_uid, pid);
}

int anonymous_file(std::string_view name) {
    const auto shm = std::format("/xbus-{}-{}", ::getpid(), name);
    const int fd = ::shm_open(shm.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) ::shm_unlink(shm.c_str());
    return fd;
}

}  // namespace luban::xbus::detail::backend::sys
