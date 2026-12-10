// xlings.platform:os on macOS: the verb macOS answers apart from Linux (host/posix.cpp has the rest).
module xlings.platform;

import std;

namespace xlings::platform_impl {

// macOS has renamex_np(.., RENAME_SWAP) but it is not wired up yet; false keeps the caller's
// manual-swap fallback in charge.
bool atomic_swap_paths(const std::filesystem::path&, const std::filesystem::path&) { return false; }

}  // namespace xlings::platform_impl
