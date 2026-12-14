---
name: xlings-subos-exec
description: Use when running one command inside a SubOS (or a throwaway one) and taking its output and exit status.
---

# xlings subos exec

Runs one command inside a SubOS and exits with its status. Everything after
`--` (or from the command's first word) is the command's own.

## Examples

```
xlings subos exec work -- make -j8
xlings subos exec box --sandbox=locked -- ./untrusted
xlings subos exec box --net none --timeout 2m -- python3 job.py
xlings subos exec --temp --from work -- ./build.sh
xlings subos exec work --env CI=1 --cwd /src -- make test
xlings subos exec work --json -- make
```

## Reads, writes, network

- Runs the command with the SubOS's shims and home. Its policy (and the
  options, which may only tighten it) decide the network, mounts and grants.
- `--temp` uses a throwaway SubOS removed afterwards (its audit kept).
- For this call only, and only tightening the policy: `--proxy <url>` (for `--net proxy`),
  `--observe <off|basic|standard|full>`, `--fetch <auto|ask|deny>`, `--allow <grant>`, `--mount
  <host[:inside][:ro|rw]>` and `--publish <host:sandbox>` (repeatable), `--user <name>` (a root: that user);
  `--no-degrade` refuses to run when anything asked for is missing.
- `--json` prints the result on standard error when the command ends.

## Exit status

The command's own; 124 when `--timeout` ran out; 125 failed before entering
(including a policy this machine cannot give); 126/127 cannot run / not
found; 128+n ended by signal n; 13 refused; 75 queued for approval.

## Related

`subos new`, `subos config` (the policy), `subos status`, `subos log` (what happened), `subos start` (a session).
