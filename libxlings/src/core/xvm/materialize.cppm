export module xlings.core.xvm.materialize;

import std;
import xlings.core.xvm.types;

export namespace xlings::xvm::materialize {
namespace fs = std::filesystem;

struct AssetClaim {
    fs::path source;
    fs::path destination;
    bool descendants { false };
};
struct AssetChange {
    fs::path source;
    fs::path destination;
    bool remove { false };
};
struct Proof {
    fs::path source;
    fs::path destination;
};

enum class ClaimSource { Recorded, Present };

// Claims come from the scope's installed registrations, never from merely
// discovering a symlink whose target happens to be inside a store.
std::expected<std::vector<AssetClaim>, std::string> collect_claims(const VersionDB& db,
    const WorkspaceInstalled& installed, const fs::path& subosRoot,
    const fs::path& libraryRoot, const std::string& home,
    ClaimSource source = ClaimSource::Recorded);
// THE PROOF FOR AN ENTRY THE LEDGER DOES NOT RECORD. Every release this
// home has registered, in every version, as claims: an entry that is a link
// to EXACTLY the file (or the header directory member) one of them places at
// exactly that destination was made by xlings -- nothing else produces that
// pair -- and is owned through it. Not "a link into a store": the target must
// be the registered placement source, and every check stays `refers_`.
//
// Why it exists: the per-file ledger of a scope arrived in 2026.10.9.1, and a
// home initialized before it holds projection links the ledger never saw.
// Without this proof the first version switch after an upgrade refused every
// one of them ("user-owned or unobserved entry preserved"). With it the switch
// succeeds and the scope's ledger records the new state, so the home migrates
// itself on its first change; a regular file, or a link to anything else,
// stays the user's.
std::expected<std::vector<AssetClaim>, std::string> registered_claims(const VersionDB& db,
    const fs::path& subosRoot, const fs::path& libraryRoot, const std::string& home);

// `root`: the SubOS whose record of placed files proves the copies and
// Windows hard links among them (empty: none is proven by a record).
std::expected<std::vector<AssetChange>, std::string> obsolete_assets(
    std::span<const AssetClaim> claims, std::span<const AssetClaim> desired, const fs::path& root = {});
std::expected<void, std::string> append_headers(std::vector<AssetChange>& changes,
    const HeaderAsset& asset, const fs::path& includeRoot, bool remove = false);

class Applied {
public:
    Applied();
    ~Applied();
    Applied(Applied&&);
    Applied& operator=(Applied&&);
    Applied(const Applied&) = delete;
    Applied& operator=(const Applied&) = delete;
    const std::vector<Proof>& proofs() const;
    std::expected<void, std::string> rollback();
    // Called only after metadata and the root projection are durable.
    std::expected<void, std::string> commit();
private:
    struct State;
    std::unique_ptr<State> state_;
    friend class Prepared;
};

class Prepared {
public:
    Prepared();
    ~Prepared();
    Prepared(Prepared&&);
    Prepared& operator=(Prepared&&);
    Prepared(const Prepared&) = delete;
    Prepared& operator=(const Prepared&) = delete;
    std::expected<Applied, std::string> execute(const std::function<void(std::size_t done, std::size_t of)>& placing = {});
    // The destinations this plan removes (for pruning emptied directories).
    std::vector<fs::path> removals() const;
private:
    struct State;
    std::unique_ptr<State> state_;
    friend std::expected<Prepared, std::string> preflight_materialization(
        std::span<const AssetChange>, std::span<const AssetClaim>, const fs::path&);
};

// What a change of a scope's activation does to its projection, prepared.
// A projection is a function of what is active; a change to some names is a
// change to their assets and nothing else's. So the delta is computed from
// the names that move -- whose active version or installed set differs
// between before and after, plus `reconfigured` (a release registered again,
// whose assets are placed again) -- never by recomputing every active
// package's tree: that made one switch cost the size of the whole SubOS.
// Everything else enters only as recorded claims (one per declared
// directory, not walked): the ownership a preflight proves, and what stays
// placed when a destination is shared. `releasedSources` are source trees a
// removal gives up by path (a legacy header directory): what was placed from
// them leaves too.
std::expected<Prepared, std::string> prepare_projection_change(
    const VersionDB& dbBefore, const WorkspaceInstalled& installedBefore, const Workspace& activeBefore,
    const VersionDB& dbAfter, const WorkspaceInstalled& installedAfter, const Workspace& activeAfter,
    const std::set<std::string>& reconfigured,
    const fs::path& subosRoot, const fs::path& libraryRoot, const std::string& home,
    std::span<const fs::path> releasedSources = {});

// Whether the entry at `destination` is what xlings placed there from
// `source`: a link to it, the same file (a Windows hard link), or a file the
// root's record names, unchanged. `self doctor` asks it of a declared file
// that is not a symbolic link, which is how Windows places files.
bool placed_from(const fs::path& subosRoot, const fs::path& destination, const fs::path& source);

// What a placement stands for, as `self doctor` compares it with the payload root: for a
// symbolic link its own target, one hop (a relative one taken against the link's directory);
// for a hard link or a recorded copy, `source`. The directory part is canonical and the last
// component is kept as written. Canonical, because a home reached through another path still
// names its own store; one hop, because a payload file that is itself a link out of the payload
// is the payload's own affair, and following it called the link xlings placed drift (#780).
// Empty when the link cannot be read.
fs::path placed_target(const fs::path& destination, const fs::path& source = {});

// Entire-plan preflight is read-only. execute revalidates ownership before
// publication and keeps old derived entries for rollback until commit.
//
// An entry is placed as a link to its source -- a symbolic link on POSIX; on
// Windows a junction for a directory, a hard link for a file -- and a file no
// link can reach (another volume, a filesystem without links, #755) is copied.
// A symbolic link proves itself. A copy, and any file on Windows (a hard link
// holds the payload's old file once the package is reinstalled), is proven by
// the root's record of placed files (`<root>/.placed-files.json`: destination,
// source, the file's size and time), written before the file is published and
// pruned at commit to the files that are there. One whose source changed
// since is replaced.
std::expected<Prepared, std::string> preflight_materialization(
    std::span<const AssetChange> changes, std::span<const AssetClaim> claims,
    const fs::path& subosRoot);
}
