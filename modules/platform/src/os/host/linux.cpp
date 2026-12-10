// xlings.platform:os on Linux: the verb Linux answers apart from macOS (host/posix.cpp has the rest).
module;

#include <fcntl.h>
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
