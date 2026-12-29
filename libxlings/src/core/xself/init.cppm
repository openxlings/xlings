export module xlings.core.xself.init;

import std;

import xlings.core.config;
// Cross-version compat (currently: legacy alias cleanup, profile upgrade).
// See compact/xself.cppm — each compat lives in its own version sub-namespace.
import xlings.compat.xself;
// Generated at build time from config/shell/*.{sh,fish,ps1}; see mcpp.toml.
import xlings.core.xself.profile_resources;
import luban.subos.manifest;
// The routing table's decision layer. Imported by the INTERFACE because the
// three writer functions below name its types; the pure/testable half stays
// in xvm, this module is only its binding to a home.
import xlings.core.xvm.types;
import xlings.core.xvm.shim_table;

namespace xlings::xself {

namespace fs = std::filesystem;

// Base shim names (always created).
//
// 0.4.8 collapsed to a single canonical entry point. Earlier releases also
// created shims for {xim, xvm, xinstall, xsubos, xself} as multicall
// aliases, but they were removed (see main.cpp's deprecated-alias path).
// One-shot cleanup of leftover symlinks is delegated to the compat module.
inline constexpr std::array<std::string_view, 1> SHIM_NAMES_BASE = {
    "xlings"
};

// Optional shims (created only when pkg_root/bin/<name> exists)
inline constexpr std::array<std::string_view, 0> SHIM_NAMES_OPTIONAL = {};

export enum class LinkResult { Symlink, Hardlink, Copy, Failed };

export bool is_builtin_shim(std::string_view name);
// The command names a shim directory holds, sorted: each file's program name, without the entry's
// own, `xvm-alias` and the launch records a runner home keeps beside the names.
export std::vector<std::string> command_names_in(const fs::path& bin_dir);
export bool is_bootstrap_home_root(const fs::path& root);
export fs::path xlings_binary_in_home(const fs::path& home_dir);
// Deployment S (design part 2 §5): the running binary is a system package's
// and `home_dir` has no entry of its own. Every shim links to
// `<home>/bin/xlings`, so without one nothing installed is reachable -- the
// packages land and `cmake` is still the host's. The entry becomes a symlink
// to the system binary: the package manager's upgrade reaches every user, and
// `self update` still refuses (what runs is the system file). True when the
// home has an entry afterwards; never replaces one that exists.
export bool ensure_system_entry_link(const fs::path& home_dir);
export LinkResult create_shim(const fs::path& source, const fs::path& target);
// Returns how many shims could not be created. NOT void: every result used to
// be discarded, so a shim that failed -- which on Windows is what a locked
// `xlings.exe` produces -- left the caller reporting success over a repair that
// did not happen (issue #473: "healed 3", then the same broken state).
export std::size_t ensure_subos_shims(const fs::path& target_bin_dir,
                                      const fs::path& shim_src,
                                      const fs::path& pkg_root);
export bool ensure_home_layout(const fs::path& home_dir);

// The first run of a single-file xlings (design 2026-12-14 E9, N3): the entry has written the
// carried image and entry under the home's staging directory and set XLINGS_CARRIED_BOOTSTRAP and
// XLINGS_CARRIED_VERSION. Moves them into the store as `xim:xlings`' ok form, lays the home out,
// writes the shim records and removes the staging directory. Idempotent; does nothing when the
// variables are absent or the store already has the version.
export void bootstrap_carried_home(const std::filesystem::path& staging, const std::string& version);

// A release bundle (design 2026-12-16 D131-D142): a package tree carrying both architectures'
// images, the host doors, a POSIX launcher and the initial home seed. Recognised after
// detect_source_dir() by mcpp-package.json beside libexec/xlings/ or lib/<arch>/xlings.oke.
export bool is_bundle_source(const std::filesystem::path& root);
export std::filesystem::path bundle_host_entry(const std::filesystem::path& bundle);
export std::filesystem::path bundle_host_door(const std::filesystem::path& bundle);
export std::filesystem::path bundle_host_image(const std::filesystem::path& bundle);

// Bootstrap an ok home from an image and its contentless entry (a bundle's host door or the
// carried single-file first run): place the image in the store's `xim:xlings` payload, write the
// entry to the payload and home bin, seed the home's initial files (when seed_dir names a bundle),
// lay the home out, register `xim:xlings <version>` as the active ok form (migrating an old native
// registration of the same home while keeping its packages and subos), and refresh shim records.
// `payload_file` is the image's path inside the payload (`xlings.okb` or `lib/${arch}/xlings.oke`).
// Returns an error naming the missing or unreadable file; writes nothing before validation.
export std::expected<void, std::string> bootstrap_ok_home(
    const std::filesystem::path& home,
    const std::string& version,
    const std::filesystem::path& image_source,
    const std::filesystem::path& entry_source,
    std::string_view payload_file,
    const std::filesystem::path& seed_dir = {});

// The way back when an in-place upgrade cannot work: the install script, which installs the
// bundle over the home and keeps what is in it (design 2026-12-16 §5.4).
export std::string entry_reinstall_command();

// True when this home's entry is the native door from this architecture's build (it carries the
// hidden image-loader command): such an entry stays in place across native/ok switches and
// dispatches by shim record. An older entry (no loader) is replaced by the active payload as before.
export bool entry_supports_loader(const std::filesystem::path& entry);

// True when the entry's hidden loader starts a program's image other than xlings' with that
// program's own name and arguments (the door carries `XLINGS_DOOR_LOADER_V2`, from 2026.12.19.1): only
// then may such a program's shim record name the loader. An entry with V1 alone gave every image
// xlings' start words; its programs start through the image and the entry's okrun role.
export bool entry_starts_programs(const std::filesystem::path& entry);

// The okrun a home's entry carries: what the door's marker names (`XLINGS_DOOR_OKRUN`), or the version of the payload
// a runner entry is of. A door from before the marker (2026.12.23.1) links 0.8.0 at least, and answers so. Empty when
// there is no entry. `entry_okrun()` asks of the entry this home's shims start.
export std::string entry_okrun_of(const std::filesystem::path& entry);
export std::string entry_okrun();

// Before an ok-form xlings becomes active, load its image through the home's own entry in a
// temporary home and ask its version (design 2026-12-16 §5.4, ENTRY-FLOOR): the entry's protocol
// and libokrun must accept the candidate. An older entry (one that predates `__entry-loader`) is
// not probed; the old-client alias path uses its own okrun runner. Never writes the real home.
export std::expected<void, std::string> probe_ok_image(
    const std::filesystem::path& home,
    const std::filesystem::path& image,
    std::string_view expected_version = {},
    const std::filesystem::path& through = {});

// The release a door was built for (its `XLINGS_DOOR_BUILD` marker), read from the file without
// running it: empty for a door before the marker or a file that is no door.
export std::string door_build_of(const std::filesystem::path& file);

// The door an ok payload of xlings carries for this system: `<payload>/bin/xlings[.exe]`, taken out of
// the payload's okb (`libexec/xlings/<os>-<arch>/xlings-door[.exe]`) the first time. Empty when the
// payload has none.
export std::filesystem::path payload_door(const std::filesystem::path& payload);

// What an ok-form xlings needs before a scope selects it, whether an install or a switch does (ENTRY-FLOOR): its
// launcher stands in its payload, where a root's `/usr/bin/xlings` leads, and the entry the home will have loads its
// image (`probe_ok_image`): the launcher where the switch moves the entry to it (D150), else the entry it has. Called
// before anything is projected or published; refused, the scope keeps the version it runs. Another form needs nothing.
export std::expected<void, std::string> ready_to_activate(const std::filesystem::path& home, const xvm::VData& version,
                                                          std::string_view name);

// Whether `door` is of a later release than the home's entry `entry` (design 2026-12-17 D150): the
// entry moves only forward, so a switch to an older version keeps the newer door, which loads it.
export bool door_moves_forward(const std::filesystem::path& entry, const std::filesystem::path& door);
// When a tool shim reaches the full image through a stale or absent record, rewrite the records
// before dispatch (design 2026-12-14 E7): the next call takes the native entry's direct path.
export void refresh_shim_record_if_stale(const std::string& program_name, const std::filesystem::path& invoked);

// ─── The routing table's single writer ──────────────────────────────
//
// `xvm::shim_table` holds the decision (pure, unit-testable, no Config).
// These three bind it to this home: they are the only code that computes a
// subos's desired command names, and the only code that adds or removes a
// file in a subos bin directory.
//
// See .agents/docs/2026-09-03-project-shim-routing-vs-state-design.md.

// What each known project contributes, recomputed from the project's own
// state file. A project whose state file is gone or unparseable comes back
// with `readable == false` and contributes nothing — its command names leave
// every table on the next rebuild, which is how a deleted project is
// reclaimed without the user doing anything.
export std::vector<xvm::ProjectContribution> project_contributions();

// What a rebuild of `subos_dir`'s table would change. Read-only.
export xvm::TableDiff plan_shim_table(
        const fs::path& subos_dir,
        const xvm::Workspace& active,
        const xvm::VersionDB& db,
        const std::vector<xvm::ProjectContribution>& projects);

// Apply a plan. Callers must already hold the home's state lock: the table is
// derived from the workspace, and the two must not be written apart.
export xvm::TableReport apply_shim_table(const fs::path& subos_dir,
                                         const xvm::TableDiff& diff);

// Bring this home's routing tables up to date after a workspace change.
//
// The one call install / use / remove make. It syncs the scope that was just
// written, and — when that scope is a PROJECT — also the global active subos,
// because a project's own bin is never on PATH: its command names have to
// reach the directory that is. That second sync is what replaced
// `mirror_shim_to_global_bin`, and the difference is that the names now
// arrive as derived table entries with an owner and a reclamation path,
// rather than as files nobody records and nothing can remove.
//
// Shim updates are best-effort and doctor reports drift. A root projection
// failure is returned to the write command: its /usr must not be reported as
// updated when it still names the previous generation.

// What a rebuild changed, summed over the scopes it touched. Returned so the
// callers that run on UPGRADE can say what they repaired -- a repair nobody
// can see is indistinguishable from one that did not happen.
export struct ShimSyncSummary {
    std::size_t added   {};
    std::size_t removed {};
    std::size_t repointed {};
    std::size_t refused {};   // scopes whose workspace could not be observed
    std::string root_error;   // a root projection did not converge

    [[nodiscard]] bool changed() const {
        return added != 0 || removed != 0 || repointed != 0;
    }
};

export ShimSyncSummary sync_shim_tables();

// Several changes of one scope whose table of commands, and a root's generation, are made once, at their end
// (xself::RoutesTogether). Told to the xlings a hook starts as well.
export void defer_routes(const fs::path& scope, bool on);
export bool routes_deferred();   // those of the scope this process acts in now
// The commands of these targets where they are deferred, which a hook after them may run by name; the whole otherwise.
export ShimSyncSummary sync_routes_of(const std::set<std::string>& targets);

// The routes of every overlay instance of the home: each one's shim table and records, as a
// command acting on it would leave them (design 2026-12-17 D145). An instance a presenter or a root
// owns is left to its own flow. The instances that could not be rebuilt, each with why.
export std::vector<std::pair<std::string, std::string>> rebuild_routes_all();

// ─── Shims that run an older build than the entry (#615) ────────────
//
// Replacing the entry binary changes its FILE OBJECT on Windows (a running
// image cannot be overwritten in place), and every shim there is a hard link
// to the old one. These two find and fix that across EVERY bin directory that
// holds this home's shims -- all real subos and every known project's subos
// -- not just the scope a command wrote.
//
// That breadth is allowed because relinking is not a routing decision: no
// name is added or removed, the file behind a name is swapped for the file it
// was always meant to be. The name set stays `sync_shim_tables`'s alone.

export struct StaleShims {
    fs::path                  binDir;
    // Legacy builds: they run their own (old) dispatcher. The #615 state.
    std::vector<std::string>  legacy;
    // Newer builds: they hand off to the entry at startup, so they already
    // run the right code; relinking only saves a process.
    std::vector<std::string>  handoff;
    std::vector<std::string>  unknown;   // could not be read

    [[nodiscard]] bool empty() const {
        return legacy.empty() && handoff.empty();
    }
};

// Read-only. One entry per bin directory that has something to report.
export std::vector<StaleShims> find_stale_shims(const fs::path& home);

export struct RepointSummary {
    std::size_t repointed {};
    std::size_t swept     {};   // `*.xlings.old*` leftovers deleted
    std::vector<std::pair<fs::path, std::string>> failed;
    bool refused { false };     // could not take the state lock
};

// Relink every stale shim to the entry. Takes the state lock (re-entrant).
export RepointSummary repoint_stale_shims(const fs::path& home);

// On Windows a program that runs keeps its file: `self update` moves the entry it is running from, and each shim that
// is a link to the same file, to `<name>.xlings.old`. Those names are removed here, from every bin directory of the
// home, by the first change after that program ended. A change of a home with nothing put aside lists its `bin/` and
// reads nothing else. How many were removed.
export std::size_t sweep_displaced_shims(const fs::path& home);

// The shim path `target` free for a new file or gone: unlinked, or on Windows, where its program runs, put aside
// and noted for `sweep_displaced_shims`. False where it cannot be moved either.
export bool free_shim_path(const fs::path& target);

// Stated by the xlings program at its start: it may be placed as a home's entry. A program that links libxlings
// states nothing, and nothing of it is placed anywhere.
export void this_program_is_xlings();

// The entry of a home that has none, so that commands can be made in it (M83): linked where xlings is the system's,
// else this program placed there (in an ok image, the door it runs under with the image in the store, as
// `self install` places a bundle's), and the home laid out. No shell profile is written. False where there is an
// entry already, or this process has none to offer.
export std::expected<bool, std::string> ensure_home_entry();

// A command that runs THIS home's entry binary, spelled so it can be pasted.
//
// Not `xlings ...`: on a home with stale shims the `xlings` on PATH is one of
// them, and the command would run the old client -- which does not know the
// repair it is being asked for. PowerShell needs `&` to run a quoted path.
export std::string entry_command(const fs::path& home, std::string_view args);

// Replace the entry binary with `payloadBinary`, then re-point every shim at
// it. The one way `use` and `install` switch the running client: whoever
// changes the entry's file object is the one that knows every hard-link shim
// just detached from it, so the repair lives with the change rather than
// with each caller remembering it.
export struct PackageEntryActivation {
    std::string provider;
    fs::path source_home;
};

// Move the home's entry forward to the door of the ok payload `payload` (xlings `version`) when that
// door is of a later release (design 2026-12-17 D150), through the entry's one writer. True when it
// was replaced; an error says why it could not be.
export std::expected<bool, std::string> advance_entry(const fs::path& home, const fs::path& payload,
                                                      std::string_view version);

// The same, to the door of the version the home selects (`self doctor --fix`).
export std::expected<bool, std::string> advance_entry_to_selection(const fs::path& home);

export bool replace_entry_binary(const fs::path& payloadBinary,
                                 const fs::path& entry,
                                 std::string_view coordinate,
                                 std::string_view toVersion,
                                 const PackageEntryActivation& activation);

bool is_builtin_shim(std::string_view name);

bool is_bootstrap_home_root(const fs::path& root);

fs::path xlings_binary_in_home(const fs::path& home_dir);

// Unified shim creation: symlink (Unix) > hardlink > copy
LinkResult create_shim(const fs::path& source, const fs::path& target);

std::size_t ensure_subos_shims(const fs::path& target_bin_dir,
                               const fs::path& shim_src,
                               const fs::path& pkg_root);

bool ensure_home_layout(const fs::path& home_dir);

// `xlings self init` — bootstrap (or repair) the home directory layout.
// Thin wrapper over ensure_home_layout; kept here so the dispatcher in
// xself.cppm can route by command name without pulling Config into a
// separate translation unit.
//
// With `home`: select that directory as this user's home (ecosystem SPEC-010,
// the semantics of `mcpp self init --home`). It is initialized, then named by
// `home.json` in the raw home -- XLINGS_HOME, a self-contained root, or
// ~/.xlings -- which every later command follows one hop. Naming the raw home
// itself removes the locator. A locator that already names a different
// initialized home is replaced only with `force`. Nothing is moved or deleted.
export struct InitOptions {
    std::optional<fs::path> home;
    bool force { false };
};
export int cmd_init(const InitOptions& opts = {});

} // namespace xlings::xself
