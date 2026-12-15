// The programs an older archive placed beside the xlings entry, and the stage-0 names of a machine
// set up before Luban's system moved out of this archive (design 2026-12-14 D98).
//
// An archive up to 2026.12.5 carried `luban`, `luban-init` and `xbus` in <home>/bin beside the entry.
// A home that still has them keeps them travelling with the client into a root, an exported image and
// a carrier's guest, and a machine that boots `init=<home>/boot/xlings-init` still boots. A home that
// gets Luban as a package has its programs from the scope's content and needs none of this.
export module xlings.compat.companions;

import std;

export namespace xlings::compat::companions::v2026_12 {

namespace fs = std::filesystem;

// COMPAT(2026.12.5 -> drop in 2027.4)
// The names of the regular files in `bin_dir` other than the entry itself: what an older archive
// placed with it, sorted.
std::vector<std::string> beside_the_entry(const fs::path& bin_dir);

// COMPAT(2026.12.5 -> drop in 2027.4)
// The programs beside the owner's entry, carried into a domain's own bin (a system in a prefix domain
// lays its root out from there): each replaced whole, a staged copy renamed over, only when it differs.
// The root a domain makes then has what the owner's home has beside the client.
std::expected<void, std::string> carry_into_domain(const fs::path& owner_bin, const fs::path& domain_bin);

// COMPAT(2026.12.5 -> drop in 2027.4)
// A root an older luban made names its presenter in its owner file (`"presenter": "luban"`): the program
// that laid the root out then was the subsystem's own, which this client calls in process. True for that
// name; the root is presented as one without a presenter of its own.
bool is_older_presenter(std::string_view name);

// COMPAT(2026.10.13 -> drop in 2027.4)
// Stage-0 of a machine is the companion `luban-init`; `xlings-init` is its older name, kept for an
// init whose `::restart:` names it and for a machine that boots `<home>/boot/xlings-init`.
inline constexpr std::string_view stage0 = "luban-init";
inline constexpr std::string_view stage0_older_name = "xlings-init";

// The programs a root carries for stage-0: `luban-init` and its older name pointing at it when the
// home has it, else the older name pointing at the entry. Pairs of (name, target).
std::vector<std::pair<std::string, fs::path>> stage0_programs(const fs::path& home, const fs::path& entry);

// The names of stage-0 an exported image's boot/ holds: links `xlings-init` and `luban-init` into
// ../bin when the image has stage-0, `xlings-init` into the entry otherwise. False: no stage-0.
bool place_boot_links(const fs::path& image_home, std::error_code& ec);

// Whether `home`'s boot/xlings-init is a link that names something other than stage-0 while the
// home has it, and the repair: the link made to name stage-0. (The format step `boot-stage0`.)
bool boot_link_stale(const fs::path& home);
std::expected<std::string, std::string> repoint_boot_link(const fs::path& home);

// A process started as `xlings-init` is a machine's first process of an older setup: it is handed to
// the stage-0 beside it. Returns only when there is none (the exit code to give); never when handed.
std::optional<int> hand_to_stage0(int argc, char* argv[]);

}  // namespace xlings::compat::companions::v2026_12
