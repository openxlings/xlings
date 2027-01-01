# Packages and Versions

**English** | [简体中文](zh/03-packages-and-versions.md)

Any number of versions of a tool live side by side; each SubOS (SubOS)
chooses its own active one, and the payloads are stored once and shared.

## Install a version

```bash
xlings install gcc@14.2.0
xlings install gcc@16.1.0
```

Versions install next to each other. A payload lives at
`~/.xlings/data/xpkgs/<namespace>-x-<package>/<version>/`, for example
`xim-x-gcc/16.1.0/`. The namespace is the index the package comes from (`xim`
for the official one); it appears in the directory and in the coordinate on
the command line.

An install declares what it is given in the SubOS it acts on (`xlings.toml` and `xlings.lock`, see
[Projects](04-projects.md)): after the two commands above, the SubOS declares `gcc = "16.1.0"`, and that is the
version that runs. Installing a version only to have it beside the others is `xlings install gcc@14.2.0 --no-declare`.

**A version for this machine's architecture (2026.12.20.1+).** A request with no version, with a range
(`gcc@>=15`) or with `latest` is answered among the versions the recipe ships for this machine's architecture.
Where `latest` names a version this architecture has no build of, the newest version it has is installed, and
the install says so: on Windows on ARM64, `xlings install gcc` installs Arm's GCC, whose versions are not the
x86_64 ones. A version named outright (`gcc@15.1.0`) is that version, and an architecture it has no build for
is refused, naming the ones it has.

## Move to the newest version

```bash
xlings update gcc
```

In your own environment this installs the newest version, makes it the one that runs, and writes it into
the declaration; the old version stays installed and the output names the command that removes it. In a
project the file belongs to the people who share it and is not changed ([Projects](04-projects.md)).
A declaration that is a range (`^16`) is kept, and the package moves within it.

## Switch the active version

```bash
xlings use gcc 14.2.0
xlings use gcc@14.2.0     # the same
```

Where a SubOS declares the package, `use` of another version is refused (`xvm.pinned_by_declaration`) and
names the command that changes it: `xlings install gcc@14.2.0` writes the new version into the declaration, and
the version it declares runs, whether it was installed now or before. A prefix of the declared version selects it
(`xlings use gcc 16.1` under a declared `16.1.0`). Packages no declaration names switch with `use` as always.
`xlings self doctor` names a declared version the SubOS does not run, with the `use` that runs it.

After the switch, `gcc` in this SubOS is 14.2.0. A package that belongs to
a release group (gcc provides `gcc`, `g++`, `cpp`, …) switches as a group.

**A program the new release does not have is named.** If the old release
registered `gcc-ar` and the new one does not, it stays pointing at the release
you left, and `use` says so:

```text
[xlings] gcc -> 16.1.0
[warn] 1 program(s) are not part of gcc@16.1.0 and still resolve to the release you switched away from:
[warn]     gcc-ar (still 14.2.0)
```

`--strict` refuses such a switch and changes nothing.

### What depends on the version you leave

A package that needs another program runs on the version it resolved to when it was installed
(`bound`, the default): switching the program afterwards does not move it, and when the new version
is outside the range the package requires, `use` says once which version it keeps running on. A
package whose recipe says `bind = "follow"` runs on whichever version the scope has active, within
its range; a switch that would leave it outside the range is refused, naming it, its range and
the installed versions every such package allows, and changes nothing:

```text
[error] zlib 4.0.0 would leave app 1.0.0 outside the range it requires
        app 1.0.0 follows zlib: requires `>=1 <4`
        use a version every dependent allows: xlings use zlib 3.1.0
        or switch anyway:                     xlings use zlib 4.0.0 --force
```

`--force` switches anyway; `xlings subos new <name> --from <current>` switches in a SubOS
of its own. Only the packages that are active, and the versions their `bound` dependencies resolved
to, are asked: what depends on those is not moved by the switch.

### Without a version: done when certain, listed when not

`xlings use <name>` without a version never opens an interactive picker:

| Versions installed in this SubOS | What happens | Exit |
|---|---|:---:|
| 1 | it switches to it | 0 |
| more than 1 | nothing changes; the candidates are listed with the exact command | 0 |
| 0 | an error, with the install command | 1 |

```bash
xlings use gcc            # one installed: switched; several: listed
xlings use gcc --all      # the candidates of every SubOS
```

Several candidates exit 0: leaving the version out is a question, and the
command answered it. To switch, name the version.

### `use` switches between installed versions only

`xlings use <name> <version>` requires the version to be installed **in this
SubOS**; in a new SubOS it refuses and points at `install`, even when another
SubOS has the version. Only `install` resolves and installs dependencies — a
gcc activated without its glibc would run and not compile.

### Coordinates: the namespace first

A package is its namespace and its name. A name written without a namespace is the
official index's package (`duo` is `xim:duo`); where that index has none, it is the
only other one of that name, and with several xlings lists their full names and
installs nothing (2026.12.28.1+).

| Command | Where the name is looked up |
|---|---|
| `install`, `info` | the packages of the indexes |
| `remove`, `update` | the packages installed in this scope: with only `intel:duo` installed, `remove duo` removes that one |
| a recipe's dependency | the index the recipe is in, then as `install` |

A package of another index is `<namespace>:<package>@<version>`:

```bash
xlings install local:mcpp@0.0.27
xlings install fromsource:freetype@2.13.2
```

`mcpp@local:0.0.27` would be read as a version named `local:0.0.27`. The
version argument of `use` is written as the version database stores it:

```bash
xlings use freetype fromsource:2.13.2
```

### Several distributions of one program: flavors (2026.12.20.1+)

Several packages register one program: `gcc` by GCC, by `musl-gcc` and by
the cross compilers to musl; `java` by each JDK. A package that registers a
program beside another distribution's line of it registers it under a
**flavor**, a word after the version (`16.1.0-musl`, `25.0.4-zulu`); the
version is the package's and the flavor is recorded with it
([xpkg §7.2](specs/xpkg.md)). A cross compiler's own names
(`x86_64-w64-mingw32-gcc`, `aarch64-linux-musl-gcc`) are programs of their
own, switched by those names.

```bash
xlings use gcc 16.1              # 16.1.0: a version with no flavor is the unflavored line's
xlings use gcc 16.1.0-musl       # the musl flavor; gcc, g++, cpp, gcc-ar and gcov switch together
xlings use gcc 16.1-musl         # the same: a prefix within the flavor
xlings use x86_64-w64-mingw32-gcc 16.2.0   # a cross compiler, by its own name
xlings use java 25               # the one JDK flavor of 25 installed, or, with several, a list:
#   [error] 'java' 25 is registered by several flavors: 25.0.4-temurin, 25.0.4-zulu
#   [error]   name one: xlings use java 25.0.4-temurin
```

A version with no flavor selects among the versions registered with none,
and among the flavored ones only when none matches; `latest` does the same.

Packages of different indexes may have a command of one name too. The one that
serves it goes on serving when another is installed, declared or updated, and the
install says how to switch; where none served, the official index's does. `xlings
use duo` lists both, and a package that declares a flavor is listed and chosen by
it:

```bash
xlings use duo 3-intel           # intel:duo, registered with the flavor `intel`
xlings use duo intel:3.0.0       # intel:duo, registered without one
xlings remove intel:duo          # by the package, whatever its command's version is called
```

### Releases for several platforms (2027.1.2.1+)

A package can have a release for the system (`linux`, `macosx`, `windows`) and
one for `openkal`, an image that starts on each of them. The platform is a
property beside the version, and no part of it. Without a word about it the
system's own release is taken, and an openkal one where there is no other.

```bash
xlings install jq --platform openkal     # the image, declared as { version = "1.8.1", platform = "openkal" }
xlings install jq --platform host        # the system's own again
xlings use jq --platform openkal         # the same version, the image
xlings remove jq@1.8.1 --platform linux  # one of the two
```

A version installed for two platforms is there twice, each beside the other.
`use` changes between the two and keeps the version, as far as the SubOS's declaration
admits both: one that states a platform is changed by `install`, as one that states a
version is. `update` stays on the platform in use, and `remove jq@1.8.1` asks which of the two is meant. What starts an
image (`okrun`) is installed with the first one that needs it. A SubOS that
takes packages from openkal first says so in its declaration
([Projects](04-projects.md#where-packages-are-taken-from-2027121)).

### What is installed

```bash
xlings list                      # the current SubOS's packages, or the project's
xlings list --subos dev          # another SubOS's
xlings list --all                # every SubOS's, each row with where it is used
```

The store is one for every SubOS; a list is of one. A package that another SubOS or a project
alone uses is not in it, and the last line counts such packages.

## How it works

### Shims

A SubOS's `bin/` holds a link per program, to the xlings binary itself. Run as
`gcc`, xlings reads its own name, looks up the active version in the SubOS's
workspace and runs that version's program from its payload.

The arguments reach the program as they were given. On Windows the shim creates
the program's process directly, quoting each argument by the rules Windows
programs split their command line with; no command interpreter reads them, so
`"`, `&`, `%`, `^`, spaces and trailing backslashes arrive unchanged. A program
that is a `.bat` or `.cmd` script can only be run by `cmd.exe`, which reads
`%^&|<>"` and line breaks as its own syntax whatever the quoting: the shim
refuses such an argument, naming it, and runs nothing (exit code 126).

### Version views and reference counts

Every SubOS shares the payloads in `~/.xlings/data/xpkgs/` and records only its
own view of them. A payload is deleted when the last view that uses it lets go.

### Installing again, and `--reconfig`

A payload in the store is configured once per SubOS: its commands
registered, its sysroot links made, its SubOS recorded. Each SubOS records
which packages it configured, at which recipe revision
([release records](specs/release-records.md)):

```bash
xlings install chatgpt          # downloads, installs and configures the closure
xlings install chatgpt          # installed and configured here: nothing runs again
xlings install chatgpt --reconfig   # configure the whole closure again
```

It configures again on its own when the package is first installed in another
SubOS, when the recipe raised its `revision`, and after a `remove` here. A
damaged SubOS is repaired with `--reconfig` or `xlings self doctor --fix`.

### A newer packaging of the same version

A recipe raises a version's `revision` when what it installs changes and the
upstream version does not. `xlings install` and `xlings update` of the package,
by its name, replace the payload with the new packaging; a failed replacement
leaves the previous payload in place. Nothing replaces a payload behind the user's back: a
dependency of what is installed, and a program that only uses the package
(`xlings interface payload_status`, mcpp's builds), keep the installed payload
while it is *usable* — complete, and at or above the version entry's `floor`,
which the recipe raises only when the new revision fixes something every
installed payload has. `xlings info <package>` shows the revision that is here
where the index has another one.

Every install starts from a SubOS whose references resolve: an active
version or an `installed[]` entry whose registration is gone (left by a hand
edit or an interrupted removal) is dropped, and the install says so. It used to
refuse every later install of a package that registers the same command.

### Two commands at once

A home is changed by one command at a time. `install` of a package that is not
installed yet first downloads and extracts the archives of its plan, without holding the
home, and only then takes the home's lock to install them; a second `install` downloads beside it and waits for the
lock only afterwards. Two installs that want the same archive download it once.

A command that has to wait says `waiting for another command in this home` and
gives up after ten minutes. `XLINGS_LOCK_TIMEOUT` states that bound in seconds;
`0` waits without one.

### Picture

```mermaid
graph TD
    subgraph SubOS-A
        A1[".xlings.json<br/>gcc → 14.2.0"]
        A2["bin/gcc → xlings"]
    end
    subgraph SubOS-B
        B1[".xlings.json<br/>gcc → 16.1.0"]
        B2["bin/gcc → xlings"]
    end
    subgraph store
        P1["data/xpkgs/xim-x-gcc/14.2.0/"]
        P2["data/xpkgs/xim-x-gcc/16.1.0/"]
    end
    A2 -->|shim| P1
    B2 -->|shim| P2
    A1 -.->|view| P1
    B1 -.->|view| P2
```

### A local recipe (`--add-xpkg`)

`xlings config --add-xpkg <file>` copies a recipe into a local overlay index,
and it then installs like any package:

```bash
xlings config --add-xpkg ./mypkg.lua
xlings install mypkg@1.0.0
```

```bash
xlings config --list-xpkg              # every recipe in the local overlay
xlings config --remove-xpkg mypkg      # one of them
xlings config --clear-xpkg all         # all of them
xlings config --clear-xpkg stale       # those the index has caught up with
xlings config --clear-xpkg refused     # those the catalog does not take
```

`--list-xpkg` says how each relates to the synced index: `unique` (only here),
`identical` (the index has the same bytes), `modified`, `behind` (the index has
a newer version), `refused` (the catalog does not take it: its namespace is one
an index reserves). `stale` is `identical` and `behind`; `xlings update` removes
the `identical` ones on its own. `--add-xpkg` refuses, with exit status 2, a file
that declares no package and a recipe the catalog would refuse.

A local recipe is `local:<name>`, whatever namespace it declares. When it is a
changed copy of a package an index publishes (same namespace and name), the full
name is the index's and `local:<name>` the local copy:

```bash
xlings install local:dbpp@0.4.2         # the local recipe
xlings install farnaherry:dbpp@0.4.2    # the index's
```

## Across SubOS

Each SubOS has its own workspace (`.xlings.json`): `use` in one does not change
another, and the same command may run a different version in each.

```bash
xlings subos new dev-legacy
xlings subos new dev-latest
xlings install gcc@14.2.0 --subos dev-legacy
xlings install gcc@16.1.0 --subos dev-latest
xlings subos exec dev-legacy -- gcc --version    # 14.2.0
xlings subos exec dev-latest -- gcc --version    # 16.1.0
```

## Removing

`xlings remove <package>` acts on the active version of this SubOS:

- `--all` — every installed version of it
- `--all-subos` — in every SubOS that has it
- `--subos <NAME>` — in that SubOS
- `--unused` — every version that no SubOS or project uses
- `--older-than <VERSION>` — every version older than that one that nothing
  uses, in every SubOS (`--dry-run` lists them)

```bash
xlings remove gcc --all-subos
xlings remove gcc --subos probe
xlings remove mcpp --unused --dry-run
xlings remove mcpp --older-than 2026.10.1 --dry-run
```

A payload another SubOS still uses is kept. `--unused` and `--older-than` list what they
remove (with sizes) and what they keep and why — active in a SubOS or a project,
the xlings that is running, linked by another package — then asks once.

A version is refused only when removing it breaks a package that depends on it:
one linked against that payload, one bound to that version (the default: it runs
on exactly the version its install resolved, and the refusal names it), or one
that follows the scope's version and would have no installed version left in its
range. A scope's `[bindings]` turns a binding into a follow, and back. A runner is refused
the same way when a program of the format it runs resolves to it and no other
installed runner would. `--force` removes it anyway; `xlings self doctor` then
names each program whose runner cannot be chosen, with its install.

## Platforms

Whether a package installs on your machine is the recipe's answer: a recipe
that lists its builds per architecture and has none for yours is refused before
the download. Linux x86_64 and aarch64 are covered best; on macOS and Windows
some recipes publish fewer builds.
