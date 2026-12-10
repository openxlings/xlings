// xlings.platform on macOS: what macOS answers apart from Linux (host/posix.cpp has the rest).
module;

#include <sys/stat.h>
#include <sys/clonefile.h>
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
