# libxlings

**Status:** in force since 2026.12.15.1; implemented in `libxlings/src/libxlings` (modules `libxlings.*`),
tested by `tests/libxlings`. The inventory of every exported name is generated:
[libxlings interface inventory](../generated/libxlings-interface.md).

libxlings is xlings as a library: the operations of the package manager over a home, as values and
events. A program — a build tool, an editor, a service — may link it instead of starting the `xlings`
binary and reading the machine interface. The binary and the library are two views of one set of
operations; the binary is written over the event-streaming functions of the core that the library's
operations are also written over, and neither shapes the contract of the other.

## 1. Two views of one project

The project has two faces. They do the same things and are designed for different readers.

| | `xlings` binary (a person at a command line) | libxlings (a program) |
|---|---|---|
| Input | words and options; the scope is inferred from the directory and the environment | values: a `Scope`, a `PackageRef`, an options struct; nothing is inferred |
| Output | one conclusion and the next step, colour, progress lines, an exit code | a return value, events, a `Problem`; nothing is printed, nothing exits |
| Questions | asked at the terminal, or `--yes`; agent mode fails naming the flag that answers | never asked: a plan is returned and the caller decides |
| State | the process's `Config` | an explicit `Home` and `Scope` |
| Stability | the command tree, exit codes, the machine interface | the public modules, `api_level` and `features` |
| Grain | one command does the whole thing a person wants | one operation does one small thing; composition is the caller's |

What is **not** in libxlings: a command line, a renderer, the framing of the machine interface, any
prompt. The package `libxlings/` imports none of them, and the build refuses a library that imports its
consumer (`tools/lint_layer_deps.sh`). Its log uses the symbols, the roles and the terminal lock of mcpplibs.cliui, so that a
line it writes where no observer takes it stands beside what a program draws with the same library; `modules/ui` is the
binary's (2026.12.19.1). The consumer test captures the
process's standard output and error across its whole flow and finds them empty.

## 2. Rules of the interface

1. **One operation, one thing.** A name is a verb and a noun (`install::plan`, `versions::activate`).
   No boolean switch changes the type an operation returns.
2. **Plan, then apply.** An operation that changes state has a pure `plan` that returns a value and an
   `apply` that takes only that value. A plan can be shown, stored, compared or sent; applying it asks
   nothing, because the caller decided.
3. **The scope is explicit.** Every operation takes a `Scope` (a home and one of its environments).
   The process's environment variables and working directory never choose it: an empty environment
   means the one the home itself records as current. This holds for the configuration an operation
   reads again while it runs: in a program that holds a home, a project is the one `Home::project`
   names, never one found above the working directory (*2026.12.21.1*; before, a home scope's index
   list read again below a project's `xlings.toml` took that project's indexes).
4. **No printing, no questions, no exit.** The answer is a `Result<T>`: a value, or a `Problem`. The
   program's output is its own: a wait for another command in the home is a `LogEvent` that is `passing`
   (*2026.12.23.1*; before, `Home::create` wrote that line to the program's stdout).
5. **A failure is one `Problem`**: a stable `code`, one line, facts, and the actions that fix it
   (`luban::diag::Diagnostic`, the object the command line prints and the machine interface carries).
6. **Events are the machine interface's vocabulary.** What an operation says while it runs
   (progress, log lines, data records, the error that ended it) is reported to the `Observer` of the
   `Call`. The NDJSON stream of `xlings interface` is one such observer.
7. **Stopping is a parameter.** `Call::cancel` is asked between the steps of an operation that has
   steps (`install::plan` and `install::apply` today); one that stops returns `libxlings.cancelled`.
   An operation that is a single read ignores it.
   **So is the environment of the programs.** `Call::variables` (feature `call_variables`) are what
   the programs an operation starts and its recipes' hooks (`os.getenv`) receive, for that call, on
   top of what the library states for them; after the call each is what it was. The calling
   program's own environment is never changed (D7). A network probe starts no program and takes
   none.
8. **The contract is versioned.** The exported modules follow semantic versioning;
   `libxlings::api_level` rises only for a change an existing caller could notice, and a new
   capability is a word in `libxlings::features`, so a caller tests with `if constexpr`, not by
   asking a process.

## 3. The modules

Every module is imported alone or all at once as `libxlings`. The inventory has each name, its
declaration and its first comment sentence; this table says what each is for.

| Module | For | Changes state |
|---|---|---|
| `libxlings.version` | `api_level`, `features`, `has_feature`, `release` | no |
| `libxlings.events` | `Problem`, `Result`, `Event`, `Observer`, `Cancel`, `Call` | no |
| `libxlings.package` | `PackageRef`: `[namespace:]name[@version]`, read and written by one grammar, and the platform a release is for (feature `platforms`, 2027.1.2.1) | no |
| `libxlings.layout` | pure functions of paths and names: a payload's place in a store, whose payload a directory is, the payloads a store holds | no |
| `libxlings.home` | `Home::open`, `OpenOptions` (the host door, feature `home_door`), `Home::create` with `CreateOptions` (indexes, mirror; features `home_create`, `home_upgrade`), `Home::project` (a project's scope with its state given; feature `scope_project`), `Home::status` (the binding state `self doctor` inspects; feature `home_status`) -- 2026.12.19.1; `Layout`, `Scope`, `Change` | claims the process; `create` makes or brings forward the home |
| `libxlings.index` | `find`, `describe`, `sync`, `stage`; `adopt` a snapshot as an index's copy, `mirror`, `set_mirror`, `status`, `repos`, `add_repo`, `remove_repo` (features `index_adopt`, `index_mirror`, `index_status`, `index_repos`; 2026.12.19.1) | `sync`, `stage`, `adopt`, `set_mirror`, `add_repo`, `remove_repo` |
| `libxlings.resolve` | `payloads`: what references mean here and the state of each payload | no |
| `libxlings.install` | `plan`, `apply`; since 2026.12.29.2 `apply` extracts before the home is locked, and its events tell `register` (feature `install_stages`) | `apply` |
| `libxlings.installed` | `list`: what a scope has opted into, and since 2027.1.2.1 each package's directory and the words that start its programs here (feature `platforms`) | no |
| `libxlings.versions` | `list`, `activate` | `activate` |
| `libxlings.remove` | `plan`, `apply`, `exact` | `apply`, `exact` |
| `libxlings.network` | `set_trust_adopter`: how the program takes the home's `ca-certificates` bundle where it has no trust roots (feature `network_trust`); `set_trust_roots`: a bundle the program brings, the last that is taken (feature `network_trust_roots`, 2026.12.29.2); `endpoints` and `probe`, the connectivity check's two reads (feature `network_check`); 2026.12.19.1 | the adopter's choice |
| `libxlings.store` | `collect` (its dry run is the plan), `upstreams`, `set_upstreams`, `duplicates`, `link_to_upstream`, `download` a bundle; `install::Options::bundle` installs from one (features `store_collect`, `store_upstreams`, `store_bundle`; 2026.12.19.1); `fetch` the files of packages for a system (feature `store_fetch`; 2026.12.25.1) | `collect`, `set_upstreams`, `link_to_upstream`, `download`, `fetch` |
| `libxlings.environment` | `info`: an environment's directories, runtime, declared variables and the order of platforms its packages are taken from (feature `platforms`); `declared_platforms`: that order where a program stands, asked of the declarations alone, before a home is opened and of a home that is not the open one (feature `platforms`); `pin_runtime` (features `environment_info`, `runtime_pin`; 2026.12.19.1) | `pin_runtime` |
| `libxlings.worker` | `claims`, `run`: the program is the worker its fenced hooks run in (feature `worker`; 2026.12.19.1) | the hook's |

Not in `api_level` 1 and reserved by name: an environment's shims and the creation of an environment. They are not offered by a lesser form; an operation is
added when its plan/apply shape is designed.

## 4. A home and a scope

```cpp
import libxlings;

auto home = libxlings::Home::open("/path/to/home");        // Result<Home>
if (!home) return report(home.error());                     // a Problem: code, summary, actions
auto scope = home->scope();                                 // the home's current environment
const libxlings::PackageRef gcc{.ns = "xim", .name = "gcc", .version = "16.1.0"};

auto plan = libxlings::install::plan(*scope, std::span(&gcc, 1));     // changes nothing
if (plan && !plan->empty())
    auto done = libxlings::install::apply(*scope, *plan, {.observer = show});
```

**A process holds one home.** The core keeps its paths and its version database per process.
`Home::open` of the same home again is the same home; another path is `libxlings.home_busy`,
never a silent mix. A path that is no home is `libxlings.no_home`, with the action that makes one
(`xlings self init --home <path>`). A home whose configuration lost a setting to a slip in the file
([`.xlings.json`](xlings-json.md)) is `libxlings.home_unreadable`: `Home::create` states the program's
settings again and repairs the file, and the home keeps its packages and environments (*2026.12.23.1*).

**Making a home (2026.12.19.1).** `Home::create` makes a home at a path with the indexes and the mirror
it is given, as `xlings self init` lays one out, and opens it; a home already there is brought to the
current format and keeps its packages and environments. The indexes given become the home's, in
order; one named as the default index (`xim`) is the URL that name declares. They are written before
the process reads the home, so the first operation reads them. Laying out a new home looks the default
environment's runtime up in the index, which fetches it where none is there: the `Call` it takes last
hears that, may stop it and states its variables, an unreachable network among them. A snapshot
`index::adopt` places is read by the next operation of the same process. With `CreateOptions::runner` the home's
entry is that runner (an okrun of openkal-image 0.8.1 or later): each program an environment provides
is a link to it with a launch record beside it, exported from the program's shim record whenever the
routing is written, and the home has no xlings program among its names ([.xlings.json](xlings-json.md)
`runner_entry`; feature `home_runner_entry`). A home whose entry was its xlings program takes the runner the
same way: the links to `bin/xlings` are links to the runner afterwards, and the program's own names go. A home
given a newer version of its runner takes it alike: a name that is a link to (or, where the system makes no
link, a copy of) another version of the runner's package the home holds is the home's, and starts the runner
the home has now (*2026.12.21.2*; before, such a name went on starting the version it was made with).

**The platform of a release (2027.1.2.1, feature `platforms`).** A package has releases for platforms
([xpkg](xpkg.md) §4.10). `PackageRef::platform` is the one a reference is for: empty in a request, the scope's order
decides ([xlings.toml](xlings-toml.md), XT-50); in an answer it is the one the release is of. `layout::payload_of` and
`layout::payload_dir` read and write the directory of a release of another platform, whose name has the platform after
the version. A program that starts tools of an environment asks `installed::list` once: each package has its directory,
its platform and, for each program, the words that start it here, an image's runner included; no process is started and
no state file is read for it. What an observer hears is said in a person's words: `jq@1.8.1 · openkal`, and
`--platform openkal` in a command.

**A project's scope (2026.12.19.1).** `Home::project(declaration, state)` is the scope of the SubOS a
project's `xlings.toml` (or a variant `xlings.<name>.toml`) declares. Its state is in `state` when the
program gives one, else in the canonical `.xlings` beside the declaration; nothing of the project's
is written beside the declaration then. The home records the project with that state, and everything
that reads a known project's records (a removal's check, the routing rebuild) reads them there. The
working directory never chooses a project scope, and an install into it does not activate a version
unless `install::Options::activate` says so; the payload's path is `resolve::payloads`'s answer.
A declaration that cannot be read is not read as an empty one: the operations of the scope fail with the diagnostic the
command line has for it (`scope.declaration_unreadable`, or an `env.*` code), which names the file and the reason, and
nothing is done for the project ([xlings.toml](xlings-toml.md) XT-24).

**What opening a home does to the process.** `Home::open` names the home to the core and reads it
once. It creates nothing: a path that holds no home is refused, `xlings self init` makes one. The
program's environment stays as it is, through `Home::open` and every operation (2026.12.19.1): what the
core states — `XLINGS_HOME`, `XLINGS_ACTIVE_SUBOS`, `PATH` and the rest — reaches the programs the
library starts as their environment (luban.platform's children's overlay), and is not written into
the program's own. The programs that program starts itself inherit its environment unchanged.

**The worker and the door (2026.12.19.1).** A hook that runs fenced (an environment's policy, a borrowed
payload, a root without the runtime its loader names) runs in a worker: the program that links the
library, started again with the worker's word, which `main` hands to `libxlings::worker::run` before it
reads anything of its own. A program that runs as an image has no fence of its own; its host door, the
native program that starts the worker inside the fence and answers the host's questions, is
`OpenOptions::door`. The library reads no variable for it. Without one an image answers both
"unavailable" and such a hook does not run; a native build answers them in its own process.

**One operation at a time.** Operations in one process are serialized by the library; a caller that
wants two homes at once starts two processes. Removing the process-wide state is an internal
refactor and changes nothing here.

**The observer** is called one at a time, in the order the events happen; an event of work an
operation runs on a thread of its own is heard on that thread. It hears `ProgressEvent`,
`LogEvent`, `DataEvent` (a record of the machine interface, as JSON text, by kind),
`ErrorEvent` and `CompletedEvent`. It never hears a `PromptEvent` that expects an answer. Every
note, warning and refusal of the core is heard as the interface writes it, the `diagnostic` record
([interface §6.3.3](interface-ndjson-v1.md)), also when it becomes the operation's `Problem`
(2026.12.19.1).

## 5. Errors

A failed operation returns a `Problem`. Its `code` is the one stable thing:

- the codes of the library itself are `libxlings.*` ([inventory](../generated/libxlings-interface.md#problem-codes));
- an operation that fails inside the core returns the core's problem, with its own code
  ([diagnostic codes](../generated/diagnostic-codes.md));
- an operation that ended with an error and raised no problem returns `libxlings.<kind>` for the
  error's kind (`not_found`, `network`, `permission`, `disk_full`, `cancelled`, `unsupported`,
  `needs_administrator`, `foreign_machine`, `invalid_input`, `internal`); one that failed saying
  nothing returns `libxlings.failed`.

| Code | Meaning |
|---|---|
| `libxlings.no_home` | the path is no xlings home; the action makes one |
| `libxlings.home_busy` | another home is open in this process |
| `libxlings.home_not_open` | the scope's home is not the one open in this process |
| `libxlings.home_locator` | the home's locator (`home.json`) names nothing usable |
| `libxlings.home_unreadable` | a setting of the home's configuration cannot be read (`why`, `read`); `Home::create` states it again |
| `libxlings.no_environment` | the home has no environment of that name |
| `libxlings.invalid_ref` | the text is not `[namespace:]name[@version]` |
| `libxlings.invalid_input` | an operation was given nothing to do, or an argument it cannot use |
| `libxlings.not_found` | the index or the store has no such package |
| `libxlings.unreadable` | state of the home could not be read; nothing was decided from it |
| `libxlings.cancelled`, `.network`, `.permission`, `.disk_full`, `.needs_administrator`, `.unsupported`, `.foreign_machine`, `.internal` | the kinds of error the operation ended with |
| `libxlings.failed` | the operation failed and said nothing more |

"Could not read" is never "empty": a record that is damaged stops the operation that needs it and is
named, as in the command line (`upgrade-and-compatibility.md`).

## 6. What an operation does and does not

- `index::find`, `describe`, `resolve::payloads`, `installed::list`, `versions::list`,
  `install::plan`, `remove::plan` read; they fetch nothing and change nothing. (`install::plan`
  resolves from the index copy on disk.)
- `index::sync` brings every configured index up to date, as `xlings update` does; a failed index is
  in the report and the call still returns it. The report's `complete` (2026.12.28.1) is what the command's exit
  code says: every index that was asked for, the main one and each configured one, is up to date. `index::stage` fetches one index into a directory the
  caller owns and leaves the home's copy alone.
- `install::apply` resolves the plan's requests again as it runs: an index that moved in between is the
  index's answer. It installs the packages and their dependencies and registers them in the scope.
  Making a version the active one is `Options::activate` or `versions::activate`.
- `install::declared` makes a project scope what its declaration asks, as `xlings install` with no
  package does, and writes neither the declaration nor the lock (feature `install_declared`;
  [xlings-lock](xlings-lock.md) XL-9): the packages it and the files it is built on declare, resolved
  with the versions their locks keep, and its `[envs]` and `[policy]` taken into the scope's state.
  A lock that does not satisfy the declaration is `scope.lock_stale`; a scope of a home's environment
  is `libxlings.invalid_input`.
- `Home::create` with `CreateOptions::bundle` makes the home from a bundle's index snapshots and
  archives (feature `home_create_bundle`): what the creation asks of an index (the runtime the
  default environment binds to) is the snapshots' answer, not a built-in value where there is no
  network.
- `remove::plan` decides what goes and what stays, each with its reason: a version active in an
  environment or a known project, the running program, or bound by a dependent stays
  (design 2026-12-14 D103). It forgets no project; `Plan::missing_projects` lists those whose directory
  is gone. `remove::apply` removes what the plan names in every environment each version is installed
  in; `remove::exact` removes one named version under the same check, and `force` breaks it.
- `layout` functions read no home: given a path or a name they answer from the store's layout.
- `index::adopt` exchanges the copy in one step and never replaces a copy the home did not place (a
  local index, a git checkout, a directory without the marker of a fetch or a snapshot): the answer
  says it was kept and why. `index::set_mirror` writes the home's configuration; the value in force
  is the one a declaration above it (the home's `xlings.toml`, a project) sets, if any.
- `store::collect` removes what `xlings self clean` removes and refuses as a whole when ownership or
  an environment's state cannot be read. `store::link_to_upstream` acts only on a pair
  `store::duplicates` finds at that moment. A bundle given to `install::Options::bundle` serves that
  call only: the process's archive directories and indexes are its own again after it.
- `store::fetch` places the files of packages and of what they need to run, as they are for the system
  asked (`linux`, `macosx` or `windows`, and an architecture), beneath the caller's directory as
  `<namespace>-x-<name>/<version>`, and returns each with its directory, dependencies first. It
  registers nothing in the home and runs no configuration hook; a payload already there is kept.
  Install hooks run to place files; for a home made to be run elsewhere (of a system other than this
  machine's, or lying elsewhere in its system), a hook that would run a program of a package fails the
  call, as does a file system that cannot hold a package's links or names. Build-only dependencies are
  fetched only for this machine's system (feature `store_fetch`).
- `network::endpoints` reads configuration only; `network::probe` makes one small request and
  reports an unreachable URL as its answer, not as a problem. A probe reads nothing of the home, so
  probes run together, beside each other and beside another operation; every other operation of a
  process runs one at a time.
- `environment::pin_runtime` of the runtime in force writes nothing (*2026.12.23.1*; before, it wrote the
  home's configuration again), so a build tool may state it before every build.
- Each of these operations is the machine interface's capability of the same name with the same
  record ([interface-ndjson-v1](interface-ndjson-v1.md) §7.8).

## 7. Compatibility

- **Names.** A name exported at `api_level` N keeps its meaning at every later level; a change an
  existing caller could notice (a removed or reshaped name, another meaning) raises `api_level`, and the
  inventory's diff shows it. The inventory is checked in CI: a change to an exported name that is not
  in the generated file fails.
- **Records.** Operations read the machine interface's records; a field an older or newer xlings does
  not write reads as its default. The records themselves are
  [interface-ndjson-v1](interface-ndjson-v1.md).
- **Homes.** A home is read as the binary reads it: the format moves forward
  ([upgrade and compatibility](upgrade-and-compatibility.md)); a program using libxlings writes
  the same files the binary does, in the same layout.
- **Internal modules.** Everything else (`xlings.*` of `libxlings/`) is internal and may change in any
  release. The `xlings` binary reaches the core directly today, below the typed surface;
  `tools/lint_public_api.allow` names each such import and `tools/lint_public_api.sh` allows no new
  one and no stale entry, so the list only shrinks as the binary's command families move onto the
  public operations.

## 8. Delivery

The library is the package `libxlings/` (`libxlings/mcpp.toml`, name `libxlings`, the target `libxlings`),
versioned with xlings: `Info::VERSION`, the root `mcpp.toml` and `libxlings/mcpp.toml` carry the same
release and `tests/unit/scripts/test_version_consistency.py` checks it. A program depends on it as
a library package; `[modules] exports` in the manifest is an assertion of the public list, and the
build fails when a public module is missing from it.

The consumers named by this design are the `xlings` binary and mcpp. The first group of mcpp's
`Provider` and `Layout` ports (resolving, installing, listing, switching, removing, the store's layout)
is covered by the operations above; the rest (the store's collection and bundles, environment variables,
the network check) is the reserved names of section 3. The matrix is design 2026-12-14 §5.16; mcpp's own
policy stays in mcpp.
