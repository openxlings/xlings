---
name: xlings-subos-config
description: Use when reading or changing the policy of a SubOS: network, grants, mounts, observation, what may be fetched from inside.
---

# xlings subos config

Shows or writes the policy of a SubOS: what a program inside it may do, every time it is entered.

## Examples

```
xlings subos config box
xlings subos config box --json
xlings subos config box --sandbox=private --net none
xlings subos config box --net proxy --proxy socks5h://127.0.0.1:1080 --tz proxy
xlings subos config box --allow display --allow audio
xlings subos config box --mount /data:/data:ro --unmount /old
xlings subos config box --fetch ask --index-update deny
xlings subos config box --reset
```

## Options

- `--sandbox <preset|package>` starts from `dev`, `private`, `locked` or a policy package (`ns:name[@version]`);
  `--policy-upgrade` moves to the newest version of the selected package.
- `--net <host|nat|none|proxy>` with `--proxy <url>` for `proxy`; `--tz <utc|proxy|name>` is a neutral identity's
  time zone.
- `--fetch <auto|ask|deny>` governs installing a missing package from inside, `--index-update <auto|ask|deny>`
  updating the index from inside.
- `--observe <off|basic|standard|full>` is how much of what happens is recorded.
- `--allow <grant>` grants `display`, `audio`, `camera`, `gpu`, `ssh-agent`, `dbus` or `host-loopback`;
  `--disallow <grant>` withdraws one; `--grants-allowed <list>` is what a single call may add.
- `--env-pass <name>` lets a host variable in (`NAME*` for a prefix).
- `--mount <host[:inside][:ro|rw]>` maps a host path in; `--unmount <path>` stops.
- `--no-degrade` refuses to enter when anything asked for is missing; `--degrade` enters and reports it.
- `--reset` removes the policy file; `--json` prints it as a record.

## Reads, writes, network

Reads or writes the SubOS's policy file. No network.

## Related

`subos use` and `subos start` (a call may tighten it), `subos exec`, `subos new`, `subos doctor`.
