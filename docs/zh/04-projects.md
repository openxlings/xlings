# 项目

[English](../04-projects.md) | **简体中文**

一个项目有自己的环境：它声明的工具链装进项目自己的一层，叠在它声明的 base 之上。

## 思路

```mermaid
graph TD
    A[the shell's SubOS] -->|base not written| B[project A]
    C[SubOS develop] -->|base = develop| D[project B]
    B --> E[gcc 16.1.0 + xmake 3.0.7]
    D --> F[llvm 20.1.7 + xmake 3.0.5]
```

有 `xlings.toml` 的目录是项目根。在其中（或其子目录里）xlings 使用项目的环境；离开后使用 shell 所在的。

## `xlings.toml`

```toml
# The tools this project uses
base = "develop"        # not written: the SubOS the shell is in; "none": only this file

[workspace]
xmake = "3.0.7"
gcc   = { linux = "16.1.0" }
llvm  = { macosx = "20.1.7", windows = "19.1.0" }
```

| 字段 | 含义 |
|---|---|
| `[workspace]` | 项目使用的包及其版本 |
| `pkg = "ver"` | 所有平台同一版本 |
| `pkg = { linux = "ver", … }` | 按平台指定版本（`linux`、`macosx`、`windows`，以及 `default`）；其他平台跳过 |
| `base`（可选） | 项目叠在什么上：不写，shell 所在的 SubOS；`"none"`，什么都不叠；`"<name>"`，home 里的那个 SubOS |

这个文件是人写的：纳入版本控制，命令从不写它。命令写的（选择、安装记录）在 `.xlings/` 里。全部字段见
[`xlings.toml` 规范](../specs/xlings-toml.md)。这个 xlings 不认识的键或段会让作用在这个项目上的命令停下，并指出
那一行：从不忽略。

## 项目叠在什么上

| `base` | 项目下面是 | 用途 |
|---|---|---|
| 不写 | shell 所在的 SubOS | 常见情况：项目的工具叠在你的之上 |
| `"none"` | 什么都没有 | 只有项目声明的 |
| `"<name>"` | home 里的 SubOS `<name>`，不管 shell 在哪个 | 几个项目共用的一套工具链 |

项目里运行的是项目声明的版本：在项目里 `xlings use` 另一个版本会被拒绝（`xvm.pinned_by_declaration`：改
`xlings.toml` 再 `xlings install`；或者用 `-g` 作用在 shell 所在的 SubOS），声明了而还没安装的版本不会有别的版本
代替它运行（`xlings install` 把它装好）。

base 只被读：在项目里安装，装进项目自己那一层；两个项目以同一个环境为 base 时互不影响。要装进 home 的某个
SubOS，用 `--subos <name>` 或 `-g`。

## 工作流

在项目根写 `xlings.toml`：

```toml
[workspace]
xmake = "3.0.7"
gcc   = { linux = "16.1.0" }
```

然后：

```bash
xlings install      # installs what the project declares
xmake build         # the project's toolchain is on PATH here
```

## 隔离

项目写了 `[isolation]` 时，它运行的每个程序都在隔离中启动（Linux）：

```toml
[isolation]
network = false          # default true
write   = ["."]          # default: the project's directory
read    = ["${home}/Android/Sdk"]
```

程序只读地看到系统的程序与 xlings home，有自己的 `/home` 与 `/tmp`，以及所列的路径；项目的 `.xlings/`
对它只读。与 `[vars]` 相同，它在 `xlings install` 时生效。机器上没有能强制它的后端时（没有可用的 bwrap，或在
macOS、Windows 上），程序不启动（`env.isolation_unavailable`），不会不加隔离地运行。home 的环境在
`subos/<name>/xlings.toml` 里以同样的写法声明。

## 有 `.xlings.json` 的项目

为更早的 xlings 写的项目里有人写的 `.xlings.json`。它照旧可用（`"subos": "<n>"` 读作 `base = "none"`）。第一次
写这个项目的命令（`install`、`use`、`remove`）由它写出 `xlings.toml`，说一行，并把项目的状态移到 `.xlings/` 里
它的位置。之后 `.xlings.json` 不再被读；项目里没有人再用更早的 xlings 之后可以删掉它（更早的 xlings 不认识
`xlings.toml`）。`xlings.toml` 里没有对应位置的键不转换，并被点名。

## 常见用法

- **两个项目，两个编译器**——一个用 gcc 14，一个用 gcc 16，并存。
- **团队**——`xlings.toml` 纳入版本控制；克隆后 `xlings install`，每个人得到相同的版本。
- **CI**——流水线用同一个文件，构建所用的就是开发者所用的。
