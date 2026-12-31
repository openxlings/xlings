---
name: xlings-self
description: Use when checking, repairing, updating or reading the records of xlings itself and its home.
---

# xlings self

Manages xlings and its home: its version, its health, its records.

## Examples

```
xlings self doctor
xlings self doctor --fix
xlings self doctor --isolation --json
xlings self update
xlings self update --check
xlings self migrate --dry-run
xlings self log
xlings self log 3f2a --json
xlings self clean --dry-run
xlings self config
```

## Reads, writes, network

- `self config --json`: the record `home_config` on stdout, one JSON document.
- `doctor` reads; `doctor --fix` repairs derived state (shims, records,
  registrations), never a SubOS's home directory.
- `doctor` audits payloads and runtime with `--deep`, one package with `--scope <package[@version]>`, one
  SubOS with `--subos <name>`; `--fix` implies `--deep`, `--dry-run` previews the repairs, `--show-ok` (`--all`,
  deprecated) lists what is not a defect, `--reset-metadata` discards unreadable metadata.
- `doctor` reports a version that follows a tool and is left outside its range (`follows`, with the
  `xlings use` that repairs it) and a program of a format no runner can start (`runner`, with the install).
- `init --home <dir>` initializes a directory and selects it as the user's home; `--force` replaces a home
  already selected and moves nothing.
- `update --user` installs into this home even when xlings is a system package's.
- `log` marks an operation that wrote a SubOS's `xlings.toml` or `xlings.lock` (`[declared xlings.toml]`,
  `declared` in `--json`); `log <trace>` shows each entry written, the lock change and what was resolved.
- `log --bundle [file]` writes an operation and its side files in one file, the home's paths and the user's
  name taken out; `log --subos <name>` selects the latest operation on that SubOS.
- `update` installs and selects the newest xlings for the whole home (every SubOS and project), then the
  new version upgrades the home: one line each for the index, xlings and the home, steps under `-v` or
  on failure. Refused inside a SubOS session. `update --check` reads the index's pointer and says a
  newer version or an advisory for this one; it installs nothing.
- `migrate` runs the home's upgrade now (format steps, kept first in `state/upgrade-backups/`, then
  every SubOS's routes); `--dry-run` names the steps due and the files they would rewrite.
- `clean` deletes caches; `uninstall` (`-y`/`--yes` skips the question) removes xlings and, without
  `--keep-data`, its home.
- `log` reads the journal of operations under `<home>/logs/`.

## Refusals

- `xself.needs_confirmation`: `uninstall` with nobody to ask; exit 2.
- `xself.no_release_here`: `self install` from a program in no release package (a package's payload); `self init` makes a home with it.
- An administrator step kept by an install is run by `xlings self doctor --fix`.

## Related

`--version` (what a shim runs), `update` (the index), `config` (settings); reporting a defect: the root sheet, "When xlings misbehaves".
