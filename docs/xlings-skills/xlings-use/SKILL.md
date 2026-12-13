---
name: xlings-use
description: Use when switching the active version of an installed tool, or listing the versions installed of it.
---

# xlings use

With a version: makes it the active one in the scope. With a name alone:
lists the installed versions and changes nothing.

## Examples

```
xlings use gcc 16
xlings use gcc@11
xlings use gcc
xlings use gcc --all
xlings use llvm 22 --strict
xlings use node 22.11.0 -g     # in the shell's SubOS, not the project's
```

## Reads, writes, network

- Writes the scope's active version and shims. No network.
- A program the new release does not have keeps its old version, and the
  output names it; `--strict` refuses such a switch.

## Refusals

- Exit 0 means the version serves the program in this scope; `interface use_version` says it as
  `scope_change`.
- `xvm.not_in_subos`: the version is not installed in this scope
  (`xlings install <name>@<version>`).
- `xvm.unknown_target`: the name is not one this home knows.
- `xvm.pinned_by_declaration`: the project's (or outside a project, the
  environment's) `xlings.toml` pins another version, so this one would never
  run here (change it there, then `xlings install`; in a project, or `-g`).

## Related

`list`, `install` (a version not here), `profile` (record and restore a set), `subos use` (another environment).
