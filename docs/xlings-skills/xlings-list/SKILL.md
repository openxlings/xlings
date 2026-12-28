---
name: xlings-list
description: Use when checking what is installed and active in the current scope, or in every SubOS.
---

# xlings list

Lists the installed packages of the scope with their versions, the active
one marked.

## Examples

```
xlings list
xlings list gcc
xlings list --all
xlings list --subos dev
xlings list --json        # the record installed_packages: scope and packages
```

## Reads, writes, network

- `--json`: stdout is the command's record, one JSON document (warnings and errors on stderr).
- A row the SubOS's declaration selects is marked `declared`; one a constraint (`^16`) selects is the
  highest installed version it admits.
- A package another SubOS alone uses is not listed, though the store is one for both; the last line counts
  them and names `--all`.
- Reads the scope's records (`--all`: every SubOS). Changes nothing, no network.

## Related

`use` (switch), `info`, `remove`, `why`, `subos list` (the scopes).
