<div align=center>
  <img width="120" src="https://xlings.d2learn.org/imgs/xlings-logo.png">

  <h1>xlings</h1>

  <em>通用包管理基础设施与类 OS 的 SubOS 隔离<br/>
  多版本共存 · 无需 root · 去中心化索引 · 面向 Agent</em>

  <b> [官网] | [文档] | [包索引] | [社区论坛] </b>

  中文 | [English](README.md)
</div>

[官网]: https://openxlings.github.io/
[文档]: docs/zh/README.md
[包索引]: https://openxlings.github.io/xim-pkgindex
[社区论坛]: https://forum.d2learn.org/category/9/xlings

一个工具用于安装任意软件的任意版本，无需 root 即可运行，并以独立操作系统的粒度隔离；
支持 Linux、macOS 与 Windows。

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
xlings install mcpp gcc node xmake cmake   # 安装最新版本
xlings install node@20                     # 并存安装旧版本
xlings use node@20                         # 切换当前版本
xlings search gcc                          # 搜索包
xlings list                                # 查看已安装的包
```

<details open><summary>使用 AI Agent 安装与了解 xlings</summary>

xlings 内置面向 Agent 的说明：`xlings --agent-skill-doc`；各命令以同一选项返回各自的说明。

```text
阅读 https://github.com/openxlings/xlings 的 README 与 .agents/skills/xlings-usage/SKILL.md（了解机制时同时阅读 docs/），
然后安装 xlings，安装 mcpp、gcc、node、xmake 与 cmake，并说明安装结果；或者针对具体任务或机制说明 xlings 的用法并给出确切命令。
```
</details>

## 功能

| 方面 | 能力 |
|---|---|
| **包** | 二进制、脚本、配置与 SubOS 基础环境，统一为 xpkg 格式，可来自官方、第三方或自建索引 |
| **版本** | 任意多个版本并存；各 SubOS 共享同一份安装产物 |
| **SubOS** | 环境与隔离的统一概念：项目的 `xlings.toml` 与 `xlings.lock`，或具名 SubOS（独立的工具、home 与策略），直至无 root 沙箱 |
| **Agent** | `xlings subos exec`、语义明确的退出码、`XLINGS_AGENT_MODE=1` 与 NDJSON 接口 |
| **修复** | `xlings self doctor --fix` 检查自身状态并一次修复 |

## 场景

**多套工具链并存，互不冲突** —— [指南](docs/zh/03-packages-and-versions.md)

```bash
xlings install gcc@16 gcc@11     # 两个版本均保留；先写出的版本生效
xlings install gcc@11            # 随时切换到另一版本，并可切回
```

**团队统一使用同一个 SubOS** —— [指南](docs/zh/04-projects.md)

```toml
# xlings.toml，置于代码旁
[dependencies]
gcc   = "^16"
xmake = "3.1.2"
cmake = "4.5.1"
```

```bash
xlings install gcc xmake cmake   # 安装，并写入 xlings.toml 与 xlings.lock；两者均需提交
xlings install                   # 克隆仓库后得到相同的版本；CI 中以 --locked 拒绝过期的 lock
```

**在沙箱中运行 Agent 与不受信任的代码** —— [指南](docs/zh/10-subos.md)

```bash
xlings subos new agent-ws --sandbox=private      # 隔离级别在此声明一次
xlings subos exec agent-ws -- python run.py      # 之后每次进入均为该沙箱；返回命令自身的退出码
```

<details><summary><code>--sandbox</code> 在各平台的隔离范围</summary>

| 平台 | 发布产物 | `--sandbox` 隔离范围 |
|---|---|---|
| Linux x86_64 / aarch64 | ✅ | 文件系统、进程、网络、身份（bwrap） |
| macOS 14+ arm64 | ✅ | **仅 `$HOME`** |
| Windows x86_64 | ✅ | **仅 `%USERPROFILE%`** |

macOS 与 Windows 上的 `--sandbox` 不构成安全边界；运行不受信任的代码应使用操作系统级沙箱或
虚拟机。`xlings subos status <name>` 显示某个 SubOS 的要求以及本机实际提供的能力。
</details>

**升级与修复** —— [指南](docs/zh/06-self-management.md)：`xlings self update` · `xlings self doctor --fix`

## 文档

| 类别 | 文档 |
|---|---|
| **开始** | [xlings 是什么](docs/zh/00-what-xlings-is.md) · [快速开始](docs/zh/01-getting-started.md) · [场景](docs/zh/02-scenarios.md) · [按场景索引命令](docs/zh/09-commands-by-scenario.md) |
| **使用** | [包与版本](docs/zh/03-packages-and-versions.md) · [项目](docs/zh/04-projects.md) · [索引与镜像](docs/zh/05-indexes-and-mirrors.md) · [自我管理](docs/zh/06-self-management.md) |
| **SubOS** | [SubOS](docs/zh/10-subos.md) · [沙箱与策略](docs/zh/11-sandbox-and-policy.md) · [根与代](docs/zh/12-roots-and-generations.md) · [macOS 与 Windows](docs/zh/13-subos-on-macos-and-windows.md) |
| **扩展** | [编写包](docs/zh/30-authoring-a-package.md) · [自建索引](docs/zh/31-hosting-an-index.md) · [SubOS 模板](docs/zh/32-authoring-a-subos-template.md) |
| **约定** | [Agent 与机器接口](docs/zh/50-agents-and-machine-interface.md) · [支持的平台](docs/zh/51-supported-platforms.md) · [规范（英文）](docs/specs/README.md) · [命令参考](docs/generated/command-reference.md) |
| **xlings 本身** | [从源码构建](docs/zh/90-build-from-source.md) · [架构](docs/zh/91-architecture.md) · [发布](docs/zh/92-release.md) |

## 社区

**项目**：[MCPP](https://github.com/mcpp-community/mcpp)（通过 xlings 分发的 C++ 工具链）· [xim-pkgindex](https://github.com/openxlings/xim-pkgindex)（官方包索引）

**社区**：[论坛](https://forum.d2learn.org/category/9/xlings) · QQ 群 167535744 / 1006282943 · [Issues](https://github.com/openxlings/xlings/issues)

**贡献**：[Issue 与 Bug 修复](https://xlings.d2learn.org/documents/community/contribute/issues.html) · [添加新包](https://xlings.d2learn.org/documents/community/contribute/add-xpkg.html) · [文档编写](https://xlings.d2learn.org/documents/community/contribute/documentation.html)

<details open><summary>使用 AI Agent 参与贡献</summary>

在分支上修改，并同时补充测试与文档；提交 Pull Request 并通过 CI（`<type>(<scope>): <description>`）。
规则见 [AGENTS.md](AGENTS.md)，Agent 流程见 `.agents/skills/xlings-contributing/SKILL.md`。

```text
阅读 https://github.com/openxlings/xlings 的 AGENTS.md 与 .agents/skills/xlings-contributing/SKILL.md，
按其指南帮助我向 xlings 提交一次贡献。
```
</details>

<a href="https://github.com/openxlings/xlings/graphs/contributors">
  <img src="https://contrib.rocks/image?repo=openxlings/xlings" />
</a>

[![Star History Chart](https://api.star-history.com/svg?repos=openxlings/xlings,openxlings/xim-pkgindex&type=Date)](https://star-history.com/#openxlings/xlings&openxlings/xim-pkgindex&Date)
