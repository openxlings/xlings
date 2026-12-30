# Upgrade and compatibility

> Status: in force since xlings 2026.10.12.2; the upgrade engine (§2), the data classes (§1) and
> the starting points (§6) since 2026.12.18.1. Implemented in
> `libxlings/src/core/xself/upgrade.cpp` (the upgrade steps), `xlings.home.format` (the
> engine), `libxlings/src/core/home_health.cpp` (the home config's health), `src/main.cpp` (the home
> layout) and the specifications each surface below links to. How the client replaces itself is
> [Self update](self-update.md).

How a new xlings takes over a home an older one wrote, what an older xlings
does with state a newer one wrote, and how a failure stays small. The rules
follow what long-lived package managers and runtimes converge on: migrations
that come with the new version and run by themselves, readers that tolerate
what they do not know, writers that declare the reader they need, failures
confined to the part that failed, and a way back.

## 1. Failure domains

The state of a home is of three classes, and an upgrade treats each in one way:

| Class | What | An upgrade |
|---|---|---|
| derived | payloads, index snapshots, shims and shim records, placed files, `abi.gen/<n>`, content generations, caches, logs, the entry | rebuilds it; never deletes a payload (the store's collection alone does, by its roots) |
| environment state | the home config, `data/releases/`, each SubOS's `.xlings.json` and `packages.json`, `xlings.toml` and `xlings.lock`, owner files, policies, `state/admin-steps.json` | keeps what a step rewrites before it rewrites it (§2) |
| user data | a SubOS's home, a root system's `/etc`, `/home`, `/root`, `/var`, projects, a person's themes | never writes it |

The state of a home is divided into domains. A domain that cannot be read or
used fails on its own: the commands that do not need it run, and every command
that touches it says which file, what falls back while it is broken, and the
command that repairs it. **A domain that cannot be read is never treated as
empty, and never silently.** The home config and a project's state
([derived state](derived-state.md) §8) need no command: the next one that changes
the home, or installs into the project, repairs them, keeps the file as it was and
says so in one line. What cannot be told for certain stays as it is.

| Domain | When it is broken | Repair |
|---|---|---|
| the home config `<home>/.xlings.json` (not readable JSON, or a field of the wrong shape) | every command runs with what can be read of it and says so in one line: a setting that cannot be read takes its default, the version records come from `data/releases/` (`data/versions.json` where there is none) and the SubOS registry from `subos/` | the next command that changes the home keeps it as `.xlings.json.corrupt-<time>` and writes what was read; so does `xlings self doctor --fix` ([`.xlings.json`](xlings-json.md)) |
| one SubOS's state | that SubOS is unusable and `self doctor` names it | `xlings self doctor --fix` keeps the file and writes a fresh one; the SubOS's home is never touched |
| one payload | that package is unusable | `xlings install <package>` |
| one policy file | that instance refuses entry and says why | `xlings subos config <name> --reset` |
| a theme | the default theme, said once | `xlings config --theme default` |
| an upgrade step (§2) | it becomes a pending item | the item's command |
| the index | the previous snapshot, or the one this client is routed to | `xlings update` |

## 2. The upgrade

After the first command a client runs on a home that changes it and succeeds
(a read-only or a refused command leaves the home exactly as it was), when the
home's last upgrade was by another version (`upgrade.to` in the home config;
`verifiedBy` or `version` when that is absent):

| The recorded version is | What happens |
|---|---|
| this one | nothing |
| absent (a new home) | this version is recorded |
| newer (a downgrade) | nothing is changed; said once: the newer version, and `xlings use xlings <it>` when it is installed, `xlings self update` otherwise |
| older | the steps below |

The steps run in order. Each is a failure domain: an exception or a refusal
becomes a pending item with its command and stops neither the next step nor
the command the user ran.

1. The home config (§1), repaired when there is a slip in it. When what it says stays unknown, the
   steps that read it are skipped.
2. The home's format steps (`xlings.home.format`), under the home's lock; when another xlings
   holds it, nothing is recorded and the next command runs the steps. Each step declares the
   environment-state files it may rewrite. Before the first step that is due, those files are
   kept under `<home>/state/upgrade-backups/<from>-to-<to>-<time>/` with a `manifest.json` (path,
   size and sha256 of each); the three newest are kept, and every one younger than thirty days.
   A step that fails puts back the files it declared as they were before that step. Then every shim
   that starts an earlier entry of the home is linked to this one, in the bin directory of each SubOS
   and project (2026.12.23.1). An entry of any release is known by what its file states: the door
   (`XLINGS_DOOR_LOADER_V1`, since 2026.12.17.1) and the xlings program before it. A name that a
   running program holds on Windows is put aside as `<name>.xlings.old`, and removed by the first
   change of the home after that program ended, from whichever of these bin directories it is in
   (*2026.12.25.1*; before, only when the entry's own was still put aside). What is put aside outside
   the home's `bin/` is noted in `bin/.xlings-put-aside`, so a change of a home with nothing put aside
   lists `bin/` and no other directory for it. A shim that cannot be linked is a pending item.
3. A read-only check by the same detector `xlings self doctor` runs: each error
   or warning that has a repairing command becomes a pending item.
4. After the upgrade is recorded, derived state is rebuilt from the records: the command routes
   of every overlay SubOS (a root's generation is its presenter's). These are idempotent, so they
   are redone rather than migrated; they follow the record because the home config is in every
   shim record's basis.

The upgrade runs from three places, with one result: the first command of a new version that
changes the home; `xlings self update`'s last step (`xlings __upgrade-finish`, run by the
version it switched to, [Self update](self-update.md) §4); and `xlings self migrate`, its explicit
form (`--dry-run` names the steps due and the files they would rewrite). `xlings self doctor
--fix` runs the same steps and rebuilds the same routes. The upgrade does not run in the steps
`self update` takes before its last (`XLINGS_UPGRADE_DEFERRED`).

The result is recorded as `upgrade: {from, to, at, pending: [{what, command}]}`
in the home config and appended to `<home>/logs/upgrade.ndjson`. When nothing is
pending the upgrade says nothing. Otherwise it says once: each item (the first
five), each distinct command, and `xlings use xlings <from>` when that version
is still installed.

The steps do not run in a command another xlings started while holding the
home's lock (a hook's, `self update`'s own steps: the outermost command does
it), inside a SubOS session (the session's home is its owner's,
upgraded by the owner's next command), after a session's command (`subos use`,
`exec`, `start`, `stop`: their exit code is the program's), nor for `xlings self
...` and `xlings interface`, which report the same facts as part of their own
work.

## 3. Compatibility

| Surface | Version | A client that is too old |
|---|---|---|
| the home layout (`.xlings-home`) | an integer, raised when a layout is added | reads it, never writes it, and names the home's own client |
| a policy file | `min_client` | refuses to enter, with `xlings self update` |
| an edition (SubOS template) | `min_client` | refuses before anything is fetched, with `xlings self update` |
| an index snapshot | the [index version contract](index-version-contract.md) | is routed to a snapshot it can read |
| the NDJSON interface | `protocol_version`, additions only within 1.x ([interface](interface-ndjson-v1.md)) | sees fields it ignores; a client probes capabilities, never versions |
| a recipe's format | `spec` ([the xpkg format](xpkg.md) §2): 1, 2, 3 (libxpkg 0.0.68) | refuses that package alone, naming the update that reads it; the command fails when it was asked for |
| a recipe | `revision` and `floor` per version ([the xpkg format](xpkg.md) §4.3) | — a changed revision reconfigures every scope on its next install; an installed payload at or above `floor` stays usable (2026.10.17.1) |
| the version records (2026.12.29.2) | a record per release in `data/releases/`, `format = 1`; a SubOS's selection in `packages.json` ([release records](release-records.md)) | reads `versions` of the home config and `workspace` of the SubOS, which every command writes once until 2027.7; what it changes there is taken over by the next command of a later client |
| a dependency packaged again (2026.12.29.2) | `floor` of the recipe | an earlier client installs a dependency again at every change of its `revision` |
| a registration's identity (2026.12) | `payload` (package, version, store) and `dir` beside the derived `path` | reads `path`, which every write derives from the identity; runs, lists and switches the home unchanged (measured with 2026.12.5.2) |
| the runtime indirection (2026.10.15) | `<home>/abi` -> `abi.gen/<n>`, `abi.json`, the record's `source: "scope"` | a payload bound through it runs on any client (its loader is an ordinary path); an older client rebinds such a package by path when it reinstalls it, which is still correct for that home |
| a Luban system in the system domain (2026.10.15) | its control record's `prefix_domain` | an older `luban` lists it without its edition; `xlings subos` routes it through the domain as before |
| administrator steps (2026.10.15) | `state/admin-steps.json` | ignored: the steps stay until a client that knows them runs `self doctor --fix` |
| a SubOS's declaration (2026.12.15) | `xlings.toml` of a project or of `subos/<name>/`, a closed vocabulary of tables ([`xlings.toml`](xlings-toml.md)) | does not read it: a project's `.xlings.json` is read as before; a table this client does not know stops the commands that act on the SubOS and names the version that reads it (XT-23) |
| a SubOS's lock (2026.12.15) | `xlings.lock` beside the declaration ([`xlings.lock`](xlings-lock.md)), `version = 1` | ignored; a lock of a version this client does not know is named and not read as empty |
| the key a lock's row was declared under (2026.12.28.1) | `declared_as` of the row, only where the declaration's key is not the package's `id` | reads the row without it and leaves it out when it writes the lock again; `--locked` then refuses the bare key, as before, until a later client installs |
| xlings registered by an older client through the okb entry (2026.12.5) | the payload root registered as a native `bindir`, `xlings.okb` there; the selection in the SubOS that was active | the entry reads it as that okb; the home step `self-registration` brings it to `format = "ok"` (its `path` kept) and the selection to the default SubOS (`apps/entry/src/compat`, `libxlings/src/compat`, drop in 2027.6) |
| xlings registered by its `bin/` (until 2026-12-28 by the index's recipe, for the payload the install script places) | the entry of a release, `<payload>/bin/xlings`, as a native program | 2026.12.28.1 and later run that release's image, `<payload>/lib/<arch>/xlings.oke`; an earlier entry started the file by its own path, and in a project every program answered as xlings. The next version installed registers its image |
| a native xlings selected in a home whose entry is a release's (before 2026.12.17) | the registration without `format` | the entry becomes that program: under the name it was called by, with `XLINGS_HOME` stating the home (2026.12.28.1; before, under its file's path, with the home left to where the file is) |
| a session an xlings before 2026.12 started | its supervisor at `exec.sock`, one JSON object a datagram | listed as "older xlings" and stopped (an image client asks its native door, `__session-compat`); never joined or started over (drop in 2027.4) |
| the entry's start of an ok program other than xlings (2026.12.19.1) | the door's marker `XLINGS_DOOR_LOADER_V2`: its loader gives xlings' start words (the home, the door) to xlings' image alone, any other image its own name and arguments | an image writes such a program's `@loader` record only where the entry carries the marker; elsewhere the program starts through the image and the entry's okrun role (`<entry> --argv0=<name> -- <file>`), which every loader entry has. A 2026.12.18.1 client gave the program xlings' start words through its record and refused its first start before the record; an index that serves ok programs other than xlings sets its client floor at 2026.12.19.1 |
| what an xlings entry states of itself (2026.12.23.1) | the marker `xlings:multicall-shim:abi=1:caps=handoff:f615c0de`, in the program and in the door; a door before 2026.12.23.1 is known by `XLINGS_DOOR_LOADER_V1` | takes the shims of such a door for somebody else's files and leaves them; the first version that knows them relinks them when it upgrades the home |
| the okrun a home's entry carries (2026.12.23.1) | the door's marker `XLINGS_DOOR_OKRUN=<version>`, stated by the door's build of the openkal-run it resolved; for a runner entry, the version of the payload it is in | a door without the marker answers 0.8.0, the least a door links: a program that asks for a later okrun (`xim:okrun@>=0.9.0`) starts through an installed one |
| the name `okrun` in a SubOS (2026.12.23.1) | the scope's shim record of `okrun` | the version of `xim:okrun` selected there runs, as of every other program; the entry answers the name with the okrun it links only where no package supplies one, or as a copy outside a home. The loader's command, `okrun --argv0=<name> -- <image>`, is the entry's in either case: an image starts another by the loader that runs it (openkal-run 0.9.1) |
| the request an image leaves for its entry (2026.12.28.2) | the name the entry gives: on Linux memory, named `/proc/<pid>/fd/<n>`, and a file of the home elsewhere. A name in memory is written in place; a file is written beside its name and renamed to it. Each field ends with a NUL and an empty field ends the request; what is in memory and does not end so is no request | an entry of 2026.12.27.1 to 2026.12.28.1 names a file of the home, which a later image writes as before, and it reads the empty field at the end as nothing changed. An image of those releases writes beside its name, which memory does not take: a later entry gives it a file of the home and writes `@<that file>` into memory, where the waiting entry reads it |
| what a person was told (2026.12.18) | `state/notices.json` | the older keys of the home config (`hintsSeen`, `updateNoticeSaid`) move there once (the home step `notice-state`); an older client keeps writing its keys, which a newer one no longer reads |

Rules:

- **Readers tolerate.** A field a client does not know is kept and passed
  through; a value it does not know refuses only the thing that holds it.
- **Writers declare.** State that an older client would misread carries the
  version that reads it (`min_client`, a layout), so the older client refuses
  with the command that fixes it instead of guessing.
- **Additions only within a major version** of a protocol or a format.
- **Compatibility code says when it goes and sits where it can be found**:
  `COMPAT(<since> -> drop in <YYYY.M>)`, or `COMPAT(<since> -> permanent ...)` for
  what does not expire, kept at least six months after the release that made it
  unnecessary. The code of a shim is under a `compat/` directory (`libxlings/src/compat`,
  `modules/<m>/src/compat`, `apps/<a>/src/compat`), in a namespace named for the version it dates from
  (`v2026_12`), so that removing it is deleting the namespace and following the
  build errors. What translates an upstream's interface for this client is a
  port, not compatibility, and is not there. `tools/lint_compat.sh` holds the
  markers and the directories to this.

What moves forward on its own, without a layout change (2026.10.15):

- **Payloads already bound by path** keep running: their glibc is still where
  they name it. New installs are bound through `<home>/abi`; nothing rewrites
  an installed payload.
- **A Luban system made before** stays where it is and keeps working;
  `luban upgrade <n> -y` moves it into the system domain (an archive of its
  `/etc`, `/home`, `/root`, `/var`, its policy, settings and own packages,
  kept until the new one stands, named if it does not).
- **`/etc/hostname = luban`**, the editions' placeholder, is read as no name:
  the system's own is used. `etc/profile.d/luban.sh` is written when missing,
  never rewritten.

What changes with the client of libxpkg 0.0.68 (design 2026-11-27): a
command's result is computed from what its steps did -- done, skipped and
said, refused, failed -- and a warning no longer stands in for a failure.
For a script or a CI job that calls xlings:

- a requested package that is refused or fails makes the command exit non-zero
  (it could exit 0 before): `subos runtime` refused, a recipe that cannot be
  read, an archive that cannot be fetched, a package of a `spec` this client
  does not read, a hook that reported success with a failed call and an empty
  install directory (spec 1 and 2);
- `name@<key>`, where the key is a version of the index, is that version
  only: a longer installed version no longer answers it;
- a package whose files for the host to run are another machine's fails to
  install (`E_FOREIGN_MACHINE`, [payload rules](payload-rules.md) rule M);
  so does one with files to patch and no patch tool, or an explicit patch call
  naming files without one;
- `remove --older-than` stops at a project state it cannot read;
- a hook's `log.warn` and `log.error` appear after the command's summary;
- in recipes of spec 1 and 2, `fs.symlink` and `fs.remove` raise when not
  done, and `fs.remove` removes a whole tree;
- `docs/specs/xpkg-manifest-v1.md` is replaced by [the xpkg format](xpkg.md).

What moves forward on its own, without a layout change (2026.12): a
registration names its payload by identity -- the store (`home`), the package
and the version -- and the directory beneath the payload root; the path written
beside it is derived from the identity at every write and read only by older
clients. A record from before is read as an identity: a path in this home's
store, one in another home's store (resolved to this home's store, or an
ordinary "needs install" when it is not there), or a host program's path, kept
as it is. The home's records are brought forward once (the home step
`record-identity`); a project's at its first write. An identity that cannot be
read is kept as written and named by `xlings self doctor`
(`payload-identity-unreadable`) with its fix: reinstall the package, or discard
the record with `--reset-metadata`.

A home that an older client set up has no declaration and none is written for it: the first `install` of a newer client
declares the packages it is given, in the SubOS it acts on, and a package it does not name stays as it was selected
(`xlings use` is refused only for a package a declaration names). `--no-declare` keeps a script from writing either file.

What moves forward on its own: a SubOS whose declaration an older client left
naming a version its store lacks, while its view serves another, is brought to
the version served once and recorded (the home step `runtime-declaration`,
no layout change). Installed packages are not reinstalled: their recipe and
revision are what they were.

### 3.1 Luban OS's compatibility entries

What Luban OS keeps for a released older part of its own is in its repository:
luban-os/luban `docs/specs/upgrade-and-compatibility.md` (`os/compat`).

## 4. Releases

- A release is `YYYY.M.D.N`, published through the index's `latest` ref, its
  assets on GitHub and mirrored to GitCode, with a cross-region fallback.
- Before it is published: the pull request's CI (Linux, macOS, Windows,
  aarch64, the static performance lane), the release candidate's own install,
  and the host matrix (smoke on every pull request; every leg nightly and on
  demand), whose `oldhome` scenario upgrades a home an older release filled.
- After: the fresh-install suite installs whatever `latest` resolves to; it
  never pins the version under test.

## 5. When an upgrade cannot be done in place

| Situation | The command |
|---|---|
| a pending item | the item's command, usually `xlings self doctor --fix` |
| the new version misbehaves | `xlings use xlings <previous>` |
| `self update` cannot reach the index | `xlings config --mirror CN` or `GLOBAL`, then `xlings self update` |
| `self update` cannot install | the install script, which installs over the home and keeps everything in it: `curl -fsSL https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.sh \| bash` (Windows: `irm …/quick_install.ps1 \| iex`) |
| the entry still starts the previous version after a switch (a 2026.12.17.1 client places no door from an image-only payload: its `self update` and `use xlings` exit 0 with the entry on 2026.12.17.1) | the install script, as above; a later `self update` fails in this state and names it (xlings#780) |

## 6. Starting points and what each release delivers

A release is upgraded to, in one `xlings self update`, from every version of the starting set: the
versions released in the six months before it that are not below the index's client floor (the
newest snapshot's `requires.xlings.min`). A client below the floor reads only older snapshots; its
`self update` either works or changes nothing and names the install script, which installs over
the home and keeps it. The release names its starting set as versions; raising the floor shrinks
it, so the floor is raised together with the release gate's starting points
([index version contract](index-version-contract.md) §3).

The release gate upgrades from: the previous release, the earliest of the starting set, the latest
formal release (`.0`) of the set when there is one, and, by the install script, one version below
the set.

A change of persisted state delivers, in the same release: a format step (`needed` reading only,
`apply` idempotent, the files it rewrites declared); a row of §3; a requirement of
`tests/ledgers/` and its old-home case from the gate's starting points; and, when an older client
would misread the result, a raised layout or a `min_client`. A change of derived state delivers no
step: rebuilding recognises an older record as stale. A change of a protocol between processes (a
session, the broker, the door's plumbing) keeps a newer client able to see and stop the processes
of the previous protocol. Compatibility code is removed once every version it serves has left the
starting set and it is at least six months old.
