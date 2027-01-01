---
name: xlings-install
description: Use when installing packages into the active scope (a project's, a SubOS's or the global one), from an index, a local recipe or a downloaded bundle.
---

# xlings install

Installs packages and what they need, and declares the packages it is given in the
SubOS it acts on (`xlings.toml`, with the exact resolution in `xlings.lock`
beside it). A version becomes active where nothing else of that package is active;
`-u` (`--use`) makes it active anyway.

## Examples

```
xlings install gcc@16 cmake -y
xlings install node@22 -u -y
xlings install
xlings install --locked
xlings install gcc --no-declare -y
xlings install jq -g -y
xlings install jq --subos work -y
xlings install pytest --subos ci -y
xlings install local:mytool -y
xlings install gcc --reconfig -y
xlings install jq --platform openkal -y
xlings install --from ./bundle gcc -y
```

A package is `name`, `name@version` (a version, or a constraint such as `^16`), `ns:name` (from the index named ns) or
`local:name` (a recipe added with `xlings config --add-xpkg`). `xlings install`
alone installs what the project's `xlings.toml` declares (`[dependencies]`); outside a
project, what the SubOS's `~/.xlings/subos/<name>/xlings.toml` declares. It also takes the
declaration's `[envs]` and `[policy]`: with `[policy]` every program of the scope then starts
confined (Linux), or not at all (`env.isolation_unavailable`).

## Declares

- The SubOS is the project's inside a project, else the current SubOS's; `-g` the shell's
  home SubOS, `--subos <name>` that one (in a project, its `xlings.<name>.toml` and `xlings.<name>.lock`
  first: a SubOS beside the default, built on `xlings.toml`; `env.dependency_conflict` when their constraints cannot both hold). Only the packages named are written, as typed
  (`cmake@^4` writes `cmake = "^4"`), else the exact version resolved; the rest of the file stays
  as it was. `--no-declare` installs and writes neither file.
- `xlings install` alone installs what the file declares, at the versions `xlings.lock` keeps.
  `--locked` (CI) refuses before installing anything when the lock does not satisfy the file
  (`scope.lock_stale`) or an archive's checksum changed (`scope.lock_unreproducible`); it takes no
  package and resolves nothing again.
- `--platform <name>` takes the package from that platform alone: `openkal` (an image, which starts on every
  system), `host` (this system's own release), or a system by its name. The entry then says so,
  `jq = { version = "1.8.1", platform = "openkal" }`. Without it the SubOS's order decides (`[subos] platforms`), or
  this system's own first and then openkal; `xlings.lock` has the platform it came to.
- A file that cannot be written stops the install before it starts (`scope.declaration_not_writable`).
- Output: `scope:`, `declared:` (file, key, value, change) and `locked:` fields; the `declaration`
  data event says the same to an interface client.

## Reads, writes, network

- Reads the synced index (syncs it when there is none) and downloads the
  archives; directories added with `xlings config --add-archives` and
  `--from <dir>` are read first.
- Writes the home's store, the scope's records and shims; runs the package's
  install hooks.
- Scope: the project's inside a project, else the current SubOS; `-g` (`--global`) the
  shell's SubOS, `--subos <name>` that SubOS, `--system` the system layer.
- `-g` inside a project is the command as it would run outside of it: a name without a version is not the version the
  project declares, and an unusable `xlings.toml` does not stop it.
- A package another project or SubOS installed is used from the store: only its configuration runs here, and the files
  the others run are not replaced.

## Refusals

- Exit 0 means what was asked is in effect in this scope: in the store, registered here, and serving
  the programs it was to serve (`-u`, or nothing served them). A version a declaration keeps out
  fails with the declaration's way out; `interface install_packages` says it as `scope_change`.
- Not in the index: the error lists the closest names and how old the
  index snapshot is; `xlings update` syncs it.
- No release for the platform stated, or for any of the order: refused before anything is installed, naming the
  platforms that have one. A platform whose programs nothing here starts is refused (exit 2).
- `xvm.constraint_unsatisfied`: no version of the package meets the constraint; the newest there are
  and the two ways on are listed.
- `scope.declaration_unreadable`: the SubOS's `xlings.toml` is named with its line; nothing is
  installed into a file that cannot be read.
- A name without a namespace is the official index's package, else the only other one. "is ambiguous": several
  other indexes' packages have it; use `ns:name`. "publishes the same package": two indexes have one identity; run
  the `--rm-index-repo` line it gives.
- `xim.subos_absent`: `--subos` names no SubOS (`xlings subos list`).
- `cli.needs_confirmation`: agent mode without `-y`; exit 2.
- A step that needs the administrator is asked once after the install, or
  kept for `xlings self doctor --fix`.

## Waits

A command that changes the home takes its lock; a second one waits for the
first (`XLINGS_LOCK_TIMEOUT` seconds bounds the wait).

## Related

`search`, `info` (before), `use`, `list`, `why` (after), `remove` (undo), `download` (offline), `config --add-xpkg` (your own recipe), `self doctor` (when it fails).
