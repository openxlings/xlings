<div align=center>
  <img width="120" src="https://xlings.d2learn.org/imgs/xlings-logo.png">

  <h1>xlings</h1>

  <em>Universal package infrastructure with OS-like SubOS isolation.<br/>
  Multi-version · Rootless · Decentralized Index · Agent-ready.</em>

  <b> [Website] | [Docs] | [Package Index] | [Forum] </b>

  [中文](README.zh.md) | English
</div>

[Website]: https://openxlings.github.io/
[Docs]: docs/README.md
[Package Index]: https://openxlings.github.io/xim-pkgindex
[Forum]: https://forum.d2learn.org/category/9/xlings

One tool to install any version of anything, run it without root, and isolate
it like an OS of its own — on Linux, macOS and Windows.

## Quick Start

```bash
# Linux / macOS
curl -fsSL https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.sh | bash
```

```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.ps1 | iex
```

```bash
xlings install mcpp gcc node xmake cmake   # install the latest versions
xlings install node@20                     # an older version, beside it
xlings use node@20                         # switch the active version
xlings search gcc                          # search packages
xlings list                                # what is installed
```

<details open><summary>Install and learn with an AI agent</summary>

xlings carries its guide for agents: `xlings --agent-skill-doc`, and each command answers the flag with its own.

```text
Read the README and .agents/skills/xlings-usage/SKILL.md of https://github.com/openxlings/xlings
(and docs/ when a mechanism is asked), then install xlings, install mcpp, gcc, node, xmake and cmake
for me and show what is installed — or explain how xlings serves my task, with the exact commands.
```
</details>

## What it does

| Area | What you get |
|---|---|
| **Packages** | binaries, scripts, configs, SubOS bases — one format (xpkg), from official, third-party or self-hosted indexes |
| **Versions** | any number side by side; every SubOS shares one copy of each payload |
| **SubOS** | the one concept of environment and isolation: a project's `xlings.toml` and `xlings.lock`, or a named SubOS with its own tools, home and policy, up to a rootless sandbox |
| **Agents** | `xlings subos exec`, exit codes that mean something, `XLINGS_AGENT_MODE=1`, an NDJSON interface |
| **Repair** | `xlings self doctor --fix` checks its own state and repairs it in one run |

## Scenarios

**Several toolchains, no conflicts** — [guide](docs/03-packages-and-versions.md)

```bash
xlings install gcc@16 gcc@11     # both stay installed; the first named runs
xlings install gcc@11            # switch to the other, and back, any time
```

**One SubOS for the whole team** — [guide](docs/04-projects.md)

```toml
# xlings.toml, next to your code
[dependencies]
gcc   = "^16"
xmake = "3.1.2"
cmake = "4.5.1"
```

```bash
xlings install gcc xmake cmake   # installs, writes xlings.toml and xlings.lock; commit both
xlings install                   # a clone gets the same versions; --locked in CI refuses a stale lock
```

**Agents and untrusted code in a sandbox** — [guide](docs/10-subos.md)

```bash
xlings subos new agent-ws --sandbox=private      # isolation is declared once, here
xlings subos exec agent-ws -- python run.py      # every entry is that sandbox; its own exit code
```

<details><summary>What <code>--sandbox</code> isolates on each platform</summary>

| Platform | Release | `--sandbox` isolates |
|---|---|---|
| Linux x86_64 / aarch64 | ✅ | filesystem, processes, network, identity (bwrap) |
| macOS 14+ arm64 | ✅ | **only `$HOME`** |
| Windows x86_64 | ✅ | **only `%USERPROFILE%`** |

On macOS and Windows `--sandbox` is not a security boundary: use an OS sandbox or a VM for code you do
not trust. `xlings subos status <name>` shows what a SubOS asks for and what this machine gives it.
</details>

**Upgrade and repair** — [guide](docs/06-self-management.md): `xlings self update` · `xlings self doctor --fix`

## Documentation

| Topic | Docs |
|---|---|
| **Start** | [What xlings is](docs/00-what-xlings-is.md) · [Getting started](docs/01-getting-started.md) · [Scenarios](docs/02-scenarios.md) · [Commands by scenario](docs/09-commands-by-scenario.md) |
| **Use** | [Packages and versions](docs/03-packages-and-versions.md) · [Projects](docs/04-projects.md) · [Indexes and mirrors](docs/05-indexes-and-mirrors.md) · [Self-management](docs/06-self-management.md) |
| **SubOS** | [SubOS](docs/10-subos.md) · [Sandbox and policy](docs/11-sandbox-and-policy.md) · [Roots and generations](docs/12-roots-and-generations.md) · [macOS and Windows](docs/13-subos-on-macos-and-windows.md) |
| **Extend** | [Authoring a package](docs/30-authoring-a-package.md) · [Hosting an index](docs/31-hosting-an-index.md) · [SubOS templates](docs/32-authoring-a-subos-template.md) |
| **Contracts** | [Agents and the machine interface](docs/50-agents-and-machine-interface.md) · [Platforms](docs/51-supported-platforms.md) · [Specifications](docs/specs/README.md) · [Commands](docs/generated/command-reference.md) |
| **xlings itself** | [Build from source](docs/90-build-from-source.md) · [Architecture](docs/91-architecture.md) · [Release](docs/92-release.md) |

## Community

**Projects**: [MCPP](https://github.com/mcpp-community/mcpp) (a C++ toolchain distributed through xlings) · [xim-pkgindex](https://github.com/openxlings/xim-pkgindex) (the official package index)

**Community**: [Forum](https://forum.d2learn.org/category/9/xlings) · QQ 167535744 / 1006282943 · [Issues](https://github.com/openxlings/xlings/issues)

**Contributing**: [issues](https://xlings.d2learn.org/en/documents/community/contribute/issues.html) · [packages](https://xlings.d2learn.org/en/documents/community/contribute/add-xpkg.html) · [docs](https://xlings.d2learn.org/en/documents/community/contribute/documentation.html)

<details open><summary>Contribute with an AI agent</summary>

Change it on a branch with its tests and docs; open a pull request and make CI pass
(`<type>(<scope>): <description>`). The rules are [AGENTS.md](AGENTS.md); an agent's flow is `.agents/skills/xlings-contributing/SKILL.md`.

```text
Read AGENTS.md and .agents/skills/xlings-contributing/SKILL.md of the
https://github.com/openxlings/xlings repository,
then follow the guide to help me submit a contribution to xlings.
```
</details>

<a href="https://github.com/openxlings/xlings/graphs/contributors">
  <img src="https://contrib.rocks/image?repo=openxlings/xlings" />
</a>

[![Star History Chart](https://api.star-history.com/svg?repos=openxlings/xlings,openxlings/xim-pkgindex&type=Date)](https://star-history.com/#openxlings/xlings&openxlings/xim-pkgindex&Date)
