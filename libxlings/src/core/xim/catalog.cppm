export module xlings.core.xim.catalog;

import std;
import mcpplibs.xpkg;

import xlings.core.config;
import xlings.core.log;
import xlings.core.notice;
import xlings.core.xim.payload;
import xlings.core.xim.index;
import xlings.core.xim.repo;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.semver;
import luban.platform.target;
import xlings.core.platforms;

namespace xpkg = mcpplibs::xpkg;

export namespace xlings::xim {

struct RepoIndexSpec {
    std::string name;
    std::string url;
    std::filesystem::path dir;
    PackageScope scope { PackageScope::Global };
    std::string defaultNamespace;
    bool subIndex { false };  // sub-index repos: lower priority for bare-name resolution
    // Where the payloads it serves are installed: its declared store, else
    // empty for the scope's <data>/xpkgs.
    std::filesystem::path store;
};

// A candidate that lost the bare-name namespace-priority tiebreak.
//
// `version` is carried separately from `coordinate` (rather than parsed back
// out of it) so a caller can ask "did this candidate lose only because it is
// the same build the index already has" without re-splitting a string on
// `@`. Two `local:` copies of the identical version are not a conflict worth
// a word; a `local:` copy BEHIND the index is.
struct DemotedCandidate {
    std::string coordinate;  // "local:xlings@0.4.51" -- no `@` when there is no version
    std::string version;     // "0.4.51", bare
};

struct PackageMatch {
    std::string query;
    std::string rawName;
    std::string name;
    std::string version;
    // The platform it is taken from, as the recipe's table has it (xpkg §4.10); empty where no version was chosen.
    std::string platform;
    // Why `version` is not the newest: that one needs a newer client (its
    // min_client). Empty when it is the newest, or one was asked for.
    std::string passedOver;
    std::string namespaceName;
    std::string canonicalName;
    std::string repoName;
    std::filesystem::path pkgFile;
    std::filesystem::path storeRoot;
    PackageScope scope { PackageScope::Global };
    // The payload directory exists and holds something. Says nothing about
    // WHOSE platform built it -- see payloadForeign.
    bool installed { false };
    // The payload provably belongs to another platform. Kept separate from
    // `installed` because the two answer different questions: install must
    // treat this as "not installed" (so the artifact is downloaded again),
    // while remove, list and everything else must still see the payload that
    // is sitting on disk. Folding it into `installed` made `xlings remove`
    // refuse the very package the user was told to remove.
    bool payloadForeign { false };
    // Candidates that also answered to this bare name and lost on namespace
    // priority. Empty in the ordinary case.
    //
    // Carried on the match rather than logged and forgotten so a test can
    // assert the choice was made AND announced -- a demotion the user cannot
    // see is a silent pick, which is the shape this rule was added to remove,
    // not to introduce.
    std::vector<DemotedCandidate> demoted;
    // The alias the version was asked by (`lts` of `node@lts`): a key of the
    // platform table with a `ref` that is not a version (design 2026-11-27
    // §7.3). Empty for a version, a range or no version at all.
    std::string alias;
    // The version as records and targets name this release: `23.1.3+openkal` beside the machine's own `23.1.3`.
    [[nodiscard]] std::string version_key() const { return platforms::key(platform, version); }
    // The release as a target that names it and no other one (`xim:llvm@23.1.3+linux`); the package where no version is known.
    [[nodiscard]] std::string target() const {
        return version.empty() ? canonicalName : canonicalName + "@" + platforms::exact(version_key());
    }
};

// #374: a single index repo that could not be loaded during rebuild
// (no pkgs/, unsynced, empty redirect target). Recorded instead of
// aborting the whole catalog; the command layer surfaces these on the
// wire so a skipped repo is never silent.
struct RepoLoadWarning {
    std::string name;
    PackageScope scope { PackageScope::Global };
    std::filesystem::path dir;
    std::string error;
};

// A package an index publishes in a namespace another index reserves for
// itself (index-compat.json: namespaces.reserved): not taken.
struct RefusedPackage {
    std::string package;          // its canonical name
    std::string repo;             // the index that has it
    std::filesystem::path recipe;
    std::string owner;            // the index that reserves the namespace
};

// The namespaces an index tree reserves for itself (index-compat.json:
// {"namespaces": {"reserved": [...]}}); none when it says nothing.
std::vector<std::string> reserved_namespaces(const std::filesystem::path& indexDir);

std::string canonical_package_name(std::string_view namespaceName, std::string_view name);

std::string package_store_name(std::string_view namespaceName, std::string_view name);

std::string package_scope_label(PackageScope scope);

// The parsed shape of a command-line coordinate: `[ns:]name[@version[+platform]]`.
//
// Exported because the coordinate is now produced in more than one place --
// `self doctor` synthesises remedies -- and a renderer that cannot be checked
// against the parser is a renderer that drifts from it. Round-tripping is a
// unit test, not a hope.
struct ParsedPackageTarget {
    std::string raw;
    std::string name;
    std::string version;
    std::string platform;   // the one it names (xlings.core.platforms); empty: by the scope's order
    std::string namespaceName;
    bool explicitNamespace { false };
};

ParsedPackageTarget parse_package_target(std::string target);

// `removable` names the candidates' indexes that `xlings config
// --rm-index-repo` can remove: what is left to choose between when two indexes
// publish one package.
std::string format_ambiguous_candidates(std::string_view target,
                                        std::span<const PackageMatch> matches,
                                        std::span<const std::string> removable = {});

// The index a recipe was loaded from. A bare dependency name in that recipe
// means the package of that name in THIS index first -- not whatever the
// installing user's configured indexes happen to offer.
struct DeclaringRepo {
    std::string repoName;
    PackageScope scope { PackageScope::Global };
    // The platform the declaring package is taken from: what it needs is looked for there first.
    std::string platform {};
};

// A dependency the declaring index does not provide, offered by more than one
// other index. Unlike format_ambiguous_candidates it does not suggest
// `xlings install <candidate>`: installing one does not change what the
// recipe's bare name resolves to, so that advice cannot unblock anything.
// `removable` names the candidates' repos that are plain index_repos entries,
// for which `xlings config --rm-index-repo` is a real way out.
std::string format_ambiguous_dependency(std::string_view spec,
                                        std::string_view declarer,
                                        std::span<const PackageMatch> matches,
                                        std::span<const std::string> removable);

namespace detail_ {

struct ParsedTarget_ {
    std::string raw;
    std::string name;
    std::string version;
    std::string platform;
    std::string namespaceName;
    bool explicitNamespace { false };
};

ParsedTarget_ parse_target_(std::string target);

}  // namespace detail_

// Definition sits here rather than beside the declaration: it delegates to
// detail_::parse_target_, which is what every other resolution path uses, so
// the exported form cannot drift from the internal one.
ParsedPackageTarget parse_package_target(std::string target);

namespace detail_ {

// The version a target resolves to, among the versions that serve `arch`
// (empty: every architecture; with none serving it, among all). With none
// named: what "latest" names -- or the newest version `arch` has, when it
// does not have that one -- or, when this client (`client`, empty: this
// xlings) is older than that version's min_client, the newest version up to
// it that the client can use; `passedOver` then says which was passed over
// and why. A version named outright is that version.
std::string select_version_(const xpkg::Package& pkg,
                            const std::string& platform,
                            const std::string& versionHint,
                            std::string_view arch = {},
                            std::string_view client = {},
                            std::string* passedOver = nullptr);

std::string make_canonical_name_(const std::string& namespaceName,
                                 const std::string& name);

bool same_match_identity_(const PackageMatch& lhs, const PackageMatch& rhs);

std::vector<PackageMatch> dedupe_matches_(
    std::vector<PackageMatch> matches);

// Namespace priority: `local` ranks below every other namespace.
//
// WHY A RULE AND NOT A REFUSAL
//
// Refusing an ambiguous bare name is the right answer when there is NO rule
// -- the deterministic-or-refuse contract (2026.7.30.2) exists because
// picking silently between two equally-valid answers is how a machine ends up
// running something nobody chose. But that argument only holds where the two
// candidates are peers.
//
// `local` is not a peer. It is the side-loading namespace: recipes a user or
// a dev script dropped into the local index, never fetched, never bumped, and
// never removed when they go stale. Measured on this machine: `local:xlings`
// carried a payload from June while `xim:xlings` was current, and because the
// two tied, `xlings self update` REFUSED -- so nothing upgraded the entry
// binary, and every shim in the home dispatched through a six-week-old client
// whose symptom surfaced three layers away as `ld: cannot find crt1.o`.
//
// A refusal is not a safe default when the refused operation is the one that
// repairs the machine. So: rank, announce, and keep the escape hatch.
//
// SCOPE, deliberately narrow:
//   * Only for a target with NO explicit namespace. `local:foo` is untouched;
//     the priority answers "the user did not say which", never "the user said
//     which and was overruled".
//   * Only `local` is demoted here. A bare name is the default index's package
//     when it has one, which is decided before this (`answers_bare_name_`);
//     between two other publishers there is no rule, and a tie refuses.
//   * The loser is NAMED (PackageMatch::demoted -> one printed line). This
//     turns "undetermined" into "determined, and here is what it beat", which
//     is a different thing from determinism being dropped.
int namespace_rank_(std::string_view namespaceName);

// Whether a package of `namespaceName` answers a bare name whose package is
// `own`'s (design 2026-12-27 §9.2, D245). A name written without a namespace is
// the default index's package -- in a recipe, that of the index the recipe is
// in -- and only when that index has none does another publisher answer it. It
// is what the bare spelling means, so nothing is said about the others. The
// overlay's recipes stay candidates and rank last, as above.
bool answers_bare_name_(std::string_view namespaceName, std::string_view own);

struct NamespaceRankResult_ {
    std::vector<PackageMatch> kept;
    std::vector<DemotedCandidate> demoted;
};

// BY CONST REFERENCE, and it copies what it keeps.
//
// Both callers use their `matches` again when ranking fails to decide -- to
// build the ambiguity message, which must list every candidate. Taking this by
// value happens to be safe (the copy is what gets moved from), but the safety
// then lives in a signature rather than in the code that depends on it, and
// one edit to `&&` would silently produce an ambiguity message full of empty
// strings. A vector of a handful of matches is not worth that.
NamespaceRankResult_ prefer_namespace_rank_(
    const std::vector<PackageMatch>& matches);

std::vector<PackageMatch> prefer_project_scope_(
    std::vector<PackageMatch> matches);

// Whether a namespace-priority demotion is worth a word, computed ONCE and
// shared by both `PackageCatalog::announce_demotion_`'s in-process gate and
// `demotion_notice`'s persisted one -- before this they each rebuilt
// `losers` and the "every loser is a duplicate of the chosen version" check
// independently, the same verdict derived twice by two copies of the same
// three lines.
//
// nullopt when there is nothing to report: no candidates lost the tiebreak,
// or every one that did is the identical version already chosen (the
// ordinary shape of a dev machine with a `local:` copy next to the index's
// own build, not a conflict).
struct DemotionVerdict {
    std::string fingerprint;  // target + "\x1f" + canonicalName + "\x1f" + losers
    std::string losers;       // comma-joined `coordinate`s, for the message
};

std::optional<DemotionVerdict> demotion_verdict(const std::string& target,
                                                const PackageMatch& chosen);

// The decision behind `PackageCatalog::announce_demotion_`, and the only
// part of it worth unit-testing: whether a demotion is worth a word (via
// `demotion_verdict`) and whether this Memo has already said so. Free
// function with an injected `notice::Memo` rather than a `PackageCatalog`
// member, so a test can drive it without a home or a loaded catalog -- see
// test_xim_catalog.cpp.
//
// Returns true when it emitted.
bool demotion_notice(const std::string& target, const PackageMatch& chosen,
                     const notice::Memo& memo);

}  // namespace detail_

namespace catalog_detail {

struct LocalIdentityRepoView {
    std::string repoName;
    PackageScope scope { PackageScope::Global };
    bool subIndex { false };
    const IndexManager* index { nullptr };
    std::filesystem::path storeRoot;
};

std::expected<PackageMatch, std::string>
resolve_local_identity_from_repos(
    std::span<const LocalIdentityRepoView> repos,
    const std::string& target);

}  // namespace catalog_detail

class PackageCatalog {
    struct RepoState {
        RepoIndexSpec spec;
        IndexManager index;
    };

    std::vector<RepoState> projectRepos_;
    std::vector<RepoState> globalRepos_;
    std::vector<RepoLoadWarning> loadWarnings_;
    std::vector<RefusedPackage> refused_;
    // Recipe -> parsed package, for the lifetime of the process. See
    // load_package() for why.
    std::unordered_map<std::string, xpkg::Package> packageCache_;
    // What announce_demotion_ has already said. `mutable` because resolution
    // is const and the announcement is a property of the process, not of the
    // catalog's contents.
    mutable std::unordered_set<std::string> demotionsAnnounced_;
    // The candidates of the last resolution whose recipe could not be read
    // (its Lua worker not starting, a broken file): "could not read" is
    // never "not found" (design 2026-10-20 WuXian §13.2, H26).
    struct Unreadable {
        std::string name;       // its canonical name
        std::string error;
    };
    mutable std::vector<Unreadable> unreadable_;
    bool loaded_ { false };

    static std::vector<RepoIndexSpec> repo_specs_();
public:
    // Every configured index tree is here (its pkgs/): a catalog that still
    // cannot be built failed locally -- a recipe, a sandbox, a cache -- and
    // fetching the index again cannot help (design 2026-10-20 §4.9, G13).
    static bool index_trees_present();
    // The index trees a catalog reads, in its order: what `xlings download
    // --with-index` takes a snapshot of.
    static std::vector<RepoIndexSpec> index_trees() { return repo_specs_(); }
private:

    static RepoState make_state_(const RepoIndexSpec& spec);

    static bool publishes_(const RepoState& state, std::string_view namespaceName, const std::string& name);

    // The namespace whose package a bare name is: the default index's when an
    // index has that package, empty otherwise and for a name written in full.
    std::string bare_name_owner_(const detail_::ParsedTarget_& parsed) const;

    // `own`, when stated, leaves only what answers a bare name of that
    // namespace (`answers_bare_name_`).
    static std::vector<PackageMatch>
    build_matches_(const RepoState& state,
                   const detail_::ParsedTarget_& parsed,
                   std::span<const std::string> order,
                   std::string_view arch,
                   bool forSearch = false,
                   std::vector<Unreadable>* unreadable = nullptr,
                   std::string_view own = {});

    std::vector<PackageMatch> collect_matches_(const std::string& target,
                                               std::span<const std::string> order,
                                               std::string_view arch) const;

    // Which platforms DO have a build of this target, for the case where
    // this one has none. Empty when the target is genuinely absent.
    //
    // Exists so "not found" can stop being said about a package that is
    // right there in the index — see resolve_target.
    std::vector<std::string> platforms_offering_(const std::string& target) const;

    // "not in the index" and "not in the index YET" were the same string.
    // Names the revision the answer was decided against, so the two become
    // distinguishable. See the definition for why that matters.
    std::string not_found_(const std::string& target) const;

    // For a bare name the default index's package could not answer: whose name
    // it is, and the other packages of that name. Empty when there are none.
    std::string other_publishers_(const std::string& target) const;

    std::expected<PackageMatch, std::string> local_identity_(const std::string& target) const;

    // Of the indexes these candidates came from, those the user added.
    std::vector<std::string> removable_indexes_(std::span<const PackageMatch> matches) const;

    // The tie-break resolve_target applies to a candidate list: project scope
    // first, then namespace priority. `chosen` is empty when it could not
    // decide, and `tied` then holds every candidate it could not choose
    // between -- the one list both resolve_target and resolve_dependency
    // format, each in its own words.
    struct Decision_ {
        std::optional<PackageMatch> chosen;
        std::vector<PackageMatch> tied;
    };
    Decision_ decide_(const std::string& target,
                      std::vector<PackageMatch> matches) const;

public:
    std::expected<void, std::string> rebuild(bool forceRebuild = false);

    bool is_loaded() const;

    // #374: repos skipped during the last rebuild (best-effort). The
    // command layer emits these on the EventStream so a degraded
    // multi-repo config is visible to interface consumers (mcpp), not
    // silently swallowed.
    const std::vector<RepoLoadWarning>& load_warnings() const;
    // What was not taken because its namespace is another index's.
    const std::vector<RefusedPackage>& refused() const;

    // The indexes an answer was decided against (#751): "not in the index" and "not in the index yet" are
    // told apart by these.
    struct IndexFacts {
        std::vector<std::string> names;          // each once, in the order they are read
        std::vector<std::string> revisions;      // `xim@78fe9f0`, for those that state one
        long long fetchedAgo { -1 };             // seconds, of the newest fetch; -1 where none is recorded
        std::optional<SnapshotFacts> snapshot;   // the default index's, as its sync recorded it

        // Fetched within five minutes: long enough that "this is the newest index" is true, short enough
        // that a package published since still gets the advice to fetch.
        bool fresh() const { return fetchedAgo >= 0 && fetchedAgo < 300; }
        bool regional() const { return snapshot && !snapshot->mirror.empty() && snapshot->mirror != "GLOBAL"; }
    };
    IndexFacts index_facts() const;

    // When project and global have the same package, keep only project-scoped match
    static std::vector<PackageMatch> prefer_project_scope_(std::vector<PackageMatch> matches);

    // Say which candidate the namespace priority beat, exactly once.
    //
    // Emitted HERE rather than at each command, because `resolve_target` has
    // sixteen callers and several of them resolve the same target twice in one
    // run (planner, then installer). A per-command line would have to be added
    // sixteen times and would be forgotten somewhere -- the forgotten one is
    // then a silent pick, which is the whole thing this rule must not become.
    // One writer, deduplicated by what it actually said.
    void announce_demotion_(const std::string& target,
                            const PackageMatch& chosen) const;

    // Whether a version in use answers a request that names no platform and is asked of `order`: it is of the first of
    // these platforms that has the package. One of a later platform was chosen for another scope, or another package.
    [[nodiscard]] bool stands(const std::string& package, std::string_view version, std::span<const std::string> order,
                              std::string_view arch = {});

    // `platform`: the one it is taken from; empty is the scope's order (Config::platforms), the first that has
    // what is asked for. A platform the target names itself (`gcc@16.1.0+openkal`) is the only one asked.
    // `arch`: the architecture the version is taken for (select_version_);
    // empty is this process's, host_architecture().
    std::expected<PackageMatch, std::string>
    resolve_target(const std::string& target,
                   const std::string& platform,
                   std::string_view arch = {}) const;

    // Resolve a dependency declared by a recipe from `declarer`.
    //
    // An explicit `ns:name` is resolve_target, unchanged. A bare name is
    // looked up in the declaring index first, and if that index has the name
    // at all, the answer comes from there: a version or platform it cannot
    // satisfy is an error naming it, never a reason to switch to another
    // index's package of the same name. Only a name the declaring index does
    // not have falls through to the global rule.
    std::expected<PackageMatch, std::string>
    resolve_dependency(const std::string& spec,
                       const DeclaringRepo& declarer,
                       const std::string& platform,
                       std::string_view arch = {}) const;

    // Resolve an already-indexed package identity without evaluating its Lua
    // recipe, selecting a version, syncing a repository, or touching payload
    // contents. Inventory uses this as a leaf existence/uniqueness check so a
    // missing stamped identity cannot turn into an all-recipe scan.
    std::expected<PackageMatch, std::string>
    resolve_local_identity(const std::string& target) const;

    // The package a name (no version) stands for, written in full, by the rules
    // of resolve_target -- of resolve_dependency for a recipe of `declarer`. No
    // recipe is read, no version chosen and nothing said. One that is another
    // name of a package is that package; one that nothing answers, or several
    // do, is returned as it is.
    std::string full_name(const std::string& name, const DeclaringRepo* declarer = nullptr) const;

    std::vector<PackageMatch> search(const std::string& query, const std::string& platform);

    std::expected<xpkg::Package, std::string> load_package(const PackageMatch& match);

    void mark_installed(const PackageMatch& match, bool installed);
};

// Resolve one package coordinate against an already-loaded catalog. This is a
// deliberately narrow leaf for local diagnostics: it never rebuilds or syncs
// the catalog, and it uses the same recipe version/ref selection, namespace
// ambiguity and project-preference rules as normal package resolution.
std::optional<PackageMatch>
resolve_local_coordinate(const PackageCatalog& catalog,
                         std::string_view coordinate);

// "4 hours", "12 minutes", "31 seconds".
std::string humanize_age(long long seconds);

}  // namespace xlings::xim
