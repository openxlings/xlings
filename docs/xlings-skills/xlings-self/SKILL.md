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
xlings self log
xlings self log 3f2a --json
xlings self clean --dry-run
xlings self config
```

## Reads, writes, network

- `self config --json`: the record `home_config` on stdout, one JSON document.
- `doctor` reads; `doctor --fix` repairs derived state (shims, records,
  registrations), never a SubOS's home directory.
- `doctor` reports a version that follows a tool and is left outside its range (`follows`, with the
  `xlings use` that repairs it) and a program of a format no runner can start (`runner`, with the install).
- `update` downloads and installs the newest xlings; it says the index and xlings in one line each, and
  shows its steps under `-v` or when one fails.
- `clean` deletes caches; `uninstall` removes xlings and, without
  `--keep-data`, its home.
- `log` reads the journal of operations under `<home>/logs/`.

## Refusals

- `xself.needs_confirmation`: `uninstall` with nobody to ask; exit 2.
- An administrator step kept by an install is run by `xlings self doctor --fix`.

## Related

`--version` (what a shim runs), `update` (the index), `config` (settings); reporting a defect: the root sheet, "When xlings misbehaves".
