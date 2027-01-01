---
name: xlings-subos
description: Use when creating, entering, running commands in, inspecting or removing SubOSes, isolated or sandboxed.
---

# xlings subos

A SubOS is a named set over the home: its own active versions, shims and
home directory, optionally a sandbox with a declared policy.

## Examples

```
xlings subos new work
xlings subos new box --sandbox=private
xlings subos list
xlings subos exec work -- make -j8
xlings subos exec box --timeout 10m -- ./run-tests
xlings subos start work --ttl 30m
xlings subos stop work -y
xlings subos status box --json
xlings subos remove work -y
```

`xlings subos <command> --agent-skill-doc` prints a command's own sheet.

## Reads, writes, network

- `subos list --json`: the record `subos_list` on stdout, one JSON document.
- `new`, `config`, `upgrade` write the home; `remove` deletes the
  SubOS and its home directory (the user's files).
- A root (`--rootfs`) is its owner's: `new --rootfs` needs `--owner <json>`, the owner file its
  owner wrote; making, rollback, export and boot of a Luban root are
  `luban new|rollback|export|write` (`subos.luban_tier` names the command).
- In a project, `list` also names the project's own SubOSes (`xlings.<name>.toml`, built on `xlings.toml`),
  `info <name>` says which files one is built on, and `remove <name>` refuses it: the file is the project's.
- `list --all` lists the Luban systems too; `doctor --fix` reinstalls a policy package whose payload is missing.
- `report --session <id>` and `log --session <id>` narrow to one session; `log --kind <kind>` (`ops`,
  `lifecycle`, `perm`, `exec`, `net`, `fs`; repeatable), `-n`/`--lines <n>` and `-f`/`--follow` read the
  events as they come.
- `upgrade --to <version>` moves it to a version of its edition or to the package that replaces it, `--dry-run`
  shows the plan; `pack --as <ns:name@version> --out <dir>` makes it a package tarball.
- `exec`, `use` and `start` run programs inside it; `--sandbox` isolates them
  (held by the kernel on Linux).

## Refusals and status

- Agent mode: `subos use` without `--cmd` is refused (it opens a shell);
  use `xlings subos exec <name> -- <command>`.
- `subos remove` without `-y` with nobody to ask deletes nothing, exit 2.
  Pass `-y` only when the user asked for the deletion.
- 13: only the owner can do it; 75: queued for approval
  (`xlings subos requests <name>` outside); 125: could not enter.

## Related

`xlings subos <command> --agent-skill-doc`; `install --subos <name>`, `self doctor --isolation` (what this host can isolate with).
