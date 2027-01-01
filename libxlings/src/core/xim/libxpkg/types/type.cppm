export module xlings.core.xim.libxpkg.types.type;

import std;
import xlings.core.platforms;

export namespace xlings::xim {

enum class PackageScope {
    Global,
    Project,
};

// Install phase for UI status tracking
// What a recipe said to the person installing it: a log.warn or log.error of
// one of its hooks (design 2026-11-27 §9.2). Shown after the summary.
struct HookNoticeLine {
    std::string level;   // "warn" | "error"
    std::string text;
    std::string hook;    // "install", "config", ...
};

enum class InstallPhase {
    Pending,
    Downloading,
    Extracting,
    Building,
    Installing,
    Configuring,
    Registering,   // told only where placing its files takes longer than a second
    Done,
    Failed,
    // A gate refused the node and nothing was changed: a recipe of a spec
    // newer than this client, a target its entry has no artifact for (the
    // outcome `Refused`, design 2026-11-27 C1). Terminal, like Failed.
    Refused
};

// Status of a single package during install
struct InstallStatus {
    std::string name;
    InstallPhase phase { InstallPhase::Pending };
    float progress { 0.0f };
    std::string message;

    // ── the fields that make this a RECORD rather than a notification ──
    //
    // `planKey` is `<canonicalName>@<version>` -- the same key the plan and
    // the caller's requested-match table use. Without it a caller can only
    // match a status back to what it asked for by bare NAME, which is
    // ambiguous the moment a plan carries two versions of one package.
    // `Installer::execute` fills it in for every status it forwards, so no
    // emission site has to remember to.
    std::string planKey;

    // The ErrorCode wire spelling ("E_INVALID_INPUT", "E_DISK_FULL", ...) and
    // a remediation hint, for a Failed status. Empty errorCode means "no more
    // specific code than E_INTERNAL".
    //
    // Carried as strings rather than the enum so this module keeps its single
    // `import std;` -- the wire spelling is what the consumer emits anyway.
    //
    // They exist because `ExtractError::kind` used to be discarded at the call
    // site: disk-full, corrupt-archive and internal all reached the wire as
    // E_INTERNAL with no hint, so a client could not tell "retry" from
    // "free some space" (openxlings/xlings#376).
    std::string errorCode;
    std::string hint;

    // Done only: the payload was already present and current, so this run
    // installed nothing into it (its config hook and registrations may still
    // have run). What separates `already_present` from `installed` in the
    // install_targets record, without reading the free-text `message`.
    bool payloadReused { false };

    // Done only: this run executed the node's configuration -- a fresh
    // install, or a payload mapped into this scope for the first time. False
    // when there was nothing left to do because it had already been
    // configured here (#632), which is what lets a frontend say nothing about
    // that node instead of narrating a no-op.
    bool configured { false };

    // Done only: how many findings the checks of this node's payload made
    // (the closure rules: a library nothing provides, a glibc above the
    // host's, a dependency's library reached through its RUNPATH). A finding
    // does not change the outcome; the command says how many there were, and
    // each is in `-v` and in <home>/logs/findings.ndjson (design 2026-11-27 §4).
    int findings { 0 };

    // Done and Failed: what the node's hooks said to the user, in order.
    std::vector<HookNoticeLine> notices;
    // Where the hooks' whole output is, when it was written to a file.
    std::vector<std::string> hookLogs;
};

// How a node was reached in the dep graph. Determines whether the
// installer activates it in the subos workspace (Runtime) or merely
// places it in the xpkgs store for the consumer's install hook (Build).
enum class DepKind { Runtime, Build };

// What this package exposes — mirrors libxpkg's ExportsBlock but lives in
// xlings's plan so resolver/installer can pass it around without dragging
// the upstream header into every TU. All paths are RELATIVE to install_dir
// at this stage; xlings joins them with the actual install_dir before
// pushing into _RUNTIME so the Lua side gets absolute paths.
struct ExportsRuntime {
    std::string loader;                       // relative path, e.g. "lib64/ld-linux-x86-64.so.2"
    std::vector<std::string> libdirs;         // relative paths
    bool libdirs_declared { false };          // written, `{}` (none) included;
                                              // undeclared is {lib64, lib}
    std::string abi;                          // e.g. "linux-x86_64-glibc"
    // Served by the runtime's loader to every process by name (libxpkg
    // 0.0.76): a host driver's user space. Recorded in the payload's
    // resolution record; the ABI layer writes the loader's cache from it.
    std::vector<std::string> host_libdirs;    // relative paths
};

// One resolved dependency of a plan node: what the recipe wrote, and the plan
// node the resolver chose for it. Everything after the resolver reads this
// edge; nothing re-derives "which package did `spec` mean" from the name.
struct DepEdge {
    std::string spec;      // as written in the recipe: "ncurses", "xim:glibc@>=2.38"
    DepKind kind { DepKind::Runtime };
    std::string nodeKey;   // key of the chosen node: "<canonicalName>@<version>"
    // How a runtime dependency is bound (libxpkg 0.0.73): "bound", the default (the dependent
    // runs on the version it resolved to), or "follow" (on the scope's active version, within
    // the range). Empty for a build dependency.
    std::string bind;
};

// A node in the dependency-resolved install plan
struct PlanNode {
    std::string rawName;
    std::string name;
    std::string version;
    // The platform it is taken from, as the recipe's table has it (xpkg §4.10).
    std::string platform;
    std::string namespaceName;
    std::string canonicalName;
    std::string repoName;
    std::filesystem::path pkgFile;
    std::filesystem::path storeRoot;
    // A checked system-layer choice, never a writable installation target.
    std::filesystem::path borrowedPayload;
    // An upstream's payload this home publishes as a link entry at its own
    // store path (design mcpp 2026-10-16 §14 X3): installed there, configured
    // here, never written to.
    std::filesystem::path upstreamPayload;
    std::filesystem::path sourceHome;
    std::string sourceScope;
    // Effective union of runtime + build deps (kept for legacy callers
    // that don't yet distinguish; populated by resolver as `runtime ∪
    // build`).
    std::vector<std::string> deps;
    // The two kinds, populated when the package's xpm declares them
    // separately. For legacy packages where only `deps` is present in
    // the schema, both lists are equal to `deps` (loader-side fan-out).
    std::vector<std::string> runtime_deps;
    std::vector<std::string> build_deps;
    // What starts its programs, as the recipe's `deps.runner` states it (xpkg §4.8): a program of a format the system
    // does not start, and that names no runner of its own, has this one.
    std::string runner;
    // The resolver's answer for each entry of runtime_deps and build_deps.
    std::vector<DepEdge> depEdges;
    // How this node was added to the plan: Build = a transitive
    // build-only dep of some other node; Runtime = part of a consumer's
    // active workspace contract. Build nodes skip workspace activation.
    DepKind kind { DepKind::Runtime };
    // What this package itself exposes (parsed from xpm.<platform>.exports
    // by the resolver). Empty `loader` means "this package isn't a loader
    // provider"; predicate-driven elfpatch trigger reads this + dep nodes'
    // exports to decide whether and how to patch.
    ExportsRuntime exports;
    // The program names the recipe promises this package provides
    // (`package.programs`). Carried so the installer can check, after
    // everything has run, that the promise was kept -- see
    // verify_declared_programs_. Empty means the recipe made no promise and
    // nothing is verified.
    std::vector<std::string> programs;
    // The formats its programs start (`runs`): format -> the program and its command template.
    std::map<std::string, std::pair<std::string, std::vector<std::string>>> runs;
    // The host files this platform's config() depends on (`host_facts`),
    // recorded with the scope's `configured` record and checked by
    // configured_verdict (xim::host_facts).
    std::vector<std::string> hostFacts;
    bool alreadyInstalled { false };
    bool isSystemPM { false };
    PackageScope scope { PackageScope::Global };
    int pkgType { 0 };  // 0=Package, 1=Script, 2=Template, 3=Config, 4=Subos
    // The recipe's packaging revision for this version (`revision` on the
    // version entry, 0 when it states none). Recorded in the payload stamp.
    int revision { 0 };
    // The oldest installed revision the recipe still calls usable (`floor`
    // on the version entry, 0 when it states none).
    int floor { 0 };
    // Set where the payload is usable and not current, and the package was not
    // asked for by name: it stays (design 2026-12-29 D275). `pkgFile`,
    // `revision` and what the package exports are then the payload's own, by
    // the recipe kept with it; this is the index's revision.
    std::optional<int> newerRevision;
    // Non-empty when a payload of this version is on disk but stale: the
    // resolver's `payload_revision_verdict`, phrased for the plan.
    std::string staleReason;
    // The payload is current AND its config() has already run in the scope
    // this command writes, at this revision (xim::configured_verdict, #632).
    // Such a node has nothing left to do unless `--reconfig` asks for it.
    bool configuredHere { false };
    // A root scope checks every payload's resolution record against the
    // payloads it holds (subos_root::store_closure). For a payload an older
    // client left, the plan settles that before anything runs, and only one
    // of these is set (resolver: scope_evidence_):
    //   migrateRecord  no record, or one naming only program dependencies
    //                  this plan resolves differently, and nothing in the
    //                  payload links outside the plan: the record is written
    //                  from this plan's resolution;
    //   rebindReason   it links a runtime this root does not have: the
    //                  payload is reinstalled against the plan's, in place.
    bool migrateRecord { false };
    std::string rebindReason;

    // The version as records and targets name this release: `23.1.3+openkal` beside the machine's own `23.1.3`.
    [[nodiscard]] std::string version_key() const { return platforms::key(platform, version); }

    // Explicit special members to work around GCC 15 module linker bug
    PlanNode() = default;
    ~PlanNode();
    PlanNode(const PlanNode&);
    PlanNode& operator=(const PlanNode&);
    PlanNode(PlanNode&&) noexcept;
    PlanNode& operator=(PlanNode&&) noexcept;
};

// Out-of-line definitions force GCC to emit symbols in this TU
PlanNode::~PlanNode() = default;
PlanNode::PlanNode(const PlanNode&) = default;
PlanNode& PlanNode::operator=(const PlanNode&) = default;
PlanNode::PlanNode(PlanNode&&) noexcept = default;
PlanNode& PlanNode::operator=(PlanNode&&) noexcept = default;

// DAG install plan (topologically sorted)
// A node of a request's closure with no artifact for the target (design
// 2026-11-27 §5.5): the plan is refused, and every such node is in one report.
struct UnsupportedNode {
    std::string requested;              // the request whose closure it is in
    std::string package;                // its canonical name
    std::string chain;                  // requested -> ... -> it
    std::string target;                 // <os>-<arch>
    std::vector<std::string> supported; // the targets its entry gives
};

struct InstallPlan {
    std::vector<PlanNode> nodes;
    std::vector<std::string> errors;
    std::vector<UnsupportedNode> unsupported;
    // The node whose programs the hooks run by, by its key: the system has none of its own (D311).
    std::string hookTools;

    bool has_errors() const;
    // The first problem, as a line: an error, else an unsupported node.
    std::string first_error() const;
    std::size_t pending_count() const;

    InstallPlan() = default;
    ~InstallPlan();
    InstallPlan(const InstallPlan&);
    InstallPlan& operator=(const InstallPlan&);
    InstallPlan(InstallPlan&&) noexcept;
    InstallPlan& operator=(InstallPlan&&) noexcept;
};

InstallPlan::~InstallPlan() = default;
InstallPlan::InstallPlan(const InstallPlan&) = default;
InstallPlan& InstallPlan::operator=(const InstallPlan&) = default;
InstallPlan::InstallPlan(InstallPlan&&) noexcept = default;
InstallPlan& InstallPlan::operator=(InstallPlan&&) noexcept = default;

// Download task for a single resource
struct DownloadTask {
    std::string name;
    std::string url;
    std::string sha256;
    std::string cacheIdentity;
    std::filesystem::path destDir;
    std::vector<std::string> fallbackUrls;  // tried in order when url fails
    // What the archive is of, for a report and a bundle's manifest:
    // "<ns>:<name>", its version and "<os>-<arch>". Empty for a download
    // that is not a package's (an image, a carrier's file).
    std::string package;
    std::string version;
    std::string host;
    // Where its archive is extracted before the home is locked, on the file system of its store (xim::Unpacking), and
    // the components the host drops from its members when it lays the archive out itself (spec "3").
    std::filesystem::path incoming;
    std::optional<int> strip;
};

// Result of a download
struct DownloadResult {
    std::string name;
    bool success { false };
    std::string error;
    std::filesystem::path localFile;
    // The file was had already -- the download cache, or an archive directory -- and nothing was fetched.
    bool cached { false };
    // For a failure: the ErrorCode wire spelling and a remedy, as for an
    // InstallStatus. Empty means nothing more specific than E_INTERNAL.
    std::string errorCode;
    std::string hint;
    // A failure because no source has the archive and the network is not used
    // (XLINGS_NET_UNREACHABLE): reported together, once per batch
    // (archives::report_unavailable). A download the network failed is not
    // this: its own failure, with its reason, is its one report.
    bool unavailable { false };
};

// Downloader configuration
struct DownloaderConfig {
    int maxConcurrency { 4 };
    std::string preferredMirror;    // "GLOBAL" | "CN"
    bool autoDetectMirror { true };
};

} // namespace xlings::xim
