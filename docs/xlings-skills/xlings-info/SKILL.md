---
name: xlings-info
description: Use when reading what a package is - its description, its versions, where it comes from and what is installed of it.
---

# xlings info

Shows a package of the synced index: description, versions, its index and
what this home has of it.

## Examples

```
xlings info cmake
xlings info gcc@16
xlings info gcc --all-versions
xlings info cmake --json     # the record package_info
```

## Reads, writes, network

- `--json`: stdout is the command's record, one JSON document (warnings and errors on stderr).
- Reads the synced index and the home's records. Changes nothing.
- In an environment, `from` names the file and key that selects the active version (a declaration in
  `xlings.toml`, or a selection); `(ambient)` marks one the shell's environment gives, not the project.
- A dependency the version follows is marked `(follow)`; one that is not marked is bound to the version it was
  installed with.

## Refusals

- Not in the index: the closest names and how old the snapshot is
  (`xlings update`).

## Related

`search`, `install`, `use`, `index` (where it comes from).
