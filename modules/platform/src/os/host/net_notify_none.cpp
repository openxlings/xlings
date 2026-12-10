// xlings.platform net_notify where the Linux kernel's mechanisms are not (macOS, Windows, an image): every
// call says it cannot. The manifest selects this unit for those targets.
module;

module xlings.platform;

import :net_notify;

import std;
import mcpplibs.os;

namespace xlings::platform::net_notify {
int listener(Selection) { return -1; }
std::optional<Notice> next(int) { return std::nullopt; }
bool complete(int, std::uint64_t, bool) { return false; }
}  // namespace xlings::platform::net_notify
