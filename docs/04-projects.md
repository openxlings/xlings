# Projects

**English** | [简体中文](zh/04-projects.md)

A project gets a SubOS of its own: the toolchain it declares, installed
into the project's own layer. What the project does not declare is what the shell's
SubOS gives, marked as such.

## The idea

```mermaid
graph TD
    A[the shell's SubOS] -.->|programs the file does not name| B[project A]
    B --> E[gcc 16.1.0 + xmake 3.0.7]
    G[xlings.toml + xlings.lock] --> B
```

A directory with an `xlings.toml` is a project root. In it (or below it), xlings
uses the project's SubOS; outside, the shell's.

## `xlings.toml`

```toml
[dependencies]
xmake = "3.0.7"
gcc   = "^16"
llvm  = { macosx = "20.1.7", windows = "19.1.0" }
```

Most projects have only `[dependencies]`. A package is a bare name (`gcc`), or
`"index:name"` in quotes for a package of another index; its value is a version, a
range (`"16"`, `"^16.1"`, `">=16 <17"`), or a table of those per platform (`linux`,
`macosx`, `windows`, `default`; other platforms skip it).

| Table | Meaning |
|---|---|
| `[subos]` | the project's name (and, for a published SubOS, its version and description), and where its packages are taken from (below) |
| `[dependencies]` | the packages the project uses, and their versions |
| `[envs]` | variables every program of the project gets |
| `[policy]` | the project's boundary: network, mounts, grants (below) |
| `[runners]`, `[bindings]` | how a program format starts, and how a version is bound to what it depends on |
| `[[index]]` | the project's own recipe sources |

Every table and key is in the [`xlings.toml` specification](specs/xlings-toml.md). A
table or key this xlings does not know stops the commands that act on the project,
with the line and the nearest name: it is never ignored. A person's settings
(`mirror`, `lang`, `theme`, `icons`) are not a project's: they are `[xlings]` in the home's file.

## Where packages are taken from (2027.1.2.1+)

```toml
[subos]
platforms = ["openkal", "host"]

[dependencies]
jq   = "1.8.1"
llvm = { version = "23.1", platform = "host" }
```

`platforms` is the order packages are taken from: here an openkal image where the package has one, else the
system's own release. Without it the system's own come first. `host` is the system itself, whichever it is, so
the file holds on every one. `platform` beside a version is a requirement: that package is taken from nowhere
else. `xlings install llvm --platform host` writes that form. The lock keeps the platform each package came
from, and an image one machine locked is the same file on every other of that processor. A changed order
applies to what is resolved anew; a locked package moves with `xlings install <package> --platform <platform>`.

## `install` adds, `xlings.lock` records

```bash
xlings install gcc          # installs gcc and writes  gcc = "16.1.0"  into xlings.toml
xlings install cmake@^4     # writes  cmake = "^4"
xlings remove cmake         # takes the entry out of xlings.toml
```

`install` declares the packages it is given, in the SubOS it acts on: in a
project, the project's file; with `-g`, the shell's home SubOS's; with
`--subos <name>`, that one's. Only the packages named are written: the packages they
need are in `xlings.lock`, written beside the file, which holds the exact versions,
the index and the archive checksum of everything the project resolved to. Commit both.
The rest of the file stays as you wrote it, comments and order included.
`--no-declare` installs without writing either.

```bash
xlings install              # installs what xlings.toml declares, the versions xlings.lock keeps
xlings install --locked     # CI: refuses if the lock does not satisfy the file; resolves nothing again
xlings update gcc           # moves gcc to the newest version its constraint admits, and rewrites the lock
```

`update` does not change the project's file. Where the file declares a version alone (`gcc = "16.1.0"`) and a newer
one exists, `update` names it with the command that declares it, `xlings install gcc@<version>`. In your own
environment, outside a project, the declaration is yours: `update` moves the package to the newest version and writes
that into `~/.xlings/subos/<name>/xlings.toml`.

What a command did is said once at its end: `✓ 1 package(s) installed in project app`,
then `declared in project app`. An agent gets the same as fields: `scope:`, `declared:`, `locked:`, which name the files.

## What a project resolves

What the file declares comes from the project, whatever the shell's SubOS has. A
program it does not declare resolves from the shell's SubOS, then the home's default,
and `xlings info <program>` says so (`ambient`). That keeps your editor and `git` working
in every project. The fall-through is closed when the file declares `[policy]`, in a
SubOS you entered, and with `XLINGS_CLOSED=1` (for CI): a program the project does
not declare is then `scope.not_in_subos`, with the two ways to declare it.

What the project declares is what runs in it: `xlings use` of another version there
is refused (`xvm.pinned_by_declaration`: `xlings install <package>@<version>` changes the
declaration; or `-g` for the shell's SubOS), and a declared version not installed yet runs
nothing in its place (`xlings install` sets it up).

## Begin and enter a project

```bash
xlings subos new --project   # writes xlings.toml here; `xlings install <package>` fills it
xlings subos use             # a shell in the project's SubOS: (app) before the prompt
```

`subos new --project [dir]` makes a directory a project and leaves an existing one as it is. `subos use` without a
name, inside a project, starts a shell whose PATH leads with the project's programs and which takes nothing from the shell's
SubOS; `[app]` instead of `(app)` is a sandbox. `xlings subos info` says which SubOS the commands of a directory act on.

## SubOSes beside one another

A project can have more than one SubOS: `xlings.toml` is its default and `xlings.<name>.toml` another, in the
same directory. A variant is built on the default, so it holds only what differs:

```toml
# xlings.ci.toml: everything xlings.toml declares, and the test tools
[subos]
name = "app-ci"

[dependencies]
pytest = "8"
gcc    = ">=16.1"        # held together with xlings.toml's "^16": ">=16.1 <17"
```

```bash
xlings subos new ci --project        # writes xlings.ci.toml, built on xlings.toml
xlings install --subos ci pytest     # into xlings.ci.toml and xlings.ci.lock
xlings subos use ci                  # a shell in it: (app-ci) before the prompt
```

A file names what it is built on with `name = { path = "<file>" }` under `[dependencies]` (a file beside it): that
replaces the default, and `[subos] standalone = true` is built on nothing. What it is built on gives its packages,
variables, runners, bindings and indexes; the identity and the `[policy]` are the file's own. Every constraint on a
package must hold at once, and when none can (`demo` is `"1.0.0"` in one file and `"2.0.0"` in the other) the SubOS
stops with both lines named (`env.dependency_conflict`); the default and the other variants go on. A SubOS's lock is
its own file, `xlings.ci.lock`, which starts from the versions the locks of what it is built on hold. The SubOSes of a
project share its store, so a package is on disk once; `subos list` lists them, and `subos info ci` says which file
it is built on. [Clauses XT-40 to XT-47](specs/xlings-toml.md).

## Boundary

A project that writes `[policy]` starts every program it runs confined (Linux):

```toml
[policy]
extends = "private"                 # a preset: dev, private, locked
net     = "none"                    # host, nat, none, proxy
mounts  = [".:rw", "${home}/Android/Sdk:ro"]
grants  = ["gpu"]                   # within what the preset allows
```

Its programs see the system's programs and the xlings home read-only, a `/home` and `/tmp` of
their own, and only the paths named; the project's `.xlings/` stays read-only to them. A
grant the preset does not allow is refused (`env.grant_not_allowed`). Like `[envs]`, it takes
effect at `xlings install`. Where nothing can enforce it (a Linux where no sandbox can be made, or macOS and
Windows) the program does not start (`env.isolation_unavailable`); it never runs unconfined. A
home SubOS's `subos/<name>/xlings.toml` declares it the same way.

## A project with a `.xlings.json`

A project written for an older xlings has a `.xlings.json` that a person wrote. It
works as before. The first command that writes the project (`install`, `use`, `remove`)
writes `xlings.toml` from it, says so in one line, and moves the project's state to its
place in `.xlings/`. From then on `.xlings.json` is not read; delete it once nobody on the
project uses an older xlings (an older xlings does not know `xlings.toml`). A key that
`xlings.toml` has no place for (a person's setting, `projectScope`) converts nothing and
is named.

## Typical uses

- **Two projects, two compilers** — one on gcc 14, one on gcc 16, side by side.
- **A team** — `xlings.toml` and `xlings.lock` in version control; a clone plus
  `xlings install` gives everyone the same versions.
- **CI** — `xlings install --locked` builds with exactly what developers built with.
