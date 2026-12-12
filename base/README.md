# base (working layout of the split branch)

What goes to the shared base repository `luban-os/base` takes shape here first
(design `.agents/docs/2026-12-11-ecosystem-unified-design.md` §17.1, §26.3): the
specifications `opensubos`, `opencaps`, `opensal` (a surface) and `openbus` (the bus), the service
`xbus` (openbus's implementation, module `luban.xbus.*`), and the kits `telemetry` (`luban.telemetry`), `subos`, `confine`,
`hostdoor`, `journal`, `guard`, `climodel`, `i18n` (luban.i18n: words in a person's language,
which xlings.i18n and xdesk's words are built on) and `term` (a terminal's screen), which Luban and
the desktop both use. What a program asks of the system is `mcpplibs.os`'s; base keeps no system
layer of its own (D63).

Admission rule: two or more of xlings, Luban, the desktop (xdesk) and Luban's openhal providers
(hal) use it, and it knows neither "package", "machine" nor a desktop's policy (design
`2026-12-12-luban-repos-and-desktop-design.md` §3.2). Nothing here imports `xlings.*` or Luban's system modules (`tools/lint_layer_deps.sh`).

Its directories, modules and names follow Luban OS's architecture: a part is placed and named
by its layer and role (a protocol family's kit, a system's provider such as `hostdoor-host`),
never after the xlings module that first used it; xlings is one program that uses part of it.
Every module of a luban-os project begins with `luban.` (the package namespace `luban`, the C++
namespace `luban::`): `luban.hostdoor`, `luban.hostdoor.host`.

At the first export point the directory is exported with its history to the base
repository's split branch and removed from xlings, which then depends on that
branch (`git` + `branch`, X6a). This directory never reaches xlings' main.
