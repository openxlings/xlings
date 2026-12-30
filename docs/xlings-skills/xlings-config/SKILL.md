---
name: xlings-config
description: Use when reading or changing xlings's settings - language, mirror, indexes, local recipes, archive directories, runtime, a SubOS's variables.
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
xlings config --index-ttl 0                     # `update <pkg>` always asks the index (default 600 seconds)
xlings config --env GREETING=hello              # every program run in this SubOS sees it
xlings config --prepend-env PATH=/opt/tools/bin
xlings config --unset-env GREETING
xlings config --envs                            # its own and its packages', with where each comes from
```

## Reads, writes, network

- Writes the home's configuration. No network; a new index is fetched by
  `xlings update`.
- A recipe added with `--add-xpkg` is installed as `local:<name>`; `--remove-xpkg <name>` drops one.
- `--rm-index-repo <name>` and `--rm-archives <dir>` undo `--index-repo` and `--add-archives`.
- `--runtime <libc@version>` pins the home's default runtime (`glibc@latest` follows the newest installed).
- `--ui-mode cli|tui|auto`, `--theme <name|path|list>`, `--icons auto|line|block|ascii`, `--interactive <bool>` (inline prompts in `tui`) and
  `--update-notice <bool>` (say when a newer xlings is published) are display settings.
- `--hook-boundary held|off`: whether a package's hooks write only what they are for. `held` is the default; for one
  command, put `XLINGS_HOOK_BOUNDARY=off` in front of it. A project and a recipe do not change it.
- `--env`, `--prepend-env`, `--unset-env` write the SubOS's variables (`--subos <n>`, `-g`/`--global`):
  a value set here wins over the shell's, a package's only fills what is unset, a prepend goes in
  front. Applied by the shim and by `subos use`.

## Refusals

- `xim.overlay_refused`: the recipe cannot be taken (the error says why);
  nothing is added.
- `xim.overlay_identical`: the synced index already has the same recipe;
  nothing is added.
- `cli.setting_declared`: the home's `~/.xlings/xlings.toml` declares the
  setting (in `[xlings]`); change it there (`xlings config` shows the file). Nothing is written.

- In a project the variables are its `xlings.toml`'s `[envs]`, taken by `xlings install`: the
  command refuses to write them (`-g` writes the shell's SubOS instead).

## Related

`update` (after a new index), `index`, `install local:<name>`, `self config` (where things are).
