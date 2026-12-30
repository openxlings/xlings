---
name: xlings-subos-use
description: Use when entering a SubOS: persisting it as active, opening its shell, running one command in it, with a policy tightened for this call.
---

# xlings subos use

Enters a SubOS: a shell in it, or one command. Without a name, in a project, it enters the project's
SubOS: its programs first on PATH, nothing taken from the shell's SubOS, the prompt `(name)`. In a project,
`subos use ci` enters the project's own `xlings.ci.toml` the same way (it takes no isolation flag: its file's
`[policy]` holds).

## Examples

```
xlings subos use work
xlings subos use work --global
xlings subos use work --cmd "make -j8"
xlings subos use box --sandbox=locked --net none
xlings subos use box --mount /data:/data:ro
xlings subos use work --shell bash
```

## Options

- `--global` persists it as the shell's active SubOS; `--shell [kind]` prints the activation code for a shell.
- `--cmd <command>` runs one command; agent mode refuses a shell (`xlings subos exec <name> -- <command>`).
- `--keep` keeps the session after the shell exits, `--no-keep` ends it with the shell, `--ttl <seconds>` is
  the session's idle timeout.
- `--sandbox [backend]` enables the sandbox (`openkal`, `bwrap`, `proot` or `landlock` on Linux); `--sandbox=dev|private|locked`
  picks a preset.
- For this call only, and only tightening the policy: `--net <host|nat|none|proxy>`, `--proxy <url>` (for `proxy`),
  `--observe <off|basic|standard|full>`, `--fetch <auto|ask|deny>`, `--allow <grant>` (from the policy's
  `grants_allowed`), `--mount <host[:inside][:ro|rw]>` (repeatable), `--gpu` (bwrap only).
- `--no-degrade` refuses to enter when anything asked for is missing.
- A root: `--persist <all|home|none>` is what stays of its state after the session; `--user <name>` logs in as
  that user this once.

## Reads, writes, network

Runs programs inside the SubOS with its shims and home; `--global` writes the active SubOS.

## Related

`subos new`, `subos exec` (a command from outside), `subos start` (a session), `subos config` (the policy that
lasts).
