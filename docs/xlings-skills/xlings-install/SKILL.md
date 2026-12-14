---
name: xlings-install
description: Use when installing packages into the active scope (a project's, a SubOS's or the global one), from an index, a local recipe or a downloaded bundle.
---

# xlings install

Installs packages and what they need. A version becomes active where nothing
else of that package is active; `-u` (`--use`) makes it active anyway.

## Examples

```
xlings install gcc@16 cmake -y
xlings install node@22 -u -y
xlings install
xlings install jq -g -y
xlings install jq --subos work -y
xlings install local:mytool -y
xlings install gcc --reconfig -y
xlings install --from ./bundle gcc -y
```

A package is `name`, `name@version`, `ns:name` (from the index named ns) or
`local:name` (a recipe added with `xlings config --add-xpkg`). `xlings install`
alone installs what the project's `xlings.toml` declares (`[workspace]`); outside a
project, what the environment's `~/.xlings/subos/<name>/xlings.toml` declares. It also takes the
declaration's `[vars]` and `[isolation]`: with `[isolation]` every program of the scope then starts
confined (Linux), or not at all (`env.isolation_unavailable`).

## Reads, writes, network

- Reads the synced index (syncs it when there is none) and downloads the
  archives; directories added with `xlings config --add-archives` and
  `--from <dir>` are read first.
- Writes the home's store, the scope's records and shims; runs the package's
  install hooks.
- Scope: the project's inside a project, else the current SubOS; `-g` (`--global`) the
  shell's SubOS, `--subos <name>` that SubOS, `--system` the system layer.

## Refusals

- Exit 0 means what was asked is in effect in this scope: in the store, registered here, and serving
  the programs it was to serve (`-u`, or nothing served them). A version a declaration keeps out
  fails with the declaration's way out; `interface install_packages` says it as `scope_change`.
- Not in the index: the error lists the closest names and how old the
  index snapshot is; `xlings update` syncs it.
- `xim.ambiguous_target`: several indexes have the name; use `ns:name`.
- `xim.subos_absent`: `--subos` names no SubOS (`xlings subos list`).
- `cli.needs_confirmation`: agent mode without `-y`; exit 2.
- A step that needs the administrator is asked once after the install, or
  kept for `xlings self doctor --fix`.

## Waits

A command that changes the home takes its lock; a second one waits for the
first (`XLINGS_LOCK_TIMEOUT` seconds bounds the wait).

## Related

`search`, `info` (before), `use`, `list`, `why` (after), `remove` (undo), `download` (offline), `config --add-xpkg` (your own recipe), `self doctor` (when it fails).
