# libxlings interface inventory

<!-- Generated from the exported module interface units of libxlings/src/libxlings; do not edit by hand.
     Regenerate with: python3 tools/gen_libxlings_interface.py --write -->

`api_level` 1. Features: `events`, `package_ref`, `home_open`, `layout`, `index_sync`, `index_stage`, `index_find`, `payload_status`, `install_plan`, `versions`, `remove_plan`, `installed_list`, `network_trust`, `home_door`, `worker`, `network_check`, `index_adopt`, `index_mirror`, `index_status`, `store_collect`, `store_upstreams`, `store_bundle`, `environment_info`, `runtime_pin`, `home_create`, `home_upgrade`, `scope_project`, `home_runner_entry`, `index_repos`, `home_status`, `call_variables`, `install_keep_selection`, `install_declared`, `home_create_bundle`, `store_fetch`, `install_stages`, `network_trust_roots`, `platforms`.

The explanation of the interface, its rules and its errors is [libxlings](../specs/libxlings.md). This inventory lists what each public module exports; a name that is not here is not public.

| Module | What it is for |
|---|---|
| `libxlings.version` | What a program using libxlings asks before it relies on anything else: which contract it is linked against and what that contract has. |
| `libxlings.environment` | What one environment of a home is for the programs run in it, and the runtime the home pins. |
| `libxlings.events` | The words every operation of libxlings speaks in: how it answers, what it says while it runs, how it is asked to stop. |
| `libxlings.home` | The place xlings keeps its state: a home, the environments in it, and the scope an operation acts on. |
| `libxlings.index` | What the indexes know: which packages exist, what each is, and bringing the home's copy of the indexes up to date. |
| `libxlings.install` | Putting packages into a scope: what an install would do, and doing it. |
| `libxlings.installed` | What a scope has opted into: the packages installed in it and the programs each provides. |
| `libxlings.layout` | Where a package's payload is in a store, and whose payload a directory is: the store's layout as pure functions of paths and names. |
| `libxlings.network` | The network as a home reaches it: what this process trusts, the endpoints the home's indexes are reached at, and one small request to one of them. |
| `libxlings.package` | What a package is called: `[namespace:]name[@version]`, the same text a person types after `xlings install`, and the platform a release of it is for. |
| `libxlings.remove` | Taking packages out of a scope. |
| `libxlings.resolve` | What a package reference means on this machine, without installing anything: which package and version it resolves to, where its payload is, and whether that payload is there, whole and current. |
| `libxlings.store` | The home's store as a whole: collecting what nothing holds, the upstream homes it borrows payloads from and the copies it holds of theirs, and a directory that carries what an install needs to a machine without a network. |
| `libxlings.versions` | The versions of one program installed in a scope, and which of them serves. |
| `libxlings.worker` | The program that links libxlings is also the worker a package's hooks run in, held to what they are for (design 2026-12-31 D334), or to an environment's policy. |
| `libxlings` | the whole surface: re-exports every module above |

## `libxlings.version`

What a program using libxlings asks before it relies on anything else: which contract it is linked against and what that contract has. Constants, so the question is answered at compile time and by `if constexpr`; no handshake is needed.

| Name | Kind | Declaration | |
|---|---|---|---|
| `api_level` | constant | `inline constexpr int api_level = 1` | The contract's level. |
| `features` | constant | `inline constexpr std::array<std::string_view, 38> features{ "events", "package_ref", "home_open", "layout", "index_sync", "index_stage", "index_find", "payload_status", "install_plan", "versions", "remove_plan", "installed_list", "network_trust", "home_door", "worker", "network_check", "index_adopt", "index_mirror", "index_status", "store_collect", "store_upstreams", "store_bundle", "environment_info", "runtime_pin", "home_create", "home_upgrade", "scope_project", "home_runner_entry", "index_repos", "home_status", "call_variables", "install_keep_selection", "install_declared", "home_create_bundle", "store_fetch", "install_stages", "network_trust_roots", "platforms", }` | What this level offers beyond the names every level has: one word per capability a caller may need to test for, stable once published. |
| `has_feature` | function | `[[nodiscard]] constexpr bool has_feature(std::string_view name)` |  |
| `release` | function | `[[nodiscard]] std::string_view release()` | The xlings release this library is part of (`YYYY.M.D.N`). |

## `libxlings.environment`

What one environment of a home is for the programs run in it, and the runtime the home pins. A program that starts tools of an environment composes their environment from this; it never reads the environment's state files.

| Name | Kind | Declaration | |
|---|---|---|---|
| `environment::Declaration` | struct | `struct Declaration` | One variable a package declares for the programs run in the environment. |
| `environment::Declaration::variable` | member | `std::string variable` |  |
| `environment::Declaration::op` | member | `std::string op` | "set" or "prepend" |
| `environment::Declaration::value` | member | `std::string value` | may name the environment's own directory |
| `environment::Declarer` | struct | `struct Declarer` | The declarations of one installed package, by its binding (`name@version`). |
| `environment::Declarer::binding` | member | `std::string binding` |  |
| `environment::Declarer::declarations` | member | `std::vector<Declaration> declarations` |  |
| `environment::Info` | struct | `struct Info` |  |
| `environment::Info::environment` | member | `std::string environment` | its name |
| `environment::Info::dir` | member | `std::filesystem::path dir` | its root: what a build targets as its sysroot |
| `environment::Info::bin` | member | `std::filesystem::path bin` | the programs it provides |
| `environment::Info::runtime` | member | `std::string runtime` | the libc it is bound to ("glibc@2.44.3"); empty: none stated |
| `environment::Info::variables` | member | `std::vector<Declarer> variables` |  |
| `environment::Info::description` | member | `std::string description` | the environment's whole description (the record's `description`, JSON text) |
| `environment::Info::note` | member | `std::string note` | why it does not describe itself; empty when it does |
| `environment::Info::platforms` | member | `std::vector<std::string> platforms {}` | What its packages are taken from, the first one first: what it declares, else the system's own platform and openkal, without those whose programs nothing starts here. |
| `environment::info` | function | `[[nodiscard]] Result<Info> info(const Scope& scope, const Call& call = {})` | The scope's environment as the programs run in it see it. |
| `environment::Standing` | struct | `struct Standing` | Where a program stands, in the values it was started with: the library reads no variable itself. |
| `environment::Standing::home` | member | `std::filesystem::path home` | the home its commands act on (`XLINGS_HOME`); empty: none |
| `environment::Standing::active` | member | `std::string active` | the environment its shell is in (`XLINGS_ACTIVE_SUBOS`); empty: the home's current one |
| `environment::Standing::project` | member | `std::filesystem::path project` | the directory of a project's `xlings.toml`; empty: none |
| `environment::declared_platforms` | function | `[[nodiscard]] std::vector<std::string> declared_platforms(const Standing& at)` | The order of platforms packages are taken from there, where a declaration states one: the nearest of the project's, the environment's and the Luban system's. |
| `environment::Runtime` | struct | `struct Runtime` | One family's runtime in force after a pin. |
| `environment::Runtime::tag` | member | `std::string tag` | linux-x86_64-glibc |
| `environment::Runtime::package` | member | `std::string package` |  |
| `environment::Runtime::version` | member | `std::string version` |  |
| `environment::pin_runtime` | function | `[[nodiscard]] Result<std::vector<Runtime>> pin_runtime(const Scope& scope, std::string_view runtime, const Call& call = {})` | Pins the home's runtime of a family (`glibc@2.44.3`; `glibc@latest`: the newest installed); the version must be installed (`libxlings.invalid_input` says how to install it). |

## `libxlings.events`

The words every operation of libxlings speaks in: how it answers, what it says while it runs, how it is asked to stop. An operation returns a value or a `Problem`; it prints nothing, asks nothing and exits nothing.

| Name | Kind | Declaration | |
|---|---|---|---|
| `Problem` | alias | `using Problem = luban::diag::Diagnostic` | One problem, one object: a stable code, one line, the facts, and what to run next. |
| `Result` | alias | `template <class T> using Result = std::expected<T, Problem>` |  |
| `Event` | alias | `using Event = xlings::Event` | What an operation says while it runs: progress, log lines, facts, problems, the end. |
| `ProgressEvent` | alias | `using ProgressEvent = xlings::ProgressEvent` | a phase and how far it is (0.0 to 1.0) |
| `LogEvent` | alias | `using LogEvent = xlings::LogEvent` | a line the operation would have printed |
| `LogLevel` | alias | `using LogLevel = xlings::LogLevel` |  |
| `DataEvent` | alias | `using DataEvent = xlings::DataEvent` | a fact, by kind, as JSON text (the records of the machine interface) |
| `ErrorEvent` | alias | `using ErrorEvent = xlings::ErrorEvent` | the error that ended the operation, as the interface carries it |
| `PromptEvent` | alias | `using PromptEvent = xlings::PromptEvent` | a question; never asked here: an operation takes the answer it needs as a parameter |
| `CompletedEvent` | alias | `using CompletedEvent = xlings::CompletedEvent` |  |
| `ErrorCode` | alias | `using ErrorCode = xlings::ErrorCode` |  |
| `to_wire_string` | member | `using xlings::to_wire_string` | An error's code as the machine interface writes it (`E_NOT_FOUND`, ...): a program that reads both transports compares one spelling. |
| `Observer` | alias | `using Observer = std::function<void(const Event&)>` | Called for each event as it happens, one at a time (an event of work on a thread of the operation's own is heard on that thread); an empty observer hears nothing. |
| `Cancel` | alias | `using Cancel = luban::runtime::CancellationToken` | A request to stop, asked between steps; an operation that stops returns `libxlings.cancelled`. |
| `Variable` | alias | `using Variable = std::pair<std::string, std::optional<std::string>>` | A variable a call states: a value sets it, none removes it. |
| `Call` | struct | `struct Call` | What every operation takes last: who hears it, who may stop it, and the variables of its programs. |
| `Call::observer` | member | `Observer observer` |  |
| `Call::cancel` | member | `Cancel* cancel{nullptr}` |  |
| `Call::variables` | member | `std::vector<Variable> variables` | What the programs the operation starts, and its recipes' hooks (`os.getenv`), receive on top of what the library states for them, for this call (design 2026-12-18 D7): a program that links the library states here what it would give the xlings program it starts, and its own environment is not changed. |

## `libxlings.home`

The place xlings keeps its state: a home, the environments in it, and the scope an operation acts on. A home is opened once; every operation then takes the scope it works in. One process holds one home (the core keeps its paths and its version database per process): a second `Home::open` of another path is `libxlings.home_busy`, never a silent mix.

| Name | Kind | Declaration | |
|---|---|---|---|
| `Layout` | struct | `struct Layout` | Where things are, as absolute paths. |
| `Layout::root` | member | `std::filesystem::path root` | the home |
| `Layout::data` | member | `std::filesystem::path data` | shared by every environment |
| `Layout::store` | member | `std::filesystem::path store` | the default payload store: <data>/xpkgs |
| `Layout::stores` | member | `std::vector<std::filesystem::path> stores` | every store this home reads, `store` included |
| `Layout::index_dirs` | member | `std::vector<std::filesystem::path> index_dirs` | each configured index's checkout |
| `Layout::environments` | member | `std::filesystem::path environments` | <root>/subos: one directory per environment |
| `Scope` | struct | `struct Scope` | Where an operation acts: a home and one of its environments (a SubOS). |
| `Scope::home` | member | `std::filesystem::path home` | the home's root, as `Home::open` returned it |
| `Scope::environment` | member | `std::string environment` | the environment's name; empty: the one the home records as current |
| `Scope::project` | member | `std::filesystem::path project` | A project scope (Home::project): the declaration (`xlings.toml`, or a variant `xlings.<name>.toml`) whose SubOS the scope is, and its state directory (empty: the canonical `.xlings` beside the declaration). |
| `Scope::state` | member | `std::filesystem::path state` |  |
| `Change` | struct | `struct Change` | What a write of a scope reports: for each package asked, whether it is in the store, whether the scope has it, and whether the scope as a whole is as asked. |
| `Change::Target` | struct | `struct Target` |  |
| `Change::Target::package` | member | `PackageRef package` |  |
| `Change::Target::in_store` | member | `std::optional<bool> in_store` |  |
| `Change::Target::registered` | member | `std::optional<bool> registered` |  |
| `Change::satisfied` | member | `bool satisfied{false}` |  |
| `Change::targets` | member | `std::vector<Target> targets` |  |
| `OpenOptions` | struct | `struct OpenOptions` | What opening a home is told, as values: the library reads nothing of the process to fill them. |
| `OpenOptions::door` | member | `std::optional<std::filesystem::path> door` | The host door of a program that runs as an image: the native program that answers the host's questions and starts a fenced hook's worker (libxlings.worker) inside its fence. |
| `IndexSource` | struct | `struct IndexSource` | One index a home reads: its name, its URL (a git URL, an artifact base, or a directory), and where its data and the payloads it serves live (empty: the home's own). |
| `IndexSource::name` | member | `std::string name` |  |
| `IndexSource::url` | member | `std::string url` |  |
| `IndexSource::dir` | member | `std::filesystem::path dir` |  |
| `IndexSource::store` | member | `std::filesystem::path store` |  |
| `IndexSource::source` | member | `std::string source` | "", "auto", "artifact" or "git" |
| `IndexSource::artifact` | member | `std::vector<std::pair<std::string, std::string>> artifact` | region ("GLOBAL", "CN") -> the published index's base |
| `CreateOptions` | struct | `struct CreateOptions` | What a home is made with, as values. |
| `CreateOptions::indexes` | member | `std::vector<IndexSource> indexes` | the indexes the home reads, in order; empty: its own default |
| `CreateOptions::mirror` | member | `std::string mirror` | the region it downloads from; empty: its default |
| `CreateOptions::door` | member | `std::optional<std::filesystem::path> door` | as OpenOptions::door |
| `CreateOptions::runner` | member | `std::filesystem::path runner` | The home's entry is this runner (an okrun): each program an environment provides is a link to it with a launch record beside it, and the home has no xlings program among its names. |
| `CreateOptions::bundle` | member | `std::filesystem::path bundle` | A directory `store::download` wrote: the home is made from its index snapshots and archives, as an install given it is (Options::bundle). |
| `Finding` | struct | `struct Finding` | A finding of the binding state `xlings self doctor` inspects. |
| `Finding::code` | member | `std::string code` |  |
| `Finding::broken` | member | `bool broken{false}` | false: a notice |
| `Finding::environment` | member | `std::string environment` |  |
| `Finding::target` | member | `std::string target` |  |
| `Finding::version` | member | `std::string version` |  |
| `Finding::summary` | member | `std::string summary` |  |
| `Finding::hint` | member | `std::string hint` | the command that repairs it, when there is one |
| `Home` | class | `class Home` | An opened home: its facts and the scopes in it. |
| `Home::open` | function | `[[nodiscard]] static Result<Home> open(const std::filesystem::path& root, const OpenOptions& options = {})` | Opens the home at `root` (the raw home: its locator is followed). |
| `Home::create` | function | `[[nodiscard]] static Result<Home> create(const std::filesystem::path& root, const CreateOptions& options = {}, const Call& call = {})` | Makes a home at `root` and opens it; a home that is there already is brought to the current format (what `xlings self init` does to an older one) and keeps its packages. |
| `Home::layout` | function | `[[nodiscard]] const Layout& layout() const` |  |
| `Home::root` | function | `[[nodiscard]] const std::filesystem::path& root() const` |  |
| `Home::environments` | function | `[[nodiscard]] Result<std::vector<std::string>> environments() const` | The environments of this home, by name. |
| `Home::current_environment` | function | `[[nodiscard]] std::string current_environment() const` | The one the home has current. |
| `Home::scope` | function | `[[nodiscard]] Result<Scope> scope(std::string environment = {}) const` | A scope in this home. |
| `Home::project` | function | `[[nodiscard]] Result<Scope> project(const std::filesystem::path& declaration, const std::filesystem::path& state = {}) const` | The scope of a project: the SubOS `declaration` declares, its state in `state` (empty: the canonical `.xlings` beside the declaration; a program that keeps it elsewhere names it). |
| `Home::status` | function | `[[nodiscard]] Result<std::vector<Finding>> status(const Scope& scope, const Call& call = {}) const` | The binding state of the scope's environment and of the home's other environments, as `xlings self doctor` inspects it: read-only. |

## `libxlings.index`

What the indexes know: which packages exist, what each is, and bringing the home's copy of the indexes up to date. Searching and describing read what is on disk; only `sync` and `stage` use the network.

| Name | Kind | Declaration | |
|---|---|---|---|
| `index::Package` | struct | `struct Package` | What the index says of one package. |
| `index::Package::ref` | member | `PackageRef ref` | as the index names it; the version is the newest this machine can use |
| `index::Package::index` | member | `std::string index` | the index it resolves in |
| `index::Package::description` | member | `std::string description` |  |
| `index::Package::status` | member | `std::string status` | "dev", "stable" or "deprecated" |
| `index::Package::categories` | member | `std::vector<std::string> categories` |  |
| `index::Package::keywords` | member | `std::vector<std::string> keywords` |  |
| `index::Package::archs` | member | `std::vector<std::string> archs` |  |
| `index::Package::versions` | member | `std::vector<std::string> versions` | concrete versions of the platform, newest first (describe only) |
| `index::find` | function | `[[nodiscard]] Result<std::vector<Package>> find(const Scope& scope, std::string_view keyword, std::string_view category = {}, const Call& call = {})` | Packages whose name, description or keywords hold `keyword` (empty: every package), optionally of one category. |
| `index::describe` | function | `[[nodiscard]] Result<Package> describe(const Scope& scope, const PackageRef& package, std::string_view platform = {}, const Call& call = {})` | One package: what it is and the versions the index has. |
| `index::Synced` | struct | `struct Synced` | What one configured index did in a sync. |
| `index::Synced::name` | member | `std::string name` |  |
| `index::Synced::state` | member | `std::string state` | "updated", "unchanged", "skipped" or "failed" |
| `index::Synced::from` | member | `std::string from` | revision before and after |
| `index::Synced::to` | member | `std::string to` |  |
| `index::Synced::bytes` | member | `std::uint64_t bytes{}` |  |
| `index::Synced::reason` | member | `std::string reason` | why it was skipped or failed |
| `index::SyncReport` | struct | `struct SyncReport` | What a sync did: each configured index, and whether the check was skipped as recent. |
| `index::SyncReport::indexes` | member | `std::vector<Synced> indexes` |  |
| `index::SyncReport::fresh` | member | `bool fresh{false}` | true: nothing was asked, the last check is recent enough |
| `index::SyncReport::checked_seconds_ago` | member | `std::int64_t checked_seconds_ago{}` |  |
| `index::SyncReport::complete` | member | `bool complete{true}` | Every index that was asked for is up to date: the main one and each one the home or the client configured. |
| `index::SyncReport::ok` | function | `[[nodiscard]] bool ok() const` | no index failed |
| `index::sync` | function | `[[nodiscard]] Result<SyncReport> sync(const Scope& scope, const Call& call = {})` | Brings every configured index of the home up to date. |
| `index::stage` | function | `[[nodiscard]] Result<std::filesystem::path> stage(const Scope& scope, std::string_view name, const std::filesystem::path& dest, const Call& call = {})` | Fetches one configured index into `dest` (a directory the caller owns; the home's own copy is not touched), so a caller can check it and put it in place itself. |
| `index::Adopted` | struct | `struct Adopted` | What taking a snapshot as an index's copy did. |
| `index::Adopted::name` | member | `std::string name` |  |
| `index::Adopted::dir` | member | `std::filesystem::path dir` | the copy's place |
| `index::Adopted::placed` | member | `bool placed{false}` | false: the copy in place was kept |
| `index::Adopted::reason` | member | `std::string reason` | why it was kept: a git checkout, a copy the home did not place |
| `index::adopt` | function | `[[nodiscard]] Result<Adopted> adopt(const Scope& scope, std::string_view name, const std::filesystem::path& snapshot, const Call& call = {})` | Takes `snapshot` (one index's files, as a staging or `xlings download --with-index` writes them) as the home's copy of the configured index `name`, exchanged in one step. |
| `index::mirror` | function | `[[nodiscard]] Result<std::string> mirror(const Scope& scope, const Call& call = {})` | The region the home downloads from ("GLOBAL", "CN", or a name its configuration gives). |
| `index::set_mirror` | function | `[[nodiscard]] Result<bool> set_mirror(const Scope& scope, std::string_view mirror, const Call& call = {})` | Sets the home's mirror; returns whether the configuration changed. |
| `index::Copy` | struct | `struct Copy` | One configured index as it is on disk. |
| `index::Copy::name` | member | `std::string name` |  |
| `index::Copy::dir` | member | `std::filesystem::path dir` |  |
| `index::Copy::present` | member | `bool present{false}` |  |
| `index::Copy::revision` | member | `std::string revision` | the published snapshot's version; empty for a git copy |
| `index::Status` | struct | `struct Status` | The indexes as they are and when the home last asked about them: one check asks every index. |
| `index::Status::indexes` | member | `std::vector<Copy> indexes` |  |
| `index::Status::checked_seconds_ago` | member | `std::optional<std::int64_t> checked_seconds_ago` | none: never checked |
| `index::Status::fresh` | member | `bool fresh{false}` | checked within the ttl asked |
| `index::status` | function | `[[nodiscard]] Result<Status> status(const Scope& scope, std::chrono::seconds ttl, const Call& call = {})` | The scope's indexes and their freshness against `ttl`. |
| `index::Repo` | struct | `struct Repo` | One configured index as the home's configuration states it. |
| `index::Repo::name` | member | `std::string name` |  |
| `index::Repo::url` | member | `std::string url` |  |
| `index::Repo::scope` | member | `std::string scope` | "global" or "project" |
| `index::Repo::artifact` | member | `std::vector<std::pair<std::string, std::string>> artifact` | region -> base, in the order tried |
| `index::repos` | function | `[[nodiscard]] Result<std::vector<Repo>> repos(const Scope& scope, const Call& call = {})` | The indexes the scope reads: the home's, and a project's own when the scope is a project's. |
| `index::add_repo` | function | `[[nodiscard]] Result<bool> add_repo(const Scope& scope, std::string_view name, std::string_view url, const Call& call = {})` | Adds the index `name` at `url` to the home's configuration, or gives an existing one that URL; returns whether it existed. |
| `index::remove_repo` | function | `[[nodiscard]] Result<void> remove_repo(const Scope& scope, std::string_view name, const Call& call = {})` | Removes the index `name` from the home's configuration; one it does not have is `libxlings.not_found`. |

## `libxlings.install`

Putting packages into a scope: what an install would do, and doing it. The plan is a value a caller may show, store or send; applying it asks nothing (the caller already decided).

| Name | Kind | Declaration | |
|---|---|---|---|
| `install::Options` | struct | `struct Options` | What an install may be asked beyond the packages. |
| `install::Options::activate` | member | `bool activate{false}` | make an installed version the active one even when another is |
| `install::Options::reconfigure` | member | `bool reconfigure{false}` | run each package's configuration again, even where it is current |
| `install::Options::keep_selection` | member | `bool keep_selection{false}` | Select no version in the scope, not even the first of a program: the payload, its version record and its configuration only, used by its path (feature `install_keep_selection`; mcpp's scope). |
| `install::Options::bundle` | member | `std::filesystem::path bundle` | A directory `store::download` wrote: its archives are taken before any other source and its index snapshots resolve the request, for this call only (feature `store_bundle`). |
| `install::Step` | struct | `struct Step` | One package the install would put in place, dependencies included. |
| `install::Step::package` | member | `PackageRef package` | namespace, name and version, all stated |
| `install::Step::note` | member | `std::string note` | why it is done again, when it is ("reinstall: recipe revision 1, installed revision 0"); else empty |
| `install::Step::revision` | member | `int revision{}` | the packaging revision the recipe declares |
| `install::Plan` | struct | `struct Plan` | What an install would do, as a value: the request and the steps it resolves to. |
| `install::Plan::requested` | member | `std::vector<PackageRef> requested` | what was asked |
| `install::Plan::steps` | member | `std::vector<Step> steps` | in install order; empty when everything asked is in place |
| `install::Plan::options` | member | `Options options` |  |
| `install::Plan::empty` | function | `[[nodiscard]] bool empty() const` |  |
| `install::plan` | function | `[[nodiscard]] Result<Plan> plan(const Scope& scope, std::span<const PackageRef> packages, const Options& options = {}, const Call& call = {})` | What installing `packages` into `scope` would do. |
| `install::apply` | function | `[[nodiscard]] Result<Change> apply(const Scope& scope, const Plan& plan, const Call& call = {})` | Does what the plan names. |
| `install::declared` | function | `[[nodiscard]] Result<Change> declared(const Scope& scope, const Options& options = {}, const Call& call = {})` | Makes a project scope (Home::project) what its declaration asks on this machine, as `xlings install` with no package does: the packages it and the files it is built on declare, resolved with the versions their locks keep first; its [envs] and [policy] taken into the scope's state. |

## `libxlings.installed`

What a scope has opted into: the packages installed in it and the programs each provides.

| Name | Kind | Declaration | |
|---|---|---|---|
| `installed::Package` | struct | `struct Package` | A package a scope has opted into. |
| `installed::Package::ref` | member | `PackageRef ref` | namespace, name and version, all stated |
| `installed::Package::programs` | member | `std::vector<std::string> programs` | the programs it provides |
| `installed::Package::environment` | member | `std::string environment` | the environment holding it |
| `installed::Package::active` | member | `bool active{false}` | it provides a program this scope runs (set only for a package with programs) |
| `installed::Package::degraded` | member | `bool degraded{false}` | installed, but its payload is not whole |
| `installed::Package::from_system` | member | `bool from_system{false}` | the system's, seen through this scope |
| `installed::Package::dir` | member | `std::filesystem::path dir {}` | its payload; empty where there is none. This and what follows: feature `platforms` |
| `installed::Package::start` | member | `std::map<std::string, std::vector<std::string>> start {}` | What starts each program here: its words, the program's own arguments after them (an image's are its runner's). |
| `installed::Listing` | struct | `struct Listing` | The packages of one scope. |
| `installed::Listing::environment` | member | `std::string environment` |  |
| `installed::Listing::packages` | member | `std::vector<Package> packages` |  |
| `installed::list` | function | `[[nodiscard]] Result<Listing> list(const Scope& scope, std::string_view filter = {}, const Call& call = {})` | The packages of `scope`, those whose name holds `filter` (empty: all). |

## `libxlings.layout`

Where a package's payload is in a store, and whose payload a directory is: the store's layout as pure functions of paths and names. Nothing is read from a home and nothing is opened, so a program that holds only a path (a build cache, a project file) asks the same questions as the package manager. <store>/<namespace>-x-<name>/<version>     a payload (a package without namespace: <name>); one for another platform than the system's own: <version>+<platform>

| Name | Kind | Declaration | |
|---|---|---|---|
| `layout::store_name` | function | `[[nodiscard]] std::string store_name(const PackageRef& package)` | The directory name a package has in a store. |
| `layout::payload_dir` | function | `[[nodiscard]] std::filesystem::path payload_dir(const std::filesystem::path& store, const PackageRef& package)` | Where `package` (its version stated) has its payload in `store`. |
| `layout::payload_of` | function | `[[nodiscard]] std::optional<PackageRef> payload_of(std::string_view dir)` | Whose payload `dir` is, by where it lies: the two components after the last `xpkgs`, `<store name>/<version>`, or a path inside the payload. |
| `layout::Entry` | struct | `struct Entry` | One payload found in a store. |
| `layout::Entry::package` | member | `PackageRef package` |  |
| `layout::Entry::dir` | member | `std::filesystem::path dir` |  |
| `layout::entries` | function | `[[nodiscard]] std::expected<std::vector<Entry>, std::string> entries(const std::filesystem::path& store)` | Every payload directory of `store` (a directory that is empty is not one), by name then version. |

## `libxlings.network`

The network as a home reaches it: what this process trusts, the endpoints the home's indexes are reached at, and one small request to one of them. The policy of a check (which endpoints, in what time, what counts as reachable) is the caller's; these are its two reads.

| Name | Kind | Declaration | |
|---|---|---|---|
| `network::Endpoint` | struct | `struct Endpoint` | One endpoint of a configured index (the record `network_endpoints`). |
| `network::Endpoint::resource` | member | `std::string resource` | the index it serves |
| `network::Endpoint::region` | member | `std::string region` | "GLOBAL", "CN", or "configured" for a git index's own URL |
| `network::Endpoint::url` | member | `std::string url` |  |
| `network::endpoints` | function | `[[nodiscard]] Result<std::vector<Endpoint>> endpoints(const Scope& scope, const Call& call = {})` | Where the scope's indexes are reached, one row per distinct URL. |
| `network::Probe` | struct | `struct Probe` | What one small request found (the record `network_probe`). |
| `network::Probe::host` | member | `std::string host` |  |
| `network::Probe::status` | member | `std::string status` | "reachable", "timeout", "http", "connect" or "local" |
| `network::Probe::http_status` | member | `int http_status{}` |  |
| `network::Probe::elapsed_seconds` | member | `double elapsed_seconds{}` |  |
| `network::Probe::proxy` | member | `bool proxy{false}` | the request went through a proxy |
| `network::Probe::reachable` | member | `bool reachable{false}` |  |
| `network::probe` | function | `[[nodiscard]] Result<Probe> probe(const Scope& scope, std::string_view url, std::chrono::milliseconds socket_timeout = std::chrono::seconds(2), const Call& call = {})` | One small GET of `url` through the download transport, each socket wait bounded by `socket_timeout` (1 ms to 3 s; outside is `libxlings.invalid_input`). |
| `network::set_trust_adopter` | function | `void set_trust_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt)` | How this program takes the home's trust roots. |
| `network::TrustRoots` | struct | `struct TrustRoots` | A bundle the program carries: its PEM text and the date it was published. |
| `network::TrustRoots::pem` | member | `std::string_view pem` |  |
| `network::TrustRoots::date` | member | `std::string_view date` |  |
| `network::set_trust_roots` | function | `void set_trust_roots(TrustRoots roots)` | The program's own trust roots, the last that are asked: where neither the system nor the home's `ca-certificates` package has any, they are written to `<home>/data/trust/cacert.pem` and given to the adopter as the home's bundle is. |

## `libxlings.package`

What a package is called: `[namespace:]name[@version]`, the same text a person types after `xlings install`, and the platform a release of it is for. A value; nothing here reads the index.

| Name | Kind | Declaration | |
|---|---|---|---|
| `PackageRef` | struct | `struct PackageRef` | A package as a person or a program names it. |
| `PackageRef::ns` | member | `std::string ns` | the index namespace; empty: whichever index offers the name |
| `PackageRef::name` | member | `std::string name` |  |
| `PackageRef::version` | member | `std::string version` | empty: the newest the index offers |
| `PackageRef::platform` | member | `std::string platform {}` | The platform it is a release for (`openkal`, or a system: `linux`, `macosx`, `windows`); empty: by the order of the scope in a request, and the system's own of what is installed. |
| `PackageRef::operator==` | function | `bool operator==(const PackageRef&) const` |  |
| `PackageRef::text` | function | `[[nodiscard]] std::string text() const` | `ns:name@version`, each part only when present, and `+platform` after the version where it is stated. |
| `PackageRef::coordinate` | function | `[[nodiscard]] std::string coordinate() const` | `ns:name` or `name`. |
| `parse_package_ref` | function | `[[nodiscard]] Result<PackageRef> parse_package_ref(std::string_view text)` | `[ns:]name[@version[+platform]]`. |

## `libxlings.remove`

Taking packages out of a scope. What goes is decided first, as a value with its reasons; applying it asks nothing. A version a dependent is bound to is in use and stays (design 2026-12-14 D103); the plan says who it is bound by.

| Name | Kind | Declaration | |
|---|---|---|---|
| `remove::Selection` | struct | `struct Selection` | Which versions of one package. |
| `remove::Selection::package` | member | `std::string package` | the package's name, with or without its namespace; no version |
| `remove::Selection::older_than` | member | `std::string older_than` | empty: every version nothing uses; else those strictly older than this one |
| `remove::Going` | struct | `struct Going` | One version a plan removes. |
| `remove::Going::package` | member | `PackageRef package` | namespace, name and version, all stated |
| `remove::Going::dir` | member | `std::filesystem::path dir` | its payload |
| `remove::Going::bytes` | member | `std::uint64_t bytes{}` |  |
| `remove::Going::files` | member | `std::uint64_t files{}` |  |
| `remove::Going::environments` | member | `std::vector<std::string> environments` | every environment of the home it is installed in |
| `remove::Keeping` | struct | `struct Keeping` | One version a plan keeps, and why. |
| `remove::Keeping::version` | member | `std::string version` |  |
| `remove::Keeping::reason` | member | `std::string reason` | active in an environment or a known project, the running program, bound by a dependent, unreadable record |
| `remove::Plan` | struct | `struct Plan` | What a removal would do, as a value: what goes, what stays and why, what it frees. |
| `remove::Plan::selection` | member | `Selection selection` |  |
| `remove::Plan::package` | member | `std::string package` | the package, as the index names it, without index |
| `remove::Plan::removing` | member | `std::vector<Going> removing` |  |
| `remove::Plan::keeping` | member | `std::vector<Keeping> keeping` |  |
| `remove::Plan::missing_projects` | member | `std::vector<std::string> missing_projects` | known projects whose directory is gone (the library forgets none) |
| `remove::Plan::nothing_installed` | member | `bool nothing_installed{false}` | no version of the package, or none older, is installed |
| `remove::Plan::bytes` | member | `std::uint64_t bytes{}` | what `removing` frees |
| `remove::Plan::empty` | function | `[[nodiscard]] bool empty() const` |  |
| `remove::plan` | function | `[[nodiscard]] Result<Plan> plan(const Scope& scope, const Selection& selection, const Call& call = {})` | What `selection` would remove and what it keeps. |
| `remove::apply` | function | `[[nodiscard]] Result<void> apply(const Scope& scope, const Plan& plan, const Call& call = {})` | Removes what the plan names, in every environment each version is installed in. |
| `remove::ExactOptions` | struct | `struct ExactOptions` |  |
| `remove::ExactOptions::force` | member | `bool force{false}` | remove although a dependent is bound to it |
| `remove::exact` | function | `[[nodiscard]] Result<Change> exact(const Scope& scope, const PackageRef& package, const ExactOptions& options = {}, const Call& call = {})` | One named version, in this scope. |

## `libxlings.resolve`

What a package reference means on this machine, without installing anything: which package and version it resolves to, where its payload is, and whether that payload is there, whole and current. Reads the index copy on disk; fetches nothing.

| Name | Kind | Declaration | |
|---|---|---|---|
| `resolve::Origin` | enum | `enum class Origin { absent, local, upstream, };` |  |
| `resolve::Payload` | struct | `struct Payload` | What one reference resolved to and what its payload is here. |
| `resolve::Payload::request` | member | `PackageRef request` | as asked |
| `resolve::Payload::package` | member | `std::optional<PackageRef> package` | as resolved; empty when the reference did not resolve |
| `resolve::Payload::unresolved` | member | `std::string unresolved` | why it did not resolve (set exactly when `package` is empty) |
| `resolve::Payload::dir` | member | `std::filesystem::path dir` | where its payload is, or would be |
| `resolve::Payload::origin` | member | `Origin origin{Origin::absent}` |  |
| `resolve::Payload::revision` | member | `int revision{}` | the recipe's packaging revision |
| `resolve::Payload::installed_revision` | member | `int installed_revision{}` | the one on disk |
| `resolve::Payload::complete` | member | `bool complete{false}` | the payload is whole (integrity only) |
| `resolve::Payload::usable` | member | `bool usable{false}` | an installed revision at or above the recipe's floor: enough to use it |
| `resolve::Payload::current` | member | `bool current{false}` | the installed revision is the recipe's: no reinstall is due |
| `resolve::payloads` | function | `[[nodiscard]] Result<std::vector<Payload>> payloads(const Scope& scope, std::span<const PackageRef> packages, const Call& call = {})` | One answer per reference, in the order given. |

## `libxlings.store`

The home's store as a whole: collecting what nothing holds, the upstream homes it borrows payloads from and the copies it holds of theirs, and a directory that carries what an install needs to a machine without a network. A payload's own place is libxlings.layout's.

| Name | Kind | Declaration | |
|---|---|---|---|
| `store::Collected` | struct | `struct Collected` | One payload a collection removed, or would remove. |
| `store::Collected::name` | member | `std::string name` | the store directory's name (`xim-x-gcc`) |
| `store::Collected::version` | member | `std::string version` |  |
| `store::Collected::path` | member | `std::filesystem::path path` |  |
| `store::Collected::bytes` | member | `std::uintmax_t bytes{}` |  |
| `store::Collection` | struct | `struct Collection` |  |
| `store::Collection::dry_run` | member | `bool dry_run{false}` |  |
| `store::Collection::removed` | member | `std::vector<Collected> removed` |  |
| `store::Collection::bytes` | member | `std::uintmax_t bytes{}` |  |
| `store::collect` | function | `[[nodiscard]] Result<Collection> collect(const Scope& scope, bool dry_run = false, const Call& call = {})` | Removes the payloads of the home's own store that no environment, no project and no root holds, as `xlings self clean` does; `dry_run` removes nothing and returns what would go (the plan). |
| `store::Upstream` | struct | `struct Upstream` | A home this one borrows payloads from: its store is read after this home's own. |
| `store::Upstream::home` | member | `std::filesystem::path home` |  |
| `store::Upstream::store` | member | `std::filesystem::path store` | empty: <home>/data/xpkgs |
| `store::Upstream::namespaces` | member | `std::vector<std::string> namespaces` | empty: every namespace |
| `store::upstreams` | function | `[[nodiscard]] Result<std::vector<Upstream>> upstreams(const Scope& scope, const Call& call = {})` | The home's upstreams, as its configuration states them. |
| `store::set_upstreams` | function | `[[nodiscard]] Result<bool> set_upstreams(const Scope& scope, std::span<const Upstream> upstreams, const Call& call = {})` | Replaces the home's upstreams (an empty list: none); returns whether the configuration changed. |
| `store::Duplicate` | struct | `struct Duplicate` | A payload this home holds that an upstream holds too: the same name, version and packaging revision. |
| `store::Duplicate::local` | member | `std::filesystem::path local` |  |
| `store::Duplicate::upstream` | member | `std::filesystem::path upstream` |  |
| `store::duplicates` | function | `[[nodiscard]] Result<std::vector<Duplicate>> duplicates(const Scope& scope, const Call& call = {})` | The home's copies of what its upstreams hold, the first upstream that has each. |
| `store::link_to_upstream` | function | `[[nodiscard]] Result<void> link_to_upstream(const Scope& scope, const Duplicate& duplicate, const Call& call = {})` | Puts a link to the upstream's payload in the place of the copy, in one step, and removes the copy. |
| `store::Bundle` | struct | `struct Bundle` | What a bundle holds after `download`. |
| `store::Bundle::dir` | member | `std::filesystem::path dir` |  |
| `store::Bundle::archives` | member | `std::size_t archives{}` |  |
| `store::Bundle::bytes` | member | `std::uintmax_t bytes{}` |  |
| `store::Bundle::index_snapshots` | member | `std::size_t index_snapshots{}` |  |
| `store::download` | function | `[[nodiscard]] Result<Bundle> download(const Scope& scope, std::span<const PackageRef> packages, const std::filesystem::path& dir, const Call& call = {})` | Writes into `dir` every archive the packages' closures download on this machine, named by content, the snapshots of the indexes that resolved them and the bundle's manifest, as `xlings download --with-index` does. |
| `store::System` | struct | `struct System` | A system packages are taken for: `linux`, `macosx` or `windows`, and an architecture as a recipe of that system reads it (`x86_64`; `aarch64` on Linux, `arm64` elsewhere). |
| `store::System::os` | member | `std::string os` |  |
| `store::System::arch` | member | `std::string arch` |  |
| `store::Files` | struct | `struct Files` | One package's files. |
| `store::Files::package` | member | `PackageRef package` | namespace, name and version, all stated |
| `store::Files::dir` | member | `std::filesystem::path dir` | <into>/<namespace>-x-<name>/<version> |
| `store::fetch` | function | `[[nodiscard]] Result<std::vector<Files>> fetch(const Scope& scope, const System& system, std::span<const PackageRef> packages, const std::filesystem::path& into, const Call& call = {})` | The files of the packages and of what they need to run, as they are for `system`, placed beneath `into`; a dependency comes before what needs it. |

## `libxlings.versions`

The versions of one program installed in a scope, and which of them serves. Listing reads; activating writes the scope.

| Name | Kind | Declaration | |
|---|---|---|---|
| `versions::Version` | struct | `struct Version` | One installed version of a program. |
| `versions::Version::ns` | member | `std::string ns` | the namespace of the index it came from; empty when it has none |
| `versions::Version::version` | member | `std::string version` | the bare version |
| `versions::Version::active` | member | `bool active{false}` | the one this scope runs |
| `versions::Version::path` | member | `std::filesystem::path path` | where it is installed, when it says |
| `versions::Version::from_system` | member | `bool from_system{false}` | the system's, seen through this scope |
| `versions::Version::platform` | member | `std::string platform {}` | the one it is a release for. Feature `platforms` |
| `versions::List` | struct | `struct List` | The versions of one program in one scope. |
| `versions::List::program` | member | `std::string program` | the name asked |
| `versions::List::environment` | member | `std::string environment` | the scope's environment, by name |
| `versions::List::versions` | member | `std::vector<Version> versions` |  |
| `versions::list` | function | `[[nodiscard]] Result<List> list(const Scope& scope, std::string_view program, const Call& call = {})` | The versions of `program` this scope has. |
| `versions::ActivateOptions` | struct | `struct ActivateOptions` |  |
| `versions::ActivateOptions::force` | member | `bool force{false}` | switch although a dependent that follows the program does not allow that version |
| `versions::activate` | function | `[[nodiscard]] Result<Change> activate(const Scope& scope, std::string_view program, std::string_view version, const ActivateOptions& options = {}, const Call& call = {})` | Makes `version` the one `program` runs in this scope, and reports the scope after it. |

## `libxlings.worker`

The program that links libxlings is also the worker a package's hooks run in, held to what they are for (design 2026-12-31 D334), or to an environment's policy. The library starts this program again with the worker's arguments; the first line of `main` hands such a start to `run` when `claims` says so. In a program that never asks `claims` hooks run in the program itself, held by nothing, and the record of their start says so.

| Name | Kind | Declaration | |
|---|---|---|---|
| `worker::claims` | function | `[[nodiscard]] bool claims(int argc, char* argv[])` | Whether this start is the worker's: its first argument is the worker's word, which no command line of a program begins with. |
| `worker::run` | function | `int run(int argc, char* argv[])` | Runs the hook this start was made for and returns the status `main` returns. |

## Problem codes

A `Problem`'s `code` is stable. These are the codes libxlings raises itself; an operation that fails inside the core carries the core's own code (`docs/generated/diagnostic-codes.md`), and one that ended with an error and no problem carries `libxlings.<kind>` for the error's kind.

- `libxlings.cancelled`
- `libxlings.disk_full`
- `libxlings.failed`
- `libxlings.foreign_machine`
- `libxlings.home_busy`
- `libxlings.home_locator`
- `libxlings.home_not_open`
- `libxlings.home_unreadable`
- `libxlings.internal`
- `libxlings.invalid_input`
- `libxlings.invalid_ref`
- `libxlings.needs_administrator`
- `libxlings.network`
- `libxlings.no_environment`
- `libxlings.no_home`
- `libxlings.not_found`
- `libxlings.permission`
- `libxlings.unreadable`
- `libxlings.unsupported`
