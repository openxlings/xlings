# base (working layout of the split branch)

What goes to the shared base repository `luban-os/base` takes shape here first
(design `.agents/docs/2026-12-11-ecosystem-unified-design.md` §17.1, §26.3): the
specifications `opensubos` and `opencaps`, and the kits `subos`, `confine`,
`hostdoor`, `journal`, `guard`, `climodel`, `i18nkit`.

Admission rule: xlings and Luban both link it, and it knows neither "package" nor
"machine". Nothing here imports `xlings.*` or `luban.*` (`tools/lint_layer_deps.sh`).

At the first export point the directory is exported with its history to the base
repository's split branch and removed from xlings, which then depends on that
branch (`git` + `branch`, X6a). This directory never reaches xlings' main.
