# base (working layout of the split branch)

What goes to the shared base repository `luban-os/base` takes shape here first
(design `.agents/docs/2026-12-11-ecosystem-unified-design.md` §17.1, §26.3), a directory per
role (D69):

| Directory | What |
|---|---|
| `specs/` | the specifications `opensubos`, `opencaps`, `opensal` (a surface) and `openbus` (the bus); all but opensubos go to openlifa once stable (D70) |
| `subos/` | opensubos' implementation, base's subsystem, one package (`luban.subos`): an instance's places, declaration, policy and the identity it shows (`luban.subos.*`), and the one start into a sandbox (`luban.subos.confine`) |
| `hostdoor/` | the host door's two ends: `client/` (`luban.hostdoor`) and `host/` (`luban.hostdoor.host`) |
| `services/` | `xbus`, openbus' implementation (`luban.xbus.*`): a process of its own, reached by its library |
| `libs/` | libraries that know no SubOS, package or machine: `guard`, `climodel`, `journal`, `i18n` (words in a person's language, which `xlings.i18n` and xdesk's words are built on), `diag`, `term` (a terminal's screen), `telemetry` |

What a program asks of the system is `mcpplibs.os`'s; base keeps no system layer of its own (D63).

Admission rule: two or more of xlings, Luban, the desktop (xdesk) and Luban's openhal providers
(hal) use it, and it knows neither "package", "machine" nor a desktop's policy (design
`2026-12-12-luban-repos-and-desktop-design.md` §3.2). Nothing here imports `xlings.*` or Luban's system modules (`tools/lint_layer_deps.sh`).

Its directories, modules and names follow Luban OS's architecture: a part is placed and named
by its layer and role (a subsystem, a protocol's two ends, a library), never after the xlings
module that first used it; xlings is one program that uses part of it. A package's name is its
modules' root (`luban.subos`; xlings' `xlings.subos` is another package by its namespace).
Every module of a luban-os project begins with `luban.` (the package namespace `luban`, the C++
namespace `luban::`): `luban.hostdoor`, `luban.hostdoor.host`.

At the first export point the directory is exported with its history to the base
repository's split branch and removed from xlings, which then depends on that
branch (`git` + `branch`, X6a). This directory never reaches xlings' main.
