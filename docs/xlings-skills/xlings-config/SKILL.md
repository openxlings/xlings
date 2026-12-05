---
name: xlings-config
description: Use when reading or changing xlings's settings - language, mirror, indexes, local recipes, archive directories, runtime.
---

# xlings config

Without options: prints the configuration. With options: changes it.

## Examples

```
xlings config
xlings config --mirror CN
xlings config --lang en
xlings config --index-repo myns:https://example.com/index.git
xlings config --add-xpkg ./mytool.lua
xlings config --list-xpkg
xlings config --clear-xpkg stale
xlings config --add-archives /mnt/archives
```

## Reads, writes, network

- Writes the home's configuration. No network; a new index is fetched by
  `xlings update`.
- A recipe added with `--add-xpkg` is installed as `local:<name>`.

## Refusals

- `xim.overlay_refused`: the recipe cannot be taken (the error says why);
  nothing is added.
- `xim.overlay_identical`: the synced index already has the same recipe;
  nothing is added.

## Related

`update` (after a new index), `index`, `install local:<name>`, `self config` (where things are).
