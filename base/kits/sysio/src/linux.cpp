// luban.sysio on Linux: what it answers apart from macOS (posix.cpp has the rest).
module;

#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

module luban.sysio;

namespace luban::sysio::detail {

int receive_flags() { return MSG_CMSG_CLOEXEC; }
int send_flags() { return MSG_NOSIGNAL; }
int anonymous_file() { return ::memfd_create("xdesk", MFD_CLOEXEC); }
char** environment_block() { return environ; }   // <unistd.h> under _GNU_SOURCE

}  // namespace luban::sysio::detail
