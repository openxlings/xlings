# Projects

**English** | [简体中文](zh/04-projects.md)

A project gets an environment of its own: the toolchain it declares, installed
into the project's own layer. What the project does not declare is what the shell's
environment gives, marked as such.

## The idea

```mermaid
graph TD
    A[the shell's SubOS] -.->|programs the file does not name| B[project A]
    B --> E[gcc 16.1.0 + xmake 3.0.7]
    G[xlings.toml + xlings.lock] --> B
```

A directory with an `xlings.toml` is a project root. In it (or below it), xlings
uses the project's environment; outside, the shell's.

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
| `[subos]` | the project's name (and, for a published environment, its version and description) |
| `[dependencies]` | the packages the project uses, and their versions |
| `[envs]` | variables every program of the project gets |
| `[policy]` | the project's boundary: network, mounts, grants (below) |
| `[runners]`, `[bindings]` | how a program format starts, and how a version is bound to what it depends on |
| `[[index]]` | the project's own recipe sources |

Every table and key is in the [`xlings.toml` specification](specs/xlings-toml.md). A
table or key this xlings does not know stops the commands that act on the project,
with the line and the nearest name: it is never ignored. A person's settings
(`mirror`, `lang`, `theme`) are not a project's: they are `[xlings]` in the home's file.

## `install` adds, `xlings.lock` records

```bash
xlings install gcc          # installs gcc and writes  gcc = "16.1.0"  into xlings.toml
xlings install cmake@^4     # writes  cmake = "^4"
xlings remove cmake         # takes the entry out of xlings.toml
```

`install` declares the packages it is given, in the environment it acts on: in a
project, the project's file; with `-g`, the shell's home environment's; with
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

What a command did is said once at its end: `✓ 1 package(s) installed in project app`,
then `declared in xlings.toml`. An agent gets the same as fields: `scope:`, `declared:`, `locked:`.

## What a project resolves

What the file declares comes from the project, whatever the shell's environment has. A
program it does not declare resolves from the shell's environment, then the home's default,
and `xlings info <program>` says so (`ambient`). That keeps your editor and `git` working
in every project. The fall-through is closed when the file declares `[policy]`, in an
environment you entered, and with `XLINGS_CLOSED=1` (for CI): a program the project does
not declare is then `scope.not_in_environment`, with the two ways to declare it.

What the project declares is what runs in it: `xlings use` of another version there
is refused (`xvm.pinned_by_declaration`: `xlings install <package>@<version>` changes the
declaration; or `-g` for the shell's SubOS), and a declared version not installed yet runs
nothing in its place (`xlings install` sets it up).

## Begin and enter a project

```bash
xlings subos new --project   # writes xlings.toml here; `xlings install <package>` fills it
xlings subos use             # a shell in the project's environment: (app) before the prompt
```

`subos new --project [dir]` makes a directory a project and leaves an existing one as it is. `subos use` without a
name, inside a project, starts a shell whose PATH leads with the project's programs and which takes nothing from the shell's
environment; `[app]` instead of `(app)` is a sandbox. `xlings subos info` says which environment the commands of a directory act on.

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
effect at `xlings install`. Where nothing can enforce it (no usable bwrap, or macOS and
Windows) the program does not start (`env.isolation_unavailable`); it never runs unconfined. A
home environment's `subos/<name>/xlings.toml` declares it the same way.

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
