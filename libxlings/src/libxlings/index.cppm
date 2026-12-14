// What the indexes know: which packages exist, what each is, and bringing the home's copy of the
// indexes up to date. Searching and describing read what is on disk; only `sync` and `stage` use
// the network.
export module libxlings.index;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::index {

// What the index says of one package.
struct Package {
    PackageRef ref;                         // as the index names it; the version is the newest this machine can use
    std::string index;                      // the index it resolves in
    std::string description;
    std::string status;                     // "dev", "stable" or "deprecated"
    std::vector<std::string> categories;
    std::vector<std::string> keywords;
    std::vector<std::string> archs;
    std::vector<std::string> versions;      // concrete versions of the platform, newest first (describe only)
};

// Packages whose name, description or keywords hold `keyword` (empty: every package), optionally
// of one category. Read from the index copy on disk.
[[nodiscard]] Result<std::vector<Package>> find(const Scope& scope, std::string_view keyword,
                                                std::string_view category = {}, const Call& call = {});

// One package: what it is and the versions the index has. `platform` names whose build is
// described (empty: this machine's).
[[nodiscard]] Result<Package> describe(const Scope& scope, const PackageRef& package,
                                      std::string_view platform = {}, const Call& call = {});

// What one configured index did in a sync.
struct Synced {
    std::string name;
    std::string state;                      // "updated", "unchanged", "skipped" or "failed"
    std::string from;                       // revision before and after
    std::string to;
    std::uint64_t bytes{};
    std::string reason;                     // why it was skipped or failed
};

// What a sync did: each configured index, and whether the check was skipped as recent.
struct SyncReport {
    std::vector<Synced> indexes;
    bool fresh{false};                      // true: nothing was asked, the last check is recent enough
    std::int64_t checked_seconds_ago{};
    [[nodiscard]] bool ok() const;          // no index failed
};

// Brings every configured index of the home up to date. A failed index is in the report and the
// call still returns it; a call that could not run at all is the `Problem`.
[[nodiscard]] Result<SyncReport> sync(const Scope& scope, const Call& call = {});

// Fetches one configured index into `dest` (a directory the caller owns; the home's own copy is
// not touched), so a caller can check it and put it in place itself. Returns `dest`.
[[nodiscard]] Result<std::filesystem::path> stage(const Scope& scope, std::string_view name,
                                                  const std::filesystem::path& dest, const Call& call = {});

}  // namespace libxlings::index
