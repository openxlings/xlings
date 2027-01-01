export module xlings.core.config;

import std;

import nlohmann.json;
import luban.http;
import xlings.core.platforms;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.lock;
import xlings.core.xvm.slice;
import xlings.core.home;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import xlings.core.system;

namespace xlings {

export struct Info {
    static constexpr std::string_view VERSION = "2027.1.2.1";
    static constexpr std::string_view REPO = "https://github.com/openxlings/xlings";
};

// XLINGS_HOME as the PROCESS WAS STARTED with -- what the USER named, not
// what xlings resolved.
//
// main.cpp exports XLINGS_HOME to the home it resolved, on every single run,
// so from that line onward `getenv("XLINGS_HOME")` returns xlings's own answer.
// Anything asking "did the caller name a home?" must read it before that.
//
// Found by an e2e that had never been run in its life: `self install`'s
// conflict guard used getenv() and refused a caller who had explicitly passed
// `env -u XLINGS_HOME` -- xlings had set the variable itself two frames
// earlier. One question, two answerers, and the second one was us.
//
// Captured EXPLICITLY from main.cpp rather than at static-init: the ordering
// argument for static-init is correct but unverifiable by a reader, and a
// guard whose input silently changes meaning is what this whole round is
// about. Absent (never captured, e.g. in a unit test) means no observation,
// so nothing that consumes this fires.
namespace detail_ {
inline std::optional<std::string> ambientHome_;
inline bool ambientHomeCaptured_ { false };

// Shared by the module's two units (config.cpp, config_scope.cpp), never exported.
std::optional<std::pair<std::uintmax_t, std::filesystem::file_time_type>>
file_stat_(const std::filesystem::path& p);
}  // namespace detail_

export void capture_ambient_home_env();

export const std::optional<std::string>& ambient_home_env();

// #598: one declared artifact base together with the region it was declared
// for. `region` is empty for a flat (region-less) declaration, and is what
// lets a region object survive a load -> save round trip.
export struct ArtifactBase {
    std::string region;
    std::string url;
};

export struct IndexRepo {
    std::string name;
    std::string url;
    // #377 / #598: every declared artifact base, in the order they should be
    // TRIED -- the configured mirror's region first, then GLOBAL, then the
    // rest as declared. Empty = git-only.
    //
    // This used to be one resolved `artifactBase` string. A region object is a
    // preference order, not a selection: reading it as a selection is what made
    // a 403 from one region fall back to git instead of to the other region.
    std::vector<ArtifactBase> artifactBases;
    std::string source;        // #377: per-repo override: "" | "auto" | "artifact" | "git"
    // #476: pin this repo to one published index snapshot. Empty (or "latest")
    // means automatic routing -- the newest snapshot whose declared client
    // contract this xlings satisfies. A pin is an override for reproducing a
    // state, so it bypasses the contract check but never the sha256 check.
    std::string version;
    // Where this index's data lives and where the payloads it serves are
    // installed (design mcpp 2026-10-16 §14 X1, X2): a client that owns an
    // index (mcpp's mcpplibs, a team's) keeps both in its own home. Empty: the
    // home's data dir and its store. Relative to the home (global) or the
    // project (project scope).
    std::filesystem::path dir;
    std::filesystem::path store;

    // The preferred base -- what every "does this repo declare an artifact"
    // check and every identity derivation asks for. Empty when git-only.
    [[nodiscard]] const std::string& artifact_base() const {
        static const std::string kNone;
        return artifactBases.empty() ? kNone : artifactBases.front().url;
    }
};

// #598: read a region-keyed value as an ordered preference chain.
//
// A flat string yields one entry with an empty region. An object
// {"GLOBAL":..,"CN":..,..} yields the configured mirror's region first, then
// GLOBAL, then every other declared region in declaration order. Values are
// trimmed of whitespace and trailing slashes; empty values and duplicate URLs
// are dropped.
//
// One answerer for a shape the config layer used to decode in three places,
// each of which kept only the first hit.
export std::vector<ArtifactBase> parse_region_chain(const nlohmann::json& value,
                                                    const std::string& mirror);

// #377: parse index_repos entries. `artifact` is a flat string or a region
// object {"GLOBAL":..,"CN":..} (same shape as xim.index-base), read as a
// preference chain (#598). `source` optionally overrides the global index
// source for this repo only.
export std::vector<IndexRepo> parse_index_repos_json(const nlohmann::json& json,
                                                     const std::string& mirror);

// A read-only home this one installs from by link (design mcpp 2026-10-16
// §14 X3): a payload of the same identity (namespace, name, version,
// revision) that is complete there is published here as a link entry -- a
// symlink, a junction on Windows -- and configured here as usual. Never
// written to. `namespaces` limits what is taken from it (empty: every one);
// `store` is its store when that is not <home>/data/xpkgs.
export struct Upstream {
    std::filesystem::path home;
    std::filesystem::path store;
    std::vector<std::string> namespaces;
};

export std::vector<Upstream> parse_upstreams_json(const nlohmann::json& json);

// The home's archive directories (`.xlings.json` `archives`): local
// directories whose files are taken by content, the sha256 a recipe states,
// before the network is asked. A relative entry is relative to the home.
export std::vector<std::filesystem::path> parse_archives_json(const nlohmann::json& json,
                                                              const std::filesystem::path& home);

using MirrorServerMap = std::unordered_map<std::string, std::vector<std::string>>;

// Which subos a process is acting on: a name and the root of its tree.
//
// One value rather than two lookups. Every "which subos" question in the code
// base used to be answered by one of seven spellings, and the two that
// mattered disagreed (see Config::resolve_subos_scope_). Handing back both
// halves together removes the shape of that bug: a caller cannot take the
// name from one resolution and the root from another.
export struct SubosScope {
    std::string name;
    std::filesystem::path root;
    // A project's scope: its root, and the home environment it stacks on (its name, or "none").
    std::filesystem::path project;
    std::string base;
};

export enum class ProjectSubosMode {
    None,
    Anonymous,
    Named,
};

export class Config {
public:
    struct PathInfo {
        std::filesystem::path homeDir;      // XLINGS_HOME (~/.xlings)
        std::filesystem::path dataDir;      // $homeDir/data - global shared
        std::filesystem::path subosDir;     // effective subos dir
        std::filesystem::path binDir;       // $subosDir/bin
        std::filesystem::path libDir;       // $subosDir/lib
        std::string           activeSubos;  // effective active subos name
        bool                  selfContained = false;
        // How homeDir was chosen; the rest of "what kind of home is this"
        // (mode, layout) is home_context().
        home::Source          homeSource = home::Source::Default;
        // Inside a Luban system, a regular user's own home -- a view: homeDir
        // is ~/.xlings (its choices, shims, logs) and the system's home is the
        // layer below it, whose index and store it reads (design 2026-10-16
        // L §8; 2026-10-20 §4).
        std::filesystem::path systemLayer;
        // Inside a Luban system: this command is the first write of a user
        // who has no home of their own yet -- main asks once and starts it
        // from the system's (design 2026-10-19 §27.5).
        bool ownHomeNew { false };
        // THE HOME SELECTION (ecosystem SPEC-010, shared with mcpp): the raw
        // home -- XLINGS_HOME, a self-contained root, or ~/.xlings -- may hold
        // `home.json` naming the actual home, `self init --home` writes it, and
        // it is followed one hop. rawHomeDir is where the locator is read;
        // homeDir is the actual home; locatorError is a locator that names
        // nothing usable, which main refuses rather than fall back from.
        std::filesystem::path rawHomeDir;
        std::filesystem::path previousHome;
        std::string           locatorError;
        // The system this home's packages are for, where the home states one (design 2026-12-25 §12.2);
        // where the home lies in that system, when that is not here; and the home whose downloads and
        // indices it shares. `systemError`: a statement that contradicts the one asked for, which main refuses.
        std::optional<System> system;
        std::filesystem::path systemHome;
        std::filesystem::path sharedHome;
        std::string           systemError;
    };

    // The system whose packages this process takes: the one a call states (`use_system`), else the home's,
    // else this machine's. Everything that depends on a package's system asks this, never the build.
    [[nodiscard]] static System system();
    // That system is not this machine's: nothing of its packages can run here.
    [[nodiscard]] static bool foreign_system();
    // The home is made here to be run elsewhere: it is for another system, or lies elsewhere in its system.
    // Nothing of its packages is run by this machine.
    [[nodiscard]] static bool made_for_elsewhere();
    // Where the home lies in its own system: what a path written into a file of a package states.
    [[nodiscard]] static std::filesystem::path logical_home();
    // The downloads and indices this home takes: its own, or those of the home it shares them with.
    [[nodiscard]] static std::filesystem::path downloads_dir(const std::filesystem::path& dataRoot);
    [[nodiscard]] static std::filesystem::path index_data_dir();
    // `<os>-<arch>`, as `--system` takes it.
    [[nodiscard]] static bool names_a_system(std::string_view word);
    // Before the first Config use (`--system`, `--at`): the home of that system beneath the home chosen,
    // made if it is not there.
    // Refused when `system` names none; `at` is where that home lies in its system.
    static std::expected<void, std::string> select_system(std::string_view system, std::optional<std::filesystem::path> at = std::nullopt);

    // Where a raw home keeps its locator: `home.json`, {"home": "<abs>",
    // "previous_home": "<abs>"}.
    static std::filesystem::path home_locator_path(const std::filesystem::path& raw);

    // Owner-anchored shim dispatch (0.4.48; see
    // .agents/docs/2026-06-04-shim-owner-anchoring-design.md): inject the
    // dispatch home BEFORE first Config use. main.cpp calls this for shim
    // invocations only — the xlings CLI keeps the env-first resolution.
    // Has no effect once the singleton is constructed.
    static void override_home(const std::filesystem::path& home);

    // The command only reads (home::is_read_only_command): said by main.cpp
    // before the first Config use. Inside a Luban system, a user who has no
    // home of their own yet then reads the system's -- nothing is created,
    // nothing announced (design 2026-10-19 §19, F18).
    static void command_reads_only(bool readsOnly);

    // The command changes the packages of the SubOS it stands in (home::changes_where_it_stands): said with the above.
    // In a project under a home that is read-only here, it writes the project's part itself, from a view of that home
    // (design 2026-12-30 D321).
    static void command_changes_where_it_stands(bool changes);
    // This command is such a one, and the project it changes is found: what goes to the broker is asked of this.
    [[nodiscard]] static bool changes_a_project();

    // A system user's own home -- a view of the system's (`paths().
    // systemLayer`; design 2026-10-20 §4): its own settings (mirror, lang);
    // the index and the store it reads are the system's. Nothing is replaced
    // that is there.
    static std::expected<void, std::string> start_own_home();

    // Public because they ARE the public contract of repo_dir_for(): the
    // default index is the entry named DEFAULT_INDEX_REPO_NAME, and it lives in
    // DEFAULT_INDEX_REPO_DIR rather than in a directory named after itself.
    // Anyone asking "which of these entries is the default index" compares
    // against this name; a second copy of the literal elsewhere is how two
    // answers to one question drift apart.
    static constexpr std::string_view DEFAULT_INDEX_REPO_NAME = xvm::kDefaultNamespace;
    static constexpr std::string_view DEFAULT_INDEX_REPO_DIR  = "xim-pkgindex";

    // The URL declared for an index name, or empty when nothing declares one.
    //
    // This is what "may this entry be served the artifact published under its
    // name" is decided against -- see xim::artifact_is_declared_for. Only the
    // default index is declared here (from xim.index-repo); a sub-index is
    // declared by the default index's xim-indexrepos.lua, which lives in
    // xim::declared_sub_index_url because reading it needs the repo layer.
    [[nodiscard]] static std::string declared_index_repo_url(std::string_view name);

    // This process runs inside a Luban system: its root instance is named by
    // XLINGS_ROOT_INSTANCE, or recorded in /etc/xlings/usr (which a regular
    // user's environment, without the variable, still has).
    [[nodiscard]] static bool inside_root();
    // Inside such a system or in a sandbox: a boundary is around this process already, and what it may start in one
    // of its own is what that leaves.
    [[nodiscard]] static bool inside_a_boundary();

private:
    static std::optional<std::filesystem::path>& home_override_();
    void enter_system_home_();

    PathInfo paths_;
    std::string mirror_;
    bool mirrorDeclaredAbove_ = false;   // a declaration above the home's .xlings.json sets it
    std::string hookBoundary_;            // the setting `hook_boundary`: `held`, `off`, or empty (held)
    std::filesystem::path runnerEntry_;   // the runner the home's names start through; empty: the xlings program
    // xim.index-base override, as a preference chain (#598); empty = default
    // xlings-res. Two layers, read by index_bases(): the project's wins when
    // it sets one. Kept apart because they load at different times -- the
    // project's with the manifest, the home's lazily (ensure_index_config_)
    // -- and one shared member let the later load overwrite the earlier.
    std::vector<ArtifactBase> globalIndexBases_;
    std::vector<ArtifactBase> projectIndexBases_;
    // xim.index-repo (region-resolved via xim.mirrors.index-repo). Written by
    // `xlings self install` since it shipped and, until now, read by nothing --
    // default_global_index_repos_ carried its own copy of the URL. Empty means
    // the config predates the key, and the built-in default applies.
    std::string defaultIndexRepoUrl_;
    std::string lang_;
    // Frontend preferences. Flat keys next to `mirror`/`lang` because they
    // answer the same class of question ("which source / language / frontend /
    // colours"), and because `lang` is already flat, already in the schema and
    // already asserted flat by an e2e test -- moving it into a nested block to
    // look tidier would cost a compat layer and buy nothing.
    std::string uiMode_;        // "cli" | "tui" | "auto"/"" 
    std::string theme_;         // path reference, or a shipped theme's name
    std::string icons_;         // "line" | "block" | "ascii" | "auto"/"" (the theme's)
    std::optional<bool> tuiInteractive_;
    std::optional<bool> updateNotice_;
    std::optional<int>  indexRefreshTtl_;
    std::string globalActiveSubos_ = "default";
    // The system this runs in (a user's view keeps it after it lets go of
    // XLINGS_ROOT_INSTANCE): what system_instance() answers.
    std::string systemInstance_;
    xvm::VersionDB globalVersions_;
    xvm::VersionDB projectVersions_;
    xvm::Workspace globalWorkspace_;
    // Was `globalWorkspace_` actually READ, or is it empty because nothing
    // could be read? Consumers that DELETE things must not act on the second
    // (see `read_workspace_file_`). Starts false and is set by
    // `load_global_workspace_()`; a home whose global subos has no workspace
    // file yet is observed-and-empty, which is different again.
    bool           globalWorkspaceObserved_ { false };
    // `knownProjects` of the home config, as last read or written by THIS
    // process, with the file's size and mtime from before that read (after,
    // for a write). `known_projects()` is asked on every routing-table rebuild
    // -- once per installed package -- and used to parse the whole home config
    // for one key each time; it now re-reads only when the file differs.
    // The parses that already happen (startup, the locked reload,
    // save_versions) refresh it, so the common case costs one stat.
    struct KnownProjectsSnapshot_ {
        bool valid { false };
        std::uintmax_t size {};
        std::filesystem::file_time_type mtime {};
        std::map<std::filesystem::path, std::string> lastSeen;   // key -> stamp
        std::map<std::filesystem::path, std::filesystem::path> state;   // key -> its state, where a program placed it
    };
    KnownProjectsSnapshot_ knownProjects_;
    void remember_known_projects_(const nlohmann::json& json,
                                  std::uintmax_t size,
                                  std::filesystem::file_time_type mtime);
    void refresh_known_projects_();
    xvm::Workspace projectWorkspace_;       // from project .xlings.json
    std::map<std::string, std::string> projectDeclares_;   // the same by package, as written
    xvm::Workspace projectSubosWorkspace_;  // from project-local subos file
    // Per-subos installed[] sets, paired with the matching workspace map.
    // Only subos files (global subos and project subos) carry installed[];
    // the project manifest's workspace is intent-only and has no
    // corresponding installed map (Plan 3 of the C2 schema design).
    xvm::WorkspaceInstalled globalInstalled_;
    xvm::WorkspaceInstalled projectSubosInstalled_;
    // The `configured` record (#632), per subos file, loaded and saved with
    // the installed[] beside it. See configured_revision().
    std::map<std::string, int> globalConfigured_;
    std::map<std::string, int> projectSubosConfigured_;
    std::map<std::string, std::string> globalAliases_;
    std::map<std::string, std::string> projectSubosAliases_;
    std::map<std::string, int>& configured_mut_();
    // The host facts beside each `configured` record (xpkg host_facts), kept
    // and saved with it. See host_facts_record().
    std::map<std::string, std::map<std::string, std::string>> globalHostFacts_;
    std::map<std::string, std::map<std::string, std::string>> projectSubosHostFacts_;
    std::map<std::string, std::map<std::string, std::string>>& host_facts_mut_();
    std::map<std::string, std::string>& aliases_mut_();
    bool hasProjectConfig_ = false;
    std::string activeSubosOverride_;
    bool forceGlobalScope_ = false;
    std::string withheldProject_;   // the project's directory, while forceGlobalScope_ keeps it from what this starts
    std::filesystem::path projectDir_;      // directory containing project .xlings.json
    std::filesystem::path projectState_;    // the project's state when a program gave it; empty: <projectDir_>/.xlings
    // A project scope a program named (use_project): its declaration and its state, instead of the walk.
    std::filesystem::path explicitDeclaration_;
    std::filesystem::path explicitState_;
    std::vector<IndexRepo> globalIndexRepos_;
    std::vector<Upstream> upstreams_;
    std::vector<std::filesystem::path> archives_;
    std::optional<std::vector<IndexRepo>> indexSnapshots_;
    std::vector<IndexRepo> projectIndexRepos_;
    MirrorServerMap globalResourceServers_;
    MirrorServerMap projectResourceServers_;
    ProjectSubosMode projectSubosMode_ = ProjectSubosMode::None;
    std::string projectSubosName_;
    // The project's declaration (design 2026-12-11 §5.3): the file read as it (xlings.toml, else a
    // person's .xlings.json), what the project stacks on, and why it could not be read.
    std::filesystem::path projectDeclaration_;
    view::Base projectBase_;
    nlohmann::json projectDeclaredEnvs_ = nlohmann::json::object();
    std::string projectName_;                 // `[subos].name` of the project's declaration
    // The project's SubOS a command or a shell selected (D123): `xlings.<name>.toml` beside xlings.toml; empty for the default.
    std::string projectVariant_;
    std::vector<std::filesystem::path> projectFiles_;   // the declaration and what it is built on, nearest first
    std::map<std::string, std::string> declaring_;   // packages the running command is about to declare, with the value (empty: any)
    std::map<std::string, std::string> projectDeclaredRunners_;
    std::vector<std::string> projectDeclaredPlatforms_;
    std::map<std::string, std::string> projectDeclaredBindings_;
    view::ReadError projectFailure_;
    // The home's xlings.toml (XT-3): its settings in .xlings.json's shape, or why it cannot be used.
    std::filesystem::path homeDeclaration_;
    nlohmann::json homeDeclared_ = nlohmann::json::object();
    view::ReadError homeFailure_;
    // The layer under the project: its selections, its declaration over them (XT-5).
    xvm::Workspace baseEffective_;
    [[nodiscard]] const xvm::Workspace& project_base_layer_();
    // A home environment's declaration (<env>/xlings.toml, XT-3), read once per process and
    // environment: its [dependencies], or why it cannot be used. No file declares nothing.
    struct EnvironmentDeclaration {
        std::filesystem::path file;
        xvm::Workspace workspace;
        std::map<std::string, std::string> packages;   // the same by package, as written
        std::map<std::string, std::string> runners;
        std::vector<std::string> platforms;
        std::map<std::string, std::string> bindings;
        view::ReadError failure;
    };
    std::map<std::string, EnvironmentDeclaration> environmentDeclarations_;
    [[nodiscard]] const EnvironmentDeclaration& environment_declaration_(const std::filesystem::path& environment);
    [[nodiscard]] const xvm::Workspace& environment_choices_(const std::filesystem::path& environment);
    // The home environment this command's scope reads: the one it acts on, or the project's base.
    [[nodiscard]] std::optional<view::Layer> environment_layer_() const;
    mutable std::mutex resourceServerMutex_;
    mutable std::unordered_map<std::string, std::string> selectedResourceServerCache_;

    static std::vector<IndexRepo> default_global_index_repos_(const std::string& mirror,
                                                              const std::string& declaredUrl);

    static MirrorServerMap default_resource_servers_();

    // Resolve xim.index-base from a config json. Accepts a flat string or a
    // region object {"GLOBAL":"...","CN":"..."}. Lets a deployment point the
    // index pointer+artifact at a self-hosted server without code changes.
    // #598: returns the whole chain, preferred region first.
    static std::vector<ArtifactBase> resolve_index_base_(const nlohmann::json& json,
                                                         const std::string& mirror);

    // xim.mirrors.index-repo[<region>], else xim.index-repo. Empty when the
    // config carries neither.
    static std::string resolve_default_index_repo_(const nlohmann::json& json,
                                                   const std::string& mirror);

    static std::vector<std::string> parse_server_list_(const nlohmann::json& value);

    static void merge_resource_servers_into_(MirrorServerMap& dst, const MirrorServerMap& src);

    static void load_resource_servers_from_json_(const nlohmann::json& json,
                                                 MirrorServerMap& out);

    // Frontend preferences, read from whichever layer is being loaded.
    // Non-static because they land on the instance being populated.
    void load_ui_prefs_from_json_(const nlohmann::json& json);

    // Read a subos `.xlings.json` workspace section. Returns the new
    // SubosWorkspace bundle so callers get both `active` (Workspace) and
    // `installed[]` (WorkspaceInstalled). Legacy string-form values still
    // parse cleanly — installed[] just stays empty until the next save
    // re-emits the file in C2 form.
    static xvm::SubosWorkspace load_workspace_from_file_(const std::filesystem::path& path);

    static std::string load_project_subos_name_(const nlohmann::json& json);

    static void merge_versions_into_(xvm::VersionDB& dst, const xvm::VersionDB& src);

    static void merge_workspace_into_(xvm::Workspace& dst, const xvm::Workspace& src);

    static std::string effective_mirror_name_(std::string_view mirror,
                                              std::string_view fallback);

    static std::vector<std::string> workspace_targets_from_workspace_(const xvm::Workspace& ws);

    [[nodiscard]] std::filesystem::path project_data_dir_() const;

    [[nodiscard]] std::filesystem::path project_home_dir_() const;

    [[nodiscard]] std::filesystem::path project_state_path_() const;

    [[nodiscard]] std::filesystem::path project_manifest_path_() const;

    [[nodiscard]] std::filesystem::path project_subos_dir_() const;

    // Which subos is the GLOBAL one.
    //
    // A different question from `resolve_subos_scope_()` / `paths_.activeSubos`,
    // which answer "which subos does this command ACT ON" -- in project scope
    // that is the project's own subos (`_`, or its declared name), and the
    // project's subos is never the global scope.
    //
    // The two were spelled the same way and `load_global_workspace_()` used the
    // wrong one, so in project scope it read `<home>/subos/_/.xlings.json` --
    // a path that does not exist -- and the global workspace silently became
    // empty. The derived shim table then removed every global entry (#582), and
    // the next `self doctor` reported them missing (#604). Measured on a real
    // home: 172 routing entries gone, `gcc` active and not on PATH.
    //
    // One answerer, so there is nothing left to disagree with.
    [[nodiscard]] std::string global_subos_name_() const;
    // Inside a Luban system whose home this is: the system's instance name
    // (XLINGS_ROOT_INSTANCE, else /etc/xlings/usr); empty elsewhere.
    [[nodiscard]] std::string root_instance_name_() const;

    [[nodiscard]] std::filesystem::path global_subos_dir_() const;

    [[nodiscard]] static std::vector<std::string>
    lookup_resource_servers_in_(const MirrorServerMap& source, std::string_view mirror);

    [[nodiscard]] std::vector<std::string>
    candidate_resource_servers_for_(std::string_view mirror) const;

    // Every resource server worth trying: this region's candidates first, then
    // every other region's, deduplicated.
    //
    // The regional buckets are a routing preference, not a partition of the
    // content -- both hosts mirror the same releases. Treating them as a
    // partition is what turned a mirroring gap into an outage: `xlings-res`
    // publishes to GitHub and then mirrors to GitCode, that second step is
    // manual for large assets (the GitHub runner cannot push them across the
    // border), and until it runs a CN client's candidate list is
    // `{gitcode}` -- one host, no alternative. `2026.7.30.1` shipped with the
    // four tarballs missing from GitCode and CN users got a flat HTTP 404
    // while the same files sat on GitHub, reachable, unlisted.
    //
    // Ordering keeps the preference intact: the cross-region entries are only
    // ever tried after every same-region one has failed, so nobody in CN
    // starts pulling from GitHub while GitCode is serving.
    [[nodiscard]] std::vector<std::string>
    all_resource_servers_for_(std::string_view mirror) const;

    static double probe_resource_server_latency_(const std::string& server);

    [[nodiscard]] std::string selected_resource_server_for_(std::string_view mirror) const;

    // The ONE answer to "which subos is this process acting on".
    //
    // Resolution priority:
    //   1. Project-mode (Named or Anonymous) — strongest, "this directory
    //      asks for subos X" overrides everything else. Unless `-g` was
    //      passed, which is exactly what forceGlobalScope_ means: act on the
    //      home, not on this project.
    //   2. $XLINGS_ACTIVE_SUBOS env var — shell-level override; the shell
    //      profile honors the same priority so PATH and `xpkg install`
    //      target stay in sync.
    //   3. globalActiveSubos_ from ~/.xlings.json — the persistent default
    //      that new shells inherit when no env override is set.
    //
    // Everything that needs a subos goes through here. There used to be two
    // implementations of this question that disagreed: `update_effective_paths_`
    // (which ignored forceGlobalScope_ and was computed once at construction)
    // and `xvm_artifact_subos_dir()` (which honored it and recomputed). They
    // diverged on exactly one case -- `xlings install -g` run inside a project
    // -- and the three paths that matter had picked different ones: install
    // resolved artifacts with the second, while `use` and the removal path
    // read `paths()`, i.e. the first. Installing into one subos and cleaning
    // another is not a bug that can be fixed at a call site; it is what having
    // two authorities means.
    [[nodiscard]] SubosScope resolve_subos_scope_() const;
    // What view::resolve reads, from this process's command line, environment and project search
    // (design 2026-12-11 §5.2); the scope and its layers are view::resolve and view::chain of it.
    [[nodiscard]] view::Ask scope_ask_() const;

    // Whether this command acts on the project's scope -- its subos, its
    // workspace, its version database. ONE answer for the directory and the
    // state (design 2026-11-27 §21.2 item 1): `resolve_subos_scope_()` let an
    // override (`remove` acting on the subos that has the package, `--subos`)
    // win while every state accessor still answered the project, so a removal
    // run inside a project detached the package in the project's file and
    // rebuilt the other subos's shim table from the project's workspace (#749).
    [[nodiscard]] bool acts_on_project_() const;

    void update_effective_paths_();
    void read_runner_entry_(const nlohmann::json& json);
    void read_hook_boundary_(const nlohmann::json& json);

    Config();

    // XLINGS_PROJECT_DIR, by which what this process starts finds the project, for this process too. A command in the
    // shell's scope (`-g`) does not hand it on: a program a hook runs by name is then the shell's, and not the version
    // the project chose, or none where the project's declaration cannot be used (design 2026-12-27 D235).
    [[nodiscard]] std::string told_project_() const;
    void tell_project_(const std::string& dir);
    void load_project_config_from_dir_(const std::filesystem::path& dir);

    // The directory of the project this process stands in, or is told of; empty where there is none.
    [[nodiscard]] std::filesystem::path project_to_act_on_() const;
    void load_project_config_();

    // The three lazily-loaded layers of home state.
    //
    // The constructor parses only the CHEAP part of the home config -- a
    // capture that stops before `versions` (~90% of the bytes on a real
    // home) -- plus the project manifest. Everything else loads on first
    // use, so a shim dispatch that finds its answer in the shim-view cache
    // never pays for any of it:
    //
    //   globalVersions_   from <home>/data/versions.json when the home has
    //                     one, else the home config's `versions` field --
    //                     load_versions_json owns that choice and the
    //                     fallback.
    //   globalWorkspace_  from the global subos's .xlings.json (unchanged
    //                     reader, deferred).
    //   index config      xim/index repos/resource servers, from a capture
    //                     that skips `versions` (they need `xim`, which
    //                     sorts after it).
    //
    // `reload_state_` drops the flags; the next accessor re-reads whatever
    // the file now says.
    bool globalVersionsLoaded_ { false };
    bool globalWorkspaceLoaded_ { false };
    bool indexConfigLoaded_ { false };
    void write_versions_(bool home);   // the writer of the two above
    void write_home_versions_(const xvm::VersionDB& versions);
    // What the files of the state were when this process last read or wrote them.
    std::array<std::optional<std::filesystem::file_time_type>, 5> stateTimes_;
    [[nodiscard]] std::array<std::optional<std::filesystem::file_time_type>, 5> state_times_() const;
    // What the acting scope sees (`versions()`), kept while nothing changes it, and which of it belongs together.
    struct Seen {
        xvm::VersionDB merged;   // of a project; the home's own are globalVersions_
        std::optional<xvm::Neighbours> neighbours;
        bool ready { false };
    };
    Seen seen_;
    const xvm::VersionDB& seen_versions_();
    [[nodiscard]] xvm::VersionDB own_versions_(xvm::VersionDB merged) const;
    void ensure_global_versions_();
    void ensure_global_workspace_();
    void ensure_index_config_();

    // merge_versions_into_ restricted to ONE target: the same overlay
    // (project wins per version, type/filename filled from global) without
    // materializing the other ~3969 entries. This is what shim dispatch
    // reads; `versions()` remains the whole-DB answer for the CLI.
    [[nodiscard]] std::optional<xvm::VInfo> find_vinfo_(const std::string& target);

    void load_global_workspace_();

    // The workspace file for a subos, or nullopt when it could not be READ.
    //
    // nullopt and an empty workspace are different answers and must stay
    // different all the way to the consumer. "The file is not there" used to
    // return an empty workspace, which is indistinguishable from "this subos
    // has nothing active" -- a legitimate state for a freshly created subos.
    // A derived table fed that value derives "remove everything".
    //
    // Same rule `xvm::ProjectContribution::readable` already applies to the
    // OTHER input of `compute_desired`; this brings the subos input in line.
    [[nodiscard]] static std::optional<xvm::SubosWorkspace>
    read_workspace_file_(const std::filesystem::path& path);

    // Re-read the mutable state layers from disk.
    //
    // Config loads state during construction, and main.cpp touches it before
    // dispatching a command, so by the time a mutating command starts it is
    // already holding a snapshot taken outside any lock. Serializing writes
    // alone would not prevent a lost update: both processes would still have
    // read the same old state and the second write would erase the first.
    // Commands re-read through here *after* taking the state lock.
    //
    // Deliberately narrow: versions, workspace and project state only.
    // Mirror, language and index-repo resolution stay as they were resolved
    // at startup -- re-deriving those mid-command would change behavior
    // under the user rather than protect it.
    void reload_state_();
    // The same with nothing read: every layer comes from disk when it is next asked for.
    void drop_state_();

    static Config& instance_() {
        static Config inst;
        return inst;
    }

public:
    [[nodiscard]] static std::vector<std::string> workspace_install_targets(const xvm::Workspace& ws);

    [[nodiscard]] static xvm::VersionDB merged_versions(const xvm::VersionDB& globalVersions,
                                                        const xvm::VersionDB& projectVersions);

    [[nodiscard]] static xvm::Workspace merged_workspace(const xvm::Workspace& globalWorkspace,
                                                         const xvm::Workspace& projectWorkspace,
                                                         const xvm::Workspace& projectSubosWorkspace,
                                                         ProjectSubosMode mode);

    // Re-read versions/workspace/project state from disk. Call after taking
    // the state lock so a command operates on what is actually stored rather
    // than on the snapshot taken at process start.
    static void reload_state();
    // The same where another xlings, started by a hook of this command, changed it since.
    static void reload_changed_state();
    // Under the state lock: what is written once of the state as it is now (home_config, settle_state).
    static void settle();

    // WHERE A COMMAND THAT CHANGES WHAT THE HOME HOLDS BEGINS: the home's state lock, against any
    // other xlings changing it; a whole home config, mended when there is a slip in it
    // (home_health); and the state as it is under the lock -- this process read it at its start,
    // outside the lock, and acting on that snapshot is how two commands lose each other's work
    // (xvm/lock.cppm).
    [[nodiscard]] static std::expected<xvm::StateLock, std::string> begin_change();

    [[nodiscard]] static const PathInfo& paths();

    // Which home, in which deployment mode, at which layout (design §5):
    // the one answer. Read from `.xlings-home` once per process.
    [[nodiscard]] static const home::HomeContext& home_context();

    // Render a path for a human: anything under the xlings home shows as
    // `@xlings/...` instead of its absolute form.
    //
    // Output is full of these -- doctor lists payload and shim paths, config
    // prints the layout, install and error hints quote destinations -- and an
    // absolute home path is both noise and, in shared logs or issue reports,
    // the user's account name. `@xlings` says the one thing that matters
    // about the prefix: it is inside the installation.
    //
    // Display only. `${XLINGS_HOME}` remains the *storage* placeholder in the
    // version database (see expand_path in xvm/db.cppm); the two must not be
    // confused -- one is expanded on read, this one is never read back.
    //
    // A path outside the home is returned unchanged: substituting a prefix
    // that does not apply would be a lie about where the file is.
    [[nodiscard]] static std::string display_path(
            const std::filesystem::path& p);

    [[nodiscard]] static std::string display_path(const std::string& p);
    [[nodiscard]] static const std::string& mirror();
    // The home's .xlings.json was given `mirror` by this process: the effective value follows unless a
    // declaration above it (the home's xlings.toml, a project) sets it.
    static void note_home_mirror(const std::string& value);

    // The runner a home's programs start through (design 2026-12-18 X7, `.xlings.json`
    // `runner_entry`): each name in an environment's `bin` is a link to it and a launch record
    // beside it says what the name starts. Empty: the xlings program is the entry (its shims).
    [[nodiscard]] static const std::filesystem::path& runner_entry();
    [[nodiscard]] static const std::string& lang();

    // "cli" | "tui" | "" (auto). Empty means detect; see ui::resolve.
    [[nodiscard]] static const std::string& ui_mode();

    // A path reference to a theme file, or a shipped theme's bare name.
    // Empty means the built-in default compiled into the binary.
    [[nodiscard]] static const std::string& theme();

    // The icon set a person chose over the theme's; "auto" or empty: the theme's.
    [[nodiscard]] static const std::string& icons();
    // Whether the hooks of packages are held to what they are for (xim.hook_hold): of the home's settings alone, so
    // that no project turns it off for whoever enters it.
    [[nodiscard]] static const std::string& hook_boundary();

    // The theme file `theme()` points at, or empty for the built-in default.
    //
    // A bare name is sugar for `config/themes/<name>.json`; anything with a
    // separator or a suffix is a path, resolved against the project root when
    // it came from a project config and against the home otherwise -- the same
    // rule local index repo sources already use, so a project can ship its own
    // colours exactly the way it can ship its own index.
    [[nodiscard]] static std::filesystem::path resolve_theme_path();

    // The same resolution, applied to a candidate value rather than to the
    // stored one. `xlings config --theme <x>` uses it to refuse a value that
    // resolves to nothing -- and it must be THIS function, not a second
    // lookup, or the setter and the reader can disagree about what a name
    // means and the disagreement only shows up on the next command.
    [[nodiscard]] static std::filesystem::path resolve_theme_path_for(std::string value);

    // nullopt = not configured; the default is ON for terminals (gated by
    // ui::capabilities_of, which knows whether anyone is actually there).
    [[nodiscard]] static std::optional<bool> tui_interactive();

    // One-shot hints, remembered ACROSS RUNS.
    //
    // A per-process `static bool` -- which `xself`'s old migration-hint
    // helper used, and `xlings.core.notice`'s decision table is built to
    // replace -- shows "the first time ever" on every process, since a
    // process only runs once. An array rather than a bool per hint: these
    // will not stay singular, and a list means adding one does not change the
    // schema.
    [[nodiscard]] static bool hint_seen(std::string_view id);

    static void mark_hint_seen(std::string_view id);

    // The newer-xlings line at the end of a command (#425): on unless the
    // home's config says `"updateNotice": false` (`xlings config
    // --update-notice false`). `update_notice_said` is the one key it was
    // last said under (version and day); one slot, not one entry per day.
    [[nodiscard]] static bool update_notice();
    // How long after an index check `update <package>` and an install's refresh take it as current,
    // in seconds (`xlings config --index-ttl`; 0: always check). 600 when not set.
    [[nodiscard]] static int index_refresh_ttl();
    [[nodiscard]] static std::string update_notice_said();
    static void mark_update_notice_said(std::string_view key);
    // When an advisory for this client was last said (`<id>` -> a day), and its marking.
    [[nodiscard]] static std::string advisory_said(std::string_view id);
    static void mark_advisory_said(std::string_view id, std::string_view day);
    // Where the notices a person has been told are remembered (design 2026-12-17 D151): not the home
    // config, which every shim record's basis names -- marking a notice there made every record stale.
    [[nodiscard]] static std::filesystem::path notices_path();

    // Projects this home has ever installed into, by absolute path.
    //
    // A project's tools are only reachable from PATH because the routing
    // table in each subos's bin carries their command names — a project's own
    // bin is never on PATH and cmd.exe has no cd hook that could put it
    // there. So the table needs to know which projects exist.
    //
    // ONLY the path is stored. Which COMMAND names a project contributes is
    // recomputed from the project's own state file whenever the table is
    // rebuilt: a project manifest records PACKAGE names, and which commands a
    // package registers is known only after it is installed — so a cached
    // command list would have to be written at install time and would go
    // stale the moment the project changed its dependencies. The rebuild
    // would then faithfully recreate names that no longer exist, which is the
    // bug class the routing table exists to remove.
    [[nodiscard]] static std::vector<std::filesystem::path> known_projects();

    // Where each of them is, and the one commands act on now, which may not have installed anything yet.
    [[nodiscard]] static std::vector<view::ProjectPlace> project_places();

    // Record (or refresh) a project. Called after a project-scope install
    // succeeds. Idempotent.
    static void register_known_project(const std::filesystem::path& dir);

    // Drop `dir` from `knownProjects`: a project whose directory or state is
    // gone uses nothing, and its entry is derived state (#708). A home config
    // that cannot be read is left as it is.
    static void forget_known_project(const std::filesystem::path& dir);

    // The place of a project root: the current project's, a known project's (with the state its
    // registration names), else the canonical one.
    [[nodiscard]] static view::ProjectPlace place_of(const std::filesystem::path& root);

    // The project scope a program names (libxlings::Home::project): its declaration file
    // (`xlings.toml` or a variant `xlings.<name>.toml`) and its state directory (empty: the canonical
    // `.xlings` beside it). Read in place of the working directory's project until stop_project.
    static void use_project(const std::filesystem::path& declaration, const std::filesystem::path& state);
    static void stop_project();

    [[nodiscard]] static std::vector<std::string> resource_servers(std::string_view mirror = {});
    // Same list, extended with the other regions' servers as a last resort.
    // Use this for download fallbacks; `resource_servers()` remains the
    // "where should this region be pointed" answer used for selection.
    [[nodiscard]] static std::vector<std::string>
    resource_servers_with_cross_region(std::string_view mirror = {});
    [[nodiscard]] static std::string resource_server(std::string_view mirror = {});
    // xim.index-base override (env XLINGS_INDEX_BASE_URL takes precedence in the
    // caller). Empty => default xlings-res raw-pointer + release-artifact path.
    //
    // #598: a region object here is a chain -- the preferred region first, the
    // others after it -- and the fetch path consumes the whole chain. There is
    // deliberately no "the index base" accessor: that question is what made a
    // declared fallback unreachable in the first place.
    [[nodiscard]] static std::vector<ArtifactBase> index_bases();

    // Returns BY VALUE -- global and project state are merged into a fresh
    // map, so there is no long-lived object to hand out a reference to.
    //
    // Bind it to a named local before taking any pointer or reference into
    // it. `get_vinfo(Config::versions(), name)` compiles, and returns a
    // pointer into a temporary that dies at the end of that full expression;
    // the next line then reads freed memory. That was a real crash --
    // `xlings remove glibc` SIGSEGV'd on the musl-static release build and
    // threw bad_alloc on a glibc one, reported 2026-07-28 and present since
    // the fallback was written.
    [[nodiscard]] static xvm::VersionDB versions();
    [[nodiscard]] static xvm::VersionDB& versions_mut();
    // The database the scope writes (`save_versions`): the home's, or the
    // project's own entries when the command acts on the project.
    [[nodiscard]] static const xvm::VersionDB& scope_versions();

    // The same records without a copy, until the next change of them.
    [[nodiscard]] static const xvm::VersionDB& versions_view();
    // The targets a change has to do with, closed over releases (xvm::Neighbours): what is done on this part of the
    // records is what would be done on all of them.
    [[nodiscard]] static std::set<std::string> versions_around(const xvm::Neighbours::Change& change);
    // The records of one package's releases, and of what shares a name with them.
    [[nodiscard]] static xvm::VersionDB versions_of_package(const std::string& package);
    // `targets`' records in the acting scope are `part` from now on, here and on the disk; one that `part` does not have
    // is gone. `targets` are closed (versions_around): a release they belong to is in them whole.
    static void put_versions_of(const std::set<std::string>& targets, const xvm::VersionDB& part);
    // A transaction's result, read from the merged view `versions()` gives,
    // assigned to the scope: in a project only the entries that differ from
    // the home's are the project's. Assigning the merged view whole copied
    // every registration of the home -- with the home's absolute paths -- into
    // the project file, where they outlived that home and shadowed the home's
    // own later changes (#749, design 2026-11-27 §21.2 item 3).
    static void assign_scope_versions(xvm::VersionDB merged);
    [[nodiscard]] static const xvm::VersionDB& global_versions();

    // The ONE target's entry, project layer merged over global exactly as
    // merged_versions() would merge it. What a shim dispatch actually needs
    // -- match_version, get_vdata, recorded_owner are all target-scoped --
    // at the cost of one VInfo instead of the whole database.
    [[nodiscard]] static std::optional<xvm::VInfo> find_vinfo(const std::string& target);

    // The workspace of the GLOBALLY active subos, regardless of whether a
    // project is in scope. `workspace()` answers for the current scope --
    // which is the project's when one is loaded -- so it cannot answer "what
    // does the subos on PATH have active", and that is exactly the question
    // the routing table asks when a project install has to reach it.
    [[nodiscard]] static const xvm::Workspace& global_workspace();

    // False when `global_workspace()` is empty because it could not be read,
    // rather than because nothing is active. A caller that removes state on
    // the strength of that map must check this first.
    [[nodiscard]] static bool global_workspace_observed();
    [[nodiscard]] static const xvm::VersionDB& project_versions();

    // Effective data dir: project-local if project config exists, otherwise global
    [[nodiscard]] static std::filesystem::path global_data_dir();

    [[nodiscard]] static std::filesystem::path project_data_dir();

    [[nodiscard]] static std::filesystem::path project_home_dir();

    [[nodiscard]] static std::filesystem::path project_state_path();

    [[nodiscard]] static std::filesystem::path project_manifest_path();

    [[nodiscard]] static std::filesystem::path effective_data_dir();

    [[nodiscard]] static const std::vector<IndexRepo>& global_index_repos();

    [[nodiscard]] static const std::vector<IndexRepo>& project_index_repos();

    [[nodiscard]] static const std::vector<IndexRepo>& index_repos();

    [[nodiscard]] static std::filesystem::path repo_dir_for(const IndexRepo& repo,
                                                            bool projectScope);

    // The store the payloads an index serves are installed into: its
    // declared `store`, else the scope's <data>/xpkgs.
    [[nodiscard]] static std::filesystem::path store_for(const IndexRepo& repo, bool projectScope);

    // Every store of this home and its project: the scope stores and every
    // index's declared one, without duplicates.
    [[nodiscard]] static std::vector<std::filesystem::path> stores();

    // The home's read-only upstreams (`.xlings.json` `upstreams`).
    [[nodiscard]] static const std::vector<Upstream>& upstreams();

    // The home's archive directories (`.xlings.json` `archives`), in order.
    [[nodiscard]] static const std::vector<std::filesystem::path>& archives();

    // `install --from <dir>`: the bundle's index snapshots are the indexes of
    // this process, each an entry whose `dir` is the snapshot. The home's own
    // indexes, their sub-indexes, the project's and the local recipes are not
    // read, and nothing is fetched: the resolution is the bundle's, whatever
    // the home holds. Survives reload_state().
    static void use_index_snapshots(std::vector<IndexRepo> snapshots);
    // The configured indexes again, after a library call that resolved from a bundle's snapshots.
    static void stop_index_snapshots();
    [[nodiscard]] static bool index_snapshots_in_use();

    [[nodiscard]] static std::filesystem::path resolve_repo_source(const IndexRepo& repo,
                                                                   bool projectScope);

    [[nodiscard]] static bool is_local_repo_source(const IndexRepo& repo,
                                                   bool projectScope);

    [[nodiscard]] static const std::filesystem::path& project_dir();

    [[nodiscard]] static ProjectSubosMode project_subos_mode();

    [[nodiscard]] static const std::string& project_subos_name();

    // Get effective workspace: project overrides subos
    [[nodiscard]] static xvm::Workspace effective_workspace();

    // What this SubOS itself selects, and so carries shims and links for: a project's without the
    // environment it is laid on, whose programs run from that environment's own SubOS.
    [[nodiscard]] static xvm::Workspace own_workspace();

    // What runs in the scope this command acts on: the selections the shim records are derived
    // from. In a project the declaration is the selection; in an environment the declaration is
    // laid over the selections by `effective_workspace()` and is not what runs until a switch
    // moves them, so asking the effective view whether a version is current answered yes while the
    // shim stayed on the previous version (#776).
    [[nodiscard]] static xvm::Workspace selected_workspace();

    // WHO ASKED FOR THIS VERSION.
    //
    // `effective_workspace()` merges three layers and hands back the winner
    // with no record of which layer it came from. That is fine right up until
    // the answer is wrong: a project `.xlings.json` pinning
    // `"mcpp": "2026.99.9.9"` made every `mcpp` invocation fail with
    //
    //     xlings: version '2026.99.9.9' not found for 'mcpp'
    //
    // and nothing anywhere named the file. The user is handed a version string
    // they never typed and whose origin is unsearchable without grepping the
    // disk.
    //
    // Returns the file and field that set `target`, plus WHICH LAYER won --
    // the two halves of the same answer, so that a caller cannot get one of
    // them from here and reconstruct the other from a proxy. `source` is
    // display form (`@xlings/...`, project paths relative to the project
    // root) because it goes straight into a diagnostic, and is empty when no
    // layer claims the target.
    struct VersionOrigin {
        std::string source;
        // The PROJECT MANIFEST (`./.xlings.json -> workspace.<target>`) is
        // the winning layer, which is exactly the condition under which
        // `xlings install` with no arguments fixes the problem: that command
        // walks up for a `.xlings.json` and installs the `workspace` it
        // declares.
        //
        // Deliberately narrower than "a project config exists". The other two
        // layers also produce a non-empty `source`, and for both of them a
        // bare `xlings install` installs something ELSE and exits 0:
        //   - the global pin lives in the active subos's file, which that
        //     command never reads;
        //   - the project-subos file is not read by it either.
        // Pointing a user at a command that succeeds without fixing anything
        // is the failure this whole diagnostic exists to stop.
        //
        // A home environment's xlings.toml is the same case: a bare `xlings install` outside a
        // project installs what the environment declares (XT-3).
        bool fromDeclaration { false };
        // Who declared it: "this project" or "this environment" (empty unless fromDeclaration).
        std::string declarer;
        // The shell's environment gives it, not what the project declares (design 2026-12-15 D121): marked
        // `ambient` where it is told.
        bool ambient { false };
        // Where that is, as ordinary output names it: "project <name>" or "subos <name>", never a file.
        std::string place;
    };
    [[nodiscard]] static VersionOrigin version_origin(const std::string& target);

    // INVARIANT: a reader and its writer must resolve to the SAME map.
    //
    // They did not. `workspace_mut()` honored forceGlobalScope_ and
    // `workspace()` did not, so under `-g` a package was written into the
    // home's workspace and looked up in the project's -- present and absent
    // at the same time, depending on which half you asked. `install -g`
    // registered it and `remove -g` reported "not installed in current
    // subos", with the shim plainly on disk.
    //
    // The two bodies are therefore identical on purpose. If one grows a
    // condition, the other has to grow it too.
    [[nodiscard]] static const xvm::Workspace& workspace();
    [[nodiscard]] static xvm::Workspace& workspace_mut();

    // Read access to per-subos installed[] sets, paired with the
    // workspace returned by workspace()/workspace_mut(). Only meaningful
    // for subos-side writes (project manifest path returns an empty
    // installed map since the project file format has no installed).
    // Same invariant as workspace()/workspace_mut() above, same reason.
    [[nodiscard]] static const xvm::WorkspaceInstalled& workspace_installed();
    [[nodiscard]] static xvm::WorkspaceInstalled& workspace_installed_mut();

    // Which packages' config() has already run in the scope this command
    // writes, and at which recipe revision (#632). Keyed
    // "<ns>:<name>@<version>". `install` skips a package's config when the
    // payload is current and this record matches the recipe's revision -- see
    // xim::configured_verdict for the whole predicate. Written only by the
    // installer after a successful config; erased by an uninstall or an unbind
    // in the same scope. Held in memory like installed[] and persisted by
    // save_workspace().
    [[nodiscard]] static std::optional<int> configured_revision(std::string_view identity);
    static void mark_configured(const std::string& identity, int revision);
    static bool forget_configured(std::string_view identity);
    // The scope's `configured` records ("<ns>:<name>@<version>"): what was
    // installed and configured here, the home's own account of it.
    [[nodiscard]] static std::vector<std::string> configured_identities();
    // Every namespace's record of "<name>@<version>" (a manifest binding).
    static bool forget_configured_binding(std::string_view binding);
    // The host facts the scope's configuration of a package was derived from
    // (xpkg `host_facts`): each declared host file and the digest of its
    // contents when config() ran (xim::host_facts). Written with
    // mark_configured, erased with forget_configured; held and saved like it.
    [[nodiscard]] static std::optional<std::map<std::string, std::string>>
        host_facts_record(std::string_view identity);
    [[nodiscard]] static std::map<std::string, std::map<std::string, std::string>> host_facts_records();
    static void mark_host_facts(const std::string& identity,
                                std::map<std::string, std::string> facts);
    // The alias the scope asked for a package by (`node@lts`, design
    // 2026-11-27 §7.3), keyed by canonical name; `update` follows it. An
    // empty alias forgets it -- the package was asked for by a version, or by
    // none (it follows `latest`). Held and saved like `configured`.
    [[nodiscard]] static std::string alias_of(std::string_view package);
    static void mark_alias(const std::string& package, const std::string& alias);
    [[nodiscard]] static bool has_project_config();
    // The project's declaration file: its xlings.toml, or (XT-26) the .xlings.json a person wrote;
    // empty outside a project.
    [[nodiscard]] static const std::filesystem::path& project_declaration();
    // The declaration is a person's .xlings.json, not xlings.toml (XT-26, XT-27).
    [[nodiscard]] static bool project_declaration_legacy();
    // What a program the project does not declare resolves from (D121): the shell's environment (ambient), or nothing.
    [[nodiscard]] static const view::Base& project_base();
    // The project declaration's [envs] as written (design 2026-12-11 §5.7): what `xlings install`
    // takes; a program runs with what the last install took.
    [[nodiscard]] static const nlohmann::json& project_declared_envs();
    // The packages the running command writes into the declaration: until it has, their old declared
    // value does not stand over the version it installs (design 2026-12-15 D118).
    static void set_declaring(std::map<std::string, std::string> pending);
    // The project's `[subos].name`; empty when its declaration has none.
    [[nodiscard]] static const std::string& project_name();
    // The project's variant this command acts on (`ci` for xlings.ci.toml); empty for the default xlings.toml (D123).
    [[nodiscard]] static const std::string& project_variant();
    // `--subos <name>` naming one of this project's SubOSes (`xlings.<name>.toml`): selected, and the project read again
    // as it (D123). True when the name is the project's.
    static bool select_project_variant(std::string_view name);
    // The files the declaration is built on (itself first): what `xlings.toml` or `xlings.<name>.toml` names as bases.
    [[nodiscard]] static const std::vector<std::filesystem::path>& project_files();
    // The format table the scope configures (`[runners]` of xlings.toml, design 2026-12-11 §7.4): a
    // format to `native` or to its runner's package and version; the project's over its
    // environment's over the home's.
    [[nodiscard]] static std::map<std::string, std::string> runners();
    // The platforms packages are taken from here, the first one first (xpkg §4.10): what the scope declares
    // (`[subos] platforms`, the project's, else its environment's), else the machine's own and openkal, without those
    // whose programs nothing starts here. `xlings.core.platforms` has the names.
    [[nodiscard]] static std::vector<std::string> platforms();
    // The order as it is stated; empty where nothing states one.
    [[nodiscard]] static std::vector<std::string> declared_platforms();
    // The same of an environment of the home, by its directory.
    [[nodiscard]] static std::vector<std::string> platforms_of(const std::filesystem::path& environment);
    [[nodiscard]] static std::vector<std::string> declared_platforms_of_(const std::filesystem::path& environment);
    [[nodiscard]] static std::filesystem::path system_environment_();
    // The same where a package of `platform` needs another one: that platform first.
    [[nodiscard]] static std::vector<std::string> platforms_for(std::string_view platform);
    // The same as the rows of a lock name them, for this machine.
    [[nodiscard]] static platforms::Here here();
    // Whether anything starts the programs of a platform here: the system, or a runner that is known.
    [[nodiscard]] static bool starts(std::string_view platform);
    // How the scope binds a version to what it depends on (`[bindings]` of xlings.toml, XT-30):
    // `<package>.<dependency>` to `bound` or `follow`, the project's over its environment's over the home's.
    [[nodiscard]] static std::map<std::string, std::string> bindings();
    // The version the declaration of this command's scope pins `target` to -- the project's, or
    // outside a project the environment's (XT-3, XT-7): a selection of another would not take
    // effect.
    [[nodiscard]] static std::optional<std::string> declared_version(std::string_view target);
    // What the declaration of this command's scope says of a package (`duo`, `intel:duo`): its version or constraint,
    // empty for any. Two packages with a command of one name each have theirs here, where `declared_version` of the
    // command has none (design 2026-12-27 §9.2, D246).
    [[nodiscard]] static std::optional<std::string> declares(std::string_view package);
    // Why the project's xlings.toml could not be read -- its line, the key -- or empty (XT-23,
    // XT-24). A command acting on the project stops with it.
    [[nodiscard]] static const std::string& project_declaration_error();
    // The same, with the parts a diagnostic carries (the line, the nearest name, the code); empty message: none.
    [[nodiscard]] static const view::ReadError& project_declaration_failure();
    // The home environment's xlings.toml this command's scope reads (the one it acts on, or the
    // project's base) when it cannot be used: the file and why (XT-3, XT-24). A command acting on
    // that scope stops with it.
    struct DeclarationError {
        std::filesystem::path file;
        std::string why;
        view::ReadError failure;
    };
    // The home's xlings.toml when it declares the setting `key` (.xlings.json's name: mirror, lang,
    // uiMode, theme, tui, ...): `xlings config` writing it would not take effect (XT-7).
    [[nodiscard]] static std::optional<std::filesystem::path> home_declares(std::string_view key);
    // Why the home's xlings.toml cannot be used, with the file; empty when it can (or is absent).
    [[nodiscard]] static std::optional<DeclarationError> home_declaration_error();
    // Every file the layers of this command's scope are read from: each layer's declaration and
    // its selections, top down (view::chain). What a cache of the scope's answer is stamped with.
    [[nodiscard]] static std::vector<std::filesystem::path> scope_files();
    // `environment`: that home environment's instead (a command's --subos, or -g in a project).
    [[nodiscard]] static std::optional<DeclarationError> environment_declaration_error(
        const std::optional<std::filesystem::path>& environment = std::nullopt);
    // `name` is the subos of the project this command stands in (`_` for an
    // anonymous one): `--subos _` inside a project means the project's subos,
    // as the output's "(subos: _)" says, not a home subos called `_`.
    [[nodiscard]] static bool names_project_subos(std::string_view name);
    // The home subos this command acts on, when it is named and its directory
    // does not exist (`default` excepted: a home's first install makes it).
    [[nodiscard]] static std::optional<std::string> absent_named_subos();

    // Force all version/workspace writes to go to global scope.
    // Used by `install -g` to ensure tools are available outside project context.
    // Recomputes the cached paths: `-g` changes which subos this process acts
    // on, and paths_ is derived from that. Without the recompute the flag was
    // honored by one reader and ignored by another for the rest of the run.
    // Returns what it was, for a caller that restores it.
    static bool set_force_global_scope(bool force);

    // Act on a named subos for the rest of this call, then hand back the
    // previous override so the caller can restore it. Same recompute as the
    // scope flag above and for the same reason: paths_ is derived state, and
    // a setter that does not refresh it is honored by one reader and ignored
    // by the next.
    static std::string set_active_subos_override(std::string name);

    static std::filesystem::path subos_dir(const std::string& name);

    // Where the workspace this scope reads and writes actually lives.
    //
    // ONE implementation of the four-way scope branch (named project subos /
    // anonymous project subos / project state / global). `installer.cpp` used
    // to carry a hand-copied second version of it; two copies of a branch this
    // shape is how the two halves of one scope drift apart.
    //
    // `createDirs` is for the WRITE path, which must materialise the project
    // subos skeleton before saving. Readers pass false.
    [[nodiscard]] static std::filesystem::path
    workspace_config_path(bool createDirs = false);

    [[nodiscard]] static std::filesystem::path global_subos_dir();

    // The subos the home itself records as current (`.xlings.json` `activeSubos`), not the one the
    // shell's environment, a project or an override would pick. What a caller that acts on a home
    // without a shell (libxlings) means by "the current environment".
    [[nodiscard]] static std::string recorded_active_subos();

    [[nodiscard]] static std::filesystem::path global_subos_bin_dir();

    // Kept as a name because ~40 call sites read it, but it is no longer a
    // second implementation -- it is the single resolver, live. See
    // resolve_subos_scope_ for why there is exactly one.
    [[nodiscard]] static std::filesystem::path
    xvm_artifact_subos_dir();

    // The same answer as a value: name and root together, so a caller that
    // needs both cannot pick them from two different resolutions.
    [[nodiscard]] static SubosScope subos_scope();
    // The same as a person names it: `default`, or `project demo`, whose own SubOS has no name (`_`).
    [[nodiscard]] static std::string scope_label();
    // The Luban system this runs inside, by its instance name -- for a user's
    // view too, whose own subos is its own (empty outside a system).
    [[nodiscard]] static std::string system_instance();
    // The SubOS of the home below whose packages a view reads: the instance above where that home has it, else empty,
    // for that home's own answer (home::layers::read_source_snapshot).
    [[nodiscard]] static std::string system_scope();

    static std::vector<std::string> list_subos_names();

    // Save .xlings.json versions section (project-local if project config exists)
    static void save_versions();
    // The home's registrations, replaced and saved whatever scope the command acts on; under the home's lock.
    static void save_home_versions(xvm::VersionDB versions);

    // Which xlings set this home up.
    //
    // Always the HOME config, never a project one: this describes the
    // installed client, not a workspace. Historically only `self install`
    // wrote it (xself/install.cppm), so `self update` -- which installs
    // xlings@latest as an ordinary package -- left it reading the previous
    // version forever. The field is what tells a user their packages predate
    // their client, so a stale one is worse than none.
    [[nodiscard]] static std::string recorded_client_version();

    // The home's upgrade record (xself::upgrade): `{from, to, at, pending}`,
    // written once per client version by the first command it runs. Empty
    // object when there is none or the file cannot be read.
    [[nodiscard]] static nlohmann::json recorded_upgrade();
    static std::expected<void, std::string> record_upgrade(const nlohmann::json& record);

    // Read-modify-write of the single field, deliberately: the file also
    // holds the xvm versions DB and the user's config, and this is called
    // from a command that has not necessarily loaded either.
    //
    // Returns the write failure rather than throwing it. The home can sit on
    // a read-only mount or in a sandbox, and the atomic writer signals that
    // by throwing -- which, from `self doctor --fix`, used to reach no
    // handler at all and abort the process with SIGABRT after the report had
    // already been printed (issue #583). Stamping is bookkeeping: failing it
    // is worth a line, never the run. The caller prints that line, so
    // "stamped" and "could not stamp" stay distinguishable -- an empty catch
    // here would trade a crash for a silence.
    [[nodiscard]] static std::expected<void, std::string>
    record_client_version(const std::string& version);

    // Which xlings last confirmed this home's registrations are readable in
    // the format the running client expects.
    //
    // Distinct from `recorded_client_version`, which moves on every `self
    // install`/upgrade whether or not anything was checked. This one moves
    // only when `self doctor --fix` converges (see doctor.cpp's stamp site),
    // so the gap between the two names exactly the home a migration nudge
    // should still apply to: set up by a newer client than the last one that
    // actually looked.
    [[nodiscard]] static std::string recorded_verified_version();

    // Same shape as `record_client_version`: read-modify-write of the single
    // "verifiedBy" field, refusing to overwrite a document it cannot parse,
    // and returning the write failure rather than throwing it.
    [[nodiscard]] static std::expected<void, std::string>
    record_verified_version(const std::string& version);

    // Save current subos workspace (project-local if project config exists)
    static void save_workspace();
    // The same, of what the configuration of one package (`xim:glib`) left alone.
    static void save_configured(const std::string& package);

};

} // namespace xlings
