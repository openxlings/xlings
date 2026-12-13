# AGENTS.md

`xlings` is a package manager with OS-like SubOS isolation: one static binary,
C++23 modules, Linux / macOS / Windows. **Luban** is the OS model on top of it
(environments, machines, images; `luban` CLI and the Luban OS app).
Design records live in `.agents/docs/` (the current architecture:
`2026-10-12-luban-os-architecture-design.md`); user docs in `docs/` (en, mirror in `docs/zh/`).

## Layout and layers

```
modules/   xlings' own libraries (home, runtime, i18n, ui); platform, libs, subos, confine, carrier and image
           are on their way out (to mcpplibs.os and the host door, mcpp-index's libraries, base/subos and
           luban/env, Luban's machine: design 2026-12-12 D65)
base/      Luban OS's base, shaped here before its own repository, a directory per role (D69): specs/
           (opensubos, opencaps, opensal, openbus), subos/ (opensubos' implementation: the model and the one start into a sandbox),
           hostdoor/ (client, host), services/ (xbus), libs/ (guard, climodel, journal, i18n, diag, term,
           telemetry); modules `luban.*`, used by two or more of xlings, Luban and the desktop
luban/     specs/ (openhal until it is openlifa's), hal/ (openhal's providers), adapters/ (opensal-wlr),
           libs/ (cursor, imkit, tray), xdesk/ (the desktop: openwx, base, layout, compositor, app; its own
           repository at the second export point) -- independent projects kept here -- apps/ (programs
           inside a system), os/ (Luban OS: stage-0, service, vm, the luban command, compat, the app's
           window), host/ (luban and luban-os, the programs on the host), tests/ (Luban's tests and
           ledgers), tools/ (Luban's release scripts)
apps/      xlings' programs on the host (gui)
src/       the xlings frontend and core still being moved into modules/
tests/     unit/ and e2e/ (C++, mcpplibs.mtest), support/ (xlings.test.support), e2e/*.sh, ledgers/
```

Imports go downward only (`tools/lint_layer_deps.sh`): `luban/` -> `modules/`;
`modules/` never imports `luban.*` or `src/`; `src/` never imports `luban.*`. In `luban/`:
a spec imports only the standard library and itself; a library (hal/, adapters/, libs/, and xdesk)
never imports `xlings.*` or Luban's system modules; `os/service` imports no presentation (`luban/README.md`).
What two or more of xlings, Luban and the desktop use is base's (D42, D46); a module is xlings' own.
A package's name is its modules' root (`luban.subos`, `xlings.subos`: the namespace tells them apart);
`luban.i18n` in base is the mechanism, `xlings.i18n` xlings' words over it; nlohmann.json comes from
mcpp-index, one copy. A specification that is openlifa's comes from mcpp-index (`openlifa.openas`).
Luban is kept here until it has its own repository: what of xlings each Luban package may
import is `luban/DEPENDENCIES.toml` (base and shared modules; xlings' domain through `Port`).

## Build and test

```bash
xlings install                 # tools from .xlings.json (mcpp)
mcpp build                     # xlings; `mcpp build --workspace` for every package
XLINGS_TEST_MIRROR=CN mcpp test [pattern]   # set the mirror when testing from China
```

Tests are mcpplibs.mtest programs (`tests/support`, `Home::isolated`); every case covers a
requirement of `tests/ledgers/` with `clause{"ID"}` (Luban's: `luban/tests/ledgers/`). Tests use
an isolated home and never touch the user's. Release builds: `tools/{linux,macos}_release.sh`,
`tools/windows_release.ps1`. Sets, shards, ledgers and the suites of scripts are `mtest.toml`;
`mtest run --set cxx --shard i/n` runs what one CI machine runs (`tests/README.md`). The test tree has
no preprocessor and no header (`tools/lint_test_tree.sh`): platforms are `if constexpr` over
mcpplibs.os' constants or mtest's `only{}`, system calls come from `xlings.test.support.sys`.

## Rules the code is checked against

- **System headers and calls live in `modules/platform`** (plus the desktop
  backends). No preprocessor branch or macro anywhere: `if constexpr` over mcpplibs.os'
  constants; what one target alone has is a unit the manifest selects for it
  (`modules/platform/src/os/host/`; `tools/lint_platform_branches.sh`). Everything is designed
  to build for `<arch>-openkal` too (the ok image is the preferred distribution; design principle 21).
- **A program's environment is a parameter of its start** (D64): configuration inside a program
  is passed as parameters, never read back from a variable it set; `platform::set_env_variable`
  changes only what xlings' started programs (and in-process C libraries) receive, and every
  start states its environment (`tools/lint_started_env.sh`).
- **C headers stay in their binding modules**: a library's header is read in one
  module that exports the names used (macros as constants) and is imported
  everywhere else (`xdesk.native.*`, `luban.desktop.imgui`; `tools/lint_c_headers.sh`).
- **What the host system answers goes through the host door** (`xlings.subos.door`, a client of
  `base/hostdoor/client`; design `2026-12-12-host-door-design.md`): who the program runs as,
  owners, and administrator rights (logged in `logs/elevation.ndjson`; never asked where nobody
  can answer, never in agent mode). External programs come from one table (`xlings.subos.tools`,
  the SubOS environment's `tool` verb). A host dependency is T0 (the OS), T1 (a package in the
  index: hint `xlings install <pkg>`) or T2 (done in-process). Never a host package manager.
- **base/ is Luban OS's**: placed and named by its layer and role, modules `luban.*`; xlings uses
  part of it (`base/README.md`). Tests follow mtest's standard layout (`tests/{unit,e2e,cts,bench}`,
  `UTest`/`E2E`/`CTS`/`Bench`, `clause` with mtest's ledgers).
- **Core returns structured results; frontends render.** Questions go through the
  `Asker` port. Agent mode (`--agent`, `XLINGS_AGENT_MODE=1`) never waits for input:
  it fails with the exact flag that answers it.
- **Default output is the conclusion and the next step**; `-v` adds steps; details
  and external tools' output go to logs under `<home>/logs/`.
- **The command tree is designed** (`src/cli/spec.cpp`, `luban.cli`): a capability is
  configuration first; a new top-level command is discussed first; plumbing starts
  with `__` and is never in help or completion; every addition updates the spec
  (with its effect and scope), its agent sheet (`docs/xlings-skills/xlings-<command>/SKILL.md`,
  what `--agent-skill-doc` prints, at most 100 lines), `docs/generated/`, and a test.
  The parser is built from the same tree (`luban.climodel.cmdline`, base); a usage error exits 2.
- **"Could not read" is never "empty".** A broken file stops only what needs it and
  is named with its fix (`docs/specs/upgrade-and-compatibility.md`).
- **A SubOS's home is user data**: only a confirmed SubOS deletion removes it
  (`subos::userdata::delete_subos`, `tools/lint_subos_remove_all.sh`); derived state
  (payloads, shims, generations, registrations) may be rebuilt by any flow.
- **The home's format moves forward** (`xlings.home.format`): readers tolerate the
  previous layout, steps bring an older home forward once, idempotently, recorded.
  The marker's integer `layout` rises only for a change an older client would undo.
- **A recipe that changes what its config does bumps `revision`.** Dependency names
  resolve in the declaring index.
- **A recipe never runs `sudo`.** It declares the step (`system.admin_step`); xlings asks
  once after the install through the one door, or keeps it for `self doctor --fix`. A child
  run for nobody (a repair, a JSON call) has no terminal (`platform::run_shell_unattended`,
  `platform::stream::run`).
- **The runtime is the environment's**: a package's libc and C++ runtime are bound through
  `<home>/abi/<family>` (`xlings.core.abi`), never rewritten per consumer; a Luban system
  carries its own in its generation. The root a hook runs in has a runtime at the standard
  loader path -- the root's own, else the environment's (`xlings.subos.std_loader`; design
  `2026-11-21-issue-724-hook-runtime-and-carrier-errors-design.md`).
- **The sandbox a policy compiles to is a golden** (`tests/fixtures/intent-eq`);
  regenerate with `XLINGS_INTENT_GOLDEN_WRITE=1` only on purpose.
- **nlohmann::json brace-init**: `json{x}` of a single value makes an array; build
  objects with `{{"key", v}}` pairs or `json::object()` and check the shape you meant.

## Diagnosing

- A shim behaves strangely: first `$XLINGS_HOME/bin/xlings --version` (every shim
  runs that file). `xlings self doctor` reports drift; `--fix` repairs derived state.
- A local e2e looks stuck: check the mirror before suspecting the code.
- `XLINGS_TRACE=timing` names the slow phase; `logs/` holds upgrade, destructive
  and elevation records.

## Versions and releases

- Releases are `YYYY.M.D.N`; **N starts at 1**, `.0` is reserved for a deliberate
  formal release. Bump `mcpp.toml`, `src/core/config.cppm` and
  `luban/os/service/src/service.cppm` (kVersion) together.
- After `release.yml` is green: push the assets to the CN mirror from a CN machine
  (`tools/mirror-latest.sh xlings`; verify with GET), then write the release into an xim-pkgindex
  checkout with `tools/bump_index.py <version> <index>` (xlings, every platform block and `latest`)
  and open the index PR. These packages have no `autoupdate`: their versions are written by the release only.
- **Luban's CI and releases are paused** (design `2026-12-05-fix-release-2026.12.5.3-design.md` §3.6):
  its tests, jobs and artifacts run only with the repository variable `LUBAN_CI=on`, the PR label
  `ci:luban`, or a dispatch with `luban`. A release with Luban (`release.yml` input `luban`) also
  mirrors `luban`, `luban-os`, `xdesk` and `luban-cursors` and runs `bump_index.py --luban` (xlings, luban,
  luban-os, xim:xdesk; all or nothing); bump `pkgs/luban/cursors.lua` by hand when the theme changed.
  `bin/luban` ships in every xlings archive either way.
- Never pin a released xlings version in CI (`tests/e2e/fresh-install/` follows `latest`).

## Contributing

- Install tools with xlings (`xlings install <tool>`), never apt/brew/curl.
- Commits: `<type>(<scope>): <description>`; PRs are squash-merged; CI must pass on
  Linux, macOS and Windows; no `--no-verify`.
- No unrequested changes (comments, refactors). Match the surrounding code.
- **Privacy**: nothing in the repository identifies a person — no personal paths
  (`~/.xlings`, `/home/user` instead), names, emails or attributions
  (`tools/lint_privacy.sh`; `privacy-ok: <why>` for a line that must).
- Skills in `.agents/skills/`: xlings-usage, xlings-contributing, xlings-build,
  xlings-docs-writing, system-design, mcpp-style-ref.
