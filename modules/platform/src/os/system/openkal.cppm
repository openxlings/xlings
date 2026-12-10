// What this build is for, where it is an image (`<arch>-openkal`): it runs on every system a loader
// runs upon, so the system and its conventions are known only when it is loaded
// (mcpplibs::os::host(), conventions()). PATH_SEPARATOR and OS_NAME are not constants here: a use of
// them is a compile error that names a place still deciding by the build's system (the image line,
// design 2026-12-11 §25, X5c), where it must ask the running one.
export module xlings.platform:system;

import std;
