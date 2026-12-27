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
    // Every index that was asked for is up to date: the main one and each one the home or the client configured. One
    // the main index declares comes along with it, and its failure is in `indexes` only. What `xlings update` ends
    // with: false is its exit code 1.
    bool complete{true};
    [[nodiscard]] bool ok() const;          // no index failed
};

// Brings every configured index of the home up to date. A failed index is in the report and the
// call still returns it; a call that could not run at all is the `Problem`.
[[nodiscard]] Result<SyncReport> sync(const Scope& scope, const Call& call = {});

// Fetches one configured index into `dest` (a directory the caller owns; the home's own copy is
// not touched), so a caller can check it and put it in place itself. Returns `dest`.
[[nodiscard]] Result<std::filesystem::path> stage(const Scope& scope, std::string_view name,
                                                  const std::filesystem::path& dest, const Call& call = {});

// What taking a snapshot as an index's copy did.
struct Adopted {
    std::string name;
    std::filesystem::path dir;              // the copy's place
    bool placed{false};                     // false: the copy in place was kept
    std::string reason;                     // why it was kept: a git checkout, a copy the home did not place
};

// Takes `snapshot` (one index's files, as a staging or `xlings download --with-index` writes them)
// as the home's copy of the configured index `name`, exchanged in one step. A copy the home did not
// place (a git checkout, a directory a person keeps) is never replaced: the answer says it was
// kept and why. An index the home does not configure is `libxlings.not_found`. Feature `index_adopt`.
[[nodiscard]] Result<Adopted> adopt(const Scope& scope, std::string_view name,
                                    const std::filesystem::path& snapshot, const Call& call = {});

// The region the home downloads from ("GLOBAL", "CN", or a name its configuration gives).
// Feature `index_mirror`.
[[nodiscard]] Result<std::string> mirror(const Scope& scope, const Call& call = {});

// Sets the home's mirror; returns whether the configuration changed. Feature `index_mirror`.
[[nodiscard]] Result<bool> set_mirror(const Scope& scope, std::string_view mirror, const Call& call = {});

// One configured index as it is on disk.
struct Copy {
    std::string name;
    std::filesystem::path dir;
    bool present{false};
    std::string revision;                   // the published snapshot's version; empty for a git copy
};

// The indexes as they are and when the home last asked about them: one check asks every index.
struct Status {
    std::vector<Copy> indexes;
    std::optional<std::int64_t> checked_seconds_ago;   // none: never checked
    bool fresh{false};                                  // checked within the ttl asked
};

// The scope's indexes and their freshness against `ttl`. Reads the home; asks nothing.
// Feature `index_status`.
[[nodiscard]] Result<Status> status(const Scope& scope, std::chrono::seconds ttl, const Call& call = {});

// One configured index as the home's configuration states it.
struct Repo {
    std::string name;
    std::string url;
    std::string scope;                                           // "global" or "project"
    std::vector<std::pair<std::string, std::string>> artifact;  // region -> base, in the order tried
};

// The indexes the scope reads: the home's, and a project's own when the scope is a project's.
// Feature `index_repos`.
[[nodiscard]] Result<std::vector<Repo>> repos(const Scope& scope, const Call& call = {});

// Adds the index `name` at `url` to the home's configuration, or gives an existing one that URL;
// returns whether it existed. A sub-index the default index declares under another URL is
// `libxlings.invalid_input`. Feature `index_repos`.
[[nodiscard]] Result<bool> add_repo(const Scope& scope, std::string_view name, std::string_view url,
                                    const Call& call = {});

// Removes the index `name` from the home's configuration; one it does not have is
// `libxlings.not_found`. Feature `index_repos`.
[[nodiscard]] Result<void> remove_repo(const Scope& scope, std::string_view name, const Call& call = {});

}  // namespace libxlings::index
