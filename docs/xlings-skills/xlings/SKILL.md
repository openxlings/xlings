---
name: xlings
description: Use xlings, the package manager with isolated SubOS environments - install and switch tools, work in a project's or a SubOS's scope, diagnose and report what goes wrong, add a package, or develop xlings.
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
  (read, reversible, irreversible, external) and scope (home, subos, host).

## Concepts

- package: `name`, `name@version`, `ns:name` (from the index ns),
  `local:name` (a recipe of your own). An index is a git repository of recipes.
- home: the store of every installed payload, the indexes, the configuration.
- active version: the one the shim runs; others stay installed (`use`).
- scope: where install, use and remove act. A project (a directory with
  `xlings.toml`, or an older `.xlings.json`) has its own; else the current SubOS; `-g` the global one,
  `--subos <name>` another, `--system` every user's layer.
- SubOS: an environment over the home with its own versions, shims and home
  directory; optionally a sandbox with a declared policy.

## Scenarios

| task | start with |
|---|---|
| find and install a tool | `search`, `info`, `install` |
| switch or pin a version | `use`, `list`, `profile` |
| a project's toolchain | `xlings.toml` + `xlings install` (`install`) |
| run something isolated or untrusted | `subos new`, `subos exec` |
| a machine without network | `download`, then `install --from` |
| the index is stale or missing a package | `update`, `index`, `config --add-xpkg` |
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

## Options of every command

`-y`/`--yes` answers a confirmation, `--agent` selects stable plain-text output, `-v`/`--verbose` adds the
steps, `-q`/`--quiet` leaves out what is not essential, `--ui-mode cli|tui|auto` picks the frontend for the
run and `--home <dir>` the home for the run, as `XLINGS_HOME` does.

## When xlings misbehaves

1. Read the error: its code and the commands under it are the first remedy;
   each command runs as written. `xlings --diagnostic-codes-json` lists every
   code and its ways out; `XLINGS_TRACE=diag` prints a diagnostic's record.
2. Look closer: `xlings self doctor`, `xlings self log` (the latest
   operations), `-v` on the command; `xlings --version` when a shim is odd.
3. Work around, and say that you did: `xlings self doctor --fix`,
   `install --reconfig`, another version, `xlings update`.
4. A defect of xlings or of a recipe: tell the user what you found and ask
   whether to report it (an issue) and whether to propose the fix (a PR).
   Never file without asking. With a yes: search the existing issues first;
   `xlings self log <trace> --bundle` makes the report's attachment without the
   user's paths or name; file to openxlings/xlings (a recipe's problem: to
   openxlings/xim-pkgindex, titled `[xpkg-report]: ...`), the body ending with
   `Authorship: ai-and-human` (a workflow labels it); then print the issue's and
   the PR's URLs for the user to review.

## Contribute

- A package: `xlings index --agent-skill-doc` (write, check, try, propose).
- xlings itself: https://github.com/openxlings/xlings (read `AGENTS.md`; its
  `.agents/skills/` hold building, testing and contributing).
- Documentation: https://github.com/openxlings/xlings/tree/main/docs
- The recipe format (xpkg): `docs/specs/xpkg.md` in the xlings repository.
