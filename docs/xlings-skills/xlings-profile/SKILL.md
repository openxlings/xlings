---
name: xlings-profile
description: Use when recording the set of active versions as a generation, or going back to a recorded one.
---

# xlings profile

## Examples

```
xlings profile list
xlings profile commit "before upgrading gcc"
xlings profile rollback 3
```

## Reads, writes, network

- `profile list --json`: the record `profile_generations` on stdout, one JSON document.
- `commit` records the scope's active versions as a generation; `rollback`
  makes a recorded generation active again. No network.

## Related

`use`, `list`; a root's generations are its presenter's: luban history, luban rollback.
