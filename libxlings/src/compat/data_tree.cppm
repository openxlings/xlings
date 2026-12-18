// The home layout of xlings up to 0.4.7: a package's shims, libraries and the version database under
// `<home>/data/{bin,lib,xvm}`, before SubOSes. The home step `data-tree` moves them under the default
// SubOS once (design 2026-12-17 D155; the former `self migrate`).
export module xlings.compat.data_tree;

import std;

export namespace xlings::compat::data_tree::v0_4 {

namespace fs = std::filesystem;

// COMPAT(0.4 -> drop in 2027.6)
// Whether the home still has that layout: no `subos/default/bin`, and one of `data/{bin,lib,xvm}`.
bool stale(const fs::path& home);

// COMPAT(0.4 -> drop in 2027.6)
// Moves `data/{bin,lib,xvm}` to `subos/default/`, names `default` the active SubOS and registers it,
// and points `subos/current` at it. What it did, in one line.
std::expected<std::string, std::string> bring(const fs::path& home);

// COMPAT(0.4 -> drop in 2027.6)
std::vector<fs::path> writes(const fs::path& home);

}  // namespace xlings::compat::data_tree::v0_4
