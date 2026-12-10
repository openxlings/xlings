// xlings.platform on Linux: what Linux answers apart from macOS (host/posix.cpp has the rest).
module;

#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

module xlings.platform;

import std;

namespace xlings::platform_impl {

// RENAME_EXCHANGE of <linux/fs.h>, whose other declarations clash with the C library's.
constexpr unsigned int rename_exchange = 1u << 1;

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
    if (::syscall(SYS_close_range, static_cast<unsigned>(first), ~0u, 0) == 0) return;
    for (int fd = first; fd < limit; ++fd) ::close(fd);
}

}  // namespace xlings::platform_impl
