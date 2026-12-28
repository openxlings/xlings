# Self update

> Status: in force since xlings 2026.12.18.1. Implemented in `libxlings/src/core/xself/update.cpp`
> (the steps), `libxlings/src/core/xself/upgrade.cpp` (`__upgrade-finish`), `apps/entry/src/resolve.cpp`
> (which version the entry runs), `libxlings/src/core/xself/init.cpp` (the entry's moving forward),
> `libxlings/src/core/update_notice.cpp` and `src/cli_render.cpp` (notices).

How a client replaces itself with a newer version, which version an entry runs, and what a client
says about newer versions. The upgrade of the home that follows a new version is
[Upgrade and compatibility](upgrade-and-compatibility.md) §2.

## 1. The selection of xlings

The version of xlings a home runs is one selection, the home's: the `xlings` entry of the default
SubOS's workspace, where every released client reads and writes it.

- `xlings install xlings`, `xlings use xlings`, `xlings remove xlings` and `xlings self update` act
  on the home's selection, whichever SubOS or project is active, and declare nothing
  (`xlings.toml` never names xlings). A command naming xlings beside other packages is a usage
  error.
- A root system whose generation carries its own xlings has a selection of its own; there these
  commands act on the system.
- Every scope's shim records carry an `xlings` record that follows the home's selection; the
  home's selection is in the record's basis.

## 2. Which version the entry runs

The entry (`<home>/bin/xlings`, the contentless door) resolves, in order:

1. the scope's `xlings` shim record, when fresh;
2. the home's (the default SubOS's) `xlings` shim record, when fresh and the scope selects none;
3. the scope's selection, then the home's, through the registration: `format = "ok"` runs its
   `file`; a native registration runs its program; a selection without a registration runs the
   selected version's image in the store; a door registered as a program is no client, and the
   entry goes on as for a home without registrations;
4. a selection whose registration or payload cannot be used: the entry names it and its repair
   (`xlings self doctor --fix`, or the install script) and exits 127; it never runs another
   version;
5. a home without any registration (a cold home, a release root, a system package): the newest
   image in the store by version order (`lib/<arch>/xlings.oke`, then `xlings.okb`), then the
   images beside the entry, then the image of the door's own release (its `XLINGS_DOOR_BUILD`) in
   the default home's store: a door copied out of its home into a tool's private one (mcpp's
   registry, `<registry>/bin/xlings`) runs its release there.

A home with no entry gets one from `install` (*2026.12.25.1*; before, the packages
were installed and no command was made): a system package's xlings is linked, as for
every first change of such a home; else the running program is copied to `bin/xlings`,
or, for an ok image, the door it runs under is placed with the image in the store, as
`self install` places a bundle's. The home is laid out; no shell profile is written.
An install that cannot place it fails before it installs anything. A program that links
libxlings places nothing.

An older client's registration of an okb payload (its payload root registered as a native
`bindir`, with `xlings.okb` there) is read as that okb until the home step `self-registration`
brings it to the ok form (`apps/entry/src/compat`, drop in 2027.6).

An image started with no native entry beside it (`okrun xlings.okb`) is its own host door: it starts
itself in that role when it first asks one. A program in that role has no host door (*2026.12.29.1*):
what it cannot answer itself it says it cannot, and it starts no other door. An image started under
its own file's name, one that ends in `.okb` or `.oke`, is xlings (*2026.12.29.1*).

A shim or a home's entry that replaces itself with a program, the program itself or a loader
of it, removes `KAL_PREOPENS` and `KAL_GRANT_RIGHTS` from the environment first
(*2026.12.25.1*). The two name directories a starter gave to one process; the program keeps the
shim's process number, and the descriptors do not survive the replacement. It is given what a
shell would give it, and a restriction the system enforces on the process stays.

## 3. The entry moves only forward

A door names the release it was built for in the marker `XLINGS_DOOR_BUILD=<version>`, read from
the file without running it. When a switch makes an ok version of xlings active, the door of that
version (taken out of its okb, `libexec/xlings/<os>-<arch>/xlings-door[.exe]`, once, to
`<payload>/bin/xlings[.exe]`, owner `rwx`, group and others `r-x`; a door found there without
these bits is given them) replaces the home's entry if its release is later, through the
entry's one writer; on Windows the replaced file is renamed aside and every shim is linked
again. The candidate image is probed through the door that will run it, in a temporary home,
before the switch. A switch to an older version keeps the newer door, which loads it. An entry
that a system package owns is not replaced. A replacement that fails leaves the switch in place
and is repaired by `xlings self doctor --fix`.

## 4. `xlings self update`

| Step | What it does | When it fails |
|---|---|---|
| index | syncs the index, routed to the newest snapshot | the main index was not refreshed: nothing changed; the other mirror and the install script are named. Another index was not: that is said, and the update goes on (2026.12.28.1) |
| xlings | installs and selects the newest xlings (download, verification, probe, switch, the entry moving forward) | nothing changed; the command and the install script are named |
| home | `xlings __upgrade-finish`, run by the version just selected: the upgrade of the home, said in one line, then each pending item with its command | the next command of the new version runs it |

- The steps before the last do not upgrade the home (`XLINGS_UPGRADE_DEFERRED` in their
  environment); the version switched to does it once.
- Postcondition of the xlings step: the entry, run with `--version`, reports the version selected.
  An entry that reports another version, or does not answer, fails the command with the install
  script, which places the door over the home and keeps everything in it (2026.12.19.1; xlings#780).
  `xlings self doctor` names the same script for an entry behind a selection whose payload holds a
  door, instead of `xlings use xlings`, which already ran.
- Inside a SubOS session the command is refused: the home is the owner's and read-only there.
- An entry a system package owns: the command names that package manager's command, or
  `--user` installs a home-level xlings.
- `--check` reads the index's pointer and says whether a newer xlings exists and the advisories
  of this one; it installs nothing.

Output, one line a step:

```text
✓ index   updated xim 2026.12.17 -> 2026.12.18
✓ xlings  2026.12.17.1 -> 2026.12.18.1
✓ home    brought forward · backup kept
```

## 5. Notices

| Where | Condition | Cadence |
|---|---|---|
| `xlings update` | the pointer's `client_latest` is newer than this client | every time |
| another command whose index sync read the pointer | the same | at most once in seven days; off with `xlings config --update-notice false` |
| an advisory | the pointer's `client_advisories` names a range holding this client | once a day, whatever the setting, until the client is past it |
| `--agent`, `--json`, no terminal | any of the above | the `update_available` event only |

The client never contacts the network to find a newer version: a notice is a fact of an index sync
the command made for its own work. What was said is remembered in `<home>/state/notices.json`,
not in the home config (whose changes make every shim record stale).

`client_advisories` (index pointer, [index version contract](index-version-contract.md)) is an
array of `{id, client, versions, level, summary, fixed_in}`; `versions` is a list of constraints
(`>=`, `<=`, `>`, `<`, `=`, or a bare version) separated by spaces or commas, all of which must hold.

## 6. Automatic replacement

The client is never replaced in the background. The home's upgrade is automatic (the first command
of a new version, or `self update`'s last step); the client's version changes only through
`self update`, `install xlings` or `use xlings`.
