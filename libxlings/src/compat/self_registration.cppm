// The xlings registration an older client leaves when it upgrades a home through the okb entry
// (design 2026-12-17 D147, M1): the payload root registered as a native `bindir` (its recipe branch
// put the host door and `xlings.okb` there), and the selection in whichever SubOS was active. The
// home step `self-registration` brings both forward once; the entry reads the older shape only until
// then (apps/entry/src/compat).
export module xlings.compat.self_registration;

import std;

export namespace xlings::compat::self_registration::v2026_12 {

namespace fs = std::filesystem;

// COMPAT(2026.12.5 -> drop in 2027.6)
// Whether the home holds the older shape: a registration of xlings whose payload root has
// `xlings.okb` and which is not `format = "ok"`, no selection in the default SubOS while another
// SubOS selects xlings, or an overlay SubOS other than the default with a selection of its own.
bool stale(const fs::path& home);

// COMPAT(2026.12.5 -> drop in 2027.6)
// The step: such a registration becomes `format = "ok"`, `file = "xlings.okb"` (its `path` kept, which
// every older client reads); the selection moves to the default SubOS (the active SubOS's, else the
// newest any SubOS names), and the overlay SubOSes other than the default select none. A root system's
// own selection is its content and is kept. What it did, in one line.
std::expected<std::string, std::string> bring(const fs::path& home);

// COMPAT(2026.12.5 -> drop in 2027.6)
// The files the step may rewrite: the home config and every SubOS's state.
std::vector<fs::path> writes(const fs::path& home);

}  // namespace xlings::compat::self_registration::v2026_12
