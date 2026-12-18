// COMPAT(2026.12.5 -> drop in 2027.6): the shapes an xlings before the new architecture leaves in a
// home it upgrades through the okb entry (design 2026-12-17 D147, C1). The format step
// `self-registration` brings them forward on the new version's first command; the entry reads
// them only until then.
export module xlings.entry.compat.v2026_12;

import std;
import nlohmann.json;

export namespace xlings::entry::compat::v2026_12 {

namespace fs = std::filesystem;

// An older client registers an okb payload by its root (`bindir`), where its recipe branch put the
// host door and `xlings.okb`: the okb is the version's image.
fs::path okb_of_native_registration(const fs::path& payload);

// An older client ran `self update` in its active SubOS and selected xlings there, not in the
// default SubOS: the selection of the SubOS the home names active.
std::string selection_in_active_subos(const fs::path& home);

}  // namespace xlings::entry::compat::v2026_12
