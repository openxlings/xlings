---
name: xlings-subos-start
description: Use when starting a long-lived session of a SubOS that later commands enter, with its idle time and published ports.
---

# xlings subos start

Starts a session of a SubOS that stays until `subos stop` or its idle time.

## Examples

```
xlings subos start work
xlings subos start work --ttl 30m
xlings subos start box --sandbox=locked --net nat --publish 8080:80
xlings subos start box --mount /data:/data:ro --observe full
```

## Options

- `--ttl <duration>` ends it after that idle time (`90`, `30s`, `10m`, `2h`); the default is until stop.
- `--sandbox [backend]` is the backend (`openkal`, `bwrap`, `proot` or `landlock`); `--sandbox=dev|private|locked` picks a
  preset.
- For this call only, and only tightening the policy: `--net <host|nat|none|proxy>`, `--proxy <url>`,
  `--observe <off|basic|standard|full>`, `--allow <grant>`, `--mount <host[:inside][:ro|rw]>` (repeatable).
- `--publish <host:sandbox>` publishes a TCP port with `--net nat` (repeatable).
- `--no-degrade` refuses to start when anything asked for is missing.

## Related

`subos stop`, `subos exec` (enter it), `subos use`, `subos config`, `subos log`.
