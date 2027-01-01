# Release records

> Status: in force since xlings 2026.12.29.2. Implemented in the modules `xlings.core.state.release`,
> `.store` and `.selection` of `libxlings`, and `xlings.core.xself.scope_change`. The form earlier
> clients read stays written until 2027.7 (§6).

What a home has installed is recorded in two layers, each fact in one place:

| Layer | States | Where | Written |
|---|---|---|---|
| Records | what a release -- one version of one package -- provides: its commands, libraries and files | one file per release, `<home>/data/releases/` | when it is registered; removed with it |
| Selections | which packages a SubOS has, and the version of each it uses | one file per SubOS, `<subos>/packages.json` | by an install, a switch, a removal |

Links, shims and shim records are derived from the two ([derived state](derived-state.md)). What
registering a package reads and writes does not grow with the number of releases a home has.

## 1. The record of a release

`<home>/data/releases/<ns>-x-<package>@<version>.json`: the names of the payload's two directories in
the store. A byte that is none of `A-Z a-z 0-9 . _ + - ~ =` is written `%XX`.

```json
{
 "format": 1,
 "package": "xim:glib",
 "version": "2.88.3",
 "groups": { "glib": { "root": "glib", "key": "2.88.3" } },
 "commands": { "glib-compile-schemas": { "at": "bin" } },
 "libraries": { "libglib-2.0.so": { "at": "lib/libglib-2.0.so", "alias": ["libglib-2.0.so"] } },
 "files": [ ["include/glib-2.0", "usr/include/glib-2.0"] ]
}
```

| Field | Meaning |
|---|---|
| `format` | `1`. A record of another format is left as it is and named as unreadable |
| `package`, `version` | the release, its version with the platform where that is not the system's own: `1.8.1+openkal` (2027.1.2.1), which a reader of any age takes as a version; a registration that no package made is of the package `unowned:<name>` |
| `key` | the version key ([`.xlings.json`](xlings-json.md)) where it is not `version` |
| `groups` | the release's binding groups: the root and its key |
| `commands`, `libraries`, `other` | by name: `at`, the place below the payload, and the fields of a version record that differ from what the release says |
| `files` | `[place in the payload, place below the SubOS]`, in the order of registration; an object with `from` and `to` where an entry says more |
| `entries` | instead of the four above: the release's version records as they are, for one that would not come back exactly from them |

A record is written whole: to a temporary file, then renamed. Paths of the home are not in it, so a
home of another system, and a copy of the home, read the same record.

**A command in another package's directory.** A script that an interpreter runs registers a command whose directory is
the interpreter's (`meson`, in the payload of `python`). It is in the record of the release whose payload it lies in,
and its `bindingGroup` names the package that registered it. Such a registration changes the other release's record,
which is written with everything else it holds. What a package has registered is asked by the provider an entry names,
and by its payload only where it names none: `meson` being there does not say that the commands of `python` are.

**The index.** `<home>/data/releases.index` is every record in one file, with the modification time of
the directory. It is a cache: a reader that finds another time, or no file, reads the records. A writer
removes it before it changes a record and writes it at the end of its command. A record edited in its
place does not change the directory; `xlings self doctor` compares each, and `--fix` removes the index.

**A record that cannot be read** -- it is not JSON, is of another format, or holds a value that a record does not have
there -- costs the release it is of and nothing else. The other releases are read, the file stays as it is, and a command
that read the records says one line when it ends:

```text
the record of xim:fx@40.0.2 cannot be read: `commands` does not hold an object for each name; fix: xlings install xim:fx@40.0.2 --reconfig
```

`xlings self doctor` lists each of them. No payload is removed as unused while one is there. A selection
(§2) that cannot be read is left as it is: a command that would write it stops, and the line at the end of a command names
the file. `xlings self doctor --fix` keeps it as `packages.json.corrupt-<time>` and makes the selection again of the one
written for earlier clients (§6).

## 2. The selection of a SubOS

```json
{
 "format": 1,
 "packages": { "xim:glib": { "active": "2.88.3", "installed": ["2.88.3"] } },
 "served_by": { "commands": { "cc": "xim:gcc" }, "places": { "usr/include/zlib.h": "xim:zlib" } },
 "configured": { "xim:glib@2.88.3": 1 }
}
```

| Field | Meaning |
|---|---|
| `packages` | the versions the SubOS has, and the one it uses; none is used where a program only uses the payload by its path |
| `served_by` | whose a command, or a place below the SubOS, is, where several of the packages in use have it. One that a single package has is not listed |
| `targets` | by command, in the form of an earlier `workspace`: a release of which only a part is used |
| `configured`, `host_facts`, `aliases` | as in [`.xlings.json`](xlings-json.md) and [derived state](derived-state.md) §3 |

A project's selection stays in its state file (`<project>/.xlings/.xlings.json`), in the form it had.

## 3. A change

A command that changes a home holds its lock, and for each package:

1. plans the change on the part of the records it has to do with -- the releases of the package, those that
   have one of its commands or places, and what these are bound to -- and refuses here what cannot be made;
2. notes in `<home>/state/pending.json` the targets of the change as they were;
3. writes the record, then the selection; a removal writes the selection first;
4. places the files and makes the package's own commands.

At its end it writes the shim records of the whole SubOS, presents a root's generation once, and removes
the note. Facts are written before what is derived from them, so a reader without the lock never finds a
selection that names no record.

**A command that was ended** leaves the note. The next command that changes the home makes what is derived
again, from the records and the selections as they are, and says so. Doing it twice gives the same result.

**One command is one generation** of a root ([roots and generations](../12-roots-and-generations.md)). Where
the root refuses it, the packages of the command are presented one by one: the one it refuses, and those that
need it, are put back as they were and fail; the others stay.

## 4. An install

| Step | Holding the home's lock |
|---|---|
| fetch an archive, compare its digest, extract it into `<home>/data/incoming/<operation>/` | no |
| resolve the plan again, move what was extracted into place, run `install()` and `config()`, register | yes |

At most four archives are extracted at once, each as soon as it is fetched. A damaged archive and a full disk
are met before the home is changed. The directory of an operation goes with it; what an ended command left is
removed by a later one, which takes the lock file beside it.

Packages are registered in the order of the plan, whatever the order of their downloads.

## 5. A payload that is usable

A payload is **current** when its revision is the recipe's, and **usable** when it is complete and its revision
is not below the recipe's `floor` ([the xpkg format](xpkg.md) §4.3).

| The package is | Usable, not current | Not usable |
|---|---|---|
| named by the command | installed again, at the current revision | installed again |
| a dependency | kept: not fetched, not configured again; its exports are those of the recipe its payload keeps | installed again |
| in a system layer or an upstream | used | as if it were not there |

`xlings info` shows both revisions where they differ.

## 6. Earlier clients

COMPAT(2026.12.29.2 -> drop in 2027.7). A client before 2026.12.29.2 reads the registrations from `versions` of
`<home>/.xlings.json`, and a SubOS's selection from `workspace` of `<subos>/.xlings.json`.

- **Taking over.** The first command that changes a home without records makes them, and the selections, of those
  two. It goes by what is there and not by a version, so the order in which clients are used does not matter. The
  directory of the records appears whole, and taking over leaves the two files as they are. A command that only
  reads converts in memory.
- **Writing.** A command that changes a registration or a selection writes the file of it once, before it releases
  the lock.
- **An earlier client's change.** With each writing, the file's size and time and a mark of each release are kept
  (`<home>/state/releases-exported.json`; `exported` in `packages.json`). Where the file is another one, each
  release is compared with its mark: one that differs is the earlier client's change and is taken over; one that is
  gone is its removal; one without a mark was registered here and is kept.

**Records from 2026.12.29.2 to 2027.1.1.1.** These clients wrote the record of such an interpreter with the script's
command alone. A SubOS that has the interpreter and finds none of what its installation registered is named by
`xlings self doctor`, whose `--fix` installs it again, as does an install of it or of a package that needs it.
