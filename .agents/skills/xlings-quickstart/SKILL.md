---
name: xlings-quickstart
description: Getting started with xlings — install tools, switch versions, indexes, SubOS (its environment and isolation). Use when a task runs xlings commands; the guide itself is in the binary.
---

# XLINGS Quickstart

The quickstart is the binary's own (it cannot disagree with the xlings you run):

```bash
xlings --agent-skill-doc             # concepts, scenarios, agent mode, exit codes, feedback
xlings install --agent-skill-doc     # any command's sheet, with the commands related to it
```

A SubOS is where a command acts: the project's (a directory with an `xlings.toml`), the shell's, or one by name (`--subos`).
`xlings install <package>` installs into it and declares the package in its `xlings.toml` and `xlings.lock`; commit both.

See the `xlings-usage` skill for where each kind of task starts.
