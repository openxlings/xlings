// What `subos new --offline-from <dir>` carries: `payloads/<package dir>/<version>/` and `index/<index>/`, as a home
// keeps them under data/ and as `luban import` unpacks them from an archive. Placed in a home where it lacks them,
// before anything is fetched (design 2026-10-19 §9.3), so `subos new` finds them installed and resolves without the
// network.
export module xlings.core.subos.offline;

import std;
import xlings.runtime;

export namespace xlings::subos::offline {

struct Carried {
    std::filesystem::path from;
    std::filesystem::path under_data;   // where a home keeps it
    bool                  payload;
};

// The directory's content, checked whole before any of it is placed (design 2026-12-27 D236): what it holds itself,
// each level of the layout a directory and not a link, an index under a name that is not the home's own.
std::expected<std::vector<Carried>, ErrorEvent> content(const std::filesystem::path& dir);

// Placed in `home` where it is not there yet; how many were.
std::expected<std::size_t, std::string> place(std::span<const Carried> content, const std::filesystem::path& home);

}  // namespace xlings::subos::offline
