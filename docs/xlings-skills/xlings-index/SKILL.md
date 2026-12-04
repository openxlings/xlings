---
name: xlings-index
description: Use when listing or pinning the package indexes, checking recipes against the xpkg format, or adding a package of your own or to the official index.
---

# xlings index

The indexes are git repositories of recipes (`pkgs/<letter>/<name>.lua`);
`xim` is the official one (https://github.com/openxlings/xim-pkgindex).

## Examples

```
xlings index list
xlings index list --json
xlings index use xim <snapshot>
xlings index use xim latest
xlings index check ./pkgs/m/mytool.lua
xlings index check . --json
```

## Reads, writes, network

- `list` reads the configured indexes and the snapshots they publish.
- `use` pins an index to a snapshot (or back to `latest`) in the home.
- `check` reads recipes on disk and reports each finding with its line; it
  changes nothing.

## Add a package

1. Look first: `xlings search <name>`, `xlings info <name>`; an index of
   your own is `xlings config --index-repo <ns>:<url>`.
2. Write the recipe: `docs/30-authoring-a-package.md` and the format
   `docs/specs/xpkg.md` in the xlings repository; an existing recipe of the
   same kind in xim-pkgindex is the best template.
3. Check and try it, then take it away:

```
xlings index check ./mytool.lua
xlings config --add-xpkg ./mytool.lua
xlings install local:mytool -y
xlings remove mytool -y
xlings config --remove-xpkg mytool
```

4. Propose it with the user's consent: a pull request to
   openxlings/xim-pkgindex (label `add-xpkg`; `update-xpkg` for a new version)
   whose CI installs it on every platform; print its URL for the user.

## Related

`search`, `info` (what exists), `update` (sync), `config --add-xpkg`
(local recipes), `install local:<name>`.
