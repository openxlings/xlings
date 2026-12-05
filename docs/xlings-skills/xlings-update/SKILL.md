---
name: xlings-update
description: Use when the package index is stale or a package should move to its newest version.
---

# xlings update

Without a package: syncs every configured index. With an installed package:
installs its newest version (along the version it was installed by, as
`gcc@16`) and makes it active. A package that is not installed is not
installed by update: the output names the install command.

## Examples

```
xlings update
xlings update cmake -y
xlings update gcc@16 -y
```

## Reads, writes, network

- Downloads index snapshots (and the package's archives); writes the home's
  index and, for a package, the scope as install does.

## Refusals

- An index that cannot be reached keeps its last snapshot and says so; the
  other indexes still update.
- A mirror's snapshot can lag the publisher: the update log says since when
  the mirror holds it.

## Related

`index list` and `index use` (snapshots and pins), `install`, `use`, `self update` (xlings itself).
