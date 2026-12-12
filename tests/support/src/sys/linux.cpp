// xlings.test.support.sys on Linux: seccomp, the terminal-injection request, the mount namespace's
// owner and Landlock (the manifest selects this unit for Linux only; src/sys.cppm says why).
module;

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/nsfs.h>
#include <linux/seccomp.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

module xlings.test.support.sys;

import std;

namespace xlings::test::sys::posix {

// A socket made close-on-exec at once (Linux's SOCK_CLOEXEC; macOS has no such type flag).
const int sock_cloexec = SOCK_CLOEXEC;

}  // namespace xlings::test::sys::posix

namespace xlings::test::sys::linux {

int install_seccomp_filter(std::span<const std::uint8_t> program) {
    sock_fprog prog{};
    prog.len = static_cast<unsigned short>(program.size() / sizeof(sock_filter));
    prog.filter = reinterpret_cast<sock_filter*>(const_cast<std::uint8_t*>(program.data()));
    if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return 10;
    if (::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) != 0) return 11;
    return 0;
}

int inject_into_terminal(int fd, char c) { return ::ioctl(fd, TIOCSTI, &c); }

int inject_into_terminal_wide(int fd, char c) {
    return static_cast<int>(::syscall(SYS_ioctl, fd, 0x100000000UL | TIOCSTI, &c));
}

int ask_window_size(int fd) {
    winsize ws{};
    return ::ioctl(fd, TIOCGWINSZ, &ws);
}

std::optional<std::string> mount_namespace_owner_hidden() {
    const int mnt = ::open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC);
    if (mnt < 0) return std::string("cannot open /proc/self/ns/mnt: ") + std::strerror(errno);
    const int owner = ::ioctl(mnt, NS_GET_USERNS);
    const int why = errno;
    ::close(mnt);
    if (owner >= 0) {
        ::close(owner);
        return std::nullopt;
    }
    return std::string("the owner of this process's mount namespace is not visible from it "
                       "(NS_GET_USERNS: ") + std::strerror(why) + "), as in a user namespace nested under another process's";
}

int landlock_abi() {
    // landlock_create_ruleset(NULL, 0, LANDLOCK_CREATE_RULESET_VERSION)
    return static_cast<int>(::syscall(444, nullptr, 0, 1u));
}

}  // namespace xlings::test::sys::linux
