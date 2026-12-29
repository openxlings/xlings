# Derived state

> Status: in force since xlings 2026.11.23.1; §5 and §6 since 2026.12.5.3; §7 since 2026.12.18.1; §8 since 2026.12.19.1; §9 since 2026.12.25.1.
> Implemented in `libxlings/src/core/xim/host_facts.cpp` (host facts),
> `libxlings/src/core/xim/install_state.cpp` (the configured verdict),
> `libxlings/src/core/xim/installer_uninstall.cpp` (removal) and `installer.cpp` (a release registered again),
> `libxlings/src/core/xself/doctor.cpp` and `libxlings/src/core/xself/repair.cpp` (repair),
> `libxlings/src/core/profile.cpp` (the store's references, [store roots](store-roots.md)),
> `libxlings/src/core/xvm/materialize.cpp` and base's `luban.platform` `place_file` (placement),
> `libxlings/src/core/xvm/registration.cpp` (a release's members), and
> `libxlings/src/core/abi.cpp` (the run-time families), `libxlings/src/core/abi_cache.cpp` (the runtime loader's cache), and
> `libxlings/src/core/xim/installer_scope.cpp` (a project's state).

Much of a home is derived: payload directories, shims, sysroot links, the
records of which package was configured where, the link farms a recipe
generates. Two rules already govern it. Derived state may be rebuilt by any
flow ([upgrade and compatibility](upgrade-and-compatibility.md)), and a part
that could not be read is never read as empty. This specification states the
third, and the places it applies.

## 1. The rule

**Derived state carries the fact it was derived from; the place that uses it
checks that fact.** When the fact still holds, the state is used. When it does
not, the state is generated again, or the use is refused with the reason and
the command that repairs it. It is never used silently as though the fact still
held.

| Derived state | The fact it depends on | Where it is checked | § |
|---|---|---|---|
| The store's payloads | who references each one | `self clean`, before anything is deleted | [store roots](store-roots.md) |
| "Removed", "repaired" | what is on disk after the action | the removal and every repair step | §2 |
| A configuration generated from the host | the host files its `config()` read | install, activation, entering a SubOS, `self doctor` | §3 |
| The recipe a payload keeps | the install it ran for | the removal, which runs that copy | §4.1 |
| The shell profile | the client's profile version | `self init`, every upgrade | §4.2 |
| A file placed in a SubOS by copying, or on Windows | the source it was placed from, and the file as placed | every projection change of that SubOS | §5 |
| A release's registered members | the `config()` that registered them | every registration of that release | §6 |
| The runtime loader's cache | the home's declarations of host libraries, and their directories | an install or removal that touches them, `self doctor` | §7 |
| A project's state | the packages its installs registered, each in the store | an install or removal into the project | §8 |

## 2. Removal and repair report what the disk says

### 2.1 The installer owns the install directory

An install directory (`<data>/xpkgs/<store>/<version>`) is created by the
installer, and its deletion belongs to the installer too. A removal runs the
package's `uninstall()` hook (which withdraws what the package registered), then
deletes the directory itself, then reports the package removed. The hook is not
asked to delete it: a hook that reclaims its payload through `xvm.remove`
deletes nothing for a payload the version database has no record of. A
versionless `xvm.remove(name)` for a name with no record asks for what already
holds and removes nothing; it does not fail the removal.

The directory is kept only where something else holds it, and the removal says
so: another SubOS still uses the version (the removal detaches this SubOS), a
retained root generation links into it (the retained ledger), or a file in it
cannot be deleted (the rest is deleted and the directory is marked incomplete,
so a later install rebuilds it).

### 2.2 A repair checks after each action

`xlings self doctor --fix` judges a repair by the finding, not by the exit code
of the command it ran. After each action the finding is detected again: a swept
payload's fingerprint after its removal and after its reinstall, a stale
configuration's record after it is configured again, every finding once more
at the end of each phase. A finding that outlives its repair is reported as a
failure, with what was run and what is still there; it is never reported as
repaired, and it reaches the exit code.

## 3. Host facts

A package states the host files its configuration depends on in its recipe
(`host_facts`, [the xpkg format](xpkg.md) §3.5).

### 3.1 The record

When a package's `config()` succeeds in a scope, the installer records, for each
path the recipe declares for the host's platform, the state it reads at that
moment:

| State | Meaning |
|---|---|
| `sha256:<hex>` | the SHA-256 of the file's contents, as a read returns them |
| `absent` | there is no such file |
| `unreadable` | the file exists and cannot be read |

The record is kept in the scope's state file (the SubOS's `.xlings.json`, or a
project's state file), as a top-level object beside `configured`, keyed like it
by `<namespace>:<name>@<version>`:

```json
{
  "configured": { "xim:nvidia-gl-host-link@0.1.4": 0 },
  "host_facts": {
    "xim:nvidia-gl-host-link@0.1.4": {
      "/sys/module/nvidia/version": "sha256:3b4c..."
    }
  }
}
```

It is written and erased with the `configured` record: an uninstall or an unbind
in the scope removes both. A client before 2026.11.23.1 keeps the key when it
writes the file and does not read it.

### 3.2 The check

A configuration is current only when every recorded path reads as recorded, and
the recipe declares no path the record lacks. The check reads the recorded
files and nothing else; no recipe is loaded and no recipe code runs.

| Where | What happens when it is not current |
|---|---|
| `xlings install` of the package | `config()` runs again (the configured verdict, beside the recorded revision) |
| activation: `xlings use <target>` | `config()` of that package runs again in the current scope |
| entering a SubOS: `subos use`, `subos exec`, `subos start` | `config()` of each such package runs again in that SubOS's scope, before the entry |
| `xlings self doctor` | reported as `host facts changed`, with the file and the command; `--fix` runs the command and checks the record again |

A user's home over a [system layer](../12-roots-and-generations.md#the-system-layer)
takes registrations over from the system's records. Each carries, in its
`layer` object, the system's home and scope, `record` -- a mark of the system's
record of that release as it was -- and `configured: true` where the package's
`config()` ran in the user's scope. A record there with another mark is a fact
that changed, and the table above holds for it: the system updated or
configured the release again, and what the user's scope has of it is taken over
anew. `use` replaces what was taken over as it was and keeps what `config()`
registered in the user's scope. A registration without a mark was made by a
client before 2026.12.29.2 and is not compared.

When configuring again fails, or leaves the record different from the host, the
client says so, names the file that changed and the command that configures the
package (`xlings install <coordinate> --reconfig`), and goes on: the entry is
not refused. The check is not made on a shim's launch.

### 3.3 Recipes

A recipe that states `host_facts` generates what depends on them in `config()`,
from the facts as they read then -- a glob over the host's directory rather than
a list of file names -- so that running `config()` again is the whole repair.

## 4. What a payload keeps, and the shell profile

### 4.1 The recipe a payload keeps

An install keeps the recipe it ran -- with its index's template, and the
index libs it imports, followed through the libs' own imports -- as an index
of that one recipe inside the payload: `.xpkg/pkgs/<dir>/<name>.lua` and
`.xpkg/libs/`. A removal runs that copy, so `uninstall()` undoes what that
install's `config()` did, with the libs it had, whatever the index holds by
then (#743).

A payload a client before this layout installed kept `.xpkg.lua` alone. The
first removal that reads it writes the new layout with the libs the package's
index has then (the best fact left) and deletes the old file; a payload it
cannot write keeps the old file. A call into a lib that is nowhere fails the
hook that makes it, naming the lib -- never a silent success
([xpkg](xpkg.md) §6.4).

### 4.2 The shell profile

`config/shell/xlings-profile.{sh,fish,ps1}` is generated by xlings; its first
line is `# xlings-profile-version: <N>`. `self init` (and so every upgrade)
rewrites a profile of another version and leaves one of the current version
as it is. What it replaces is kept at
`<home>/logs/profile-upgrades/<file>.v<old>` first: an edit, or a block a
package wrote there, is not lost silently.

A package does not write into the profile. It declares its shell completion
(`xvm.add(name, { completion = { bash, zsh, fish, pwsh } })`, [xpkg](xpkg.md)
§7): each file is a file asset of its release, linked into the subos's
`usr/share/bash-completion/completions/<name>`,
`usr/share/zsh/site-functions/_<name>`,
`usr/share/fish/vendor_completions.d/<name>.fish` and
`usr/share/powershell/completions/<name>.ps1`, moved by `xlings use`,
withdrawn with the release and rebuilt by `self doctor --fix`. The profile
(version 14) loads those directories (#744).

## 5. What a SubOS places: a link, or a recorded file

A package's files are placed into a SubOS (`usr/include`, `lib`, the files a
recipe declares, shell completions) as links to its payload: symbolic links
on Linux and macOS; on Windows a junction for a directory and a hard link for
a file, which need no privilege. A symbolic link proves itself: it names the
payload's path. A hard link is the payload's file only until the package is
reinstalled, which writes new files: the link then holds the old one.

A hard link cannot reach another volume, and a filesystem without links
(FAT, exFAT) takes none. A project's SubOS is in the project
(`<project>/.xlings/subos/_`), so a project on `D:` with the home on `C:` --
the GitHub Windows runner's layout, and a common one -- has every file placed
across volumes (#755). Where the filesystem of the destination, and the two
volumes, allow no link, the file is **copied**, with the source's
modification time.

A copy proves nothing by itself: equal bytes do not say whose a file is. The
SubOS keeps a record of the files it was given that a link does not prove --
every copy, and every file on Windows --, `<subos>/.placed-files.json`: for
each destination (relative to the SubOS), the source and the size and time
the file had. A regular file there is xlings' own when the record names it
with that source and it still has that size and time; one that changed is
the user's edit and is kept, as any entry not proven xlings' is ("move it
aside and retry"). A hard link whose source changed in place (the same file)
keeps its record, brought up to date at the next change.

- The record is written before the copy is published, and a rollback takes
  both back: a crash leaves a record without a file (nothing), never a file
  without a record (a user's file in the way of the next install).
- A copy does not follow its source, nor does a hard link a reinstalled
  payload. When the source is not what the file was placed from (its size or
  time differ), the projection replaces the file.
- Commit keeps in the record the copies that are there as placed; a removal
  takes the copy and its entry.
- A record that cannot be read proves no copy; a placement that needs it
  stops, naming the file and its fix (remove it: the copies it named are
  placed again).

The record is derived state: deleting it makes its files the user's until
they are moved aside, never deletes them. A client before 2026.12.5.3 places
no copy and reads no record; a Windows hard link it placed is proven only
while its package's payload is the one it was made from (a reinstall of that
package after the upgrade cannot prove it, and asks to move it aside once).

## 6. A release's registration is its last `config()`'s

A package's `config()` registers programs, libraries, files and completions
as members of its release (provider and version). A reinstall of the same
release -- a raised `revision`, `--reconfig`, a repair -- registers what that
`config()` registers now:

- A member the release had and this `config()` does not register is
  withdrawn first, in the same transaction, through the removal path: its
  shim, its placed files, its activation (#754). It used to be refused
  (`xvm-owned-group-incomplete`), asking for a removal and an install by hand
  on every machine that had the package.
- A member it registers for the first time joins the release where the
  release is active. It used to stay inactive, so a revision that added a
  completion registered it and never placed it.
- Another release still cannot rewrite part of this one's group: that
  refusal is about ownership, not about the release rewriting itself.
- A member another home lends this one (an install from the system layer)
  is that home's, and stays.

An index keeps a revision additive while its `requires.xlings.min` is older
than 2026.12.5.3: an older client refuses a reinstall that drops a member.

## 7. The runtime loader's cache

A host driver's user space (NVIDIA's GL, EGL and Vulkan libraries, Mesa d3d12's
`libd3d12.so`) opens its own libraries and their dependencies by bare name and
carries no search path. A package that links such a driver into the store states
the directories the runtime's loader serves to every process by name
(`exports.runtime.host_libdirs`, [the xpkg format](xpkg.md) §4.1); the
installer copies them into the payload's resolution record. The loader of a
glibc payload (2.44.3 revision 2 and later) reads a cache beside itself,
`<its directory>/../etc/ld.so.cache`, after each object's own search path.

### 7.1 Contents

The cache of a home holds, in order:

1. the declared directories of each declaring package, at its newest installed
   version, packages in name order;
2. the library directories of each declaring package's runtime closure, breadth
   first, read from the resolution records its dependencies' installs wrote;
   the runtime itself is not part of it;
3. the payload's own library directory, which its `ldconfig` adds.

Nothing else of the host is in it: a host library that no package declares
stays unreachable by name. The cache is consulted after a library's DT_RPATH or
DT_RUNPATH, so a package's own closure is found first, and a soname already
loaded is reused. The closure check of a payload does not read it.

### 7.2 Where it is

| File | What it is |
|---|---|
| `<glibc payload>/etc/ld.so.cache` | the cache, written by that payload's `sbin/ldconfig -X -f /dev/null -C`, through a temporary file and a rename |
| `<glibc payload>/etc/ld.so.cache.xlings` | what it was made from: the directories, when each last changed, the declaring packages |
| `<home>/abi/etc/ld.so.cache` | a link of the runtime generation to the bound payload's cache |

A program whose interpreter is the payload's loader reads the first; one whose
interpreter is the generation's link (`<home>/abi/<family>/ld-linux-*`) reads
the third, which is the same file. A root's runtime takes the same links. Each
glibc payload of the home's own store has a cache of its own, written by its own
`ldconfig`: the entries of a glibc's own libraries belong to its version. A
system layer's payloads are written by the system layer's home.

### 7.3 When it changes

The fact is the set of directories and the time each last changed: a host link
package replaces its links when the driver changes (its `host_facts`, §3), and
the sonames of a driver's private libraries carry its version.

- An install or configuration of a declaring package, or the install of a
  runtime, brings every cache of the home to the declarations; a removal does
  the same. An unchanged fact writes nothing.
- Nothing declared: a cache this layer wrote is removed with its record and its
  link; a cache it did not write is left.
- A cache that cannot be written (no `ldconfig` in the payload, a read-only
  payload) is reported and does not fail the command.
- `xlings self doctor` reports a cache that is missing or out of date (fixed by
  `--fix`), a home bound to a system layer's runtime while it declares host
  libraries, and a bound runtime outside the range a declaring package requires
  of it (its loader reads no cache).

No home format step is involved: the cache is derived from the payloads, an
older client neither writes nor removes it, and a loader older than 2.44.3
revision 2 does not read it.

## 8. A project's state

A project's state, `<project>/.xlings/.xlings.json`, records which packages the
project's installs registered and how. It is derived: each package it names is
in the store, and an install registers it again without a download. The home's
own `.xlings.json` is not: it also holds the mirror, the SubOS registry and the
known projects, so it is never begun anew. A slip in it costs the member it is
in, and the file as it was is kept ([`.xlings.json`](xlings-json.md)).

An install or removal into a project whose state is a file that is not a JSON
object moves it aside as `.xlings.json.unreadable`, beside the original, says so
once (`scope.state_rebuilt`, a note naming both files and the reason), and
continues from an empty state; the packages the project needs are registered
again as its installs ask for them. A state this user cannot read, or one that
is not a file, is not moved, and the operation fails naming it. Before
2026.12.19.1 every install into such a project failed with "cannot observe
metadata" and named no file.

## 9. A home's run-time families

A family is a run-time that the programs of a home share: the directory
`<home>/abi/<family>`, bound to one installed version of one package, its
provider. The links and `<home>/abi.json` are derived from the installed
payloads and the home's pins.

### 9.1 Which families there are

| Family | Provider |
|---|---|
| `linux-<arch>-glibc`, `linux-<arch>-musl` | the package named `glibc` or `musl`; `gcc-runtime` adds the C++ runtime to the glibc family |
| a stated one, such as `openkal-x86_64` | a package whose recipe states `exports.runtime.abi` |

A stated family holds on every system. Its name is the word the recipe states,
in which `${arch}` is the home's architecture: letters, digits and `-_.+`, not
beginning with a `.`, and not the name of a libc family. Its directory is the
first entry of `exports.runtime.libdirs`, else `lib`, again with `${arch}`. The
install record of the payload keeps both
(`"runtime": {"abi": ..., "libdirs": [...]}`), so a family is known without the
index.

### 9.2 Which version

The version the home pins (`xlings config --runtime <package>@<version>`), else
the newest installed. Where two packages state one family, the home keeps the
one it is bound to; before there is one, the official index's (`xim:`), then the
first by identity. A pin takes the other.

### 9.3 What is bound to it

A package one of whose run-time dependencies states a family records that
dependency with `"source": "scope"` and the library directory
`<home>/abi/<family>`, which `pkginfo.resolved_dep` returns. A file it places
there, or a link it makes to it, follows the home's choice without the package
being installed again. An environment made from records (a confined SubOS, a
root) holds the directory the record names. Removing the provider that the home
is bound to binds the family to what remains.

### 9.4 How it changes

On Linux and macOS the families are part of the generation `abi.gen/<n>`, and
`<home>/abi` is switched with one rename. On Windows `<home>/abi` is a
directory and each family a junction in it, given its new target in one
operation, without administrator rights; if the operation fails the junction is
removed, and the next change makes it again. A home with no stated family is
as before.
