---
name: xlings-usage
description: How to use xlings, the package manager with SubOS environments — install/use/search/remove flows, scopes (project, SubOS, global), SubOS lifecycle and sandboxes, agent mode, --json and the NDJSON interface. Use when a task runs xlings commands.
---

# xlings Usage

The guide for using xlings is the binary's own, so it cannot disagree with the
xlings you run:

```bash
xlings --agent-skill-doc                 # the whole picture: daily loop, scopes, agent mode, exit codes
xlings install --agent-skill-doc         # one command's sheet; every command answers the flag
xlings subos exec --agent-skill-doc      # a nested command's (its parent's when it has none)
xlings <command> --help                  # its options; `xlings --help --all` lists every command
xlings --command-reference-json          # every command with its options, effect and scope
```

The sheets' sources are `docs/xlings-skills/` (rendered into the binary by
`build.mcpp`; a unit test checks them against the command tree). Change them
there, not here: this file only points at them.

## Where each task starts

| task | first step |
|---|---|
| use xlings | `xlings --agent-skill-doc`, then the command's own sheet |
| xlings misbehaves | the root sheet's "When xlings misbehaves": diagnose, work around, then ask the user before an issue or a PR, and print their URLs |
| add or fix a package | `xlings index --agent-skill-doc`; `docs/30-authoring-a-package.md`; `docs/specs/xpkg.md` |
| change xlings | `AGENTS.md`, then `xlings-build` and `xlings-contributing` |
| write documentation | `xlings-docs-writing` |

For people: `docs/` (English) and `docs/zh/`.
