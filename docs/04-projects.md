# Projects

**English** | [简体中文](zh/04-projects.md)

A project gets an environment of its own: the toolchain it declares, installed
into the project's own layer, on top of what it says it stacks on.

## The idea

```mermaid
graph TD
    A[the shell's SubOS] -->|base not written| B[project A]
    C[SubOS develop] -->|base = develop| D[project B]
    B --> E[gcc 16.1.0 + xmake 3.0.7]
    D --> F[llvm 20.1.7 + xmake 3.0.5]
```

A directory with an `xlings.toml` is a project root. In it (or below it), xlings
uses the project's environment; outside, the shell's.

## `xlings.toml`

```toml
# The tools this project uses
base = "develop"        # not written: the SubOS the shell is in; "none": only this file

[workspace]
xmake = "3.0.7"
gcc   = { linux = "16.1.0" }
llvm  = { macosx = "20.1.7", windows = "19.1.0" }
```

| Key | Meaning |
|---|---|
| `[workspace]` | the packages the project uses, and their versions |
| `pkg = "ver"` | the same version on every platform |
| `pkg = { linux = "ver", … }` | a version per platform (`linux`, `macosx`, `windows`, and `default`); other platforms skip it |
| `base` (optional) | what the project stacks on: not written, the shell's SubOS; `"none"`, nothing; `"<name>"`, that SubOS of the home |

The file is a person's: it goes into version control, and commands never write it.
What commands write (the selections, the install records) is in `.xlings/`. Every
key is in the [`xlings.toml` specification](specs/xlings-toml.md). A key or section
this xlings does not know stops the commands that act on the project, with the line
named: it is never ignored.

## What a project stacks on

| `base` | Below the project | Use |
|---|---|---|
| not written | the SubOS the shell is in | the common case: the project's tools on top of yours |
| `"none"` | nothing | only what the project declares |
| `"<name>"` | the home's SubOS `<name>`, whichever the shell is in | a toolchain several projects share |

What the project declares is what runs in it: `xlings use` of another version there
is refused (`xvm.pinned_by_declaration`: change `xlings.toml`, then `xlings install`;
or `-g` for the shell's SubOS), and a declared version not installed yet runs
nothing in its place (`xlings install` sets it up).

A base is only read: an install inside the project goes to the project's own layer,
and two projects on one base do not affect each other. To install into a SubOS of the
home, use `--subos <name>` or `-g`.

## Workflow

Write `xlings.toml` in the project's root:

```toml
[workspace]
xmake = "3.0.7"
gcc   = { linux = "16.1.0" }
```

then:

```bash
xlings install      # installs what the project declares
xmake build         # the project's toolchain is on PATH here
```

## Isolation

A project that writes `[isolation]` starts every program it runs confined (Linux):

```toml
[isolation]
network = false          # default true
write   = ["."]          # default: the project's directory
read    = ["${home}/Android/Sdk"]
```

Its programs see the system's programs and the xlings home read-only, a `/home` and `/tmp` of
their own, and only the paths named; the project's `.xlings/` stays read-only to them. Like
`[vars]`, it takes effect at `xlings install`. Where nothing can enforce it (no usable bwrap, or
macOS and Windows) the program does not start (`env.isolation_unavailable`); it never runs
unconfined. A home environment's `subos/<name>/xlings.toml` declares it the same way.

## A project with a `.xlings.json`

A project written for an older xlings has a `.xlings.json` that a person wrote. It
works as before (its `"subos": "<n>"` reads as `base = "none"`). The first command
that writes the project (`install`, `use`, `remove`) writes `xlings.toml` from it,
says so in one line, and moves the project's state to its place in `.xlings/`.
From then on `.xlings.json` is not read; delete it once nobody on the project uses
an older xlings (an older xlings does not know `xlings.toml`). A key that
`xlings.toml` has no place for converts nothing and is named.

## Typical uses

- **Two projects, two compilers** — one on gcc 14, one on gcc 16, side by side.
- **A team** — `xlings.toml` in version control; a clone plus `xlings install`
  gives everyone the same versions.
- **CI** — the same file drives the pipeline, so it builds with what developers
  build with.
