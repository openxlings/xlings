export module luban.subos.rootfs;

import std;
import nlohmann.json;

// The root projection (design part 2 §6): a SubOS presented as `/`.
//
// A SubOS's content -- its workspace, its home, its policy -- does not change
// with how a process sees it. The root projection is the third way to see it,
// after the PATH overlay and the sandbox view: `/usr` is a tree of links into
// the payloads of what the SubOS has active, the rest of a root (`/etc`,
// `/home`, `/var`) is machine state, and the two never mix.
//
//   <subos>/root            -> root.gen/<k>      the current generation (one rename)
//   <subos>/root.gen/<k>/usr/...                 links, nothing else
//   <subos>/rootfs/                              an instance's root tree (/usr -> <subos>/root/usr)
//
// Everything here is file-system work on paths it is given: no Config, no
// version DB. The adapter (src/core/subos/rootfs.cpp) turns a workspace into
// `Inputs`; this module decides what the tree holds and writes it.
export namespace luban::subos::rootfs {

namespace fs = std::filesystem;

// The payload `p` lives in: <...>/xpkgs/<package>/<version>, or nullopt for a path outside a
// store (a sysroot link, the client itself). A root links into the store by this shape; the
// store's own bookkeeping (xlings.store) reads it from here.
std::optional<fs::path> payload_root(const fs::path& p);

// ── what /usr holds ──────────────────────────────────────────────────

struct Program {
    std::string name;        // usr/bin/<name>
    fs::path target;         // the payload's file, or the shim when it has alias arguments
};

struct Library {
    std::string name;        // usr/lib/<name>
    fs::path target;
};

struct Inputs {
    // Registered first: a name xvm knows wins over a file a payload carries.
    std::vector<Program> programs;
    std::vector<Library> libraries;
    // The payload roots of the active packages, in workspace order. A
    // package's bin/ and sbin/ are what it puts in /usr/bin, its lib/ and
    // lib64/ shared objects what it puts in /usr/lib -- an ordinary
    // distribution's semantics (busybox's applet links arrive this way).
    std::vector<fs::path> payloads;
    // The SubOS's sysroot (<subos>/usr: include/, share/, what the sysroot
    // model wrote), xvm's library links (<subos>/lib), and runtime datasets
    // (<subos>/share), lowest priority.
    fs::path sysroot_usr;
    fs::path sysroot_lib;
    fs::path sysroot_share;
    // The root's own default runtime (part 3 §4): `<family>/<file>` -> the
    // runtime payload's file, at usr/lib/xlings-abi. The home's runtime
    // indirection (<home>/abi) is this tree inside the root, so a payload
    // bound through it runs on the root's runtime and switches with the
    // generation.
    std::vector<std::pair<std::string, fs::path>> runtime;
};
inline constexpr std::string_view kRuntimeDir = "usr/lib/xlings-abi";

struct Link {
    std::string rel;         // "usr/bin/sh"
    fs::path target;         // absolute
    std::string from;        // who claimed it: "program", "library", a payload, "sysroot"
};

struct Conflict {
    std::string rel;
    std::string kept;        // the claimant that has it
    std::string dropped;     // the one that wanted it too
};

struct Plan {
    std::vector<Link> links;
    std::vector<Conflict> conflicts;
};

Plan plan(const Inputs& in);

// ── generations ──────────────────────────────────────────────────────

inline constexpr std::string_view kPointer = "root";
inline constexpr std::string_view kGenerations = "root.gen";
inline constexpr std::string_view kTree = "rootfs";

// Ascending. Unreadable or absent is empty.
std::vector<int> generations(const fs::path& subos);
std::optional<int> current(const fs::path& subos);
// Reuse the same full inventory proof that authorizes generation pruning.
std::expected<void, std::string> validate_generation(const fs::path& subos, int generation);
// <subos>/root/usr: what a root's /usr points at.
fs::path usr_of(const fs::path& subos);

struct GenerationInfo {
    int number { 0 };
    std::string created;     // UTC, ISO 8601
    std::string reason;
    std::size_t links { 0 };
    std::vector<Conflict> conflicts;
};
std::optional<GenerationInfo> info(const fs::path& subos, int generation);

// Writes the next generation and moves the pointer to it. The pointer moves
// with one rename(2): a reader resolves the old generation or the new one,
// never neither (ROOT-GEN-ATOMIC). A reader acquires that link once and uses
// the referenced immutable directory for its whole read; independent lookups
// through the changing pointer do not form a snapshot. A plan identical to the current
// generation's writes nothing and returns the current number.
// Its directories: mount entries (mounts.tsv, design 2026-10-16 L §6.2) for
// a root that mounts its /usr, links for one that mounts nothing (an
// exported tarball or directory).
enum class Directories { Mounted, Linked };
std::expected<int, std::string> commit(const fs::path& subos, const Plan& plan,
                                       std::string_view reason, Directories form = Directories::Mounted);
// Whether a switch waits for the pointer to reach stable storage. Every
// caller in the product switches durably (ROOT-GEN-DURABLE); Deferred exists
// so the performance lane can time the CHECK apart from the disk's flush
// latency, which is the device's number, not ours.
enum class Flush { Durable, Deferred };

// What a switch proves before it moves the pointer. Choosing an existing
// generation (rollback, a boot entry) proves its tree is as placed AND that
// every payload it links into is still there; publishing one commit just
// built proves the tree only -- its links may name payloads at a logical path
// (an exported image's home, a prefix domain) that exists where it is used,
// not here.
enum class Verify { TreeAndPayloads, Tree };

// The pointer to an existing generation (rollback). Nothing is re-planned.
std::expected<void, std::string> switch_to(const fs::path& subos, int generation,
                                           Flush flush = Flush::Durable,
                                           Verify verify = Verify::TreeAndPayloads);
// How many generations a SubOS keeps besides its current one, the one a boot
// entry or the running machine uses (design part 3 §7.1).
inline constexpr std::size_t kKeepGenerations = 5;

// Removes generations beyond the `keep` newest; never the current one or a
// `pinned` one. Only trees whose complete contents match their projection
// manifest are derived data; unknown or modified trees are left alone.
// A pointer that exists but does not name a generation removes nothing: the
// generation it really refers to is not known, so none may go.
// Returns what it removed.
std::vector<int> prune(const fs::path& subos, std::size_t keep, std::span<const int> pinned = {});

// The absolute targets generation `generation` links to, from its record
// (links.tsv). A generation that cannot be read is an error, never "links to
// nothing": what it holds must stay held (design part 3 §7.1).
std::expected<std::vector<fs::path>, std::string> linked_targets(const fs::path& subos, int generation);

// ── a root tree ──────────────────────────────────────────────────────

// What a root needs besides /usr: the merged-usr links, the mount points and
// the machine-state directories, and `usr` -> `usr_target` (an absolute
// link: it resolves the same inside a sandbox, a container and a booted
// machine, because the home is at the same path in all three). `home` is
// the home's logical path; its directory is created as a mount point.
// Existing files are never replaced, except a `usr` link pointing elsewhere.
// How a root's /usr is: a mount point that the presentation mounts the
// generation on (a sandbox, a machine, stage-0), or a link for an init that
// mounts nothing (an exported tar, WSL).
enum class UsrForm { Mount, Link };
// The record of what a mounted /usr is the generation of (the link's target).
inline constexpr std::string_view kUsrRecord = "etc/xlings/usr";
std::expected<void, std::string> lay_out(const fs::path& root, const fs::path& usr_target,
                                         const fs::path& home, UsrForm form = UsrForm::Mount);
// What /usr presents: the link's target, or the record of a mount point.
std::optional<fs::path> usr_target_of(const fs::path& root);
// The layout of a root tree, by what it is (design 2026-10-18 §9): 1 -- its
// /usr a link to the generation (made before 2026.10.16.1); 2 -- a mount point
// with its record (kUsrRecord). A reader that knows a lower one reads a root of
// this one wrongly (E6: an older Luban OS app saw an empty /usr). 0: not a root.
inline constexpr int kLayout = 2;
int layout_of(const fs::path& root);
// Where a root's /usr can be read from here: the root's own /usr when it is
// a link or mounted (a running root), else, for a tree on this host, its
// instance's current generation (<instance>/root/usr).
fs::path presented_usr(const fs::path& root);
// An absolute path of the root (/usr/..., /bin/..., /lib/..., /etc/...) as it
// can be read from here.
fs::path in_root(const fs::path& root, const fs::path& absolute);
// Mounts `subos`'s current generation on <root>/usr and its directories
// inside it, shallowest first: what a machine's agent and stage-0 do before
// the system's init, and what a switch on a running machine does again (a new
// mount over the old: what runs keeps its files, what starts sees the new).
std::expected<void, std::string> mount_usr(const fs::path& root, const fs::path& subos);
// A generation's directories presented as bind mounts, {rel, target},
// shallowest first; empty for a generation from before them.
std::vector<std::pair<fs::path, fs::path>> mounts_of(const fs::path& generationDir);

// The SubOS a root's /usr points at, read from the link: the host of a
// machine in deployment R. nullopt when /usr is not a projection.
std::optional<std::string> host_of(const fs::path& root, const fs::path& home);

// The scope whose immutable generation /usr actually names. Also accepts a
// session's pinned generation after its host current pointer has moved.
std::optional<int> running_projection(const fs::path& root, const fs::path& scope);

}  // namespace luban::subos::rootfs
