---
name: xlings-why
description: Use when a dependency resolved to an unexpected version and the record of that decision is wanted.
---

# xlings why

Reads back the resolution recorded when a package was installed: each
dependency, the version chosen, and the constraint that chose it.

## Examples

```
xlings why mytool
xlings why mytool openssl
```

## Reads, writes, network

- Reads the scope's records. Changes nothing, no network.

## Related

`info`, `list`, `install --reconfig`, `self log` (the operation that resolved it).
