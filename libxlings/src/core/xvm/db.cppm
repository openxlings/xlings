export module xlings.core.xvm.db;

import std;

import xlings.core.xvm.types;
import nlohmann.json;
import luban.platform;
import xlings.core.system;
import xlings.core.platforms;

export namespace xlings::xvm {

// Parse "ns:ver" into (namespace, version). Plain "ver" → ("", "ver").
std::pair<std::string, std::string> parse_ns_version(const std::string& s);

// Build "ns:ver" from namespace and version. Empty namespace → plain "ver".
std::string make_ns_version(const std::string& ns, const std::string& ver);

// Strip namespace prefix, returning bare version.
std::string strip_namespace(const std::string& s);

// Get namespace prefix (empty if none).
std::string get_namespace(const std::string& s);

// How a (target, version-key) pair is written for a human, and for a shell.
//
// The two forms are REVERSED and that is the whole reason this exists. The
// database keys a version as "ns:ver" -- the namespace rides on the version.
// Everything a user types keys it as "ns:target@ver" -- the namespace rides on
// the front of the coordinate. Code that formats a finding as "{}@{}" produces
// `mcpp@local:0.0.27`, which reads like a version called `local:0.0.27` and
// parses as one too: `xlings install mcpp@local:0.0.27` looks up a version that
// does not exist. Every renderer goes through here instead.
//
//   ("mcpp", "local:0.0.27")  -> "local:mcpp@0.0.27"
//   ("llvm", "20.1.7")        -> "llvm@20.1.7"
//   ("gcc",  "")              -> "gcc"
std::string display_coordinate(std::string_view target,
                               std::string_view versionKey);

// The namespace a name written without one has (design 2026-12-27 §9.2, D244): the default index's. Its packages are
// `gcc` or `xim:gcc`, and their versions are recorded without a namespace.
inline constexpr std::string_view kDefaultNamespace = "xim";

// A package's name with the default namespace left out: one spelling for one package.
std::string normalized_package(std::string_view package);

// A coordinate in the form the command line accepts: `[ns:]package@version`.
//
// Note where the namespace sits. The versions DB keys a version as "ns:ver";
// the command line keys the coordinate as "ns:name@ver". Anything that formats
// the DB key straight into a command produces `mcpp@local:0.0.27`, which is
// not a thing. See display_coordinate in xvm/db.cppm.
struct InstallCoordinate {
    std::string ns;        // "" when the package is unnamespaced
    std::string package;   // the PACKAGE name, not the xvm target
    std::string version;   // never carries the namespace; names the platform where it is not the machine's own

    [[nodiscard]] bool empty() const;

    [[nodiscard]] std::string canonical() const;

    [[nodiscard]] std::string install_command() const;

    // Its payload's place in a store: `<ns>-x-<package>/<version>`.
    [[nodiscard]] std::string store_key() const;

    // The same package at the same version; a namespace that is not stated is the default one.
    [[nodiscard]] bool same_as(const InstallCoordinate& other) const;

    friend bool operator==(const InstallCoordinate&,
                           const InstallCoordinate&) = default;
    friend auto operator<=>(const InstallCoordinate&,
                            const InstallCoordinate&) = default;
};

// The coordinate an identity spells (`intel:duo@3.0.0`, a scope's `configured` record); nullopt when it is none.
std::optional<InstallCoordinate> coordinate_from_identity(std::string_view identity);

// Recover the package identity from where its payload was put.
//
// The store layout is written by the installer, not guessed at here:
// `<dataDir>/xpkgs/<ns>-x-<package>/<version>[/subdir...]`, with the `-x-`
// separator coming from `package_store_name` and the unnamespaced case being a
// bare `<package>`. So the payload path is not evidence ABOUT the package -- it
// is the package identity, recorded by the code that installed it.
//
// This is what makes the hopeless cases resolvable. `VBoxHeadless@config:7.2.8`
// names no package anywhere, but its payload sits in `config-x-virtualbox/7.2.8`
// and `config:virtualbox@7.2.8` installs. Likewise `xim-musl-gnu-gcc@15.1.0` ->
// `musl-gcc@15.1.0`, and `nm@20.1.7` -> `llvm@20.1.7`.
//
// Separators are normalised first. A record written on Windows and read on
// Linux carries backslashes, and that record is exactly the one nothing else
// can identify.
std::optional<InstallCoordinate>
coordinate_from_payload_path(std::string_view payloadPath);

// Whether two payload directories (`<...>/xpkgs/<store name>/<version>`) are of one store. The coordinate says which
// package, the store whose copy: two stores may each hold one identity, and a record of the one says nothing about the
// other (design 2026-12-27 §9.4).
bool same_store(const std::filesystem::path& a, const std::filesystem::path& b);

// Add or update a version entry in the database.
// If ns is non-empty, the version key becomes "ns:version".
void add_version(VersionDB& db,
                 const std::string& target,
                 const std::string& version,
                 const std::string& path,
                 const std::string& type = "program",
                 const std::string& filename = "",
                 const std::string& alias = "",
                 const std::string& ns = "",
                 const std::string& binding = "");

// Remove a version from the database.
// Namespaced input must match exactly. Bare input resolves only when exactly
// one stored key has that bare version.
enum class RemovalErrorKind {
    VersionNotFound,
    AmbiguousVersion,
    AsymmetricEdge,
    SelectionInvalid,
    ProviderRequired,
    ProviderMismatch,
    ProviderVersionNotFound,
    VersionMismatch,
};

struct RemovalError {
    RemovalErrorKind kind { RemovalErrorKind::VersionNotFound };
    std::string target;
    std::string version;
    std::string peerTarget;
    std::string peerVersion;
    std::string message;
};

// Resolve a version as the user or a recipe wrote it to the key it is stored
// under. An exact key wins. Otherwise a bare query stands for that version
// under any namespace, and a namespaced query stands for the BARE spelling of
// the same version as well -- see version_key_matches. Keys that are twins
// (below) collapse to one answer; anything else that matches more than one
// stored key is ambiguous and says so.
std::expected<std::string, RemovalError>
resolve_exact_version_key(const VersionDB& db,
                          const std::string& target,
                          const std::string& version);

std::expected<std::string, RemovalError>
remove_version(VersionDB& db,
               const std::string& target,
               const std::string& version);

// ── Version-key identity ─────────────────────────────────────────────
//
// A version key is "ns:ver" for a package from a non-default index and bare
// "ver" for one from the default index. That spelling is decided ONCE, when
// the record is first written, and the helpers below exist so that nothing
// re-derives it later:
//
//   - a reader handed one spelling must still find the record stored under
//     the other (version_key_matches, resolve_exact_version_key,
//     match_version);
//   - a writer registering a release this provider already registered must
//     reuse the spelling on disk (registered_namespace_for);
//   - two records that differ only in spelling and name the same payload are
//     one registration written twice, and every reader treats them as one
//     (twin_version_keys, representative_version_key); `self doctor` reports
//     and merges them (plan_twin_merges).
//
// Why this exists, measured on a real home on 2026-09-02: the default index's
// entry had been moved out of `index_repos[0]`, the spelling verdict followed
// it, and the same package keyed its versions two ways on one machine. 767
// targets could no longer be removed, 10 could no longer be installed and 240
// versions were registered twice. The verdict no longer reads array position
// (xim/installer.cpp version_namespace_), and the helpers here make the
// records that were written meanwhile reachable and repairable.
// .agents/docs/2026-09-02-version-key-namespace-flip-plan.md

// The namespace of the package a stored version belongs to, by what the record states: its key, the release that
// registered it, the store directory its payload is in; the default one for a record that states none (D244). A bare
// key is the default index's spelling, and also what a home wrote for another index while that one was its first.
std::string record_namespace(std::string_view key, const VData& data);

// Whether a version request means this record: a bare one any package's, a namespaced one that package's alone. What
// selects or removes a version asks this; `version_key_matches` below is for the readers that keep a payload when in
// doubt.
bool record_answers(std::string_view query, std::string_view key, const VData& data);

// May a key written as `query` refer to the record stored as `stored`?
// Equal keys, of course. Otherwise the bare versions must agree and at least
// one side must be the bare spelling: the default index's records are bare,
// while a version under some OTHER namespace is another index's payload.
bool version_key_matches(std::string_view query, std::string_view stored);

// Separators and a trailing slash normalised, nothing else. Two writers of
// the same payload record the same string; this only forgives the spellings
// known to differ between platforms.
std::string normalized_payload_path(std::string_view path);

// Is `candidate` the payload at `root`, or something inside it?
bool payload_path_covers(std::string_view root, std::string_view candidate);

// Every key under `target` that records the same registration as `key`: the
// key itself, plus any other key with the same bare version whose payload
// path is the same. Empty when `target` or `key` is unknown.
std::vector<std::string> twin_version_keys(const VersionDB& db,
                                           const std::string& target,
                                           const std::string& key);

// The member of `key`'s twin set that carries the registration -- the one
// with a binding group -- or `key` itself when none does.
std::string representative_version_key(const VersionDB& db,
                                       const std::string& target,
                                       const std::string& key);

// The namespace (possibly empty) this provider's release is already
// registered under, if it is registered at all: an owned record of
// (provider, providerVersion) anywhere in the database, else an owner-less
// record of `primaryTarget` at that bare version whose payload lies under
// `payloadPath`. nullopt when nothing on disk answers, and the caller minds
// today's verdict.
std::optional<std::string> registered_namespace_for(
        const VersionDB& db,
        const std::string& provider,
        const std::string& providerVersion,
        const std::string& primaryTarget,
        const std::string& payloadPath);

// One twin pair to collapse: `loser` is dropped and every workspace reference
// to it is rewritten to `winner`.
struct TwinMerge {
    std::string target;
    std::string winner;
    std::string loser;
};

// Every twin pair in the database. This is the predicate the doctor reports
// with AND the predicate `--fix` repairs with, so the two cannot drift.
std::vector<TwinMerge> plan_twin_merges(const VersionDB& db);

// Rewrite one workspace's references from the loser to the winner. Returns
// how many entries changed.
std::size_t apply_twin_merge_to_workspace(Workspace& active,
                                          WorkspaceInstalled& installed,
                                          const TwinMerge& merge);

// Drop the loser record and every legacy binding edge that names it.
void apply_twin_merge_to_db(VersionDB& db, const TwinMerge& merge);

// Pick the highest semver key from a version map (descending by dotted numeric components,
// then by component count). Namespace prefix is stripped before comparison, but the
// original key is returned so callers can write it back to the workspace as-is.
// Returns empty string if the map is empty.
// Order two version keys highest-first: dotted numeric components descending,
// then the longer component list, then the raw key as a total tiebreak.
//
// The raw-key tiebreak is what makes this a strict weak ordering. Without it
// two keys that differ only by namespace ("15.1.0" vs "musl:15.1.0") compare
// equal in both directions, so which one a sort leaves in front depends on the
// input order. Callers that pick "the highest" would then return different
// answers for the same set depending on how it happened to be built.
bool version_key_greater(const std::string& lhs, const std::string& rhs);

std::string pick_highest_version(const std::map<std::string, VData>& versions, std::span<const std::string> order = {});

// Fuzzy version match: "15" -> "15.1.0", "ns:14.2" -> "ns:14.2.0"
// Matching priority:
//   1. Exact match
//   2. By flavor (xpkg §7.2): a request ending in a recorded flavor (`16.1-musl`) among that
//      flavor's versions; one with none among the unflavored versions, then among the flavored
//      ones when exactly one flavor matches (several: empty; versions_matching names them)
//   3. If namespace specified: prefix-match only within that namespace
//   4. If no namespace: the default index's versions, then those of the one other namespace that has a match
//      (several: empty; versions_matching names them), as a bare package name is read (D245)
// pick_highest_version answers `latest` by the same flavor rule.
std::string match_version(const VersionDB& db,
                          const std::string& target,
                          const std::string& prefix, std::span<const std::string> order = {});

// The versions a request could mean when nothing chooses among them: of several flavors, or of several packages of
// other indexes, and none of the unflavored line or the default index. What `use` names instead of choosing.
std::vector<std::string> versions_matching(const VersionDB& db, const std::string& target,
                                           const std::string& request, std::span<const std::string> order = {});

// A version key as it is listed: the flavor tells two distributions apart, so the namespace the key carries beside it
// is left out (`3.0.0-intel` for `intel:3.0.0-intel`) unless another version of this program would read the same.
std::string shown_version(const std::map<std::string, VData>& versions, const std::string& key);

// A declaration's value that is a version the index keys by name (`lts`, `latest`), not a version or a constraint:
// it moves with the index and selects nothing by itself (design 2026-12-15 D115). `fixture:lts` names it as well.
bool names_a_version(const std::string& declared);

// Whether a version a command would select is what a declaration's value already selects: that version, or the
// highest installed one a constraint (`^16`) admits (design 2026-12-15 D116); a name the index keys selects any.
bool declaration_selects(const VersionDB& db, const std::string& target, const std::string& declared, const std::string& version,
                         std::span<const std::string> order = {});

// Get the active version for a target from a workspace
std::string get_active_version(const Workspace& workspace,
                               const std::string& target);

// Check if a target has any versions registered
bool has_target(const VersionDB& db, const std::string& target);

// Check if a specific version exists
bool has_version(const VersionDB& db,
                 const std::string& target,
                 const std::string& version);

// Get all version strings for a target
std::vector<std::string> get_all_versions(const VersionDB& db,
                                          const std::string& target);

// Get VData for a specific version
const VData* get_vdata(const VersionDB& db,
                       const std::string& target,
                       const std::string& version);

// Get VInfo for a target
const VInfo* get_vinfo(const VersionDB& db, const std::string& target);

// Both accessors above hand back a pointer INTO the map, so passing a
// temporary map is a use-after-free every time -- the map dies at the end of
// the full expression and the caller is left holding a pointer into freed
// storage.
//
// That is not hypothetical. `Config::versions()` and
// `Config::effective_workspace()` return BY VALUE (global and project state
// are merged into a fresh map), and
//
//     const auto* vinfo = xvm::get_vinfo(Config::versions(), name);
//
// compiled cleanly, shipped in three releases, and SIGSEGV'd in the field
// (#432) when the next line walked the freed map and read a stack address as
// a string length.
//
// A `const&` parameter binds to a temporary, so nothing stopped it. Deleting
// the rvalue overload does: the same line is now a compile error at every
// call site, present and future. `const VersionDB&&` rather than
// `VersionDB&&` so a const temporary is caught too.
//
// The point fix in #432 corrected one call site; this is what makes the class
// of bug unwritable instead of a comment someone has to remember to read.
const VData* get_vdata(const VersionDB&&, const std::string&,
                       const std::string&) = delete;
const VInfo* get_vinfo(const VersionDB&&, const std::string&) = delete;

// Get binding for a target (e.g., g++ -> g++-15 for gcc version 15.1.0)
std::string get_binding(const VersionDB& db,
                        const std::string& target,
                        const std::string& binding_name,
                        const std::string& version);

// ── subos-relative alias/env normalization ───────────────────────────
//
// `gcc.lua` bakes `--sysroot=<subos_sysrootdir()>` -- the ABSOLUTE path of
// whichever subos was active at install time -- into the alias. The versions
// DB is shared by the entire home and `subos use` rewrites nothing, so that
// path outlives every switch: the user switches to `default` and their g++
// keeps compiling against `dev-hello`, against a sysroot that may not even
// exist any more. Re-point such paths at the subos THIS process resolves to,
// at the moment the alias is executed. Doing it here rather than at install
// time is what makes existing homes correct without a reinstall.
//
// Only provably-ours paths are touched: the segment before /subos/ must be the
// home itself, or end in `.xlings` (which is how a PROJECT subos --
// <projectDir>/.xlings/subos/<name>, not under homeDir at all -- is caught).
// A user's own /opt/subos/foo, the flags around the path, and all quoting come
// through byte-identical. So does a path that continues into a home nested
// below the `subos/<name>/` segment (home_identity::is_home): the nearest home
// owns it, and re-rooting it at this home's SubOS broke the inner home (#624).
std::string normalize_subos_paths(const std::string& text,
                                  const std::string& xlings_home,
                                  const std::string& active_subos_dir);

// The marker a recipe writes when it needs the ACTIVE subos, and its
// expansion at execution time.
//
// `${XLINGS_HOME}` (expand_path, below) has always been how this codebase
// keeps a home-relative path out of a stored record. This is the same
// mechanism one level down, and it exists for the same reason: the versions
// database is shared by every subos in the home, so a value naming one of
// them is right for the subos that installed the package and wrong for all
// the others -- the rule VData::fileSrc/fileDst has carried since the `files`
// kind was added.
//
// **The core knows this marker and nothing else.** It does not know
// `--sysroot`, `-isysroot` or `--gcc-toolchain=`; how a tool wants to be told
// is the recipe's business, and a new toolchain with a new spelling needs no
// change here. What xlings owns is the dictionary of runtime FACTS a recipe
// can reference by name; what a recipe owns is the syntax it renders them
// into. An earlier attempt inverted that -- registration recognised
// `--sysroot` and the shim re-emitted it -- which put one compiler's flag
// inside a generic version manager and still did nothing for `envs`.
//
// Measured before choosing: of 184 `xvm.add` calls in the package index,
// exactly one (gcc.lua) puts a subos path into an alias. musl-gcc.lua also
// writes absolute paths there, but they point into the PAYLOAD and are
// therefore correct from every subos -- which is why the rule is "no concrete
// SUBOS path", not "no absolute path".
inline constexpr std::string_view kSubosPlaceholder =
    "${XLINGS_DYNAMIC_SUBOS_DIR}";

// Rewrite every concrete subos path of this home to the marker.
//
// A REPAIR primitive, not an ingestion filter: registration stores what the
// recipe wrote, verbatim. This is what `self doctor --fix` applies to a
// record that pinned one subos, and what the detection side asks ("would this
// change?") so that detection and repair cannot drift.
//
// Implemented as normalize_subos_paths with the marker as the destination --
// literally the same traversal, so the two can never disagree about which
// paths are ours.
std::string pin_subos_paths(const std::string& text,
                            const std::string& xlings_home);

// A `${XLINGS_*}` reference in a command this client is about to hand to a
// shell, which that shell would expand to NOTHING. Returns the name
// (`XLINGS_FOO`), or nullopt when there is no such reference.
//
// WHY THIS EXISTS
//
// A record is written by the INDEX and read by whatever client the user has.
// When the index starts using a marker a client predates, that client passes
// it through untouched -- and a shell expands an unset variable to the EMPTY
// STRING.
//
// Empty is worse than literal. `gcc --sysroot=${XLINGS_DYNAMIC_SUBOS_DIR}`
// reaching a shell became `--sysroot=`, which gcc accepts and reads as "the
// host root": self-containment was lost with no error anywhere, for five days,
// and the symptom surfaced three layers away as `cannot find crt1.o`. The
// literal would have made gcc complain on the spot.
//
// WHY THE TEST IS "WOULD EXPAND TO EMPTY" AND NOT "IS A MARKER"
//
// A name list is the obvious implementation and it is wrong in both
// directions. `${XLINGS_SUBOS_LIB}` in an alias is LEGITIMATE -- xlings
// exports that variable, so the recipe is deliberately deferring to the
// environment (the `ld` wrapper does exactly this) -- and a list of "markers
// we expand" would reject it. Meanwhile the marker that actually caused the
// outage is one a list written today cannot contain, because the whole failure
// mode is a name INVENTED AFTER this client shipped.
//
// So ask the question the damage is actually about: at the moment of exec,
// with the child's environment already set up, would this reference vanish?
// That is one `getenv` and it needs no dictionary. It catches a marker from a
// newer index, catches an unexpanded `${XLINGS_DYNAMIC_SUBOS_DIR}` when no
// subos resolved, and lets every genuinely-exported name through.
//
// `${XLINGS_*}` only, never `${...}`: a recipe may reference any other shell
// variable and mean it, and that is not xlings's business to police.
std::optional<std::string> vanishing_xlings_reference(std::string_view text);

std::string expand_subos_placeholder(const std::string& text,
                                     const std::string& subos_dir);

// Expand ${XLINGS_HOME} in a path string
std::string expand_path(const std::string& path, const std::string& xlings_home);

// --- JSON serialization ---

nlohmann::json vdata_to_json(const VData& vdata);

VData vdata_from_json(const nlohmann::json& j);

nlohmann::json vinfo_to_json(const VInfo& info);

VInfo vinfo_from_json(const nlohmann::json& j);

nlohmann::json versions_to_json(const VersionDB& db);

// Construct in the database module to avoid foreign-module map default-constructor instantiation.
VersionDB empty_version_db();

VersionDB versions_from_json(const nlohmann::json& j);

// A registration names what it registers by identity, not by location (design 2026-12-11 §5.5,
// D9): the store (`home`), the package and the version of the payload, and the directory beneath
// the payload root (`dir`), so a record another home wrote resolves to this home's store or is an
// ordinary "needs install". `path` beside it is derived from the identity at every write and read
// only by the clients before this one, which read nothing else: they run, list and switch such a
// home unchanged (V9, V16 measured with 2026.12.5.2), so the layout does not rise.
//
// `home` is the home whose store `home` names, as this client sees it. Writing: a record whose
// payload is in that store is written by identity; a borrowed one (`layer`) and an external one
// (a host program) as they are. Reading: an identity resolves to that store; a record from before
// it is read as one -- a path in the home, written `${XLINGS_HOME}`, or in another home's store
// (its `.../data/xpkgs/<store>/<version>` shape) resolves to this home's store; any other path is
// external and kept. An identity that cannot be read keeps its text, has no path, and is named by
// doctor with its fix (`payload-identity-unreadable`).
nlohmann::json versions_to_record(const VersionDB& db, const std::string& home);
VersionDB versions_from_record(const nlohmann::json& j, const std::string& home);
// Whether a `versions` document still names a payload of `home`'s store by its path: what the
// home's migration step brings forward once.
bool record_names_paths(const nlohmann::json& versions, const std::string& home);
// The same document with each of those payloads named by its identity as well, and nothing else changed.
nlohmann::json name_payloads(nlohmann::json versions, const std::string& home);

// The home config's cheap index of the DB's keys: {program: filename-stem}.
// Written beside `versions` (as `dbIndex`) in the same dump, so the writer
// cannot make the two diverge. Read by the partial home-config capture to
// answer "does this home know this program" without lexing `versions`.
// A fast path, never an authority: a miss falls through to the real DB.
nlohmann::json program_index_to_json(const VersionDB& db);
// The same of the records as they are written.
nlohmann::json program_index_of(const nlohmann::json& versions);

// Resolve a project-style workspace value (string | platform-conditional
// object) to a single version string. Lifted out of workspace_from_json
// so subos_workspace_from_json can reuse the same fallback semantics
// when it falls through to the form-(3) platform branch. Returns
// std::nullopt when the value has no matching platform key and no
// `default` key — caller decides whether to skip or error.
inline std::optional<std::string>
resolve_platform_workspace_value_(const nlohmann::json& value, std::span<const std::string> order = {}) {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (!value.is_object()) {
        return std::nullopt;
    }
    return platforms::constraint([&](std::string_view key) -> std::optional<std::string> {
        const auto it = value.find(key);
        return it != value.end() && it->is_string() ? std::optional(it->get<std::string>()) : std::nullopt;
    }, order);
}

// `order`: the platforms packages are taken from, for a value that is a table by platform.
Workspace workspace_from_json(const nlohmann::json& j, std::span<const std::string> order = {});

// The same declaration by package: `normalized_package` to its version or constraint, one entry for each declared.
std::map<std::string, std::string> declared_packages(const nlohmann::json& j, std::span<const std::string> order = {});

nlohmann::json workspace_to_json(const Workspace& ws);

// Subos-flavored workspace parser. Accepts three value shapes per target:
//
//   1. string                      (legacy, pre-0.4.19) — active version,
//                                  installed[] implied to be {active}
//   2. {active, installed[]}       (current, 0.4.19+)   — both fields
//   3. {linux|windows|macosx|...}  (project-style)      — resolved to a
//                                  single string the same way project files
//                                  resolve it; subos files normally don't
//                                  have this shape but we accept it as a
//                                  graceful fallback so users who ever
//                                  hand-edit a subos file aren't surprised
//
// Disambiguation between (2) and (3) is by reserved-key detection: the
// presence of an "active" or "installed" key marks form (2). This is the
// "Plan 1" disambiguation strategy from the C2 design discussion — `active`
// and `installed` cannot meaningfully be platform names, so the two object
// shapes can never collide.
SubosWorkspace subos_workspace_from_json(const nlohmann::json& j);

// The `host_facts` record of a subos file (SubosWorkspace::hostFacts), read
// from the WHOLE document: identity -> {path -> digest}. An entry that is not
// an object of strings is dropped -- a record that cannot be read proves
// nothing, and a missing one only means "configure it", the safe direction.
std::map<std::string, std::map<std::string, std::string>>
subos_host_facts_from_json(const nlohmann::json& doc);

// The `configured` record of a scope's document (#632). Anything that is not a non-negative integer is dropped: a
// record that cannot be read proves nothing, and a missing entry only means "configure it", the safe direction.
std::map<std::string, int> configured_from_json(const nlohmann::json& doc);
// The alias a package was asked for by, which `update` follows: `aliases` of a SubOS's state.
std::map<std::string, std::string> subos_aliases_from_json(const nlohmann::json& doc);

// Subos workspace serializer. Always emits the C2 object form with
// `active` and `installed` keys. The `installed` set is normalized to
// always include the active version (write-time invariant: an active
// version is implicitly installed). `installed` is omitted from output
// when empty, keeping legacy entries — those that were read in form (1)
// and never had an install/remove since — visually compact.
//
// Stable sort on installed[] so json diffs remain reviewable across runs.
nlohmann::json subos_workspace_to_json(const SubosWorkspace& sws);

} // namespace xlings::xvm
