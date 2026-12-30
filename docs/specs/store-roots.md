# The store's references and roots

> Status: in force since xlings 2026.11.23.1. Implemented in the module
> `xlings.store` of the `modules/home` package (the link walk, the roots) and
> `libxlings/src/core/profile.cpp` (`collect_subos_references_`, `gc`).

`xlings self clean` deletes the payloads of a home's store
(`<home>/data/xpkgs/<store-name>/<version>`) that nothing references. This
specification states what counts as a reference, and the format of a **root**:
the way a program other than xlings states that it uses a payload. A program
that wires store paths into its own output (mcpp writes payload paths into its
builds) registers a root for each payload it uses, and the collection keeps
those payloads. The collection has one implementation, xlings'; when a root
goes is the owner's decision.

## 1. The reference set

A payload is referenced when it is in the union of four parts:

| Part | What it reads |
|---|---|
| 1. Registrations | the workspace (`active` and `installed`) of every SubOS and of every project that installed through the home, each target mapped through the versions database (a project's: its own state's) to the payloads its versions name; and the packages the scope recorded as configured (`configured`), which name their payloads themselves (since 2026.12.28.1) |
| 2. Views | every link under a SubOS's or a project environment's `usr`, `etc`, `share`, `lib`, `lib64` and `bin`; the record of every root generation (`root.gen/<k>`); the environment's runtime links (`<home>/abi.gen`). A link's payload is the `xpkgs/<store-name>/<version>` its target lies in |
| 3. Dependencies | for every payload of parts 1, 2 and 4, the `install_dir` of each dependency its install record (`.xlings-resolution.json`) states, and so on to the closure |
| 4. Roots | every root under `<home>/data/roots/` (§2) |

**Projects.** The home's configuration names each project that installed through
it (`knownProjects`). What a project uses is what its state
(`<project>/.xlings/.xlings.json`) says was installed for it; its declaration is
not read. A project whose state is gone uses nothing. A removal
(`xlings remove`, `remove --unused`) asks the same scopes before it deletes a
payload, and names the project that keeps one. (Projects are read since
2026.12.23.1. Before, the collection removed the payloads that only projects
used.)

**A package is in use whatever it registers.** Its commands may have other
names than the package (`tealdeer` registers `tldr`), and a package used by its
path registers none. A removal asks by the package: by any registration of the
release, and by the scopes' `configured` records. (Before 2026.12.28.1 it asked
by the package's own name among the commands: a removal in one SubOS deleted
the payload another one used, and the collection deleted the payloads of
packages that register nothing.)

**Could not read is not "references nothing".** When any part cannot be read --
a SubOS's or a project's state file, the versions database or one record of it, a directory of a view, a root
generation's record, a roots directory or a root, a payload's install record --
the collection is refused, says which part and why, and deletes nothing. A
payload without an install record (installed before records existed) states no
dependencies; that is not an error.

A dangling link in a view references nothing and is left to `self doctor`.

**Layers.** Each home reads its own registrations, views and roots. In a
multi-user system (Luban), a user's home does not delete a payload of the system
layer (`/xlings`); a user's root may name a system-layer payload, which the
user's collection ignores and the system layer's ownership rules protect. A
store shared with read-only borrowers is not collected.

## 2. Roots

```
<home>/data/roots/<owner>/<store-name>@<version>  ->  <home>/data/xpkgs/<store-name>/<version>
```

| Part | Rule |
|---|---|
| Owner | a directory under `<home>/data/roots`, named for the program that holds the roots: lowercase letters, digits, `-`, `_` and `.` (`mcpp`). One owner's roots are one directory; no other program writes into it |
| Root | a link in the owner's directory: a symbolic link, or on Windows a symbolic link or a directory junction. A regular file or a directory there is not a root; the collection names it and ignores it |
| Name | `<store-name>@<version>`, the payload's two path components (`xim-x-gcc@16.1.0`). The name is the owner's key, so that registering the same payload twice is one root |
| Target | the payload directory itself, `<home>/data/xpkgs/<store-name>/<version>`: an absolute path, or a path relative to the owner's directory (`../../xpkgs/xim-x-gcc/16.1.0`). Relative is recommended: it survives a move of the home. The collection reads the target, not the name: a link to a file inside a payload, or to something outside a store, is not a root |
| Last use | the modification time of the link itself (`lstat`), set by the owner when it uses the payload (`touch -h`, `utimensat(..., AT_SYMLINK_NOFOLLOW)`, or replacing the link). xlings does not read it; the owner's policy decides when an unused root is removed |
| Dangling | a root whose target does not exist holds nothing. The collection removes it (a dry run lists it) |

**Registering, using and dropping a root needs no lock and no xlings process.**
The owner creates the link (atomically: create it under a temporary name in the
same directory, then rename it over the root), touches it, and deletes it, with
the file system's own operations. A collection that runs meanwhile reads each
root once: a root created before the collection read the directory keeps its
payload; a payload whose root is created after it may be deleted, so an owner
registers the root before it starts to use a payload and checks that the payload
is still there afterwards.

**An xlings before 2026.11.23.1 does not read roots**, and its collection removes
what they hold. The handshake (`xlings interface --version`) names the feature
`store_roots` from 2026.11.23.1 on (protocol 1.19); a program that registers
roots requires it of the xlings it asks for a collection, and refuses the
collection otherwise.

A home written before 2026.11.23.1 has no roots; its collection behaves as
before for every payload no root names. An owner that starts registering roots
on such a home registers one for every payload it uses before its next
collection.

## 3. The command

```bash
xlings self clean --dry-run   # what would be removed, and the dangling roots
xlings self clean             # remove it
```

A refusal prints `gc refused: <which part> could not be read ...` and exits 1.

## 4. One payload, many scopes (2026.12.28.1)

A payload is the home's; a registration is one scope's: a SubOS of the home shares the home's versions
database, and a project has its own. A package that one scope installed is therefore complete for the next.

**Complete.** The install writes into the payload how many programs, libraries and files it registered. A
payload that says so is incomplete only when *no* scope of the home has any of them: the acting scope, the home,
and every project the home knows. A scope whose state cannot be read may be the one that has them, so the payload
is not incomplete then. A payload whose install said that it did not finish is incomplete, whatever is registered.
Clause `SCOPE-PAYLOAD-SHARED`.

A complete payload is used as it is: the scope that asks for the package runs its `config()` and nothing is
downloaded, unpacked or replaced. (Before 2026.12.28.1 the acting scope's registrations alone were read: a package a
project had installed was made again for a second project, which replaced the files the first one's programs ran
from, and `install -g` inside the project ran the install hook with nothing downloaded and emptied the payload.)

**Made again.** Where an install hook does run for a version whose payload is there -- an incomplete one, one of
another packaging revision, one of another platform -- the payload is moved aside first and comes back when the hook
fails. An entry that names a download is not made again in a run that did not fetch it: the payload stays, and the
install fails with the reason. Clause `PAYLOAD-RERUN-ASIDE`.

**Removed.** The payload goes with its last user, and what the home registers of it goes with the payload, also where
that user is a project (*2026.12.29.1*; before, a project's removal took back its own registrations alone, and
`self doctor` named a broken payload). Clause `SCOPE-PAYLOAD-SHARED`.

**`install -g`.** The command acts in the shell's scope from its first step: a name without a version takes the
version the shell's scope has, else the index's newest, never the one the project declares. The programs its hooks
start are the shell's scope's as well, so the command works where the project's declaration cannot be used. A package
that only the project's index has is installed in the project, and that is said. Clause `SCOPE-GLOBAL-WHOLE`.
