// xlings.test.support.sys on macOS: what Linux has and macOS answers differently (the manifest
// selects this unit for macOS only, beside the POSIX one; src/sys.cppm says why).
module xlings.test.support.sys;

namespace xlings::test::sys::posix {

// No type flag makes a socket close-on-exec here: a socket is made without it.
const int sock_cloexec = 0;

}  // namespace xlings::test::sys::posix
