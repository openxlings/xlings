# Architecture

**English** | [简体中文](zh/91-architecture.md)

xlings is one static binary written in C++23 modules. This chapter is the map of
it: the packages it is built from, where it keeps things, and how an install and
a SubOS work inside.

## Packages

```text
modules/            linked into xlings, one per responsibility
  i18n/             xlings' words over base's i18n
  runtime/          the event model of a running operation: events, streams, capabilities, tasks
  ui/               the terminal's primitives, the renderers, the theme, xlings' catalogues
  home/             the home: its format (layout, steps) and its payload store (GC roots, the retained ledger)
  subos/            the SubOS over base's SubOS subsystem: user data, graphics
libxlings/          libxlings: the package manager as a library -- core (config, xim, xvm, xself, subos, view), the command tree, compat,
                    and its public modules (libxlings/src/libxlings/: what a program importing the library may use)
src/                the xlings binary's sources: the command line, the machine interface (interface A), the entry
apps/door/          the host door an xlings image starts
```

What xlings and Luban OS both use is [base](https://github.com/luban-os/base) (modules `luban.*`,
by git): the platform layer (`luban.platform`: every system header and call), the SubOS subsystem
(`luban.subos.*`: an instance's model, a root's format, the sandbox's description and tools, the
light SubOS's kit -- intent, backends, selector, one start -- sessions, images, carriers -- local,
wsl2, vz), the host door, and the libraries (sha, okelf, http, runtime,
guard, journal, climodel, i18n, diag, testkit). [Luban OS](https://github.com/luban-os/luban) runs
xlings and is not linked into it.

Layers import downward only: `modules/` never uses libxlings, libxlings never uses the binary's modules; nothing imports Luban OS. A platform
is chosen with `if constexpr`, so every build compiles every branch. These are build rules
(`tools/lint_*.sh`), not conventions.

The library's contract is its public modules, `libxlings.*` (`libxlings/src/libxlings`); every other module is
internal. [libxlings](specs/libxlings.md) explains the interface, and the
[interface inventory](generated/libxlings-interface.md) lists each exported name.

## Terms and layers

| Term | Meaning |
|---|---|
| Luban OS | the ecosystem and the system concept: environments, systems, machines, images, the desktop |
| luban | the command of Luban OS that manages systems (`luban new`, `enter`, `run`, `rollback`, `export`, `boot`) |
| base | Luban OS's foundation: the SubOS subsystem and its service, the platform layer, the host door, the shared libraries |
| xlings | the general multi-version package manager, and `xlings subos`: a front end of base's SubOS service for views |

A SubOS has three parts, each with one owner: its **content** (packages, versions,
variables and their generations) is xlings'; its **view** (how the content appears to a process: the
`overlay` of shims, or a root) is base's; a **system** (a SubOS of kind `rootfs`, its lifecycle
and policy) is luban's.

```text
luban ----- package operations: interface A, a program it runs -----> xlings
  |                                                                    |
  +------------------------ links ------> base <------ links ----------+
         SubOS service, kit, sessions, roots, carriers, platform, libraries
```

The SubOS service is the verbs of the subsystem (`luban.subos.service`): `xlings subos` and `luban`
are two front ends of it, so an instance behaves the same whichever made it. The service asks the
package manager for what only it can do (install, remove, select a version, restore a generation)
through one port, `ContentPort`: xlings implements it in process, luban through interface A. A root is
presented in process by the program that changed its content; an instance whose owner names a
presenter (interface B) is the extension point left for views base does not know. Writers of one
instance take its lock first.

## Data layout

```mermaid
graph LR
    subgraph "~/.xlings (XLINGS_HOME)"
        CFG[".xlings.json -- the home's configuration"]
        BIN["bin/xlings -- the entry"]
        subgraph data
            XPKGS["xpkgs/ -- payloads, shared"]
            INDEX["xim-pkgindex/ -- indexes"]
        end
        subgraph subos
            DEF["default/"]
            USR["&lt;name&gt;/"]
        end
        CONF["config/subos/&lt;name&gt;/ -- policy, instance"]
        LOGS["logs/ -- audit, destructive, elevation, hooks"]
    end
    XPKGS -->|view| DEF
    XPKGS -->|view| USR
```

## Installing a package

```mermaid
sequenceDiagram
    participant U as user or agent
    participant R as resolver
    participant D as downloader
    participant I as installer
    participant V as xvm
    U->>R: xlings install gcc@16
    R->>R: the dependency graph, in order
    R->>D: what to fetch
    D->>D: parallel downloads, sha256 checked, failures attributed
    D->>I: archives
    I->>I: by type (package, script, subos); extract; install hook
    I->>V: register versions and programs; configure once per scope
    V->>U: done
```

A recipe's hooks run in a persistent Lua worker; on Linux with a strong
boundary only the target payload, scratch and the hook's log are writable.
Every hook's commands write to `<home>/logs/hooks/<pkg>.<hook>.log`.

## Versions: the database, the workspace, the shim

| | |
|---|---|
| version database | every target (program or library): its registered versions, their paths, bindings between members of a release |
| workspace | per scope (project > SubOS > global): the active version of each target, and what is installed there |
| shim | `bin/<program>` is a link to xlings (`<program>.exe` in a Windows home); run under a program's name, the whole of it (`ld.mold`, not `ld`), it looks up the active version and runs it from the payload |

A version not installed in a scope is invisible there, even when the database
knows it. The shim table is a derived table with one writer, rebuilt from the
workspace on every install, use and remove.

## A SubOS: content, view, carrier

| | |
|---|---|
| content | workspace, home, policy (`config/subos/<name>/policy.json`, outside the instance) |
| view | how a process sees it: the PATH overlay; the sandbox (policy → intent → a backend's argv); a root (`/usr` a generation of links); a machine (stage-0) |
| carrier | where it runs: this machine, a WSL2 distribution of the home's own, a VM |

Inside a sandbox, xlings reads locally and hands writes (`install`, `remove`,
`update`) to a broker outside, which decides by the same policy. Sessions are
supervised outside the sandbox; the audit is written where the sandbox cannot see it.

What may be done to a SubOS is one table (`roles::check(op, kind, role)`): a
running host is not removed, a boot entry is not removed, a view has no root to
export.

## Code map

| Where | What |
|---|---|
| `modules/subos/src/` | `model/` (user data), `sandbox/` (graphics, gpu) -- the rest of an instance is base's `luban.subos` (spec, caps, the tool table, network, the kit with its intent, backends and platform matrix, a root's generations and library cache, sessions) |
| `libxlings/src/core/subos/` | the `subos` commands: lifecycle, carrier routing, exec, config, audit, `root/` (projection, rollback, boot, export, pack) |
| `libxlings/src/core/xim/` | resolver, downloader, installer, catalog, indexes |
| `libxlings/src/core/state/` | what a home has installed: the records of releases, the selections of SubOSes, the form earlier clients read ([release records](specs/release-records.md)) |
| `libxlings/src/core/xvm/` | version database, workspace, shims |
| `libxlings/src/core/xself/` | self install, update, doctor |
| `tests/ledgers/` | every behaviour's requirement, one a line (mtest's ledgers); a case meets one with `clause{"ID"}` |

## Principles

1. **One binary** — no runtime dependency; the Linux release is static.
2. **Version views over one store** — N SubOSes, one copy of each payload.
3. **One writer per derived table** — the shim table, generations, the store's roots.
4. **Could not read is never empty** — an unreadable file stops a deletion instead of meaning "nothing".
5. **User data is deleted only by the user** — a SubOS's home, asked and confirmed, recorded.
6. **Everything external from the index** — or from the operating system itself ([51](51-supported-platforms.md)).
