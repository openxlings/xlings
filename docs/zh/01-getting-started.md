# 快速开始

[English](../01-getting-started.md) | **简体中文**

## 安装

```bash
# Linux / macOS
curl -fsSL https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.sh | bash
```

```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.ps1 | iex
```

安装脚本把 home 放在 `~/.xlings`（Windows 为 `%USERPROFILE%\.xlings`），并把它的 `bin/` 加入 shell 的 PATH。
机器上的其他东西都不变。没有人能回答的地方（CI、智能体的 shell）同一行也能用：没有终端时不提问，直接安装。
Windows 的安装脚本在 Windows PowerShell 5.1（`powershell.exe`）与 PowerShell 7（`pwsh`）下都能运行。
来源上没有这个发布时报告为找不到；来源连不上时写出所访问的地址与请求自己的错误。

在中国大陆，镜像设置让下载走 GitCode 而不是 GitHub：

```bash
xlings config --mirror CN
```

## 第一个包

```bash
xlings install mcpp luban node    # the latest
xlings install node@20            # an older version, beside it
xlings use node@20                # which version is active
xlings search gcc                 # what the indexes offer
xlings list                       # what is installed here
xlings remove node@20             # uninstall
```

不写版本时安装索引提供的最新版。各平台命令相同；没有为你的机器构建的包，在下载之前就会被拒绝。

## 常见任务

| 任务 | 做法 |
|---|---|
| 同一个工具的多个版本 | `xlings install gcc@16 gcc@11`，然后 `xlings use`（[03](03-packages-and-versions.md)） |
| 项目自己的工具链 | 在项目里放 `xlings.toml`，然后 `xlings install`（[04](04-projects.md)） |
| 给 agent 的隔离 SubOS | `xlings subos new agent-ws --sandbox=private`（[10](10-subos.md)） |
| 在里面运行一条命令 | `xlings subos exec agent-ws -- python run.py` |
| 一整个 Linux 环境、镜像或机器 | `luban new box`（[Luban](https://github.com/luban-os/luban/blob/main/docs/zh/README.md)） |
| 升级 xlings | `xlings self update`（[06](06-self-management.md)） |
| 出了问题 | `xlings self doctor`，然后 `xlings self doctor --fix` |

## 接下来

- [场景](02-scenarios.md) —— 每类工作用到什么
- [包与版本](03-packages-and-versions.md)
- [SubOS](10-subos.md) 与 [Luban](https://github.com/luban-os/luban/blob/main/docs/zh/README.md)
- [命令参考](../generated/command-reference.md)
