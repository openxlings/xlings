---
name: xlings-script
description: Use when running an xlings Lua script with the package API available.
---

# xlings script

Runs a Lua script with the xpkg API; every word after the script's path is
the script's own (`--help` included).

## Examples

```
xlings script ./setup.lua
xlings script ./setup.lua --name demo
```

## Reads, writes, network

- Whatever the script does: it runs with this user's rights on the host.

## Related

`index --agent-skill-doc` (recipes use the same API), `interface` (a program driving xlings).
