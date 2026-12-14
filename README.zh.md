<div align=center>
  <img width="120" src="https://xlings.d2learn.org/imgs/xlings-logo.png">

  <h1>xlings</h1>

  <em>通用包管理基础设施 + OS-like SubOS 隔离<br/>
  多版本共存 · 无需 Root · 去中心化索引 · 面向 Agent</em>

  <b> [官网] | [文档] | [包索引] | [社区论坛] </b>

  中文 | [English](README.md)
</div>

[官网]: https://openxlings.github.io/
[文档]: docs/zh/README.md
[包索引]: https://openxlings.github.io/xim-pkgindex
[社区论坛]: https://forum.d2learn.org/category/9/xlings

一个工具，安装任意版本的任意软件，无需 root 运行，并像一个独立的 OS 一样隔离它 ——
在 Linux / macOS / Windows 上用法一致。

## 快速开始

```bash
# Linux / macOS
curl -fsSL https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.sh | bash
```

```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.ps1 | iex
```

```bash
xlings install gcc node          # 安装（最新版本）
xlings install node@20           # 再装一个老版本，与新版本并存
xlings use node@20               # 切换当前版本
xlings search cmake              # 搜索包
xlings list                      # 已安装的包
```

<details><summary>让 AI Agent 安装并学习 xlings</summary>

写给 Agent 的使用说明就在二进制里：`xlings --agent-skill-doc`，每个命令都用这个选项给出自己的那一份。

```text
阅读 https://github.com/openxlings/xlings 的 README 与 .agents/skills/xlings-usage/SKILL.md，
然后帮我安装 xlings，安装 gcc 和 node，并告诉我装了什么。
```

```text
阅读 https://github.com/openxlings/xlings 仓库的 .agents/skills/xlings-usage/SKILL.md 与 docs/ 目录，
然后针对我的任务（或我想了解的机制），给出 xlings 的用法和确切的命令。
```
</details>

## 能做什么

| 方面 | 能力 |
|---|---|
| **包** | 二进制、脚本、配置、SubOS 基础环境 —— 统一为 xpkg，来自官方、第三方或自建索引 |
| **版本** | 任意多个版本并存；每个 SubOS 共享同一份安装产物 |
| **SubOS** | 环境与隔离的唯一概念：项目的 `xlings.toml` 与 `xlings.lock`，或有名字的 SubOS（自己的工具、home 和策略），直至无 root 沙箱 |
| **Agent** | `xlings subos exec`、有含义的退出码、`XLINGS_AGENT_MODE=1`，以及 NDJSON 接口 |
| **修复** | `xlings self doctor --fix` 检查自身状态，一次修完 |

## 场景

**多套工具链，互不冲突** —— [指南](docs/zh/03-packages-and-versions.md)

```bash
xlings install gcc@16 gcc@11     # 两个都保留；先写出的那个生效
xlings install gcc@11            # 随时切到另一个，再切回来
```

**整个团队同一个 SubOS** —— [指南](docs/zh/04-projects.md)

```toml
# xlings.toml，放在代码旁边
[dependencies]
gcc   = "^16"
xmake = "3.0.7"
```

```bash
xlings install gcc xmake     # 安装，并写入 xlings.toml 与 xlings.lock；两者都提交
xlings install               # 克隆下来得到同样的版本；CI 里 --locked 拒绝过期的 lock
```

**在沙箱里运行 Agent 和不受信任的代码** —— [指南](docs/zh/10-subos.md)

```bash
xlings subos new agent-ws --sandbox=private      # 隔离程度在创建时声明一次
xlings subos exec agent-ws -- python run.py      # 之后每次进入都是这个沙箱；返回命令自己的退出码
```

<details><summary><code>--sandbox</code> 在各平台隔离什么</summary>

| 平台 | 发布产物 | `--sandbox` 隔离的是 |
|---|---|---|
| Linux x86_64 / aarch64 | ✅ | 文件系统、进程、网络、身份（bwrap） |
| macOS 14+ arm64 | ✅ | **仅 `$HOME`** |
| Windows x86_64 | ✅ | **仅 `%USERPROFILE%`** |

macOS 与 Windows 的 `--sandbox` 不是安全边界：运行不受信任的代码请使用操作系统级沙箱或
虚拟机。`xlings subos status <name>` 会显示一个 SubOS 要求什么、这台机器实际给了什么。
</details>

**升级与修复** —— [指南](docs/zh/06-self-management.md)：`xlings self update` · `xlings self doctor --fix`

## 文档

| 类别 | 文档 |
|---|---|
| **开始** | [xlings 是什么](docs/zh/00-what-xlings-is.md) · [快速开始](docs/zh/01-getting-started.md) · [场景](docs/zh/02-scenarios.md) · [按场景查命令](docs/zh/09-commands-by-scenario.md) |
| **使用** | [包与版本](docs/zh/03-packages-and-versions.md) · [项目](docs/zh/04-projects.md) · [索引与镜像](docs/zh/05-indexes-and-mirrors.md) · [自我管理](docs/zh/06-self-management.md) |
| **SubOS** | [SubOS](docs/zh/10-subos.md) · [沙箱与策略](docs/zh/11-sandbox-and-policy.md) · [根与代](docs/zh/12-roots-and-generations.md) · [macOS 与 Windows](docs/zh/13-subos-on-macos-and-windows.md) |
| **扩展** | [编写包](docs/zh/30-authoring-a-package.md) · [自建索引](docs/zh/31-hosting-an-index.md) · [SubOS 模板](docs/zh/32-authoring-a-subos-template.md) |
| **约定** | [Agent 与机器接口](docs/zh/50-agents-and-machine-interface.md) · [支持的平台](docs/zh/51-supported-platforms.md) · [规范（英文）](docs/specs/README.md) · [命令参考](docs/generated/command-reference.md) |
| **xlings 本身** | [从源码构建](docs/zh/90-build-from-source.md) · [架构](docs/zh/91-architecture.md) · [发布](docs/zh/92-release.md) |

## 社区

[MCPP](https://github.com/mcpp-community/mcpp)（通过 xlings 分发的 C++ 工具链）· [xim-pkgindex](https://github.com/openxlings/xim-pkgindex)（官方包索引）·
[论坛](https://forum.d2learn.org/category/9/xlings) · QQ 群 167535744 / 1006282943 · [Issues](https://github.com/openxlings/xlings/issues) ·
参与贡献：[Issue 与 Bug 修复](https://xlings.d2learn.org/documents/community/contribute/issues.html)、[添加新包](https://xlings.d2learn.org/documents/community/contribute/add-xpkg.html)、[文档编写](https://xlings.d2learn.org/documents/community/contribute/documentation.html)

<details><summary>让 AI Agent 参与贡献</summary>

在分支上修改并带上测试与文档；提交 Pull Request，让 CI 通过（`<type>(<scope>): <description>`）。
规则在 [AGENTS.md](AGENTS.md)，Agent 的流程在 `.agents/skills/xlings-contributing/SKILL.md`。

```text
阅读 https://github.com/openxlings/xlings 仓库的 AGENTS.md 与 .agents/skills/xlings-contributing/SKILL.md，
然后按其中的指南，帮我向 xlings 提交一次贡献。
```
</details>

<a href="https://github.com/openxlings/xlings/graphs/contributors">
  <img src="https://contrib.rocks/image?repo=openxlings/xlings" />
</a>

[![Star History Chart](https://api.star-history.com/svg?repos=openxlings/xlings,openxlings/xim-pkgindex&type=Date)](https://star-history.com/#openxlings/xlings&openxlings/xim-pkgindex&Date)
