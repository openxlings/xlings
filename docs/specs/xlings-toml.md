# `xlings.toml`

> Status: in force from 2026.12.15.1 (design 2026-12-15-environment-declaration). Implemented in
> `libxlings/src/core/view`: the file in `declaration` (toml++ from mcpp-index), where a command acts and its
> layers in `scope` (`view::resolve`, `view::chain`, a project's places in `view::ProjectPlace`, which
> XT-4's lint holds every other unit to; a home environment's places are `luban.subos.home_view`'s), the
> variables in `envs`, the declared boundary in `isolation`. The state files are still opened by the
> configuration that reads them for the scope. A project's SubOSes beside one another (XT-40 to XT-47) are read in
> `declaration:compose`. The tables every SubOS shares (`[dependencies]`, `[envs]`,
> `[runners]`, `[policy]`, `[bindings]`) are also the "declaration" chapter of opensubos; this file adds the
> tables that are xlings' own and the mapping from a project's `.xlings.json`.

## Overview

One file describes one SubOS. Three files, three authors, the same at every layer:

| File | Written by | Where |
|---|---|---|
| `xlings.toml` | a person, an agent drafting for one, and `xlings install` and `remove` for the `[dependencies]` they change | a project's root (its presence makes the directory a project); the home's file `$XLINGS_HOME/xlings.toml` and a home SubOS `$XLINGS_HOME/subos/<n>/xlings.toml` (both optional) |
| [`xlings.lock`](xlings-lock.md) | commands | beside the declaration: what it resolved to on each platform |
| `.xlings.json` | commands | each SubOS's state directory: selections and records ([`.xlings.json`](xlings-json.md)) |

The declaration is the intent, the lock the resolution and the state the result. `xlings.toml` and `xlings.lock`
go into version control with the project; `.xlings/` does not.

## The vocabulary

Every top-level key of the file is a table of a closed vocabulary (XT-31). A person's settings are not keys of a
SubOS's file: they are `[xlings]`, which only the home's file holds.

| Table | For | Project | Home SubOS | Home |
|---|---|:-:|:-:|:-:|
| `[subos]` | the SubOS's identity | yes | yes | |
| `[dependencies]` | what the SubOS has | yes | yes | |
| `[envs]` | variables the SubOS gives its programs | yes | | |
| `[policy]` | the SubOS's boundary | yes | yes | |
| `[runners]` | the program format's runner | yes | yes | yes |
| `[bindings.<package>]` | how a version is bound to what it depends on | yes | yes | yes |
| `[[index]]` | recipe sources | yes | | yes |
| `[xlings]` | a person's settings | | | yes |
| `[extensions.<owner>]` | an owner's keys, kept and never interpreted | yes | yes | yes |

## Clauses

Clauses are numbered `XT-n` and use **must**, **must not** and **may**. The conformance case that covers a
clause is named beside it; the IDs are the requirements of `tests/ledgers/`.

### Where it is read

| Clause | Text | Case |
|---|---|---|
| XT-1 | A directory is a project when it holds `xlings.toml`, or (compatibility, XT-26) a `.xlings.json` that does not say `projectScope = false`. The search walks from the working directory to the root and stops at the first project; a directory that holds `.xlings.json` and `subos/` is a home and ends the search | `SCOPE-BASE` |
| XT-2 | A project's state directory is `<project>/.xlings/`. A project's name is `[subos].name`, else its directory's name | `SCOPE-BASE` |
| XT-3 | The home's `xlings.toml` and a SubOS's `xlings.toml` are optional. Without them every value of that layer is a selection. A table of another file's vocabulary is refused, naming where it goes. A SubOS's directory is never a project root | `SCOPE-BASE` |
| XT-4 | Only the scope module opens these files; no other code joins their paths (`tools/lint_scope_paths.sh`) | lint |

### The layers and their order

| Clause | Text | Case |
|---|---|---|
| XT-5 | A scope's chain is, top down: the project (when there is one), the shell's SubOS (ambient, XT-34), the home's file, the built-in defaults. Within a layer a declaration (`xlings.toml`) comes before a selection (`.xlings.json`) | `SCOPE-PIN-PRECEDENCE` |
| XT-6 | Every value in the composed content table carries its origin: the layer, the file and the key | `SCOPE-PIN-PRECEDENCE` |
| XT-7 | A command must not make a selection take effect over a declaration of the same layer or a higher one. `use` of a target the declaration pins fails with `xvm.pinned_by_declaration`, naming the file and key, and gives the two ways out (`xlings install <package>@<version>`, which changes the declaration; `use <package> <version> -g`, which switches the shell's home SubOS) | `SCOPE-PIN-PRECEDENCE` |
| XT-8 | A selection a declaration overrides is not an error: `info` and `list` report the origin of the version in effect; `self doctor --fix` clears the overridden selection | `SCOPE-PIN-PRECEDENCE` |

### Vocabulary and identity

| Clause | Text | Case |
|---|---|---|
| XT-31 | The tables are those of the vocabulary above and no others. A table not in it, a key not in a table's list, or a table the file's kind does not hold stops the commands that act on the scope; the message names the line, says what to write, and gives the vocabulary's nearest name when one is within two edits. A name an earlier xlings used (`[workspace]`, `[vars]`, `[isolation]`, `base`, `project`, a person's setting as a top-level key) is answered with what it became | `SCOPE-LEGACY-FILE` |
| XT-32 | `[subos]` holds `name`, `version`, `description`, `authors`, `license`, `kind` (`view`, the default, or `rootfs`), `from` (the base of a `rootfs`, only with it), `standalone` (XT-42) and `platforms` (XT-50). `name` is letters, digits, `.`, `_` and `-`, starting with a letter or a digit | `SCOPE-BASE` |

### `[dependencies]`

```toml
[dependencies]
gcc   = "16.1.0"                                   # exact
cmake = "^4"                                       # a range
node  = { linux = "24.21.0", default = "22.11.0" } # by platform
llvm  = { version = "23.1", platform = "openkal" } # of one platform (XT-51)
"myteam:cpp-tools" = "1.2"                         # a package of another index
```

| Clause | Text | Case |
|---|---|---|
| XT-14 | A key is a package: a bare name is a package of the default index, `"index:name"` (quoted: `:` is not a bare key's character) one of another. A bare name the default index has no package of is the only other index's package of that name, and is refused with the full names where there are several; the lock keeps the package it led to ([xlings.lock](xlings-lock.md), XL-10). Each entry is a package of its own: `duo` and `"intel:duo"` are both installed and locked, and a command both have is served by the one the scope's selection names, the default index's until `use` says otherwise (2026.12.28.1). A value is a constraint, a table of constraints keyed by platform (`linux`, `macosx`, `windows`, `openkal`) with an optional `default`, read by the SubOS's order of platforms (XT-50): the first platform of the order the table has answers, and a table with none of them and without `default` declares nothing here; or a constraint and the platform it is for (XT-51) | `SCOPE-BASE` |
| XT-33 | A constraint is the xpkg grammar and has one parser (`xlings.core.semver`, the one `install <package>@<constraint>`, `runner` and a recipe's `deps` use): an exact version (three fields or more), a prefix (`16`, `1.2.*`), `^`, `~`, comparisons joined by spaces (`>=16 <17`), or a version the index keys by name (`latest`). Text that is none of these is a file that cannot be used, with the value named | `SCOPE-BASE` |
| XT-15 | A declared version that is not installed in the scope is `xvm.pinned_version_missing`, whose way out is `xlings install`. The dispatch must not run another version in its place | `SCOPE-PIN-PRECEDENCE` |

### `platforms`: where packages are taken from

```toml
[subos]
platforms = ["openkal", "host"]
```

A package has releases for platforms ([xpkg](xpkg.md) §4.10): `linux`, `macosx` and `windows`, whose programs the
system of that name starts, and `openkal`, whose programs are images and start on each of them through a runner. A
platform is a property of a release beside its version, and no part of it.

| Clause | Text | Case |
|---|---|---|
| XT-50 | (2027.1.2.1) `platforms` is the order packages are taken from: for each package, the first platform of it that has a version for the constraint and this processor. Its values are `host` (the system xlings runs on), `openkal`, `linux`, `macosx` and `windows`, each once. Without it the order is the system's own platform, then `openkal`. A platform whose programs nothing here starts is passed over: it is neither the system's own nor one whose format `[runners]` or an installable runner starts. Where the system starts images alone, `host` is `openkal`. A project's order is its own, else the one of the files it is built on (XT-43), which must agree, else the one of the environment it is used in. An environment of a person's own home in a Luban system that states none takes its packages in the system's order | `PLATFORM-ORDER` |
| XT-51 | (2027.1.2.1) `{ version = "<constraint>", platform = "<platform>" }` is a constraint for one platform: no other is taken, whatever the order says. `install <package> --platform <platform>` writes this form, and a later `install <package>@<version>` of that package keeps the platform; without `--platform` an entry is the version alone, and the lock has the platform it came to ([xlings.lock](xlings-lock.md), XL-11). A platform that is stated and cannot be had is refused before anything is installed | `PLATFORM-STATED` |
| XT-52 | (2027.1.2.1) Releases of one version for several platforms are installed beside each other. A declaration and an install say which version; where both are there, the one in use stays in use, and `use <package> --platform <platform>` changes the platform and keeps the version. `update` stays on the platform in use. `remove <package>@<version>` of a version that is there of several platforms, with none stated, changes nothing and gives both commands (exit 2) | `PLATFORM-BESIDE` |

### `[envs]`

```toml
[envs]
ANDROID_HOME = "${home}/Android/Sdk"
PATH = { prepend = "${projectdir}/tools" }
```

"SubOS" is the whole SubOS; `env` is its variables, and the word is the same in the table, in
`xlings config --env`, `--envs`, `--prepend-env`, `--unset-env`, in `subos use --env` and in a package's `envs`.

| Clause | Text | Case |
|---|---|---|
| XT-16 | A value is a string (an assignment) or `{ prepend = "<string>" }`. Placeholders: `${home}`, `${subosdir}`, `${xlings_home}`; in a project also `${projectdir}`. Any name a package's `envs` may set may be set here. `[envs]` is a project's table; a home SubOS's variables are set with `xlings config --env` | `SCOPE-ENVS` |
| XT-17 | Precedence for one name: `envs` (upper layer before its lower) > the value already in the process > a package's `set` (fills only an unset name); `prepend` is joined in front, as for packages | `SCOPE-ENVS` |
| XT-18 | A project's `[envs]` reach a program only through `xlings install`: until the project has been installed, they are in no program's SubOS; after the file changes, the dispatch uses the values of the last install and says so once (`scope.declaration_pending`) | `SCOPE-ENVS-PROJECT-INSTALL` |

### `[runners]`

```toml
[runners]
ok = "xim:okrun@0.7.3"
```

| Clause | Text | Case |
|---|---|---|
| XT-19 | A key is a program format, a value a package and a version condition in the `deps` syntax. The file selects a runner; it never brings a command (commands come only from an installed package's `runs`) | `RUNNER-SCOPE-CONFIG` |
| XT-19a | A value `native` starts that format on the SubOS's kernel (the format table); `native` itself is the kernel's full name `<system>-<arch>` (`linux-x86_64`; a processor by any of its names, `linux-aarch64` and `linux-arm64` are one), and `ok` where the system starts images itself. A project's table is over its SubOS's, a SubOS's over the home's | `FORMAT-NATIVE-REGISTER`, `FORMAT-FULL-NAME` |

### `[policy]`

```toml
[policy]
extends    = "private"        # a preset: dev, private, locked
grants     = ["gpu"]          # asked for at every start, within the preset's limit
net        = "none"           # host, none; nat and proxy: XT-22a
mounts     = [".:rw", "${home}/Android/Sdk:ro"]
no_degrade = true
```

The keys are the words of an instance's policy (`luban.subos.policy`): the preset, the grants, the network and
its proxy, the mounts in the `--mount` form `HOST[:INSIDE][:ro|rw]`, and `no_degrade`. The other fields of that
policy (`fetch`, `observe`, `identity`) are set on an instance's policy and are not keys here.

| Clause | Text | Case |
|---|---|---|
| XT-20 | Writing `[policy]` selects the `sandbox` level for every program the SubOS starts, through shim dispatch and through entering alike. `mounts` defaults to the directory of the declaring file, writable; `net` to `host`; `extends` to `dev`. A relative host path is relative to the declaring file; placeholders as XT-16 | `ENV-SANDBOX-DECLARED` |
| XT-20a | A program of it sees the system's programs and the home read-only, a `/home` and `/tmp` of its own, the paths of `mounts` with their modes, and the network its `net` says. The scope's own state (a project's `.xlings/`, a home environment's files other than `home/` and `tmp/`) stays read-only beneath a written path. Its variables are those the dispatch gives it; `LUBAN_ENVIRONMENT` names the environment | `ENV-SANDBOX-DECLARED` |
| XT-20b | A program started from inside a SubOS starts as it is: the SubOS adds no second layer | `ENV-LAYER-ONLY` |
| XT-20c | `grants` are within the preset's `grants_allowed`: `locked` allows none, so `extends = "locked"` with `grants = ["gpu"]` is refused as `env.grant_not_allowed` (exit 13), naming the line of the grant and of `extends`. A granted capability the host cannot give degrades and is said, unless `no_degrade`, which refuses the start. The grant is the requirement and the authorisation in one place | `ENV-SANDBOX-DECLARED` |
| XT-21 | It only narrows, and takes effect only through `xlings install` (as XT-18) | `ENV-SANDBOX-DECLARED` |
| XT-22 | When no back end on this machine can enforce it, the program must not start; the diagnostic is `env.isolation_unavailable` with a runnable way out. It must not run unconfined. The boundary is enforced by a kernel back end on Linux; on macOS and Windows it is refused with that said | `ENV-SANDBOX-UNAVAILABLE` |
| XT-22a | `net = "nat"` and `net = "proxy"` are set up before a program runs, and a program of the SubOS is started as it is: where either is declared the program must not start (XT-22), and never finds the system's network instead. An instance's own policy has both (`subos config <name> --net`), for what `subos use`, `exec` and `start` begin | `ENV-SANDBOX-UNAVAILABLE` |

### `[bindings]`

```toml
[bindings.editor]
git = "follow"    # the editor runs on the git the scope has active, within the range it asks

[bindings."llama.cpp"]
ggml = "bound"    # llama.cpp keeps the ggml it was installed with
```

A version that depends on another program is `bound` to the version its install resolved, or `follow`s the
version the scope has active (design 2026-12-14, E2); the recipe writes which, and the scope may write the
other. A package's table names the package, so a package name with a dot needs no escape.

| Clause | Text | Case |
|---|---|---|
| XT-30 | `[bindings."<package>"]` holds `<dependency> = "bound"` or `"follow"`, each name as the index names it without its index. The scope's table is over the recipes' kinds for the edges it names, and the project's over its SubOS's over the home's | `XVGRAPH-BINDINGS` |
| XT-30a | A package entry that is not a table, or a value other than the two, is a file that cannot be used (XT-23), with the key named. The dotted form (`"editor.git" = "follow"`) is answered with the nested form to write | `XVGRAPH-BINDINGS` |

### `[[index]]` and `[xlings]`

`[[index]]` is the recipe sources of the file's scope, in the fields of `index_repos` (`name`, `url`, `source`). `[xlings]`
is a person's settings and only the home's file holds it; a project's file that holds it is refused with where it
goes, so a setting never travels with a repository.

| `[xlings]` key | `.xlings.json` | Meaning |
|---|---|---|
| `mirror` | `mirror` | `GLOBAL`, `CN` |
| `lang` | `lang` | `auto`, `zh`, `en` |
| `ui_mode` | `uiMode` | `auto`, `cli`, `tui` |
| `theme` | `theme` | a path reference or a shipped theme's name; relative to the declaring file |
| `icons` | `icons` | the icons a terminal shows: `auto` (the theme's), `line`, `block`, `ascii` |
| `tui` | `tui` | the tui front end's settings |
| `resource_servers` | `XLINGS_RES` | resource servers, same forms |
| `default_index` | `xim` | where the default index comes from |

### Commands write `[dependencies]`

| Clause | Text | Case |
|---|---|---|
| XT-36 | `install <package>[@<constraint>]` adds an entry to `[dependencies]` of the SubOS it acts on and `remove <package>` deletes it: a project's `xlings.toml`; with `-g`, the shell's home SubOS's; with `--subos <n>`, that SubOS's; outside a project, the shell's home SubOS's. The file is made, holding only `[dependencies]`, when it is absent. A constraint typed after `@` is written as typed; with none, the exact version the install resolved to. A package already declared and named again without a version is installed as its declaration says and its entry is left as it is. A package named twice in one command is declared as the first version named. Only the packages the command names are written, never their dependencies (those are in the lock) | `SCOPE-DECLARATION-EDIT` |
| XT-37 | The write keeps every other byte of the file: comments, order, quoting, blank lines and line ending. It reads the result again, and writes nothing unless that says what the file said before with exactly that entry changed. An entry declared by platform (`node = { linux = … }`) is not replaced by a command: `scope.declaration_not_writable` says the line to write by hand. The writer is checked before anything is installed: a file or directory that cannot be written stops the command with the way `--no-declare` | `SCOPE-DECLARATION-EDIT` |
| XT-38 | `--no-declare` installs or removes without writing the declaration or the lock. `remove` of a whole package from its SubOS takes the entry out. `remove` of one version, or from every SubOS, leaves the declaration as it is while a version installed there meets it; where it takes the last one that does, a home SubOS no longer declares the package, and a project's file is left as it is, which is said (`still declared in project <name>`) | `SCOPE-DECLARATION-EDIT` |
| XT-39 | The words a command says about where it acted come from the scope it acted on and name a project or a SubOS, never a file: `in project <name>`; `in subos <n>`; `in subos <n>, not in this project` for `-g` in a project; `in the system layer` for `--system`. One line says what was declared (`declared in project app`), and with `-v` the lock (`versions locked in project app +4`). The words never include "global" or a statement that there is no project. An agent's text and the interface carry the scope, the declared entries with their file and the lock as fields, always | `SCOPE-DECLARATION-EDIT` |

### An update and the declaration

| Clause | Text | Case |
|---|---|---|
| XT-48 | `update <package>` of a declared package moves it to the newest version its constraint admits, and the lock with it. Where the constraint is a version alone, which is what `install` writes, nothing newer is admitted, and what follows depends on whose the file is. In a home SubOS the package moves to the newest version of the index and the entry is written anew. In a project the file stays, since it is what the people of the project agreed on, and a newer version is named with the command that declares it: `xlings install <package>@<version>` | `SCOPE-DECLARATION-EDIT` |
| XT-49 | A version that is declared and not installed is that, in `list` (`not installed`) and in `self doctor` (whose way out is `xlings install`), and no damage of the SubOS. `self doctor` in a project checks what the project's own files select: the environment it is laid on (XT-34) is checked from outside it. Whether it is installed is asked of the package's `configured` record, not of the programs it registers: a package whose programs have other names (`powershell`: `pwsh`) is not reported | `SCOPE-PIN-PRECEDENCE` |

### Programs the declaration does not name

| Clause | Text | Case |
|---|---|---|
| XT-34 | A program the SubOS declares comes from the SubOS only. A program it does not declare resolves from the shell's SubOS, then the home's default SubOS, then the built-in defaults, and the answer carries the origin `ambient` with the layer's name; `info <program>` and `list` show it. The dispatch writes no line for it | `SCOPE-BASE` |
| XT-34a | The fall-through is closed when `XLINGS_CLOSED=1`, when the file declares `[policy]`, and for an entered SubOS. A program the closed scope does not declare is `scope.not_in_subos`, naming the layer it exists in and the two ways out (`xlings install <package>`, `xlings install -g <package>`) | `SCOPE-BASE` |
| XT-35 | No key of a file selects the shell's SubOS, and a command writes only the project's own layer: the shell's SubOS is read, never written by a project's command. The files of a project may be built on one another (XT-40 to XT-47) | `SCOPE-BASE` |

### A project's SubOSes beside one another

| Clause | Text | Case |
|---|---|---|
| XT-40 | A project's SubOSes are its files: `xlings.toml` is the default, `xlings.<name>.toml` the variant `<name>` (letters, digits, `_` and `-`). `xlings.toml` makes the directory a project (XT-1); a variant does not | `SCOPE-VARIANT` |
| XT-41 | In a project, `--subos <name>` names the variant when `xlings.<name>.toml` is there, before a home SubOS of that name. `subos use <name>` enters it: the shell carries `XLINGS_PROJECT_SUBOS=<name>`, and the project's commands in it act on the variant. The variant's `[policy]` is the one that holds; `subos use <name>` takes no isolation flag | `SCOPE-VARIANT` |
| XT-42 | A variant is built on `xlings.toml` unless it says otherwise. `name = { path = "<file>" }` in `[dependencies]` names a SubOS it is built on: a file beside the one that names it (`xlings.toml` or `xlings.<name>.toml`), nothing else in the table; naming one is leaving the default, and several are read in the order written. `[subos] standalone = true` is built on nothing. A file is built on once however often it is met. A cycle, a file that is not there, a path that is not a file beside this one and a file that names itself stop the commands that act on the SubOS, with the line | `SCOPE-VARIANT` |
| XT-43 | What a SubOS is built on contributes its `[dependencies]`, `[envs]`, `[runners]`, `[bindings]` and `[[index]]`. Of `[subos]` it contributes `platforms` alone (XT-50), and no `[policy]` or `[extensions]`: the identity and the boundary are the file's own. A home SubOS's file names no SubOS by path | `SCOPE-VARIANT` |
| XT-44 | The constraints that the files put on one package must hold at once: they are joined into the comparators every one of them satisfies (an exact version that satisfies the others is that version; by platform, `default` applies where a file has no line for the platform). When no version can, the SubOS cannot be used: `env.dependency_conflict` names each file and line, the commands that act on it stop before anything changes, and the default and the other variants go on | `SCOPE-VARIANT` |
| XT-45 | A variable, a runner, a binding or an index that two files it is built on set differently is for the SubOS's own file to settle: its own entry stands over what it is built on; with none, the files conflict as in XT-44. A file's own entry always stands over what it is built on | `SCOPE-VARIANT` |
| XT-46 | `install` and `remove` act on one file: the entry is written to the SubOS's own file and recorded in its own lock, `xlings.<name>.lock` (`xlings.lock` for the default). That lock holds the closure of the whole SubOS on the platform and starts from the rows the locks of the files it is built on hold. A package that only a file it is built on declares is not removed from here (`scope.declaration_not_writable`, nothing changed): that file's SubOS removes it | `SCOPE-VARIANT` |
| XT-47 | The SubOSes of a project share its store and its records (`.xlings/`); what each runs is what it declares (XT-34, with XT-34a per SubOS). `subos list` lists them, `subos info [<name>]` names the project and what it is built on, `subos new <name> --project` writes `xlings.<name>.toml` (`[subos] name = "<project>-<name>"`, built on `xlings.toml`, which must be there), and `subos remove <name>` refuses: the file is the project's | `SCOPE-VARIANT` |

### Unknown keys and versions

| Clause | Text | Case |
|---|---|---|
| XT-23 | A table or key this client does not know stops the commands that act on that scope, with the key named and the nearest known name; it is never ignored (an ignored `[policy]` would run programs unconfined). An older client reads a table this one added as unknown and stops there, which is the file's version gate | `SCOPE-LEGACY-FILE` |
| XT-24 | A malformed file is "could not read", named with its line and fix; it is never read as empty. A table whose keys cannot be told apart (a platform key beside `path`) is malformed, the line named | `SCOPE-LEGACY-FILE` |

### A project with only `.xlings.json`

| Clause | Text | Case |
|---|---|---|
| XT-25 | With `xlings.toml` present, a person-written `.xlings.json` in the same directory is not read as a declaration | `SCOPE-LEGACY-FILE` |
| XT-26 | With only `.xlings.json`, the project works as before: the keys of the table below are read; `"subos": "<n>"` (or `projectSubos`) is the project's own SubOS, which resolves nothing from the shell's, its state from `<project>/.xlings/subos/<n>/` | `SCOPE-LEGACY-FILE` |
| XT-27 | The first command that writes the scope (`install`, `use`, `remove`, `config --env`) generates `xlings.toml` from `.xlings.json`, says so in one line, and brings the state to `<project>/.xlings/` once (idempotent, recorded in the state's `schema`). Read-only commands and the dispatch never write the project directory. `self doctor --fix` does the same. The generated project resolves ambiently (XT-34); `XLINGS_CLOSED=1` closes it as the legacy file's own SubOS was | `SCOPE-LEGACY-FILE` |
| XT-28 | A key that the table below does not map is not converted: no file is generated and the key is named (nothing is lost). A person's setting (`mirror`, `lang`, `uiMode`, `theme`, `icons`, `tui`, `XLINGS_RES`, `xim`) and `projectScope` are such keys: the first belong in the home's file or `xlings config`, the second has no table, since a file that lists dependencies without being a project root is a home SubOS's file | `SCOPE-LEGACY-FILE` |
| XT-29 | With both files present, writing commands say once that `.xlings.json` is no longer read and can be deleted when nobody on the team uses an older xlings; when the two `workspace`s differ the note names the difference. xlings does not write or synchronise `.xlings.json`. doctor's finding is `legacy_project_file` | `SCOPE-LEGACY-FILE` |

Mapping of a project's `.xlings.json`:

| `.xlings.json` | `xlings.toml` |
|---|---|
| `workspace` | `[dependencies]` (same values) |
| `subos`, `projectSubos` | `[subos] name`; state moves from `.xlings/subos/<n>/` to `.xlings/` |
| `index_repos` | `[[index]]` |
| `versions` | not a declaration: an older client's state, carried to `.xlings/.xlings.json` |

An older client does not know `xlings.toml`: a directory with only that file is not a project to it, and its
commands act on the home SubOS. Hence the note says "after everyone has upgraded", not "now".

## Example

```toml
# The tools this project uses
[subos]
name = "app"

[dependencies]
mcpp = "2026.12.7.2"
node = { linux = "24.21.0", default = "22.11.0" }

[envs]
ANDROID_HOME = "${home}/Android/Sdk"

[runners]
ok = "xim:okrun@0.7.3"

[policy]
net    = "none"
mounts = [".:rw"]
```
