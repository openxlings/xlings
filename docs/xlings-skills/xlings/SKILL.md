---
name: xlings
description: Use xlings, the package manager with isolated SubOSes - install and switch tools, declare a project's or a SubOS's toolchain in xlings.toml, diagnose and report what goes wrong, add a package, or develop xlings.
---

# xlings

xlings installs tools and libraries from package indexes into its home
(`~/.xlings`, or `XLINGS_HOME`), keeps versions side by side and puts the
active one on PATH through shims. This sheet is the map; go one level down
only for what the task needs:

- `xlings <command> --agent-skill-doc`: when to use a command, examples,
  effects, refusals and the commands related to it.
- `xlings <command> --help` (`--help --all`): every option.
- `xlings --command-reference-json`: the whole tree, each command's effect
  and scope (home, subos, host).

## Concepts

- package: `name`, `name@version`, `ns:name` (from the index ns), `local:name`
  (a recipe of your own). An index is a git repository of recipes.
- home: every payload, the indexes, the configuration. The active version of a package is the one
  its shim runs; others stay installed (`use`).
- SubOS: where install, use and remove act: a project's (a directory with an
  `xlings.toml`), else the shell's SubOS; `-g` that one, `--subos <name>` another.

## SubOSes and xlings.toml

One `xlings.toml` describes one SubOS: a project's (beside the code) or a
SubOS's (`~/.xlings/subos/<name>/xlings.toml`). Most files hold only:

    [dependencies]
    gcc = "^16"                # a version or a constraint: 16.1.0, 16, ^16.1, >=16 <17
    "fixture:tool" = "1.2.0"   # a package of another index, quoted

- `install <package>[@<constraint>]` installs, then writes the entry (as typed, else the exact
  version) and `xlings.lock` (exact versions, index, checksum). Commit both. `remove` takes it out.
- `xlings install` alone installs what the file declares, at the versions the lock keeps;
  `--locked` (CI) refuses when the lock does not satisfy the file and resolves nothing again.
  `update <package>` moves within the constraint. `--no-declare` writes neither file.
- What the file declares is what runs there: `use` of another version is refused
  (`xvm.pinned_by_declaration`; `install <package>@<version>` changes it). A program it does not
  declare comes from the shell's SubOS, marked `ambient`, unless `[policy]`,
  `XLINGS_CLOSED=1` or an entered SubOS closes that (`scope.not_in_subos`).
- Other tables: `[subos]` (name; `platforms`, the order packages are taken from: `["openkal", "host"]`), `[envs]`, `[policy]` (net, mounts, grants; Linux), `[runners]`,
  `[bindings]`, `[[index]]`. An unknown table or key stops the command and names the nearest valid one.
- `subos new --project` starts a project, `subos new ci --project` adds `xlings.ci.toml` built on `xlings.toml`
  (`--subos ci` acts on it); `subos use [ci]` enters one (prompt `(name)`, `[name]` for a sandbox), `subos info` says where commands act.
- Output names the SubOS once (`declared in xlings.toml`); `--agent` prints `scope:`, `declared:`, `locked:`.

## Scenarios

| task | start with |
|---|---|
| find and install a tool | `search`, `info`, `install` |
| pin a project's tools, reproduce them in CI | `[dependencies]` + `install`, commit both; `install --locked` |
| switch a version outside a declaration | `use`, `list`, `profile` |
| run something untrusted | `[policy] extends = "private"`, or `subos new --sandbox`, `subos exec` |
| no network, or a stale index or a missing package | `download`, `install --from`; `update`, `index` |
| something does not work | `self doctor`, `self log` (below) |
| drive xlings from a program | `--json`, `interface` |

## Agent mode

Pass `--agent` (or set `XLINGS_AGENT_MODE=1`): nothing waits for input; a
question becomes an error naming the option that answers it (usually `-y`),
exit 2. An error's first line names its code (`[error] xim.subos_absent: ...`);
the indented lines are facts, then the next commands. Add `-y` only for a
change the user asked for: removing a SubOS deletes the user's files.

| status | meaning |
|---|---|
| 0 | success |
| 1 | the command ran and failed |
| 2 | a usage error, or refused before anything ran (a confirmation nobody could give) |
| 13 | only the owner can do it, or the SubOS's policy refuses |
| 75 | a request is queued for the owner's approval |
| 124 | `subos exec --timeout` ran out |
| 125 | `subos exec` or `subos use` failed before entering |

Every command takes `-y`/`--yes`, `--agent`, `-v`/`--verbose`, `-q`/`--quiet`, `--ui-mode cli|tui|auto`, `--home <dir>`, `--system <os>-<arch>` (the home of another system, as `linux-aarch64`; `--at <dir>` states where it lies there).

## When xlings misbehaves

1. Read the error: its code and the commands under it are the first remedy; each runs as
   written. `xlings --diagnostic-codes-json` lists every code; `XLINGS_TRACE=diag` prints the record.
2. Look closer: `xlings self doctor`, `xlings self log` (the latest operations and the files
   they wrote), `-v`; `xlings --version` when a shim is odd.
3. Work around, and say so: `self doctor --fix`, `install --reconfig`, another version, `update`.
4. A defect of xlings or of a recipe: tell the user and ask whether to report it and propose the
   fix; never file without asking. Search the issues first; `xlings self log <trace> --bundle` makes
   an attachment without the user's paths; file to openxlings/xlings (a recipe: openxlings/xim-pkgindex,
   titled `[xpkg-report]: ...`), the body ending with `Authorship: ai-and-human`; print the URLs.

## Documentation

- https://github.com/openxlings/xlings/blob/main/docs/04-projects.md and `specs/xlings-toml.md`,
  `specs/xlings-lock.md`, `10-subos.md`, `generated/diagnostic-codes.md` (same directory tree)
- A package: `xlings index --agent-skill-doc`; xlings itself: https://github.com/openxlings/xlings
