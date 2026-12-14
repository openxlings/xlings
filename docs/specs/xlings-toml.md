# `xlings.toml`

> Status: in force from the release after 2026.12.5.3 for a project's file: `base`, `[workspace]`,
> xlings' own keys and the `.xlings.json` compatibility (XT-1, XT-2, XT-9 to XT-14, XT-23 to XT-29);
> for a home environment's (`[workspace]`) and the home's (its settings, XT-3). `[vars]`,
> `[runners]`, `[isolation]` and `[bindings]` are applied (XC4, XC7, XC6, XT-30); a declared isolation starts a program
> through base's light environment kit (`luban.subos.kit`) on Linux and is refused elsewhere
> (XT-22).
> In each layer the declaration comes before its selections (XT-5, XT-7, XT-15). Of XT-8, `info`
> names the origin of the active version (`from`) and `list` marks a declared one (`declared`); the
> doctor's clearing comes with the scope transaction (X3g). Implemented in `libxlings/src/core/view`: the
> file in `declaration` (toml++ from mcpp-index); where a command acts and its layers in `scope`
> (`view::resolve`, `view::chain`, a project's places in `view::ProjectPlace`, which XT-4's lint
> holds every other unit to; a home environment's places are `luban.subos.home_view`'s). The
> state files are still opened by the configuration that reads them for the scope. The sections every environment shares (`base`, `[workspace]`, `[vars]`,
> `[runners]`, `[isolation]`) are also the "declaration" chapter of opensubos; this file adds the
> keys that are xlings' own and the mapping from a project's `.xlings.json`.

## Overview

Two files, two authors, the same at every layer:

| File | Written by | Where |
|---|---|---|
| `xlings.toml` | a person, or an agent drafting for one | a project's root (its presence makes the directory a project); the home's global layer `$XLINGS_HOME/xlings.toml` and a home environment `$XLINGS_HOME/subos/<n>/xlings.toml` (both optional) |
| `.xlings.json` | commands | each environment's state directory: selections and records ([`.xlings.json`](xlings-json.md)) |

`xlings.toml` is what a person declares; it goes into version control with the project. Commands never write
it. What commands write (`use`'s selection, the registrations, the install record) stays in `.xlings.json`, whose
name, format and place do not change; only the person-written project file has a new name.

## Clauses

Clauses are numbered `XT-n` and use **must**, **must not** and **may**. The conformance case that covers a
clause is named beside it; the IDs are the requirements of `tests/ledgers/`.

### Where it is read

| Clause | Text | Case |
|---|---|---|
| XT-1 | A directory is a project when it holds `xlings.toml`, or (compatibility, XT-26) a `.xlings.json` that does not say `projectScope = false`. The search walks from the working directory to the root and stops at the first project; a directory that holds `.xlings.json` and `subos/` is a home and ends the search | `SCOPE-BASE` |
| XT-2 | A project's state directory is `<project>/.xlings/`. A project has no name | `SCOPE-BASE` |
| XT-3 | The home's `xlings.toml` and an environment's `xlings.toml` are optional. Without them every value of that layer is a selection, as before this file existed. An environment's declares `[workspace]` (a bare `xlings install` outside a project installs it); the home's, the settings (xlings' own keys other than `[workspace]`). A key of another layer is refused, naming where it goes. An environment's directory is never a project root | `SCOPE-BASE` |
| XT-4 | Only the scope module opens these files; no other code joins their paths (`tools/lint_scope_paths.sh`) | lint |

### The layers and their order

| Clause | Text | Case |
|---|---|---|
| XT-5 | A scope's chain is, top down: the project (when there is one), its base, the home's global layer, the built-in defaults. Within a layer a declaration (`xlings.toml`) comes before a selection (`.xlings.json`) | `SCOPE-PIN-PRECEDENCE` |
| XT-6 | Every value in the composed content table carries its origin: the layer, the file and the key | `SCOPE-PIN-PRECEDENCE` |
| XT-7 | A command must not make a selection take effect over a declaration of the same layer or a higher one. `use` of a target the declaration pins fails with `xvm.pinned_by_declaration`, naming the file and key, and gives the two ways out (edit the declaration then `xlings install`; or `-g`) | `SCOPE-PIN-PRECEDENCE` |
| XT-8 | A selection a declaration overrides is not an error: `info` and `list` report the origin of the version in effect; `self doctor --fix` clears the overridden selection | `SCOPE-PIN-PRECEDENCE` |

### `base`

```toml
base = "develop"   # not written: the home environment the shell is in; "none": only this file
```

| Clause | Text | Case |
|---|---|---|
| XT-9 | Not written: the project stacks on the home environment the shell is in (`XLINGS_ACTIVE_SUBOS`, else the home's `activeSubos`) | `SCOPE-BASE` |
| XT-10 | `base = "none"`: the chain is the project and the built-in defaults; the home's global layer is not in it | `SCOPE-BASE` |
| XT-11 | `base = "<name>"`: the home environment `<name>`, whatever environment the shell is in | `SCOPE-BASE` |
| XT-12 | A base is only read. Writes from a project go to the project's own layer; two projects on one base do not affect each other. Writing into a home environment is `--subos <n>` or `-g` | `SCOPE-BASE` |
| XT-13 | A base must be an overlay environment of this home. Absent: `xim.subos_absent`. A Luban system: refused with the corresponding `luban` command (a project's scope is only `overlay`) | `SCOPE-BASE` |

### `[workspace]`

```toml
[workspace]
mcpp = "2026.12.7.2"
node = { linux = "24.21.0", default = "22.11.0" }
```

| Clause | Text | Case |
|---|---|---|
| XT-14 | A key is a target name; a value is a version, or a table keyed by platform (`linux`, `macosx`, `windows`) with an optional `default`, resolved for the current platform | `SCOPE-BASE` |
| XT-15 | A declared version that is not installed in the scope is `xvm.pinned_version_missing`, whose way out is `xlings install`. The dispatch must not run another version in its place | `SCOPE-PIN-PRECEDENCE` |

### `[vars]`

```toml
[vars]
ANDROID_HOME = "${home}/Android/Sdk"
PATH = { prepend = "${projectdir}/tools" }
```

| Clause | Text | Case |
|---|---|---|
| XT-16 | A value is a string (an assignment) or `{ prepend = "<string>" }`. Placeholders: `${home}`, `${subosdir}`, `${xlings_home}`; in a project also `${projectdir}`. Any name a package's `envs` may set may be set here | `SCOPE-VARS` |
| XT-17 | Precedence for one name: `vars` (upper layer before its base) > the value already in the process > a package's `set` (fills only an unset name); `prepend` is joined in front, as for packages | `SCOPE-VARS` |
| XT-18 | A project's `[vars]` reach a program only through `xlings install`: until the project has been installed, they are in no program's environment; after the file changes, the dispatch uses the values of the last install and says so once (`scope.declaration_pending`) | `SCOPE-VARS-PROJECT-INSTALL` |

### `[runners]`

```toml
[runners]
ok = "xim:okrun@0.7.3"
```

| Clause | Text | Case |
|---|---|---|
| XT-19 | A key is a program format, a value a package and a version condition in the `deps` syntax. The file selects a runner; it never brings a command (commands come only from an installed package's `runs`) | `RUNNER-SCOPE-CONFIG` |
| XT-19a | A value `native` starts that format on the environment's kernel (the format table); `native` itself is the kernel's full name `<system>-<arch>` (`linux-x86_64`). A project's table is over its environment's, an environment's over the home's | `FORMAT-NATIVE-REGISTER`, `FORMAT-FULL-NAME` |

### `[isolation]`

```toml
[isolation]
network = true
write   = ["."]
read    = ["${home}/Android/Sdk"]
```

| Clause | Text | Case |
|---|---|---|
| XT-20 | Writing `[isolation]` selects the `sandbox` level for every program the environment starts. `write` defaults to the directory of the declaring file; `read` defaults to the read-only store and the system runtime; `network` defaults to `true`. Relative paths are relative to the declaring file | `ENV-SANDBOX-DECLARED` |
| XT-20a | A program of it sees the system's programs and the home read-only, a `/home` and `/tmp` of its own, the paths of `write` writable and those of `read` read-only, and the network only when `network` is true. The scope's own state (a project's `.xlings/`, a home environment's files other than `home/` and `tmp/`) stays read-only beneath a written path. Its variables are those the dispatch gives it; `LUBAN_ENVIRONMENT` names the environment | `ENV-SANDBOX-DECLARED` |
| XT-20b | A program started from inside an environment starts as it is: the environment adds no second layer | `ENV-LAYER-ONLY` |
| XT-21 | It only narrows, and takes effect only through `xlings install` (as XT-18) | `ENV-SANDBOX-DECLARED` |
| XT-22 | When no back end on this machine can enforce it, the program must not start; the diagnostic is `env.isolation_unavailable` with a runnable way out. It must not run unconfined | `ENV-SANDBOX-UNAVAILABLE` |

### `[bindings]`

```toml
[bindings]
"editor.git" = "follow"    # the editor runs on the git the scope has active, within the range it asks
"app.openssl" = "bound"    # the app keeps the openssl it was installed with
```

A version that depends on another program is `bound` to the version its install resolved, or `follow`s the
version the scope has active (design 2026-12-14, E2); the recipe writes which, and the scope may write the
other.

| Clause | Text | Case |
|---|---|---|
| XT-30 | A key is `<package>.<dependency>`, the package that depends and the one it depends on, each as the index names it without its index; a value is `bound` or `follow`. The scope's table is over the recipes' kinds for the edges it names, and the project's over its environment's over the home's | `XVGRAPH-BINDINGS` |
| XT-30a | A key that does not name a dependency, or a value other than the two, is a file that cannot be used (XT-23), with the key named | `XVGRAPH-BINDINGS` |

### xlings' own keys

These keep the meaning they have in `.xlings.json`; a project's value overrides the home's.

| `xlings.toml` | `.xlings.json` | Meaning |
|---|---|---|
| `mirror` | `mirror` | `GLOBAL`, `CN` |
| `lang` | `lang` | `auto`, `zh`, `en` |
| `ui_mode` | `uiMode` | `auto`, `cli`, `tui` |
| `theme` | `theme` | a path reference or a shipped theme's name; relative to the declaring file |
| `[tui]` | `tui` | the tui front end's settings |
| `[[index_repos]]` | `index_repos` | the index repositories, same fields |
| `[resource_servers]` | `XLINGS_RES` | resource servers, same forms |
| `[default_index]` | `xim` | where the default index comes from |
| `project = false` | `projectScope: false` | the file lists dependencies for `xlings install`; its directory is not a project root |

### Unknown keys and versions

| Clause | Text | Case |
|---|---|---|
| XT-23 | A key or section this client does not know stops the commands that act on that scope, with the key named and the client version that reads it; it is never ignored (an ignored `[isolation]` would run programs unconfined) | `SCOPE-LEGACY-FILE` |
| XT-24 | A malformed file is "could not read", named with its line and fix; it is never read as empty | `SCOPE-LEGACY-FILE` |

### A project with only `.xlings.json`

| Clause | Text | Case |
|---|---|---|
| XT-25 | With `xlings.toml` present, a person-written `.xlings.json` in the same directory is not read as a declaration | `SCOPE-LEGACY-FILE` |
| XT-26 | With only `.xlings.json`, the project works as before: the keys of the table below are read; `"subos": "<n>"` (or `projectSubos`) reads as `base = "none"`, its state from `<project>/.xlings/subos/<n>/` | `SCOPE-LEGACY-FILE` |
| XT-27 | The first command that writes the scope (`install`, `use`, `remove`, `config --var`) generates `xlings.toml` from `.xlings.json`, says so in one line, and brings the state to `<project>/.xlings/` once (idempotent, recorded in the state's `schema`). Read-only commands and the dispatch never write the project directory. `self doctor --fix` does the same | `SCOPE-LEGACY-FILE` |
| XT-28 | A key that the table below does not map is not converted: no file is generated and the key is named (nothing is lost) | `SCOPE-LEGACY-FILE` |
| XT-29 | With both files present, writing commands say once that `.xlings.json` is no longer read and can be deleted when nobody on the team uses an older xlings; when the two `workspace`s differ the note names the difference. xlings does not write or synchronise `.xlings.json`. doctor's finding is `legacy_project_file` | `SCOPE-LEGACY-FILE` |

Mapping of a project's `.xlings.json`:

| `.xlings.json` | `xlings.toml` |
|---|---|
| `workspace` | `[workspace]` (same values) |
| `subos`, `projectSubos` | `base = "none"`; state moves from `.xlings/subos/<n>/` to `.xlings/` |
| `projectScope: false` | `project = false` |
| `mirror`, `lang`, `uiMode`, `theme`, `tui` | `mirror`, `lang`, `ui_mode`, `theme`, `[tui]` |
| `index_repos` | `[[index_repos]]` |
| `XLINGS_RES` | `[resource_servers]` |
| `xim` | `[default_index]` |
| `versions` | not a declaration: an older client's state, carried to `.xlings/.xlings.json` |

An older client does not know `xlings.toml`: a directory with only that file is not a project to it, and its
commands act on the home environment. Hence the note says "after everyone has upgraded", not "now".

## Example

```toml
# The tools this project uses
base = "develop"

[workspace]
mcpp = "2026.12.7.2"
node = { linux = "24.21.0", default = "22.11.0" }

[vars]
ANDROID_HOME = "${home}/Android/Sdk"

[runners]
ok = "xim:okrun@0.7.3"

[isolation]
network = true
write   = ["."]
```
