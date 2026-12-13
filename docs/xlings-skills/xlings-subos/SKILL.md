---
name: xlings-subos
description: Use when creating, entering, running commands in, inspecting or removing SubOS environments, isolated or sandboxed.
---

# xlings subos

A SubOS is an environment over the home: its own active versions, shims and
home directory, optionally a sandbox with a declared policy.

## Examples

```
xlings subos new work
xlings subos new box --sandbox=private
xlings subos list
xlings subos exec work -- make -j8
xlings subos exec box --timeout 10m -- ./run-tests
xlings subos start work --ttl 30m
xlings subos stop work
xlings subos status box --json
xlings subos remove work -y
```

`xlings subos <command> --agent-skill-doc` prints a command's own sheet.

## Reads, writes, network

- `subos list --json`: the record `subos_list` on stdout, one JSON document.
- `new`, `config`, `upgrade` write the home; `remove` deletes the
  SubOS and its home directory (the user's files).
- A root (`--rootfs`) is its owner's: `new --rootfs` needs `--owner <json>` naming
  its presenter; making, rollback, export and boot of a Luban root are
  `luban new|rollback|export|boot` (`subos.luban_tier` names the command).
- `exec`, `use` and `start` run programs inside it; `--sandbox` isolates them
  (bwrap on Linux).

## Refusals and status

- Agent mode: `subos use` without `--cmd` is refused (it opens a shell);
  use `xlings subos exec <name> -- <command>`.
- `subos remove` without `-y` with nobody to ask deletes nothing, exit 2.
  Pass `-y` only when the user asked for the deletion.
- 13: only the owner can do it; 75: queued for approval
  (`xlings subos requests <name>` outside); 125: could not enter.

## Related

`xlings subos <command> --agent-skill-doc`; `install --subos <name>`, `self doctor --isolation` (what this host can isolate with).
