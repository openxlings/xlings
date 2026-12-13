// luban.testkit.sys on macOS: what Linux has and macOS answers differently (the manifest
// selects this unit for macOS only, beside the POSIX one; src/sys.cppm says why).
module luban.testkit.sys;

namespace luban::testkit::sys::posix {

// No type flag makes a socket close-on-exec here: a socket is made without it.
const int sock_cloexec = 0;

}  // namespace luban::testkit::sys::posix
