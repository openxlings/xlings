---
name: xlings-update
description: Use when the package index is stale or a package should move to its newest version.
---

# xlings update

Without a package: asks every configured index's publisher and says in one line what each did
(updated, up to date, kept). With an installed package: installs its newest version (along the version
it was installed by, as `gcc@16`) and makes it active. A package the SubOS's `xlings.toml` declares
moves to the newest version its constraint admits (`^16`), and `xlings.lock` follows; a version the
index keys by name (`lts`) moves with the index. An exact version admits only itself: in a home SubOS
the package moves to the newest one and the declaration is written anew; in a project the file is not
changed, and the output names the command that declares the newer version. A package that is not
installed is not installed by update: the output names the install command, and the network is not asked.
The package stays on the platform it is used from; `--platform <name>` moves it to another.

## Examples

```
xlings update
xlings update cmake -y
xlings update gcc@16 -y
xlings update jq --platform openkal -y
xlings update -v              # each index's step
```

## Reads, writes, network

- Reads each index's pointer (a few KB) every time; downloads a snapshot only when it is not the one
  already here. Writes the home's index and, for a package, the scope as install does.
- `xlings update <package>` takes a check made within `index-ttl` seconds (600 by default;
  `xlings config --index-ttl 0` asks every time) as current and says `up to date (checked N s ago)`;
  `xlings update` alone always asks.
- `interface update_packages` events: `index_synced` carries each index's state (`updated`, `unchanged`,
  `skipped`, `failed`) and `fresh`.
- Says a newer xlings every time (`update_available` for a machine); an advisory the index names for
  this version once a day.

## Refusals

- An index that cannot be reached keeps its last snapshot and the line says so with the reason (`not refreshed`,
  `kept`); the other indexes still update.
- Exit code of `xlings update`: 1 when the main index or one listed in `index_repos` was not refreshed; 0 when only
  one that came along with the main index was not, or the time limit (`XLINGS_UPDATE_TIMEOUT`) left one out. In a
  script that can go on with the index it has, state that: `xlings update || true`.
- `xlings update <package>` goes on with the index there is; its exit code is the package's.
- A mirror's snapshot can lag the publisher: the update log says since when the mirror holds it.

## Related

`index list` and `index use` (snapshots and pins), `install`, `use`, `config` (`--index-ttl`), `self update` (xlings itself).
