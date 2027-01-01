export module xlings.core.xim.installer;

import std;
import xlings.core.xim.unpack;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.compat;
import mcpplibs.xpkg.executor;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.compatibility;
import xlings.core.xim.payload;
import xlings.core.xim.install_state;
import xlings.core.xim.index;
import xlings.core.xim.catalog;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.hook_fetch;
import xlings.core.log;
import luban.platform;
import luban.platform.target;
import xlings.core.config;
import xlings.core.home.layers;
import xlings.core.semver;
import xlings.core.entry_binary;
import xlings.core.elf_same_source;
import xlings.core.closure_check;
import xlings.core.xself;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;
import xlings.core.xvm.removal;
import xlings.core.xvm.registration;
import xlings.core.xvm.errors;
import luban.subos.manifest;
import xlings.core.xvm.commands;
import xlings.core.xvm.materialize;
import xlings.core.xvm.shim;
import xlings.core.xim.libxpkg.types.script;
import xlings.core.xim.libxpkg.types.subos;
import luban.runtime.cancellation;

export namespace xlings::xim {

// An install that leaves every selection as it is (mcpp design 2026-12-18 §5.13): the payload, its
// version record and its configuration, and no version selected in the scope -- not even the first
// of a program, so the scope routes no command to it. For `body`'s length; a consumer that uses
// payloads by path asks it (libxlings::install::Options::keep_selection, the interface's
// "keepSelection").
int keeping_selection(const std::function<int()>& body);
bool selection_kept();

// The commands something served before the install that is running, one a hook starts included: what a package may
// take (RegistrationBatch::servedBefore).
class ServedBefore {
public:
    explicit ServedBefore(const xvm::Workspace& workspace);
    ~ServedBefore();
    ServedBefore(const ServedBefore&) = delete;
    ServedBefore& operator=(const ServedBefore&) = delete;
    [[nodiscard]] static const std::optional<std::set<std::string>>& commands();

private:
    bool outermost_ { false };
};

// A reference into nothing that a metadata transaction of this process
// dropped from the scope it published (mcpp design 2026-10-17 X2): an active
// version, or an installed[] entry, whose registration the version database
// does not have. Recorded only once the transaction committed.
struct ScopeRepair {
    std::string target;
    std::string version;
    bool wasActive { false };   // the target is now inactive
};

// Every repair recorded so far, and none after: the command that reports
// them drains the list (`install_packages` emits `scope_repaired`).
std::vector<ScopeRepair> take_scope_repairs();

enum class XpkgRegistrationErrorKind {
    InvalidVersion,
    InvalidBinding,
    ConflictingEnvironment,
};

struct XpkgRegistrationError {
    XpkgRegistrationErrorKind kind {
        XpkgRegistrationErrorKind::InvalidVersion
    };
    std::size_t operationIndex { 0 };
    std::string target;
    std::string version;
    std::string message;
};

enum class XpkgFilesystemEffectKind {
    ProgramShim,
    Library,
    FileAsset,
    InstallHeaders,
    RemoveHeaders,
};

struct XpkgFilesystemEffect {
    XpkgFilesystemEffectKind kind {
        XpkgFilesystemEffectKind::ProgramShim
    };
    std::string target;
    std::string version;
    std::string sourceDir;
};

struct XpkgResolvedFilesystemEffect {
    XpkgFilesystemEffectKind kind {
        XpkgFilesystemEffectKind::ProgramShim
    };
    std::string target;
    std::string version;
    std::string sourceDir;
    std::string path;
    std::string sourceName;
    std::string destinationName;
    bool active { false };
};

struct XpkgRegistrationPlan {
    xvm::RegistrationBatch batch;
    std::vector<XpkgFilesystemEffect> effects;
};

// The highest xpackage spec revision this build understands: the libxpkg it
// is built with runs recipes up to this one (spec "3": the environment
// without the compatibility layer, the host landing the download before
// install(); design 2026-11-27 §9.6, §9.7).
inline constexpr int max_supported_xpkg_spec = mcpplibs::xpkg::kHighestSpec;

struct XpkgSpecSupport {
    bool supported { true };
    // 0 when the declared value could not be read as a revision at all.
    int  declared { 1 };
};

// Decide whether a recipe's `spec` describes semantics this build implements.
//
// Reading a spec we do not implement is not a missing feature, it is a
// different install than the author wrote. spec "2" is the case in point: it
// made `archs` fail-closed, so a client that ignores the field does not skip
// a nicety -- it installs the wrong architecture without a word. Refusing is
// the only answer that cannot silently produce the wrong bytes.
//
// Absent is V1: the field predates being meaningful and "" has always meant
// V1. Unreadable is refused rather than assumed -- a value we cannot parse
// (say a future "2.1") is precisely the case where guessing is unsafe.
XpkgSpecSupport xpkg_spec_support(std::string_view spec);

std::optional<XpkgResolvedFilesystemEffect>
resolve_xpkg_filesystem_effect(
        const xvm::VersionDB& db,
        const xvm::Workspace& workspace,
        const XpkgFilesystemEffect& effect);

using XpkgXvmMetadataError = std::variant<
    xvm::RemovalError,
    xvm::RegistrationError>;

struct XpkgXvmMetadataResult {
    xvm::RemovalBatchResult removal;
    std::vector<xvm::RegisteredMember> registered;
    // Legacy component members this batch could not re-register and detached
    // instead of refusing over. See apply_registration_batch.
    std::vector<xvm::DetachedLegacyMember> detachedLegacy;
    // Members of this release a reinstall no longer registers, withdrawn
    // before the batch (xvm::members_left_out).
    std::vector<xvm::RemovedVersion> withdrawn;
    std::vector<XpkgFilesystemEffect> effects;
};

// Keep the release readable by an older xlings.
//
// Materialization now resolves headers through `xvm::group_header_assets`,
// which reads the group's declared assets from the root and only falls back
// to this field when there are none. So this is no longer what makes
// `xlings use` move headers -- the group assets are.
//
// It is still written, for one reason: 0.4.69 knows nothing about
// `bindingHeaders` and switches headers by reading `includedir` alone.
// Dropping it would make a downgrade from 0.4.70 silently stop moving
// headers, and the release notes promise the rollback is safe. It records
// only the last of the declared directories, which is exactly the limitation
// 0.4.69 had before -- a downgrade gets the old behavior back, not a worse
// one.
//
// One deliberate difference from the pre-batch behavior: this never brings a
// target or a version into existence. The old code indexed both maps with
// operator[], so a `headers` op from a package that registers no target of
// its own materialized an entry with no path and no kind — precisely the
// phantom state the binding-group work exists to prevent.
//
// Returns the number of entries updated (0 or 1), so callers can log the
// no-op case instead of assuming it worked.
std::size_t attach_legacy_header_dir(
        xvm::VersionDB& db,
        const std::string& target,
        const std::string& version,
        const std::vector<XpkgFilesystemEffect>& effects);

// What a hook asked to register, for a package of another platform than the machine's own: the versions name the platform,
// as its records do, and a program whose format the recipe does not state is one of that platform's (xpkg §4.10).
// A package of the machine's own platform is left as it is.
std::vector<mcpplibs::xpkg::XvmOp> operations_of_platform(std::vector<mcpplibs::xpkg::XvmOp> operations, std::string_view platform);
std::vector<mcpplibs::xpkg::XvmOp> operations_of_platform(std::vector<mcpplibs::xpkg::XvmOp> operations, const PlanNode& node,
                                                          const std::filesystem::path& payload);

std::expected<XpkgRegistrationPlan, XpkgRegistrationError>
normalize_xpkg_registration_plan(
        const PlanNode& node,
        const std::vector<mcpplibs::xpkg::XvmOp>& operations,
        const std::string& versionNamespace,
        const std::filesystem::path& dataDir,
        bool useAfterInstall);

std::expected<xvm::RemovalContext, xvm::RemovalError>
snapshot_xpkg_removal_context(
        const xvm::VersionDB& db,
        const xvm::Workspace& workspace,
        const std::vector<mcpplibs::xpkg::XvmOp>& operations,
        const std::string& executingProvider,
        const std::string& executingProviderVersion,
        const std::string& preferredTarget = {},
        const std::string& preferredVersion = {});

std::expected<xvm::RemovalBatchResult, xvm::RemovalError>
apply_xpkg_removal_operations(
        xvm::VersionDB& db,
        xvm::Workspace& workspace,
        xvm::WorkspaceInstalled& installed,
        const std::vector<mcpplibs::xpkg::XvmOp>& operations,
        const xvm::RemovalContext& context,
        const xvm::RemovalBatchOptions& options = {});

std::expected<XpkgXvmMetadataResult, XpkgXvmMetadataError>
apply_xpkg_xvm_metadata_batch(
        xvm::VersionDB& db,
        xvm::Workspace& workspace,
        xvm::WorkspaceInstalled& installed,
        const std::vector<mcpplibs::xpkg::XvmOp>& operations,
        const xvm::RemovalContext& removalContext,
        const XpkgRegistrationPlan& registration,
        const xvm::RemovalBatchOptions& removalOptions = {});

std::expected<void, std::string> cleanup_removed_xvm_library_artifacts(
        const std::filesystem::path& libDir,
        const xvm::VersionDB& dbBeforeRemoval,
        const xvm::VersionDB& currentDb,
        const xvm::RemovalBatchResult& removalResult,
        std::span<const xvm::materialize::AssetClaim> claims = {});

std::expected<void, std::string> cleanup_removed_xvm_program_artifacts(
        const std::filesystem::path& binDir,
        const xvm::VersionDB& dbBeforeRemoval,
        const xvm::VersionDB& currentDb,
        const xvm::WorkspaceInstalled& installed,
        const xvm::RemovalBatchResult& removalResult);

std::expected<void, std::string> cleanup_removed_xvm_file_artifacts(
        const std::filesystem::path& subosDir,
        const std::filesystem::path& payloadRoot,
        const xvm::VersionDB& dbBeforeRemoval,
        const xvm::VersionDB& currentDb,
        const xvm::Workspace& currentWorkspace,
        const xvm::RemovalBatchResult& removalResult,
        std::span<const xvm::materialize::AssetClaim> claims = {});

bool evict_invalid_archive_cache_(
        const std::filesystem::path& archive,
        const ExtractError& error);

// What the installer's implementation units share (installer, installer_scope, installer_execute,
// installer_uninstall).
std::vector<ScopeRepair> drop_dangling_references_(const xvm::VersionDB& db, xvm::Workspace& active,
                                                   xvm::WorkspaceInstalled& installed);
void publish_scope_repairs_(std::vector<ScopeRepair> dropped);
std::filesystem::path node_payload_path(const PlanNode& node, const std::filesystem::path& dataDir);
void normalize_scope_metadata(xvm::Workspace& active, xvm::WorkspaceInstalled& installed);
// An extraction failure as the interface names it: its code and the remedy.
struct ExtractWireError {
    std::string code;
    std::string hint;
};
ExtractWireError extract_wire_error_(const ExtractError& error);

// The users of this system whose view has chosen `target@version` from this
// home's store (design 2026-10-20 §4.7): read from each user's home in the
// system's passwd (XLINGS_ETC_PASSWD names another file), never a shared
// registry users could write. A home that is not a system's has none.
std::vector<std::string> views_choosing(const std::string& target, const std::string& version);

namespace detail_ {

std::optional<std::filesystem::path> store_version_dir_from_recorded_path_(const std::string& expandedPath,
                                                                           const std::filesystem::path& dataDir);
ExtractOptions extract_options_(const std::function<void(const InstallStatus&)>& onStatus, const std::string& name);
const PlanNode* dep_node_for_(const InstallPlan& plan, const PlanNode& consumer, std::string_view spec);
std::expected<void, std::string> save_resolution_(const PlanNode& node, const mcpplibs::xpkg::ExecutionContext& ctx, std::string sha256 = {});
void detach_selection_(const xvm::VersionDB& db, xvm::Workspace& active, xvm::WorkspaceInstalled& installed,
                       const std::string& target, const std::string& version);
// What the home registers of a payload that a project, its last user, removed. A project's removal writes the
// project's registrations alone, and the home's named a directory that was gone (`self doctor`: broken payload).
std::expected<void, std::string> take_back_home_registration_(const std::string& provider, const std::string& version);

std::expected<void, std::string> publish_removal_state_(xvm::VersionDB candidateDb, xvm::Workspace candidateWorkspace,
                                                        xvm::WorkspaceInstalled candidateInstalled,
                                                        const std::vector<mcpplibs::xpkg::XvmOp>& operations = {});

// `<hook> hook failed: <error>`, then the last lines of what the hook and its
// commands printed, then where the whole record is. `log` is the file the
// hook ran with (empty: none).
std::string format_hook_failure(
        std::string_view hookName,
        const mcpplibs::xpkg::HookResult& result,
        const std::filesystem::path& log = {});

// Where the commands a hook runs write their output
// (mcpplibs::xpkg::ExecutionContext::hook_log): one file per package and
// hook under `<home>/logs/hooks/`, rewritten by every run. Empty -- inherit
// the terminal, as before 2026.9.30.1 -- when XLINGS_HOOK_OUTPUT=inherit or
// -v asks for it, and never while something else owns stdout (the
// interface's NDJSON stream, the TUI).
std::filesystem::path hook_log_path_(std::string_view coordinate,
                                     std::string_view version,
                                     std::string_view hook);

// The last non-empty line of a log, cleaned for a one-line status: control
// characters dropped, cut to `maxBytes` on a UTF-8 boundary. Empty when the
// file cannot be read.
std::string log_last_line_(const std::filesystem::path& log,
                           std::size_t maxBytes = 80);

// Says that a hook is still running: a status after `first`, then every
// `every`, until destroyed. Lines rather than a redrawn frame, because a
// frame shares the terminal with every line the hook's own work prints.
// XLINGS_HOOK_HEARTBEAT=<first>:<every> (seconds) overrides the 10 s / 30 s
// defaults; `off` disables it.
class HookHeartbeat_ {
public:
    HookHeartbeat_(std::function<void(const InstallStatus&)> onStatus,
                   std::string name, std::string planKey, std::string hook,
                   std::filesystem::path log);
    ~HookHeartbeat_();
    HookHeartbeat_(const HookHeartbeat_&) = delete;
    HookHeartbeat_& operator=(const HookHeartbeat_&) = delete;

private:
    std::optional<hook_fetch::Told> told_;   // what the hook downloads is said in its log
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ { false };
    std::thread thread_;
};

// Does a resolved node's version satisfy the version half of a dep spec?
//
// The dep half is a RANGE (`>=2.38`, `^1.2`, `~1.2.3`), not a literal, and
// treating it as one is what this exists to prevent: matching by string
// equality made `xim:glibc@>=2.38` match no node, which dropped glibc's
// exports, which left elfpatch with no loader provider, which meant a package
// installed with none of its RPATHs written and no diagnostic anywhere.
//
// Equality is tried first so a version that is not semver at all -- a date, a
// git hash -- still matches itself when a recipe writes it out exactly, which
// is what every recipe did before ranges reached this code.
bool dep_version_matches_(std::string_view nodeVersion,
                          std::string_view depVersion);

// The context's pieces, now xlings.core.xim.hook_context's (#566); these
// names forward to it.
std::filesystem::path
configure_xpkg_execution_artifact_paths_(
        mcpplibs::xpkg::ExecutionContext& context);

void configure_dependency_store_roots_(
        mcpplibs::xpkg::ExecutionContext& context,
        const std::filesystem::path& selectedStore);

// The index root a recipe's `xim.pkgindex.*` modules are loaded from.
//
// Normally three levels up from `<index>/pkgs/<letter>/<name>.lua`. That is wrong
// for one important case: a recipe added with `xlings config --add-xpkg` lives in
// `xim-pkgindex-local`, and `cmd_add_xpkg` copies the recipe and NOTHING else --
// no `libs/`. So every `import("xim.pkgindex.X")` there resolves to a permissive
// stub whose calls evaporate.
//
// That is not a cosmetic gap. Measured 2026-08-08, installing mesa through
// `--add-xpkg`:
//
//   xvm.add(package.name)      [xim.libxpkg.xvm]        -> registered
//   graphics.declare_dri(...)  [xim.pkgindex.graphics]  -> absent from the DB
//   sysroot.declare_libs(...)  [xim.pkgindex.sysroot]   -> absent from the DB
//
// Every libxpkg call landed and every pkgindex call vanished, silently. So a
// local install cannot verify the part of a graphics recipe most likely to be
// wrong -- driver directories, EGL/Vulkan manifests, sysroot assets -- and it
// reports success. It cost a bug report filed against `xlings use` (#507) for a
// defect that did not exist.
//
// The local index is an OVERLAY on the same ecosystem rather than a separate one,
// so it should see the same modules. Fall back to the primary index root when the
// derived root has no `libs/`.
//
// Returns the root, and reports through `outHasLibs` whether the caller can
// expect pkgindex modules to resolve at all -- so the one remaining silent case
// (no index anywhere) can be made loud instead of inferred.
std::string pkgindex_root_for_(const std::filesystem::path& pkgFile,
                               bool* outHasLibs = nullptr);

// Did the provider whose uninstall hook is about to run register any xvm
// version for this target?
//
// `type = "config"` and `type = "script"` packages are in that state BY DESIGN,
// and so is any recipe that delegates its install to another package. Measured
// across xim-pkgindex 2026-08-08, four Linux recipes delegate and call `xvm.add`
// zero times: cpp.lua, mcpp-vscode-clangd.lua (config) and
// linux-sysroot-create.lua, configure-project-installer.lua (script).
//
// A version owned by another provider is not evidence that this provider
// registered one. Two things answer it: a record whose binding group names
// this provider, and -- for records from before providers were recorded -- a
// record whose payload lies inside this package's own directory
// (`payloadDir`). Other providers' entries stay outside this provider's
// ownership and are protected by the empty removal selection.
bool executing_provider_owns_no_version(
        const xvm::VersionDB& db,
        std::string_view target,
        std::string_view executingProvider,
        const std::filesystem::path& payloadDir);

std::string effective_store_name_(std::string_view namespaceName, std::string_view name);

std::string effective_store_name_(const PlanNode& node);

std::string effective_store_name_(const PackageMatch& match);

// Today's verdict for a namespace: empty for the default index (the entry
// NAMED `xim`), the repo name otherwise. Never a function of array position.
std::string version_namespace_(std::string_view namespaceName);

// The namespace this package's registrations are actually written under:
// whatever spelling its records already carry, else today's verdict.
std::string effective_version_namespace_(
        const xvm::VersionDB& db,
        std::string_view namespaceName,
        std::string_view name,
        std::string_view canonicalName,
        std::string_view version,
        const std::filesystem::path& payloadDir);

std::string effective_version_namespace_(
        const xvm::VersionDB& db,
        const PlanNode& node,
        const std::filesystem::path& dataDir);

std::string plan_key_(const PlanNode& node);
// Whether the plan has the package, and whether one of its packages needs another, through others too.
bool planned_(const InstallPlan& plan, const std::string& key);
bool relies_on_(const InstallPlan& plan, const std::string& key, const std::string& on);

std::filesystem::path data_root_for_(const std::filesystem::path& targetRoot);

std::filesystem::path runtime_dir_(const PlanNode& node,
                                   const std::filesystem::path& fallbackDataDir);

std::expected<void, std::string>
save_xpkg_snapshot_(const std::filesystem::path& sourcePkgFile,
                    const std::filesystem::path& installDir);

// The recipe a removal runs: the payload's kept one (brought forward from the
// legacy layout), else the index's; one that cannot be read is an error.
std::expected<std::filesystem::path, std::string>
uninstall_xpkg_file_(const std::filesystem::path& indexPkgFile, const std::filesystem::path& installDir);

bool is_archive_(const std::filesystem::path& path);

// The per-OS arch token used in release asset names. One definition, in
// platform::Target, because every copy of this `#if` chain is a place the
// build ABI and the machine's architecture can be confused for each other.
std::string detect_arch_();

std::string default_res_server_();

std::string build_xlings_res_url_with_server_(std::string_view server,
                                              std::string_view pkgName,
                                              std::string_view version,
                                              std::string_view platform);

std::string build_xlings_res_url_(std::string_view pkgName,
                                  std::string_view version,
                                  std::string_view platform);

// Build fallback URLs from all candidate resource servers (excluding the
// selected one).
//
// Deliberately the cross-region list: the same release is published to every
// xlings-res host, and the regional buckets only say which one to *prefer*.
// Reading `resource_servers()` here made the fallback list empty for any
// region configured with a single host -- CN, in the shipped defaults -- so a
// host that was merely missing an asset produced a hard 404 with a working
// copy one hop away. See Config::all_resource_servers_for_.
std::vector<std::string> build_xlings_res_fallback_urls_(std::string_view pkgName,
                                                         std::string_view version,
                                                         std::string_view platform);

struct DownloadResource_ {
    std::string version;
    std::string url;
    std::string sha256;
    std::unordered_map<std::string, std::string> mirrors;
    bool useResFallbacks { false };
    int strip { 0 };
};

std::expected<DownloadResource_, std::string> resolve_download_resource_(
        const mcpplibs::xpkg::PlatformMatrix& matrix,
        std::string_view name,
        std::string_view requestedVersion,
        std::string_view platform,
        std::string_view arch,
        std::string_view preferredMirror);

bool has_directory_entries_(const std::filesystem::path& dir);

bool stage_extracted_payload_(const std::filesystem::path& extractRoot,
                              const std::filesystem::path& installDir);

// A private, per-installation extraction directory: same volume as
// `runtimeDir` (so stage_extracted_payload_'s move is a rename, not a
// cross-filesystem copy), named for one plan key and this process so two
// concurrent installs of the same package cannot collide. The plan key is
// sanitized to a single safe path component -- it carries ':' from a
// namespaced name (`xim:gcc@13.3.0`), which is not legal in a Windows
// path.
std::filesystem::path private_stage_dir_(const std::filesystem::path& runtimeDir,
                                         std::string_view planKey);

// spec "3": the download placed in `installDir` before install() runs --
// extracted with `strip` components dropped, or copied in as it is when it
// is not an archive (design 2026-11-27 §9.7).
// An extraction in place: one that was not made before the home was locked.
std::expected<std::filesystem::path, ExtractError> extract_timed_(const std::filesystem::path& archive,
                                                                  const std::filesystem::path& into,
                                                                  const ExtractOptions& options);
std::expected<void, ExtractError> land_download_(const std::filesystem::path& download,
                                                 const std::filesystem::path& installDir,
                                                 const std::filesystem::path& runtimeDir,
                                                 std::string_view planKey, int strip,
                                                 ExtractOptions options = {}, std::optional<Unpacked> unpacked = {});

// What one hook run said (its notices) and where its output is; the output
// itself is printed when no log file kept it (design 2026-11-27 §9.2, E5).
void collect_hook_report_(std::string_view hook, const mcpplibs::xpkg::HookResult& result,
                          const std::filesystem::path& hookLog,
                          std::vector<HookNoticeLine>& notices, std::vector<std::string>& logs);

// A finding about `node` (design 2026-11-27 §4): -v and <home>/logs/findings.ndjson.
void record_finding_(const PlanNode& node, std::string_view rule, const std::string& text,
                     const std::filesystem::path& payload);
// The same, for a package named without a plan (a removal).
void record_finding_(std::string_view package, std::string_view version, std::string_view rule,
                     const std::string& text, const std::filesystem::path& payload);

bool normalize_file_install_(const std::filesystem::path& installPath);

class ScopedCurrentDir_ {
    std::filesystem::path oldDir_;
    bool changed_ { false };

public:
    explicit ScopedCurrentDir_(const std::filesystem::path& newDir);

    ~ScopedCurrentDir_();
};

// Removes a directory tree on destruction, whether staging into it
// succeeded or failed. Used for the private extraction directory above:
// stage_extracted_payload_ has already emptied it out entry by entry on
// success, and nothing downstream may still expect it to exist either
// way.
class ScopedStageDir_ {
    std::filesystem::path dir_;

public:
    explicit ScopedStageDir_(std::filesystem::path dir);
    ScopedStageDir_(const ScopedStageDir_&) = delete;
    ScopedStageDir_& operator=(const ScopedStageDir_&) = delete;

    ~ScopedStageDir_();
};

std::filesystem::path current_workspace_config_path_();

xvm::SubosWorkspace load_workspace_file_(const std::filesystem::path& path);

// Who uses `target@version` or recorded `package`, which that registration is of, besides the scope whose workspace is
// `excludePath`: each scope named the way a person finds it again (a SubOS by its name, a project's by `project <dir>`),
// and the scopes whose state could not be read, each with the command that repairs it. A package that registers nothing
// has only the record: `version` is empty then.
struct VersionUsers {
    struct Unreadable {
        std::string name;
        std::string repair;
    };
    std::vector<std::string> users;
    std::vector<Unreadable>  unreadable;
};
VersionUsers version_users_(const std::string& target, const std::string& version,
                            const xvm::InstallCoordinate& package, const std::filesystem::path& excludePath = {});

// That scan's verdict, so the decision to keep a payload and the report of who kept it cannot disagree (#749: "another
// subos still uses it" with no subos named). A scope that cannot be read might still use the payload: it is kept, said
// with the command that repairs the scope, and `--force` does not change that -- the state is another scope's, not
// this command's own objection to override.
bool is_version_referenced_anywhere_(const std::string& target, const std::string& version,
                                     const xvm::InstallCoordinate& package,
                                     const std::filesystem::path& excludePath = {});

// Takes `target@version`, and every member of the same release, out of the current scope. A release may be in several
// binding groups (a recipe's independent commands), and `members` holds those of all of them.
std::expected<void, std::string> detach_current_subos_(const std::string& target, const std::string& version,
                                                       const std::map<std::string, std::string>& members);

// Record a package's `subos.env` declarations into the subos it installs into.
//
// Provider-scoped, exactly like xvm registrations: everything lands under the
// declaring package's binding, and uninstall drops that key. A recipe never
// writes cleanup for it.
//
// Cross-package declarations are refused. A package may describe its own
// runtime needs; letting it write a section owned by another name would make
// uninstall unable to clean up (the owner's key is what removal keys on) and
// would hand any recipe the ability to edit any other's environment.
// A refusal carries its reason (#652).
std::expected<void, std::string> apply_subos_env_ops_(const std::vector<mcpplibs::xpkg::XvmOp>& operations,
                                                      const PlanNode& node);

// The release's registration, its sysroot update and the metadata it
// publishes; a refusal carries its reason to InstallStatus.message (#652).
std::expected<void, std::string> process_xvm_operations_(const PlanNode& node,
                                                         const std::filesystem::path& dataDir,
                                                         mcpplibs::xpkg::PackageExecutor& executor,
                                                         bool useAfterInstall,
                                                         const home::layers::BorrowPlan* borrowed = nullptr,
                                                         const std::function<void(const InstallStatus&)>& onStatus = {});

bool run_config_hook_(const PlanNode& node,
                      const std::filesystem::path& dataDir,
                      mcpplibs::xpkg::PackageExecutor& executor,
                      mcpplibs::xpkg::ExecutionContext& ctx,
                      std::function<void(const InstallStatus&)> onStatus,
                      bool useAfterInstall,
                      std::string* failureMessage = nullptr,
                      const home::layers::BorrowPlan* borrowed = nullptr,
                      int* findings = nullptr,
                      std::vector<HookNoticeLine>* notices = nullptr,
                      std::vector<std::string>* hookLogs = nullptr,
                      std::string* failureCode = nullptr);

// A package that promised programs and delivered none of them.
//
// `✓ N package(s) installed` counts recipes that did not raise, which is not
// the same as packages that work. Two real installs printed that checkmark and
// left the user with nothing: llvm on Windows registered no `clang` because
// its recipe's directory listing came back empty, and gcc on Windows
// registered nothing because the toolchain it delegates to aborted. Neither
// emitted a single diagnostic (openxlings/xlings#447).
//
// Recipes state what they provide in `package.programs`, so that promise can
// simply be checked against the version database.
//
// Deliberately checked after the WHOLE plan has run, not per node: a package
// may legitimately register nothing itself and delegate to a deferred install
// -- gcc on Windows hands off to mingw-w64 -- and that dep has not been
// installed yet at the moment its consumer's config hook returns.
//
// Only total absence is reported. Partial registration is normal and correct:
// recipes routinely declare one cross-platform program list and register the
// subset that exists on this host. Zero out of N is what never has a benign
// reading -- the package cannot do the thing it exists to do.
std::vector<std::string> unfulfilled_program_promises_(
    const InstallPlan& plan, const std::unordered_set<std::string>& failed = {});

}  // namespace detail_

using InstallRequestHandler = std::function<void(const std::vector<mcpplibs::xpkg::InstallRequest>&)>;

// The archive a plan node downloads on `platform` and `arch`: one answer for
// the install's download phase and for `xlings download`. nullopt when the
// recipe declares no download source (a payload-free package); an error when
// the source it declares does not resolve here.
std::expected<std::optional<DownloadTask>, std::string>
archive_task_for(const PlanNode& node,
                 const mcpplibs::xpkg::Package& pkg,
                 std::string_view platform,
                 std::string_view arch,
                 const DownloaderConfig& dlConfig,
                 const std::filesystem::path& dataDir);

// Downloads a caller made before execute(), by task name (the plan key): what was asked and what came of it.
// An archive is extracted already where `unpacked` says so.
struct FetchedArchive {
    DownloadTask task;
    DownloadResult result;
    std::optional<Unpacked> unpacked;
};
using Fetched = std::map<std::string, FetchedArchive>;

class Installer {
    IndexManager* index_ { nullptr };
    PackageCatalog* catalog_ { nullptr };
    bool filesOnly_ { false };

public:
    explicit Installer(IndexManager& index);
    explicit Installer(PackageCatalog& catalog);

    // execute() only places payloads, each in its node's store (libxlings' fetch, design 2026-12-25 §12.2):
    // nothing is borrowed or linked, no version record or runtime link of the home changes, and whether a
    // payload is there is what the plan says.
    void files_only() { filesOnly_ = true; }

    // Resolve a build_deps entry (e.g. "gcc", "ns:gcc@15") to its
    // payload directory inside xpkgs/<store>/<version>. Plan is in topo
    // order, so by the time a Runtime node runs its install hook all of
    // its build_deps already have their payloads laid down on disk.
    static std::filesystem::path
    locate_dep_install_dir_(const InstallPlan& plan,
                            const PlanNode& consumer,
                            const std::filesystem::path& dataDir,
                            std::string_view depRef);

    // What execute() would download for this plan, for a caller that fetches before it holds the state lock
    // (#801). Nothing is written and nothing is said: what execute() refuses, fails or takes from an
    // upstream has no task here. A git source has none either: a clone has no lock of its own.
    std::vector<DownloadTask> archives_to_fetch(const InstallPlan& plan, const DownloaderConfig& dlConfig);

    // Execute an install plan.
    // fetched: downloads already made; each is taken as it came, a failure as this run's failure.
    // useAfterInstall: when true, force the installed program version to
    // become the active one even if another version is currently active.
    // Default behavior preserves the existing active version.
    // reconfig (`--reconfig`): run config() for every node again, including
    // those already configured in this scope at their current revision
    // (xim::configured_verdict). That is what every install did before #632.
    std::expected<void, std::string>
    execute(const InstallPlan& plan,
            const DownloaderConfig& dlConfig,
            std::function<void(const InstallStatus&)> onStatus,
            InstallRequestHandler onInstallRequests = nullptr,
            DownloadProgressSink onProgressState = nullptr,
            luban::runtime::CancellationToken* cancel = nullptr,
            bool useAfterInstall = false,
            bool reconfig = false,
            Fetched fetched = {});

    // What `uninstall` actually did.
    //
    // Two very different things share this entry point, and they used to be
    // indistinguishable to the caller — which is how `xlings remove glibc`
    // came to print the same "✓ removed" whether the payload and its
    // registration were deleted or left fully intact (#443). A removal that
    // only detaches the current subos is the CORRECT behaviour when another
    // subos still uses the version; reporting it as a full removal is not.
    struct UninstallOutcome {
        // True when the version survived because another subos still pins it:
        // the current subos was detached, the registration and payload stayed.
        bool        detachedOnly { false };
        // With detachedOnly: who keeps the payload -- the scopes that still
        // use the version, an unreadable one marked so, a user's view that
        // chose it, the layer that lent it.
        std::vector<std::string> keptFor;
        std::string target;   // resolved name, as stored in the version DB
        std::string version;  // resolved version, as stored (may be namespaced)

        // Non-empty when the recipe's uninstall() ran and threw. The
        // withdrawal (version DB entry, workspace binding, shim, payload)
        // still happened -- this is a report, not a rollback signal. The
        // caller decides what "still not clean enough" means: `--force`
        // accepts it, an interactive `remove` without it does not.
        std::string hookFailure;
        // True when no index could resolve this package's recipe at all
        // (deleted upstream, index dropped, ...), so no hook ran and the
        // default removal op was synthesised directly from the version
        // record instead. Distinct from hookFailure: here there was nothing
        // to even attempt.
        bool recipeUnavailable { false };
    };

    // Uninstall a package. A payload another scope still uses, or might (its state cannot be read), is detached here and
    // kept, whatever the command was told: `remove --force` passes over this command's own objections, never that.
    std::expected<UninstallOutcome, std::string> uninstall(const std::string& name);

private:
    static std::string detect_platform_();
};

} // namespace xlings::xim
