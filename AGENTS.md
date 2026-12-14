# AGENTS.md

`xlings` is a package manager with OS-like SubOS isolation: one static binary,
C++23 modules, Linux / macOS / Windows. Design records live in `.agents/docs/`; user docs in `docs/`
(en, mirror in `docs/zh/`).

## Terms

| Term | Meaning |
|---|---|
| **Luban OS** | the ecosystem and the system concept: environments, systems, machines, images, the desktop (`luban-os/`) |
| **luban** | the command of Luban OS that manages systems: `luban new`, `enter`, `run`, `rollback`, `export`, `boot` (`luban-os/luban`) |
| **base** | Luban OS's foundation (`luban-os/base`, modules `luban.*`): the SubOS subsystem with its service, the platform layer, the host door, the shared libraries. It stands alone |
| **xlings** | the general multi-version package manager, and `xlings subos`, a front end of base's SubOS service for views. Luban OS's package manager; it keeps no Luban code, test or CI |
| **content** | an environment's packages, versions and variables, with their generations. Owned by xlings |
| **view** | how content appears to a process: `overlay`, or a root. Its format and executors are base's |
| **system** | an environment of kind `rootfs`, its lifecycle and policy. Owned by luban |

Dependencies point down: luban runs xlings (interface A) and links base; xlings links base; base links
neither. xlings' functional code never names a program of luban (`tools/lint_no_owner_names.sh`).
(Design `2026-12-14-subos-service-and-layering-design.md`.)

## Layout and layers

```
modules/   xlings' own libraries (home, i18n, runtime, ui, subos: the environment, confine: the hook sandbox)
src/       libxlings: the package manager as a library (the package `src/mcpp.toml`; public surface `libxlings.*`)
apps/      xlings' programs on the host: xlings (the binary's sources: command line, machine interface) and the host door
tests/     unit/ and e2e/ (C++, mcpplibs.mtest), support/ (xlings' home contract), e2e/*.sh, ledgers/
```

What xlings and Luban OS both use is **base's** (`luban-os/base`, by git and a commit of its
main, D84): the platform layer (`luban.platform`), the SubOS subsystem (`luban.subos.*`: an instance's
model, a root's format, the sandbox, sessions, images, carriers), the host door (`luban.hostdoor`), and
the libraries (`luban.sha`, `.okelf`, `.http`, `.runtime`, `.journal`, `.guard`, `.climodel`,
`.diag`, `.i18n`, `.testkit`). A change there is a pull request merged into base's main, then this
repository's `rev`. Imports go downward only (`tools/lint_layer_deps.sh`): `modules/` never imports
libxlings (`src/`), and `src/` never imports the binary's modules (`apps/xlings`); nothing imports Luban OS's system, desktop or devices. A package's name is its modules' root (`luban.subos`,
`xlings.subos`), declared by full identity in a manifest; `xlings.i18n` is xlings' words over
`luban.i18n`; nlohmann.json comes from mcpp-index, one copy.

## Build and test

```bash
xlings install                 # tools from .xlings.json (mcpp)
mcpp build                     # xlings; `mcpp build --workspace` for every package
XLINGS_TEST_MIRROR=CN mcpp test [pattern]   # set the mirror when testing from China
```

Tests are mcpplibs.mtest programs (`luban.testkit`, `Home::isolated`); every case covers a
requirement of `tests/ledgers/` with `clause{"ID"}`. Tests use
an isolated home and never touch the user's. Release builds: `tools/{linux,macos}_release.sh`,
`tools/windows_release.ps1`. Sets, shards, ledgers and the suites of scripts are `mtest.toml`;
`mtest run --set cxx --shard i/n` runs what one CI machine runs (`tests/README.md`). The test tree has
no preprocessor and no header (`tools/lint_test_tree.sh`): platforms are `if constexpr` over
mcpplibs.os' constants or mtest's `only{}`, system calls come from `luban.testkit.sys`.

## Rules the code is checked against

- **System headers and calls live in base's `luban.platform`**: xlings reads none
  (`tools/lint_platform_headers.sh`). No preprocessor branch or macro anywhere: `if constexpr` over
  mcpplibs.os' constants; what one target alone has is a unit a manifest selects for it
  (`tools/lint_platform_branches.sh`). Everything is designed to build for `<arch>-openkal` too
  (the ok image is the preferred distribution; design principle 21).
- **A program's environment is a parameter of its start** (D64): configuration inside a program
  is passed as parameters, never read back from a variable it set; `platform::set_env_variable`
  changes only what xlings' started programs (and in-process C libraries) receive, and every
  start states its environment (`tools/lint_started_env.sh`).
- **C headers stay in their binding modules**: a library's header is read in one
  module that exports the names used (macros as constants) and is imported
  everywhere else (`tools/lint_c_headers.sh`).
- **What the host system answers goes through the host door** (`luban.subos.door`, a client of
  `luban.hostdoor`, base; design `2026-12-12-host-door-design.md`): who the program runs as,
  owners, and administrator rights (logged in `logs/elevation.ndjson`; never asked where nobody
  can answer, never in agent mode). External programs come from one table (`luban.subos.tools`,
  the SubOS environment's `tool` verb). A host dependency is T0 (the OS), T1 (a package in the
  index: hint `xlings install <pkg>`) or T2 (done in-process). Never a host package manager.
- **base is Luban OS's** (`luban-os/base`): placed and named by its layer and role, modules
  `luban.*`; xlings uses part of it. Tests follow mtest's standard layout (`tests/{unit,e2e,cts,bench}`,
  `UTest`/`E2E`/`CTS`/`Bench`, `clause` with mtest's ledgers).
- **Core returns structured results; frontends render.** Questions go through the
  `Asker` port. Agent mode (`--agent`, `XLINGS_AGENT_MODE=1`) never waits for input:
  it fails with the exact flag that answers it.
- **Default output is the conclusion and the next step**; `-v` adds steps; details
  and external tools' output go to logs under `<home>/logs/`.
- **The command tree is designed** (`src/cli/spec.cpp`, `luban.climodel`): a capability is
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
- **Compatibility code is marked and located**: `COMPAT(<since> -> drop in <version>)` or `-> permanent`,
  in a `compat/` directory (`src/compat`, `modules/<m>/src/compat`), in a namespace of the version it dates
  from (`tools/lint_compat.sh`).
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
  formal release. Bump `mcpp.toml`, `src/mcpp.toml` and `src/core/config.cppm` together.
- After `release.yml` is green: push the assets to the CN mirror from a CN machine
  (`tools/mirror-latest.sh xlings`; verify with GET), then write the release into an xim-pkgindex
  checkout with `tools/bump_index.py <version> <index>` (xlings, every platform block and `latest`)
  and open the index PR. These packages have no `autoupdate`: their versions are written by the release only.
- **Luban OS is released from its own repositories** (luban-os/luban, xdesk): an xlings archive
  carries xlings alone (no `bin/luban`, `bin/xbus`); `bump_index.py` writes xim:xlings only.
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
