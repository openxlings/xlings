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
```

## Reads, writes, network

- Reads the scope's records (`--all`: every SubOS). Changes nothing, no network.

## Related

`use` (switch), `info`, `remove`, `why`, `subos list` (the scopes).
