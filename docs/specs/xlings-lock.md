# `xlings.lock`

> Status: in force from 2026.12.15.1 (design 2026-12-15-environment-declaration, D117). Implemented in
> `libxlings/src/core/view` (the `lock` partition of the `declaration` module: the file and the arithmetic of its
> rows) and in the binary's `install`, `remove` and `update` (`src/cli_scope.cpp`: what writes it and when).

The declaration is the intent, the lock is the resolution, the state is the result. `xlings.toml` says what a
person wants (`gcc = "^16"`); `xlings.lock` says what that came to on a machine (`gcc 16.1.0`, `glibc 2.44.3`, the
index they came from, the checksum of the archive); `.xlings.json` says what is installed and selected. A person
writes the first; commands write the second and the third; the first two go into version control, the third does
not.

## The file

`xlings.lock` is TOML beside the `xlings.toml` of the SubOS it belongs to: a project's, or a home
SubOS's (`<home>/subos/<n>/xlings.lock`). One file describes one SubOS, as the declaration does: a SubOS of a
project beside its default (`xlings.<name>.toml`, XT-40) has `xlings.<name>.lock`, the closure of the whole SubOS, the
files it is built on included; it starts from the rows their locks hold (XT-46).

```toml
# Written by xlings; commit it with xlings.toml and do not edit it.
version = 1

[[package]]
id = "xim:gcc"
version = "16.1.0"
platform = "linux-x86_64"
index = "xim@2026.12.14.2"
sha256 = "…"

[[package]]
id = "xim:glibc"
version = "2.44.3"
platform = "linux-x86_64"
index = "xim@2026.12.14.2"
sha256 = "…"
dependency_of = ["xim:gcc"]
```

| Field | Meaning |
|---|---|
| `id` | the package as its install record names it: `<index>:<name>`; `xim:gcc` and `gcc` are one package |
| `version` | exact |
| `platform` | the platform the package was taken from, with the processor: `<os>-<arch>` of the machine that resolved it (`linux-x86_64`, `macosx-arm64`, `windows-x86_64`), or `openkal-<arch>` for an image |
| `index` | the index the recipe came from, and the snapshot of it this home had (`xim@2026.12.14.2`); the index's own name when it has no snapshot (a git or local index) |
| `sha256` | the checksum the recipe gave the archive of this platform; absent when the recipe gives none (a package without a download) |
| `dependency_of` | the declared packages whose closure holds this row, never the row's own package; empty for a package nothing declared needs |
| `declared_as` | (2026.12.28.1) the declaration's key for this package where that is not its `id`: a bare name that another index's package answered; absent otherwise |

## Clauses

| Clause | Text | Case |
|---|---|---|
| XL-1 | A row is one package on one platform. The file is sorted by `id`, then `platform`, and written in this form only, so a change to one row changes only its lines; a write that would change no byte writes nothing | `SCOPE-LOCK` |
| XL-2 | A platform's rows are added when that platform first installs; the rows of another platform are not changed by it. `--locked` on a platform without rows is refused (XL-5) | `SCOPE-LOCK` |
| XL-3 | A declared package is a row even when nothing else needs it; any other row exists because a declared package's closure holds it. Removing a package from the declaration drops its own row when no other declared package needs it, and the rows only it needed | `SCOPE-LOCK` |
| XL-4 | An install keeps the versions the lock holds: a package the lock has a version for, on this platform, that the declaration's constraint still admits, is resolved to that version, not to the newest the index has; the transitive packages the same. The version is kept for the package of the row's `id` alone: another index's package of the same name resolves on its own. `xlings update <package>` moves the package and the rows only it needed to the newest version its constraint admits, or, in a home SubOS that declares a version alone, to the newest there is ([xlings.toml](xlings-toml.md), XT-48), and writes the lock | `SCOPE-LOCK` |
| XL-5 | `install --locked` refuses before it installs anything, with `scope.lock_stale`, when a declared package has no row on this platform, a row's version does not meet the declaration's constraint, or there are rows for other platforms only; it resolves nothing again and writes nothing. It takes no package | `SCOPE-LOCK` |
| XL-6 | `install --locked` refuses with `scope.lock_unreproducible` when an archive's checksum, as the recipe now gives it, is not the checksum the lock recorded for that package; the lock is left as it is. A lock row or a recipe without a checksum is not compared: reproducibility is judged by the checksum, not by the snapshot's name | `SCOPE-LOCK` |
| XL-7 | The lock is written after the install it records, with the declaration; a lock that cannot be read is said and the command's own work stands. The first time a project's lock is written, `scope.lock_created` says to commit it | `SCOPE-LOCK` |
| XL-8 | The lock is not part of the library's operations: `libxlings` installs and removes without declaring or locking, so a program that installs into a SubOS it does not own changes none of that SubOS's files | `SCOPE-LOCK` |
| XL-9 | A program that reads a project's files without owning them (`libxlings::install::declared`, the `install_declared` capability) installs what the declaration and the files it is built on declare, with the versions their locks keep (XL-4), and writes neither file. Its own lock, when there is one, is checked first as XL-5 checks it: a lock that does not satisfy the declaration is `scope.lock_stale` with `xlings install`, and nothing is installed. Without a lock the constraints resolve and no lock is written | `SCOPE-LOCK` |
| XL-10 | A declared bare name that led to another index's package is locked as that package, with the name in `declared_as`. The row keeps it: the name stands for that package in an install, in `--locked` and in a removal while the row is there, also when the default index has published a package of that name since. A lock written before 2026.12.28.1 has no `declared_as`; the next install resolves the name again and writes it | `PKG-DECLARED-IDENTITY` |
| XL-11 | (2027.1.2.1) A row for `openkal-<arch>` holds on every system of that processor: what one machine locked as an image, another takes as it is. A package is answered by the row of the first platform of the SubOS's order (XT-50) that has one; `version` is the version alone in every row. The runner an image needs is a row of the system's own platform. A change of the order that no row meets is `scope.lock_stale` for `--locked` (XL-5) | `SCOPE-LOCK`, `PLATFORM-ORDER` |

## What is not here

A lock for several platforms written from one machine needs a way to resolve for another platform, which the command
line does not have; each platform writes its own rows (XL-2). A lock does not hold the closure of a SubOS
used as a dependency (a later phase of the design).
