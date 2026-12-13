---
name: xlings-search
description: Use when looking for a package by name or keyword, or listing a category such as the desktops.
---

# xlings search

Lists the packages of the synced indexes whose name or description matches.

## Examples

```
xlings search python
xlings search --category luban-desktop
xlings search python --json   # the record packages
```

## Reads, writes, network

- `--json`: stdout is the command's record, one JSON document (warnings and errors on stderr).
- Reads the synced indexes (syncs them when there are none). Changes nothing.

## Next

`xlings info <package>` shows a package's versions and what it is;
`xlings install <package>` installs it.

## Related

`info`, `install`, `update` (a stale index), `index --agent-skill-doc` (a package that is not there).
