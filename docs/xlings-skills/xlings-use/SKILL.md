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
xlings use duo 3-intel        # a version registered with the flavor `intel`; as `xlings use duo` lists it
xlings use llvm 22 --strict
xlings use jq --platform openkal   # the version in use, of another platform; `host` for this system's own
xlings use zlib 4 --force     # although a version that follows it would be left outside its range
xlings use node 22.11.0 -g     # in the shell's SubOS (`--global`), not the project's
```

## Reads, writes, network

- Writes the scope's active version and shims. No network.
- `xlings use xlings <version>` selects the home's xlings (every SubOS and project; a root system with
  its own keeps it); a later version's door becomes the entry, an earlier one leaves the entry as it is.
- A program the new release does not have keeps its old version, and the
  output names it; `--strict` refuses such a switch.

## Refusals

- Exit 0 means the version serves the program in this scope; `interface use_version` says it as
  `scope_change`.
- A version that is installed for several platforms is answered by the SubOS's order of platforms; `--platform <name>`
  names one.
- "is registered by several": versions of several flavors or packages answer the request and none is the
  unflavored line of the official index; name one of those listed.
- `xvm.not_in_subos`: the version is not installed in this scope
  (`xlings install <name>@<version>`).
- `xvm.unknown_target`: the name is not one this home knows.
- `xvm.use_breaks_dependent`: an installed version `follows` this tool (its recipe
  says `bind = "follow"`) and requires a range the version excludes. The refusal names the
  dependent and its range and offers the installed versions every such dependent allows;
  `--force` switches anyway, and `xlings subos new <name> --from <current>` switches in
  a SubOS of its own. A version that is `bound` (the default) is not refused: the
  switch says once which version it keeps running on.
- `xvm.pinned_by_declaration`: the project's (or outside a project, the
  SubOS's) `xlings.toml` pins another version, so this one would never
  run here (change it there, then `xlings install`; in a project, or `-g`).

## Bindings

A scope's `xlings.toml` may write `[bindings]` (`"<package>.<dependency>" = "bound" | "follow"`) over
the recipes' kinds; the project's table is over the SubOS's, and that over the home's. A program
starts with the versions it is bound to first on its `PATH`, whatever its caller had or reset. A key that
names no dependency makes the file unusable and is named.

## Related

`list`, `install` (a version not here), `profile` (record and restore a set), `subos use` (another SubOS).
