// xdesk.native.descriptors: the descriptors Wayland's own interfaces take, and nothing else
// (design 2026-12-12 §4.7, D63). libwayland's loop is woken only by a descriptor
// (`wl_event_loop_add_fd`), a data source is handed a pipe's write end to send a selection
// through (`wlr_data_source_send`) and writes into one it is given, and wlroots' renderer is
// given the render node it draws with. Everything the desktop says on its own -- the control,
// the displays, files, programs -- goes through mcpplibs.os.
//
// Only what these interfaces take is here, and only what needs the system: the C library's
// `std.compat' has no descriptors (POSIX is not the C standard library), and openkal and
// mcpplibs.os hand out no native value (D63). A write to a pipe whose reader left fails rather
// than ending the program: openkal-linux, which this program links through mcpplibs.os, ignores
// SIGPIPE from its start. The package builds where wlroots does (Linux) and nowhere else; after
// J6d this module is the Wayland source's.
//
// A descriptor made here is close-on-exec; a failure is a value (nullopt, false, -1).
module;

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

export module xdesk.native.descriptors;

import std;

export namespace xdesk::native::descriptor {

// Two connected ends of a pipe, {read, write}.
inline std::optional<std::array<int, 2>> pipe() {
    int p[2];
    if (::pipe2(p, O_CLOEXEC) != 0) return std::nullopt;
    return std::array<int, 2>{ p[0], p[1] };
}

// What is there, up to `buf.size()` bytes: 0 at the end, nullopt on an error.
inline std::optional<std::size_t> read_some(int fd, std::span<char> buf) {
    for (;;) {
        const auto n = ::read(fd, buf.data(), buf.size());
        if (n >= 0) return static_cast<std::size_t>(n);
        if (errno != EINTR) return std::nullopt;
    }
}

// All of it, through short writes and interruptions.
inline bool write_all(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto n = ::write(fd, data.data(), data.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}

inline void close(int fd) {
    if (fd >= 0) ::close(fd);
}

// A device to read and write (a GPU's render node, for wlroots' renderer); -1 and why.
inline int open_device(const std::filesystem::path& path, std::string* error = nullptr) {
    const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0 && error) *error = std::generic_category().message(errno);
    return fd;
}

}  // namespace xdesk::native::descriptor
