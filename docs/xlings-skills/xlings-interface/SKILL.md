---
name: xlings-interface
description: Use when a program drives xlings through its NDJSON protocol instead of the command line.
---

# xlings interface

One capability per call, JSON in, NDJSON events out (progress, log, data,
prompt, error, result). The protocol is versioned.

## Examples

```
xlings interface --version
xlings interface --list
xlings interface install_packages --args '{"targets":["cmake"],"yes":true}'
xlings interface install_packages --args-file ./args.json
```

## Reads, writes, network

- As the capability called: `--list` names each one's schema.
- The last line is `{"kind":"result","exitCode":...}`; an error event has
  `code`, `message` and `hint`.

## Related

`--command-reference-json` (the command tree), `--diagnostic-codes-json` (every diagnostic code
and its ways out; the diagnostic event carries one's record), `--json` on queries, the root
sheet (exit status).
