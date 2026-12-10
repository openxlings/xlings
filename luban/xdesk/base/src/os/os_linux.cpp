// xdesk.os on Linux: what it answers apart from macOS (os_posix.cpp has the rest).
module;

#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

module xdesk.os;

namespace xdesk::os::detail {

int receive_flags() { return MSG_CMSG_CLOEXEC; }
int send_flags() { return MSG_NOSIGNAL; }
int anonymous_file() { return ::memfd_create("xdesk", MFD_CLOEXEC); }
char** environment_block() { return environ; }   // <unistd.h> under _GNU_SOURCE

}  // namespace xdesk::os::detail
