# Self-Management

**English** | [简体中文](zh/06-self-management.md)

`xlings self` manages xlings itself: upgrading the client, checking and
repairing the home, cleaning caches. Rarely needed — after an upgrade, or when
a command starts failing strangely, start here.

## Upgrade

```bash
xlings self update
```

```text
✓ index   updated xim 2026.12.17 -> 2026.12.18
✓ xlings  2026.12.17.1 -> 2026.12.18.1
✓ home    brought forward · backup kept
```

It syncs the index, installs the newest xlings as a package and selects it, and ends with the new
version upgrading the home: the home's format, the command routes of every SubOS, and the same
check `self doctor` makes. The files of the home's state an upgrade rewrites are kept first, in
`state/upgrade-backups/`. What it could not do by itself is said once, each item with the command
that repairs it; the log is `logs/upgrade.ndjson`. A version reached another way (`install xlings`,
`use xlings`, the install script) upgrades the home with its first command that changes it.

The version of xlings is the home's: `self update`, `install xlings` and `use xlings` change it
for every SubOS and project, whichever is active. Going back is one command while the previous
version is installed:

```bash
xlings use xlings 2026.12.17.1
```

`xlings remove xim:xlings@<version>` removes a version that neither runs this command nor is the
one the home's entry starts; those two are refused (exit 2) with the way out: select another
version first, or remove xlings itself with `xlings self uninstall`.

`--check` says whether a newer version exists and the advisories of this one, and installs nothing:

```bash
xlings self update --check
```

`xlings update` says when a newer xlings exists; another command whose index sync saw it says so
at its end at most once a week (`xlings config --update-notice false` turns that off). A defect the
index names for this version is said once a day until the upgrade. Nothing contacts the network
only to look.

When `self update` cannot work it says what to try: the other mirror
(`xlings config --mirror CN`), or the install script, which installs over the home and keeps
everything in it. It also fails, naming the install script, when at its end the entry does not
start the version it selected. Inside a SubOS session it is refused: the home is the owner's. A session an
older version started is listed by `xlings subos ps` as "older xlings"; `xlings subos stop <name>`
ends it, and the next `subos use` starts one with this version. The rules are in
[Self update](specs/self-update.md) and [Upgrade and compatibility](specs/upgrade-and-compatibility.md).

## Check

```bash
xlings self doctor
```

Read-only. It checks that these agree:

| Layer | What |
|---|---|
| workspace | the active versions the current SubOS declares |
| version database | each `package@version` registration |
| shims | the dispatch links in `bin/` |
| payloads | the directories the records point at, and their programs |
| sysroot | the links under `lib/`, `lib64/`, `usr/`, `etc/`, `share/` |

Exit 0 means the current SubOS is healthy. Warnings alone do not fail it.

```bash
xlings self doctor --show-ok          # every check, the good ones too
xlings self doctor --subos work       # another SubOS
xlings self doctor --isolation        # what this machine can sandbox with (see 11)
```

## Repair

```bash
xlings self doctor --fix
```

One run repairs what can be repaired:

- missing shims are made, stray ones removed;
- bindings to versions that do not exist are dropped;
- an active entry pointing at an unregistered version is deactivated, in every SubOS;
- a package whose payload is broken is registered again, or reinstalled;
- a broken sysroot link is **pointed back** where the version database says it belongs, and removed only when nothing says;
- a link that should be there and is not is put back;
- a home that was moved is re-pointed at where it is now (below);
- a package configured from host files that changed since (a driver
  upgrade under links named for the old one) is configured again;
- a record nothing can restore and no index provides is removed.

It checks again at the end: the report is the state **after** the repair. A
repair is judged by whether the finding is gone, not by its command's exit code;
one that outlives a reinstall is reported as the check's fault. A removal deletes
the package's directory itself, after the package's own uninstall step, so a
reinstall that follows starts from nothing ([derived state](specs/derived-state.md)).

A repair that runs another SubOS's `self doctor --fix` runs it with no terminal:
nothing it starts can wait for a password, Ctrl-C ends it, and its output is in
`logs/doctor/<subos>.log`. Steps a package declared need administrator rights
(`system.admin_step`) and nobody could approve are listed by `self doctor`
every time, and taken by `--fix` at a terminal.

### A slip in `.xlings.json`

The home's `.xlings.json` may be edited by hand. A slip in it (a comma too many, a quote
left out) costs only the setting it is in. Every command says the line and the column; the
next one that changes the home repairs the file, keeps the old one beside it as
`.xlings.json.corrupt-<time>` and goes on. `self doctor --fix` repairs it at once
([`.xlings.json`](specs/xlings-json.md)).

### The runtime

```bash
xlings config --runtime glibc@2.44.3   # pin this home's default runtime
xlings config --runtime glibc@latest   # follow the newest installed again
```

Every package bound to glibc in this home runs on one runtime: the pinned
version, else the newest installed. A change switches links (`<home>/abi`),
never a package; `abi.json` says what it is and `logs/abi.ndjson` when and
why it changed.

A package may also state a run-time family of its own, such as the shared
run-time of openkal's programs; it is chosen and pinned the same way, by the
package's name (`xlings config --runtime libokrt@<version>`), on every system
([run-time families](specs/derived-state.md#9-a-homes-run-time-families)). The
version of such a package that a SubOS selects does not change what the home's
programs run on; where the two differ, `xlings use` and `xlings install` say so.

```bash
xlings self doctor --fix --dry-run    # what it would do, changing nothing
```

### Removing a record

`--fix` removes a registration only when the payload is gone, registering and
reinstalling failed, no index provides it, and no other SubOS uses it. That
loses a fact ("this was installed"), so such a run does not end with `OK`; it
says how many it removed. Removing a sysroot link counts the same way. The exit
code stays 0: the question it answers is whether the home still needs a person.

### A moved home

Moving a home with `mv` is not supported: programs in payloads carry the old
path in their `PT_INTERP` and `RPATH`. `self doctor` says so:

```text
✗ home relocated   this home is at <new path>, but its records were written for <old path>
  → run            xlings self doctor --fix
  • note           re-points the versions database and the sysroot links;
                   binaries that baked the old path into PT_INTERP/RPATH are
                   NOT repaired — re-provision the home if the toolchain fails
```

`--fix` re-points xlings' own records and every SubOS's sysroot links at the
current root. It does not claim the toolchain works afterwards.

### A suggested command always runs

What follows `→ run` in a report is a complete command to paste. It names a
**package**, never a program (`nm` comes from llvm; there is no package `nm`).
When nothing can provide an entry, it says so instead of giving a command that
cannot work.

### Resetting metadata

```bash
xlings self doctor --reset-metadata
```

Separate from `--fix` because it loses information: unreadable release metadata
is dropped and the entry becomes a version switched on its own. Only when the
metadata is damaged and reinstalling does not help.

## Clean

```bash
xlings self clean            # caches, and payloads nothing references
xlings self clean --dry-run  # what it would delete
```

A payload is kept when anything in the home references it: a SubOS's
registrations and the packages it installed, a link in a SubOS's tree, a root
generation, the dependencies its users' install records name, or a **root**
another program registered under
`data/roots/<owner>/` (mcpp registers one for each payload a build uses). When
one of these cannot be read, nothing is removed and the command says which.
The roots' format is in [store roots](specs/store-roots.md).

A SubOS's home is user data and is never cleaned: only a deletion the user
started and confirmed removes it (`subos remove`).

## Other commands

```bash
xlings self config     # the home, the current SubOS, the mirror
xlings self install    # install from a release tarball (what the installer runs)
xlings self init       # create the home's directories
xlings self migrate    # bring the home to this client's format now (--dry-run: what it would do)
xlings self uninstall  # remove xlings, asking first
```

## Choosing the home

The home is chosen in two steps, the same ones mcpp uses (mcpp SPEC-010). The
raw home is `XLINGS_HOME` when it is set, a self-contained installation's root,
or `~/.xlings`. A raw home may hold `home.json`, which names the actual home;
it is followed once, never twice.

```bash
xlings self init --home /data/xlings           # initialize /data/xlings and select it
xlings self init --force --home /data/other    # replace that selection
xlings self init --home ~/.xlings              # back to the raw home; home.json is removed
xlings --home /tmp/h install gcc               # this run only, as XLINGS_HOME=/tmp/h
```

`--home` (or `--home=`) on the command line names the run's home over
`XLINGS_HOME` and over the home the single-file entry hands its image
(2026.12.21.2; before, that entry's home won and `--home` was ignored).

A home that holds no xlings gets one from its first `install`: the running
xlings is placed in `bin/`, or linked there where the system's package manager
installed it, the home's directories are made, and the packages' commands with
them. No shell profile is changed. Where xlings cannot be placed, the install
fails before it installs anything (2026.12.25.1).

Selecting moves and deletes nothing. A locator that names no directory stops
every command with the repair command rather than falling back to another
home. `xlings self config` shows the actual home, the locator and the previous
home. A Luban system's home is the administrator's and reads no locator.

A home has one name: the path it was created at, recorded in `.xlings-home`,
while that path still names the directory (2026.11.17.2). A home reached by
another name, such as a symbolic link to it, is the same home under its own
name: the runtime links, a payload's interpreter and search path, and every
path a command writes for later use the home's own path, so the other name
may be removed. A home that was moved or copied has the name it is reached
by.

## Packages of another system

A home belongs to one system, an operating system and an architecture: this
machine's, unless the home states another. `--system <os>-<arch>` acts on the
home of that system beneath the home chosen, `<home>/systems/<os>-<arch>/`, and
makes it the first time. It is written before the command or after it;
`install --system` with no system after it is the [system layer](12-roots-and-generations.md)
of this machine.

```bash
xlings --system linux-aarch64 install openssl
xlings --system linux-aarch64 list
XLINGS_HOME=~/.xlings/systems/linux-aarch64 xlings list    # the same home
```

The statement is written when the home is made and does not change: a
`--system` that differs from it is refused. The home reads the downloads and
package indices of the home above it and keeps its own packages, environments
and versions; nothing of it is registered in the home above. Recipes and their
hooks read the home's system (`os.host()`, `pkginfo.arch()`), and its files are
written by that system's rules: `.exe` names in a Windows home, symbolic links
for the names of a Linux or macOS one. Its entry is its own `xlings` package's
(`xlings --system <os>-<arch> install xlings`).

For a home made to be run elsewhere, one of a system other than this machine's
or one that lies elsewhere in its system (`--at`, below):

- a hook that would run a program of a package is refused, naming the package,
  the command and which of the two the home is; its work on files goes on as
  for any home;
- a package is refused where the file system cannot hold one of its symbolic
  links, or two of its names that differ only in case;
- the dynamic loader's cache is not made; that system makes it
  (`xlings self doctor --fix`).

This machine's xlings is not placed in a home of another system.

A command that only reads (`list`, `search`, `info`) makes no home.

A home composed on one machine for a place it has on another, such as the root
of a container or a disk image, states that place when it is made:

```bash
xlings --system linux-aarch64 --at /xlings install gcc
```

The files stay under `<home>/systems/linux-aarch64/`; what is written into
them (interpreters and run paths of ELF files, scripts, records) names
`/xlings`, and links within the home are relative, so that the directory is
usable as it stands once it is there. A file is restated once the hooks that
write it have run; it is replaced by one with its mode and time. The home's
records of this machine's work (`logs/`, `run/`) stay as written. A file that
cannot be restated fails the command, naming the file and the reason. `--at` takes an absolute path, needs
`--system`, and does not change afterwards.

## What a command did

Every command writes one operation journal, `logs/ops/<date>/<trace>.ndjson`,
and every process it runs (a hook, a repair, a command inside a SubOS) joins the
same file under the trace it inherits. Phases, their times and failures are
there, and a tool's own output (limine's, mkfs's) is a side file next to it.

```bash
xlings self log                      # the latest operations
xlings self log 4ed6cd2b             # one of them (a prefix of its trace)
xlings self log 4ed6cd2b --bundle    # one file for a bug report, without your paths or name
```

The journal stays on this machine; old days are removed after two weeks. The
format is in [Operation journal](specs/operation-journal.md).

## When something is wrong

```bash
xlings self doctor                   # what is wrong
xlings self doctor --fix --dry-run   # what it would do
xlings self doctor --fix             # repair
xlings self doctor                   # exit 0: clean
```

If something remains, the report says why for each item. A payload problem that
belongs to another SubOS is not repaired from here — that would pull the
package into this SubOS — and the report names the SubOS.
