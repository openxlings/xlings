---
name: xlings-remove
description: Use when removing a package, one version or every version, from the active scope, one SubOS or every SubOS.
---

# xlings remove

Removes a package from the scope. A payload another scope still uses stays
in the store and the output names who keeps it. Removing the whole package also takes its
entry out of the SubOS's `xlings.toml`, and its rows out of `xlings.lock`, when nothing
else declared needs them; `--no-declare` removes and writes neither. So does removing the last
installed version that a home SubOS's declaration admits; a project's declaration stays, and the
output says so.

## Examples

```
xlings remove ninja -y
xlings remove gcc@11 -y
xlings remove gcc --all -y
xlings remove jq -g -y
xlings remove ninja --no-declare -y
xlings remove jq --subos work -y
xlings remove jq --all-subos -y
xlings remove gcc --unused --dry-run
xlings remove gcc --older-than 16 --dry-run
xlings remove broken --force -y
xlings remove jq@1.8.1 --platform linux -y
```

## Reads, writes, network

- Writes the scope's records and shims; deletes payloads nothing else uses;
  runs the package's uninstall hook. No network.
- Scope: as install (`-g`/`--global`, `--subos`, `--all-subos`).
- `--unused` removes every installed version that nothing uses, in every SubOS: one that is not active in a
  SubOS or a known project, not the running xlings, not linked or needed by an installed package. It lists what
  goes and what stays with the reason, then asks once; `--dry-run` only lists. `--older-than <version>` is the
  same for the versions older than it.

## Refusals

- One package per command: `xlings remove ripgrep gh`, where `gh` is an
  installed package and not a version of ripgrep, is a usage error (exit 2)
  naming `xlings remove ripgrep` and `xlings remove gh`.
- A name without a namespace is the package of that name installed in the scope, the official index's when several
  are. `xim.ambiguous_target`: several others are and it is not; the error has the command for each (exit 2).
- A version that is installed for several platforms: nothing changes and the command for each is given (exit 2);
  `--platform <name>` says which.
- `xim.remove_absent`: not installed in this scope; the error names the
  scope that has it and the command (`--subos <name>`).
- Other packages depend on it, or programs of a format it runs that no other
  installed runner would start: they are listed; `--force` removes it anyway. A package bound to the
  version (the default: it runs on exactly the version its install resolved) is named as `bound`; one
  that follows the scope's version blocks only when no other version meets its range.
- `xim.uninstall_hook_failed`, `xim.uninstall_recipe_unavailable`: the hook
  failed or its recipe is gone; `--force` removes without it.
- `cli.needs_confirmation`: agent mode without `-y`; exit 2.

## Related

`list` (what is installed where), `use` (keep another version), `subos list` (other scopes), `self doctor --fix` (a half-removed package).
