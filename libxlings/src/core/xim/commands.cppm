export module xlings.core.xim.commands;

import std;
import nlohmann.json;
import xlings.core.platforms;
import xlings.core.xim.libxpkg.types.type;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import mcpplibs.xpkg.loader;
import xlings.core.xim.catalog;
import xlings.core.xim.payload;
import xlings.core.xim.inventory;
import xlings.core.xim.repo;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.installer;
import xlings.core.config;
import xlings.runtime;
import luban.platform;
import luban.platform.target;
import luban.http;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import luban.runtime.cancellation;
// Leaf module (std + log + platform only), so importing it here does not
// recreate the xim.commands <-> xself cycle that keeps `self update` shelling
// out to a subprocess.
import xlings.core.xself.repair;

namespace xpkg = mcpplibs::xpkg;

export namespace xlings::xim {

// An install that selects nothing, for the command families that reach the core (the interface's
// "keepSelection"); defined with the installer.
using xlings::xim::keeping_selection;
using xlings::xim::selection_kept;

// `CallerBuilds` is for a caller that rebuilds the catalog itself as its next
// step (`update`, which forces a rebuild after syncing). The first access
// otherwise builds the catalog, and a forced rebuild right after it runs every
// index's build script a second time.
enum class CatalogAccess { LocalOnly, InstallReady, CallerBuilds };

// Shared IndexManager instance (lazy-initialized)
PackageCatalog& get_catalog(CatalogAccess access = CatalogAccess::LocalOnly);
// The catalog every index-reading command uses; nullptr after a structured
// error with a hint when it cannot be read. Synced: an install, which fetches
// a missing index. Local: a query, which answers from what is here.
enum class CatalogNeed { Local, Synced };
PackageCatalog* ensure_catalog(EventStream& stream, CatalogNeed need);

// A batch's download state as `download_progress` data on the stream
// (protocol 1.3), under `streamId`: how install and download draw theirs.
DownloadProgressSink download_progress_sink(EventStream& stream, std::string streamId);

// What version the index says a package is, without installing anything.
//
// Exists so that a decision which must agree with `xlings install <pkg>` can
// be taken from the same source instead of from a constant kept in step by
// hand. The first caller is the subos runtime binding, where a pinned
// `glibc@<ver>` and the index's `latest` were one decision written in two
// repositories -- and the day they disagreed, every NEW subos declared a
// payload directory that does not exist (xim-pkgindex#692).
//
// LocalOnly on purpose: this answers from index files already on disk. A
// caller asking "what would install pick" must not turn into a network round
// trip, and does not need to -- `latest` is a fact about the snapshot this
// home already has.
//
// nullopt = the index cannot answer (never synced, unreadable, no such
// package, no version for this platform). It is NOT a version, and a caller
// must not turn it into one silently: absent and "the newest" are different
// facts, and only one of them is a decision.
//
// `access` is the difference between "answer from what is on disk" and "make
// the index usable, then answer".
//
//   LocalOnly     the default, and right for anything that runs often. Never
//                 touches the network: a home that has an index answers, a
//                 home that has none says nullopt.
//   InstallReady  for a caller whose answer is about to be WRITTEN DOWN
//                 somewhere durable. Syncs once if the index has never been
//                 materialized, then answers -- and still says nullopt if
//                 that fails, so the caller keeps its degradation path.
//
// The distinction exists because "the index cannot answer" means two very
// different things on a fresh home and on a working one, and only the first
// is worth a network round trip.
// The index a package resolves in (its repo's name: "xim", a community
// index's), nullopt when the index cannot answer.
std::optional<std::string> index_repo_of(std::string_view package,
                                         CatalogAccess access = CatalogAccess::LocalOnly);

std::optional<std::string> index_version_of(
    std::string_view package,
    CatalogAccess access = CatalogAccess::LocalOnly,
    std::string* passedOver = nullptr);   // why it is not the newest (a newer client needed), if so

// The ABI a runtime package says it provides, e.g. "linux-x86_64-glibc".
//
// Taken from the recipe's `xpm.<platform>.exports.runtime.abi` rather than
// derived from the package NAME. The two are not the same thing even when
// they currently agree: `family_of` in subos/manifest maps glibc -> linux-*-
// glibc by a table in this repo, while the package states it in the index --
// two derivations of one fact, neither aware of the other, and a new runtime
// that updates only one of them silently becomes "unknown".
//
// ⭐ This is what lets a runtime that is not glibc need no engine change: a
// package declares its own ABI and the subos records what it was told.
//
// nullopt means the package does not declare one (older recipe, or a runtime
// with no payload at all). Absent is not "unknown ABI" for the caller to
// invent -- it is a reason to fall back to family_of and say so.
std::optional<std::string> index_runtime_abi_of(
    std::string_view package,
    CatalogAccess access = CatalogAccess::LocalOnly);

std::string detect_platform();

// Forward declaration for deferred install request processing
//
// all: remove every version the version DB has for this target instead of
// just the resolved one (`--all`).
// subosScope: nullopt when neither `--subos` nor `--all-subos` was passed
// (act on the current subos, per the usual membership rules); "*" for
// `--all-subos` (every subos that references the target); any other value
// names one subos directly (`--subos <name>`).
int cmd_remove(const std::string& target, bool yes, EventStream& stream,
               bool force = false, bool all = false,
               std::optional<std::string> subosScope = std::nullopt);

// `remove <name> --unused` and `--older-than <V>`: every installed version
// (with a threshold, strictly older than it), across the home's subos, except
// what is still in use -- active in a subos or a known project, the running
// xlings, or linked by a dependent (removal_check). An empty `threshold` is
// `--unused`. Lists what goes and what stays (and why), then asks once.
// `dryRun` lists only.
int cmd_remove_unused(const std::string& name, const std::string& threshold,
                      bool yes, bool dryRun, EventStream& stream);

// The same removal as a value (design 2026-12-14 D103, §5.14): what goes and what stays, each with its
// reason, decided and nothing changed -- a known project that no longer exists is forgotten unless
// `dryRun`. `apply_removal` removes what the plan says, in every subos each version is installed in.
// The command line renders the plan, asks once and applies it; a program using libxlings does what it
// chooses between the two.
struct RemovalPlan {
    struct Going {
        std::string version;
        std::filesystem::path dir;
        std::uintmax_t bytes{};
        std::uintmax_t files{};
        std::string target;                 // the coordinate removed: ns:name@version
        std::vector<std::string> where;     // the subos it is installed in
    };
    std::string name;                       // the package, without its index
    std::string threshold;                  // empty: every version nothing uses; else those older than it
    std::vector<Going> remove;
    std::vector<std::pair<std::string, std::string>> keep;   // version, why it stays
    std::vector<std::string> forgotten;     // known projects whose directory is gone
    bool forgot{false};                     // they were forgotten (not a dry run)
    bool nothing_installed{false};          // no version of the package is installed (or none older)
    std::uintmax_t bytes{};
};
// The error is the exit code of a refusal already told on `stream` (a name that is not a package, a
// state that cannot be read).
std::expected<RemovalPlan, int> plan_removal(const std::string& name, const std::string& threshold,
                                             bool dryRun, EventStream& stream);
int apply_removal(const RemovalPlan& plan, bool yes, EventStream& stream);

// === install command ===
//
// dryRun: when true, resolves the install plan and emits the install_plan
// data event but does NOT download or install anything. The capability layer
// uses this to back the plan_install capability — clients can preflight
// what would be installed without making changes.
//
// useAfterInstall (`--use`): force the installed version to become active
// even when another version is already active. Default behavior preserves
// the existing active version; this flag opts back into the legacy
// "install also switches" behavior on a per-invocation basis.
// Why a package's dependency resolved the way it did.
//
// Reads the record the install wrote, not the recipe: the recipe says
// `>=2.38`, which is a question, and this answers it. Also reads the ELF on
// disk, so the answer is checked against what actually shipped rather than
// against what was intended -- those two have differed, and the difference
// is what this whole area exists to prevent.
int cmd_why(const std::string& target, const std::string& dep,
            EventStream& stream);

// A platform a caller states for its targets (`--platform openkal`), put to each of them: `llvm@23` is then
// `llvm@23+openkal`, and nothing below reads an option. Nothing for an empty word. An error, for a person, where the word
// is no platform, where a target names another, or, with `starts`, where nothing starts its programs here.
[[nodiscard]] std::expected<void, std::string> take_platform(std::span<std::string> targets, std::string_view word, bool starts);

// allInStore: when non-null, set to whether every requested payload was
// already in the store, which is the install plan's own answer. `update` reads
// it to say "is in the store" and "active: a -> b" instead of "upgraded".
//
// reconfig (`--reconfig`): run config() again for every node of the plan,
// including those already configured in this scope at their current revision.
// Without it such a node is left alone, and an install whose whole closure is
// in that state does nothing beyond activation (#632).
struct InstallTargetReport_;
//
// report: when non-null, set to each requested target's outcome (the `install_targets` record).
int cmd_install(std::span<const std::string> targets, bool yes, bool noDeps,
                EventStream& stream, bool forceGlobal = false,
                luban::runtime::CancellationToken* cancel = nullptr, bool dryRun = false,
                bool useAfterInstall = false, bool* allInStore = nullptr,
                bool reconfig = false, std::vector<InstallTargetReport_>* report = nullptr);

// A project's SubOS made what its files declare (XT-40 to XT-46), as `xlings install` with no package
// makes it, and neither file written (xlings-lock XL-9): the packages its declaration and the files
// it is built on ask on this platform, resolved with the versions their locks keep first; its [envs]
// and [policy] taken into the scope's state. The command line writes the lock after an install
// (D118); a program that only reads a person's files (libxlings::install::declared, the
// `install_declared` capability) stops before it. The SubOS is the one the configuration has
// selected; its own lock, when there is one, is checked first, and one that does not satisfy the
// declaration is `scope.lock_stale` with nothing installed. Not a project: exit 2. In declared.cpp.
int cmd_install_declared(EventStream& stream, luban::runtime::CancellationToken* cancel = nullptr,
                         bool reconfig = false);

// What the command line knows of where an install lands and what the environment keeps (design
// 2026-12-15 D117, D119): said on the conclusion line, and the versions a lock keeps, which the
// resolution takes before anything else. The library's operations set none.
struct InstallContext {
    std::string scope;                        // `in project app`, or empty when the scope needs no saying
    bool declaration_follows { false };       // a declaration line comes after the conclusion
    std::map<std::string, std::string> pins;  // package (`duo`, `intel:duo`) -> the locked version
    std::set<std::string> by_name;            // the packages a person asked for with no version
    bool keeps_platform { false };            // an update: what is here stays on its platform while the package has it
};
void set_install_context(InstallContext context);
const InstallContext& install_context();

// The version of a package in effect where the command acts: the one that serves its commands, whose names need not be
// the package's; else the one the scope declares, else the newest it has (another package serves, or the package has no
// command). Empty when it is not here.
struct InUse {
    std::string version;
    bool serves { false };
};
InUse version_in_use(const std::string& package);

// The packages called by `package`'s name that a scope took in: the current one's, or that of `subos`.
std::vector<xvm::NamedPackage> packages_here(const std::string& package, const std::string& subos = {});

// `[ns:]name[@version]` as the package it means among those (design 2026-12-27 §9.2, D245), written in full when it is
// not the default index's. A version narrows them to the packages that have it here. What is not here stays as typed;
// a name that several other indexes' packages have is their names.
std::expected<std::string, std::vector<std::string>> installed_target(const std::string& target,
                                                                      const std::string& subos = {});

// The same for a removal, where the name may also be a command's that no package here is called by: the package whose
// version serves it (the only one that has it, when none does), at that version when the scope has others of it.
std::expected<std::string, std::vector<std::string>> removal_target(const std::string& target,
                                                                    const std::string& subos = {});

// Whether a version of the package the constraint admits is installed in the scope.
bool installed_within(const std::string& package, const std::string& constraint, const std::string& subos = {});

// What an install of a declaration asks for (`view::declared::targets`), for the command line.
std::vector<std::string> declared_targets(const nlohmann::json& workspace, const std::filesystem::path& file,
                                          const platforms::Here& here);

// The package a name stands for in the indexes, written in full; the name itself when the indexes do not say.
std::string full_name(const std::string& name);

// Said when a name means several packages here: each with the command that names it (`remove`, `update`). 2.
int several_here(const std::string& target, std::span<const std::string> packages, std::string_view command);

// What `update` of a declared package installs: the newest version of the package the index has within the
// constraint, or the name itself when the constraint is a version the index keys by name (`lts`: it moves with
// the index and is remembered as it); empty, with the diagnostic said, when none is.
std::string newest_within(const std::string& package, const std::string& constraint, EventStream& stream);

// What an `update` of a declared package has before it: the version in effect, the newest one its constraint
// admits, and the one the index gives without a constraint. nullopt: none is admitted, said as a diagnostic.
// The version in use, packaged again since: the revision that is here, and the one the index has.
struct Repackaged { int installed { 0 }, available { 0 }; };
std::optional<Repackaged> repackaged(PackageCatalog& catalog, const PackageMatch& match);

struct UpdateChoice {
    std::string package;    // `xim:gcc`
    std::string name;
    std::string active;     // empty: it is not installed here
    std::string within;
    std::string newest;
    bool serves { false };  // `active` serves the package's command; else another package does, and keeps it
    // The constraint is a version alone, as `install` writes the one it resolved: it admits nothing newer.
    bool pinned { false };
    std::optional<Repackaged> repackaged;   // `within`, where it is the one in use
    std::string beside;     // the newest of another platform of the scope's order, where it is newer than `newest`
    [[nodiscard]] bool newer() const;    // `newest` is newer than `within`
};
// A release of another platform of the scope's order that is newer than `match`: an update stays on its platform, and says it.
std::optional<PackageMatch> newer_beside(PackageCatalog& catalog, const PackageMatch& match);
std::optional<UpdateChoice> update_choice(const std::string& package, const std::string& constraint, EventStream& stream);

// An install that is one step of another command (`subos new`): in this
// process, into `subos` when one is named (the current scope otherwise), with
// yes. A step that is plumbing -- a template the user never asked for by that
// name -- shows its progress and its errors but not its own plan or summary:
// one command, one plan. Never a child xlings: a child on the caller's
// terminal printed a second plan and, in its own process group, was stopped
// by the kernel the moment it probed the terminal.
// `use`: what is installed serves the programs its version before served, as `update` has it.
int cmd_install_step(std::span<const std::string> targets, std::string_view subos,
                     EventStream& stream, bool plumbing, bool use = false);

// What the installs of one change fetch, before the home is locked for all of them (#801; design 2026-12-31 D348).
// While `fetch` runs `steps`, an install ends where it would lock the home, having written nothing, and so does an
// update; the install of the same packages that follows, for as long as this lives, takes what was fetched. Inside
// another one it is that one: what that one is not fetching now it has fetched.
class FetchAhead {
public:
    FetchAhead();
    ~FetchAhead();
    FetchAhead(const FetchAhead&) = delete;
    FetchAhead& operator=(const FetchAhead&) = delete;

    int fetch(const std::function<int()>& steps);
    static bool fetching();

private:
    bool outermost_;
};

// The host facts check where a configuration is used (xpkg `host_facts`,
// openxlings/xlings#727): `xlings use`, entering a SubOS, `self doctor --fix`.
// A package configured in the scope whose recorded host files no longer read
// as they did when its config() ran is configured again, in this process, in
// that scope; one that cannot be is reported with the command that does it.
// Reads only the recorded files -- no recipe is loaded unless one changed --
// and is never asked on a shim's launch. `subos` names the scope (empty: the
// current one); a non-empty `target` limits the check to that package's name.
// Returns how many configurations it could not bring current.
int reconcile_host_facts(std::string_view subos, std::string_view target, EventStream& stream);

// The packages of a scope whose recorded host facts changed, with why
// (xim::host_facts::drifted), and those taken over from a system that registered
// them again since (home::layers::outdated). The question `reconcile_host_facts` and
// `self doctor` ask.
std::vector<std::pair<std::string, std::string>> drifted_host_facts(std::string_view subos);

// === remove command ===
//
// yes: skip the interactive confirmation. Recursive calls from install hooks
// (pkgmanager.remove inside an xpkg) always pass yes=true: the user already
// approved the parent install, so the connected uninstall is implicit.
// CLI-driven `xlings remove <pkg>` defaults to yes=false and bails on n.
//
// force: "no matter what, make it gone" -- also tolerates the recipe's
// uninstall() hook throwing and the recipe not resolving through any index
// at all. State is withdrawn either way; force only decides whether that is
// reported as success.
//
// all: instead of resolving to one version (the active one, or the lone
// version registered), remove every version this target has in the version
// DB, highest first.
//
// subosScope: nullopt acts on the current subos (escalating to every subos
// that references the target only when the target is absent here, present
// elsewhere, and `yes` was given -- see the membership guard's "remove it
// everywhere" action for the manual equivalent). "*" (`--all-subos`) acts on
// every subos that references the target. Any other value (`--subos NAME`)
// acts on exactly that one subos, whether or not it currently has the
// target.
// One package that would still need `targetBare`, by name and version.
struct Dependent { std::string name; std::string version; };

// Direct dependents of `targetBare` (a BARE package name -- no namespace,
// no version) among everything currently installed in the CURRENT subos.
//
// Shared by two callers that ask the identical question for opposite
// reasons. `cmd_remove`'s own reverse-dependency guard asks it BEFORE
// removing anything, to refuse and name them. The repair ladder's R3
// (`self doctor --fix`, libxlings/src/core/xself/repair.cpp) runs `remove --force`
// -- deliberately bypassing that guard, the same way a human's `--force`
// does -- and when the reinstall that was meant to follow then fails, the
// package is gone for real and whatever named it as a dependency is now
// broken with no diagnostic pointing back at this repair. Asking the same
// question AFTER the fact, in that one outcome, is what lets the report
// say so instead of leaving the next `ld.lld` failure to look unrelated.
//
// Only DIRECT dependents, and that is not a shortcut: a dependency's
// libdirs enter a payload's RPATH closure only when it is named as a
// direct dep (elfpatch's closure_lib_paths reads the direct list). A
// package two hops away does not have this payload on any search path, so
// removing it cannot break that package through the loader.
//
// `targetCanonical` ("xim:ncurses"), when given, is compared against what the
// consumer's install actually resolved -- its `.xlings-resolution.json` -- so
// removing `scode:ncurses` does not name xmake, whose `ncurses` was
// `xim:ncurses`. A consumer installed before those records existed is still
// matched by bare name: over-reporting is the safe direction for a guard.
std::vector<Dependent> direct_dependents_of(PackageCatalog& catalog,
                                            std::string_view targetBare,
                                            std::string_view targetCanonical = {});

// The packages of the current SubOS, by full name, that none of its others was installed with: those someone asked for,
// and what is left of one that is gone. By what each recorded of its own install.
std::vector<std::string> needed_by_none(PackageCatalog& catalog);

// What removing ONE payload (`target` at `version`, in `installDir`) would
// break -- the remove guard's question, asked about a version rather than a
// name. A dependent blocks only when the removal really breaks it:
//
//   linked       it resolved THIS payload and loads from it: the record has
//                libdirs, or one of its scripts (bin/, etc/) names the
//                payload's path, or it has no record and the payload has
//                libraries to link against;
//   unsatisfied  it only runs the payload's programs, and no other installed
//                version meets the constraint it declared.
//
// A dependent that only runs the programs and still has a version that meets
// its constraint is `remaining` (allowed; the caller says which version
// stays). One that resolved another version is not affected at all.
struct RemovalBlocker {
    std::string name;
    std::string version;
    std::string reason;     // "linked" | "bound" | "unsatisfied" | "runner" | "unreadable"
    std::string detail;     // the script that names the payload, the range it was bound with, the constraint,
                            // the format it runs, or the record that could not be read
};
struct RemovalAllowance {
    std::string name;
    std::string version;
    std::string remaining;  // the installed version that still satisfies it
};
struct RemovalCheck {
    std::vector<RemovalBlocker> blockers;
    std::vector<RemovalAllowance> allowed;
};
RemovalCheck removal_check(PackageCatalog& catalog,
                           std::string_view targetBare,
                           std::string_view targetCanonical,
                           std::string_view version,
                           const std::filesystem::path& installDir,
                           std::span<const std::string> alsoGoing = {});

std::expected<bool, std::string>
selected_payloadless_config_has_uninstall_(
        PackageCatalog& catalog,
        const PackageMatch& match);

// RAII guard for acting on a named subos for a scoped stretch of code, then
// restoring both halves of "which subos is current": the XLINGS_ACTIVE_SUBOS
// env var (what a spawned or re-entered activation path re-reads) and
// Config's active-subos override (what Config's own cached paths/workspace
// are derived from).
//
// `name.empty()` is a no-op guard -- "stay on the current subos", the common
// case -- so a caller never needs its own branch for "did I actually switch".
//
// Exit restores in the SAME relative order as entry (env var, override, one
// reload), not the reverse: `Config::set_active_subos_override("")` falls
// through to reading XLINGS_ACTIVE_SUBOS whenever the restored override is
// empty, so the env var has to already be back to its previous value BEFORE
// the override is restored -- restoring the override first would resolve
// against the env var this guard just switched, landing on the subos being
// LEFT rather than the one being returned to.
//
// There is no longer an extra explicit `Config::reload_state()` on each end.
// It existed to compensate for `set_active_subos_override`'s own reload
// reading `paths_.activeSubos` before recomputing it -- a second answerer to
// "is the workspace fresh". `global_subos_name_()` puts the override first,
// so that inner reload now reads the subos being selected.
struct ScopedSubosOverride {
    explicit ScopedSubosOverride(std::string name);
    ~ScopedSubosOverride();
    ScopedSubosOverride(const ScopedSubosOverride&) = delete;
    ScopedSubosOverride& operator=(const ScopedSubosOverride&) = delete;

private:
    bool active_;
    std::string prevEnv_;
    std::string prevOverride_;
};

int cmd_remove(const std::string& target, bool yes, EventStream& stream,
               bool force, bool all, std::optional<std::string> subosScope);

// === search command ===
// `category`: only packages whose recipe lists it (an empty keyword: all of them).
int cmd_search(const std::string& keyword, EventStream& stream, const std::string& category = {});

// === list command ===
//
// 0.4.19+: by default, list only packages opted into the **current
// subos** (i.e. present in `Config::workspace_installed()`). Pass
// `all=true` (CLI: `--all`) to widen back to "every package whose
// payload exists on disk anywhere", which is the pre-0.4.19 default.
//
// `match.installed` (catalog-side) tracks "payload directory exists on
// disk in xpkgs/" — that's *globally* installed and shared across
// subos. The new C2 schema stores per-subos opt-in via
// `workspace_installed`, so the subos-scoped list intersects the two.
// Emits `installed_packages` (the scope and each package: interface-ndjson-v1 §7), then renders it. `starts`: with
// the words that start each program, which a program reads and the rendered list has no use for.
int cmd_list(const std::string& filter, EventStream& stream, bool all = false, bool starts = true);

// === info command ===
// `allVersions`: every version there is; `everything`: every fact as well, which a terminal shows the usual ones of.
// `platform`: whose build is described (empty: this machine's) -- Luban
// asks about a Linux system from a PC or a Mac, made in a carrier's machine.
int cmd_info(const std::string& target, EventStream& stream,
             bool allVersions = false, const std::string& platform = {}, bool everything = false);

// === payload status (design mcpp 2026-10-16 §14 X4) ===
// What each target resolves to and what its payload is here, without
// installing anything: payload_dir, the recipe's revision and the installed
// one, origin (local | upstream | absent) and complete. One data event,
// "payload_status".
int cmd_payload_status(std::span<const std::string> targets, EventStream& stream);

// === one index, into a directory (X1) ===
// Syncs the configured index `name` into `dest` (its own dir when empty): a
// caller that swaps a staged index into place asks for it here. Data event
// "index_synced" {name, dir}.
int cmd_sync_index(const std::string& name, const std::filesystem::path& dest, EventStream& stream);

// === add-xpkg command ===
int cmd_add_xpkg(const std::string& fileOrUrl, EventStream& stream);

// === local overlay: list / remove / clear ===
//
// The overlay `--add-xpkg` writes into has no attribution and no way to
// clean it up. These three verbs are that: `--list-xpkg` shows what is
// there and its relationship to the synced index (see
// xlings.core.xim.overlay::Status), `--remove-xpkg` deletes one entry,
// `--clear-xpkg` deletes a whole category ("all" or "stale" — Identical
// plus Behind, the ones the synced index has already caught up with or
// moved past).
int cmd_list_xpkg();
int cmd_remove_xpkg(const std::string& name);
int cmd_clear_xpkg(const std::string& what);

// === update command ===
//
// Flow:
//   xlings update            → sync index only (legacy behavior)
//   xlings update <pkg>      → sync index, then upgrade <pkg> if a newer
//                              version is declared in the catalog
//   xlings update <pkg> -y   → same, skip the confirmation prompt
//
// Old payloads are NOT removed automatically — xlings is multi-version, and
// keeping the previous install lets the user `xlings use <pkg> <oldver>` if
// the upgrade misbehaves. We surface a hint at the end pointing at how to
// remove old versions.
// `indexOnly`: the index step of a package's update, said as that update says it, and nothing moved: the caller
// moves the package (a declared one, within its constraint).
// The exit code of `update` alone is 1 where an index that was asked for -- the main one, each configured one -- was not
// refreshed (design 2026-12-27 D238).
int cmd_update(const std::string& target, bool yes, EventStream& stream, bool indexOnly = false);
// The same refresh for `self update`: what it needs is the main index, which names the newest xlings, and the exit code
// is that one's. Another that could not be had is told, and the update goes on.
int cmd_update_for_client(EventStream& stream);

// What the commands' implementation units share (commands, commands_install, commands_remove,
// commands_query).
//
// A question nobody can answer (agent mode, no terminal): the caller states which way its default
// goes, because only it knows whether its default is affirmative.
enum class WhenNobodyCanAnswer {
    Proceed,   // the default is affirmative: do it, as this has always done
    Refuse,    // the default declines: stopping silently would read as success
};
// Returns true to proceed. On refusal it has already emitted the diagnostic; `*rc` carries the exit
// code the command should return. `again` is the command that answers it (the one asked, with `-y`).
bool confirmed_or_refused_(EventStream& stream, std::string id, std::string question, std::string defaultValue,
                           std::string_view what, WhenNobodyCanAnswer policy, int* rc, std::string_view again = {});
// One requested target's outcome in the `install_targets` record (protocol 1.1).
struct InstallTargetReport_ {
    std::string request;
    std::string namespaceName;
    std::string name;
    std::string version;
    int revision { 0 };
    int floor { 0 };
    std::string status { "failed" };   // installed | already_present | failed
    std::filesystem::path payloadDir;  // published unless failed
};
std::string install_targets_payload_(std::span<const InstallTargetReport_> targets);
void emit_scope_repairs_(EventStream& stream);
nlohmann::json scope_record_();
std::string_view status_name_(mcpplibs::xpkg::PackageStatus s);
nlohmann::json extensions_json_(const mcpplibs::xpkg::Package& pkg);
void report_unsupported_(const std::vector<UnsupportedNode>& nodes, EventStream& stream);
// Node lines are not printed while a nested step installs.
extern bool gNodeLinesQuiet;
void sort_by_closeness(std::vector<PackageMatch>& candidates, std::string_view target);

// The error of a target no index has: `message` is the catalogue's statement (resolve_target); a terminal is
// given it in parts. What another statement of the catalogue says is passed on as it is.
ErrorEvent not_found_event(const PackageCatalog& catalog, const std::string& target,
                           const std::string& platform, std::string message);

} // namespace xlings::xim
