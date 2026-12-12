// xdesk.os on macOS: what it answers apart from Linux (os_posix.cpp has the rest).
module;

#include <crt_externs.h>
#include <sys/socket.h>

module xdesk.os;

namespace xdesk::os::detail {

int receive_flags() { return 0; }   // each received descriptor is made close-on-exec after
int send_flags() { return 0; }      // SIGPIPE is the caller's to ignore
int anonymous_file() { return -1; }
char** environment_block() { return *::_NSGetEnviron(); }

}  // namespace xdesk::os::detail
