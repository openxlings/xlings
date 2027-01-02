# SubOS

**English** | [简体中文](zh/10-subos.md)

A SubOS is xlings' one concept of environment and isolation: a name for its own tool
versions, its own home and its own policy. It can be no more than a PATH switch, a rootless sandbox with a private
network, or a whole Linux root. Three things make one:

| | what it is | chapter |
|---|---|---|
| **content** | the workspace (which versions), the home, the policy | this one |
| **view** | how a process sees it: a PATH overlay, a sandbox, a root, a machine | [11](11-sandbox-and-policy.md), [12](12-roots-and-generations.md) |
| **carrier** | where it runs: this machine, a WSL2 distribution, a VM | [13](13-subos-on-macos-and-windows.md) |

## At a glance

```bash
xlings subos new work --sandbox=private        # create it, and declare its isolation
xlings subos use work                          # enter: that sandbox, no flag needed
xlings subos exec work -- make -j8             # one command; its exit code
xlings subos status work                       # what it asks for vs what this machine gives
xlings subos list                              # every SubOS
xlings subos remove work                       # delete it (with its home; asks first)
```

**Isolation belongs to the instance and is declared once**, when it is made
(`--sandbox=dev|private|locked`) or later with `subos config`. Every way in —
`use`, `exec`, `start`, the interface — enters that sandbox. Options on one call
(`--net none`, `--sandbox=locked`) can only tighten it. An instance that declared
nothing behaves as a plain SubOS: it is a sandbox only when `--sandbox`
is given. One made `--from` another inherits its declaration.

## A toolchain apart from the host

No sandbox, only versions kept apart:

```bash
xlings subos new py312
xlings subos use py312                     # a shell whose PATH is py312's tools
xlings install python@3.12 poetry          # into py312; the host is unchanged
exit
xlings install ninja --subos py312         # install without entering
xlings subos use py312 --cmd "python -V"   # one command inside
```

`--from` derives one from another, at almost no cost (payloads are shared):

```bash
xlings subos new py312-exp --from py312
xlings subos new rust-env --from subos:rust-env@1.80   # from a SubOS package
```

A SubOS may declare its tools in its own `xlings.toml`
(`~/.xlings/subos/<name>/xlings.toml`, optional), as a project does:

```toml
[dependencies]
python = "3.12.8"
ninja  = "1.12.1"
```

In that SubOS, outside a project, `xlings install` with no package sets up
what it declares, and `xlings install <package>` adds a line to it (with `--subos <name>`
from anywhere, or `-g` from a project) and records the resolution in `xlings.lock`
beside it. A declared version is the one that runs: `xlings use` of another is refused with
the file named (`xvm.pinned_by_declaration`; `xlings install <package>@<version>` changes it).
The file holds `[subos]`, `[dependencies]`, `[policy]`, `[runners]` and `[bindings]`; a table of
the home or of a project (`[xlings]`, `[envs]`) is refused with where it goes. See the [`xlings.toml` specification](specs/xlings-toml.md).

A shell entered with `subos use` says so before its prompt, and the shape says which view it has: `(py312)` for a
SubOS that shows the host's files, `[work]` for a sandbox with a view of its own. The mark needs the shell profile
(`xlings self init`), and it is the same with `NO_COLOR`.

## Sessions: one instance, many commands

Every `exec` starts the sandbox anew. To let several commands share one `/tmp`
and one set of processes (a server and its tests), start a session:

```bash
xlings subos start dev --ttl 30m                    # in the background; ends after 30 idle minutes
xlings subos exec dev -- sh -c 'redis-server --daemonize yes'
xlings subos exec dev -- make integration-test      # joins the session in milliseconds
xlings subos ps                                     # running sessions; `ps dev`: and the programs in it
xlings subos stop dev                               # ends every program in it; asks first
```

`subos stop` ends every program and every terminal running in the SubOS, so it
lists them and asks, and without a terminal to ask at it refuses; `-y` stops
without the question, and where nothing runs there is none. Each program is
asked to end and has five seconds; what is still there is then ended. The SubOS
and its files stay.

A session keeps running as it was started: an update of xlings or a changed
setting holds from its next start. A terminal or a command that states no
isolation of its own joins it where it is held no weaker than the settings ask
now. Where it is weaker, a person at a terminal is asked, and a script is
refused with what differs. A call that states its isolation (`--net none`) is
refused unless the session is held so.

`xlings subos use dev --sandbox --keep` also starts one; it outlives the shell
until `subos stop`. A command that joins from another terminal gets a terminal
of its own: job control, Ctrl-C, and the window size follow the caller's.
Terminals entering one instance (`subos use dev --sandbox`, no `--cmd`) are
peers: the first starts the session in the background and joins it as the
others do, any of them leaves at once, Ctrl-C reaches only its own program, and
the session ends a few seconds after the last one leaves.

A service in the sandbox is reachable from outside with `--publish`:

```bash
xlings subos exec dev --publish 8080:80 -- python -m http.server 80
```

## Files in and out

```bash
xlings subos cp ./data.csv dev:/tmp/           # in
xlings subos cp dev:~/results ./results        # out (~ is the instance's home)
```

Only the instance's home and `/tmp` are reachable. Links inside the instance are
not followed: it cannot make your copy write somewhere on the host.

## Storage

| `--storage` | the home | notes |
|---|---|---|
| `shared` (default) | `subos/<name>/home/<user>` | the same home for the shell and the sandbox |
| `tmpfs` | in memory; gone on exit | needs bwrap |
| `image` | `home.img`, an ext4 sparse file, loop-mounted | needs bwrap and one administrator step |

Storage decides where the home is; it adds no boundary.

## Removing

```bash
xlings subos remove dev        # asks, and says how much data its home holds
xlings subos remove dev -y     # only when the user asked for the deletion
```

A SubOS's home is user data: only a deletion the user started and confirmed
removes it (the interface's `remove_subos` needs `"yes": true`). Every deletion is
recorded in `<home>/logs/destructive.ndjson`. Upgrades, repairs and cleaning
never delete it.

## Exit codes

| Code | Meaning |
|---|---|
| the command's own | the command ran and ended |
| 125 | failed before entering (including a policy this machine cannot give) |
| 126 / 127 | the command cannot run / does not exist |
| 124 | `--timeout` ran out |
| 128 + n | ended by signal n |
| 13 | `E_PERMISSION`: only the owner can do it, or the policy refuses |
| 75 | a request is queued for approval |
| 2 | agent mode needs a confirmation, or an interactive entry was refused |
| 3 | `subos new` on Windows: the one-time setup is done and Windows asks for a restart first |

## When it does not work

```bash
xlings subos status dev        # asked vs given; why it cannot enter, item by item, with the fix
xlings subos doctor            # every instance: its policy, a real entry, its policy package, its sessions
```

`XLINGS_TRACE=caps,provider,session` prints diagnostics for one command.

## Commands

| Command | What |
|---|---|
| `subos new <name> [--sandbox=preset] [--from <src>] [--storage …]` | create, declaring its isolation |
| `subos use <name> [--sandbox] [--cmd "…"] [--keep\|--ttl N]` | enter; `--cmd` runs one command |
| `subos exec <name>\|--temp [--sandbox[=preset]] [--timeout D] -- argv` | one command, its exit code |
| `subos start / stop / ps` | sessions |
| `subos cp <src> <dst>` | copy in or out (one side `<name>:<path>`) |
| `subos config / status / doctor` | policy, what is in effect, health ([11](11-sandbox-and-policy.md)) |
| `subos log / report` | audit ([11](11-sandbox-and-policy.md)) |
| `subos upgrade <name>` | move to the edition's newest ([Luban](https://github.com/luban-os/luban/blob/main/docs/03-environments.md)) |
| `subos diff / pack` | roots ([12](12-roots-and-generations.md)); a root's rollback, export and boot are luban's |
| `subos list / info / remove` | list, details, delete |
