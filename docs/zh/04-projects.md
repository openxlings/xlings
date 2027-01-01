# 项目

[English](../04-projects.md) | **简体中文**

一个项目是一个 SubOS：它声明的工具链装进项目自己的一层。项目没有声明的，由 shell 所在的 SubOS 给出，并且被标出来。

## 思路

```mermaid
graph TD
    A[the shell's SubOS] -.->|programs the file does not name| B[project A]
    B --> E[gcc 16.1.0 + xmake 3.0.7]
    G[xlings.toml + xlings.lock] --> B
```

有 `xlings.toml` 的目录是项目根。在其中（或其子目录里）xlings 使用项目的 SubOS；离开后使用 shell 所在的。

## `xlings.toml`

```toml
[dependencies]
xmake = "3.0.7"
gcc   = "^16"
llvm  = { macosx = "20.1.7", windows = "19.1.0" }
```

多数项目只有 `[dependencies]`。包是一个裸名（`gcc`），或用引号写的 `"index:name"`（另一个索引的包）；值是一个版本、
一个范围（`"16"`、`"^16.1"`、`">=16 <17"`），或按平台给出的这些（`linux`、`macosx`、`windows`、`default`；其他平台跳过）。

| 表 | 含义 |
|---|---|
| `[subos]` | 项目的名字（已发布的 SubOS 还有版本与描述），以及包从哪些平台取（见下） |
| `[dependencies]` | 项目使用的包及其版本 |
| `[envs]` | 项目的每个程序都得到的变量 |
| `[policy]` | 项目的边界：网络、挂载、授权（见下） |
| `[runners]`、`[bindings]` | 程序格式如何启动，以及一个版本如何与它依赖的绑定 |
| `[[index]]` | 项目自己的配方来源 |

全部的表与键见 [`xlings.toml` 规范](../specs/xlings-toml.md)。这个 xlings 不认识的表或键会让作用在这个项目上的命令停下，
并指出那一行和最近的合法名字：从不忽略。个人设置（`mirror`、`lang`、`theme`、`icons`）不属于项目：它们是 home 的文件里的 `[xlings]`。

## 包从哪些平台取（2027.1.2.1+）

```toml
[subos]
platforms = ["openkal", "host"]

[dependencies]
jq   = "1.8.1"
llvm = { version = "23.1", platform = "host" }
```

`platforms` 是取包的顺序：这里先取包的 openkal 镜像，没有时取系统自己的发行。不写时系统自己的在前。`host` 就是所在的系统，
因此同一份文件在每个系统上都成立。版本旁边的 `platform` 是要求：这个包只从那里取；`xlings install llvm --platform host`
写出的就是这种形式。锁文件记录每个包取自哪个平台；一台机器锁定的镜像，在同一处理器的其他系统上就是同一个文件。改变顺序只影响
重新解析的包；已经锁定的包用 `xlings install <package> --platform <platform>` 换平台。

## `install` 即添加，`xlings.lock` 记录解析

```bash
xlings install gcc          # installs gcc and writes  gcc = "16.1.0"  into xlings.toml
xlings install cmake@^4     # writes  cmake = "^4"
xlings remove cmake         # takes the entry out of xlings.toml
```

`install` 把给它的包声明进它作用的 SubOS：在项目里是项目的文件；加 `-g` 是 shell 所在的 home SubOS 的；加 `--subos <name>` 是那一个的。
只写命令里点名的包：它们需要的包记在旁边的 `xlings.lock` 里，那里有项目解析出的每一项的精确版本、索引与归档校验和。两个文件一起提交。
文件的其余部分保持你写的样子，注释与顺序都在。`--no-declare` 只安装，两个文件都不写。

```bash
xlings install              # installs what xlings.toml declares, the versions xlings.lock keeps
xlings install --locked     # CI: refuses if the lock does not satisfy the file; resolves nothing again
xlings update gcc           # moves gcc to the newest version its constraint admits, and rewrites the lock
```

`update` 不改写项目的文件。文件声明的是一个确切版本（`gcc = "16.1.0"`）而索引中有更新的版本时，`update` 给出声明它的命令
`xlings install gcc@<version>`。在项目之外，个人环境的声明属于使用者自己：`update` 把包更新到最新版本，并写进
`~/.xlings/subos/<name>/xlings.toml`。

命令做了什么在末尾说一次：`✓ 1 package(s) installed in project app`，接着是 `declared in project app`。agent 得到的是同样的字段（其中写明文件）：
`scope:`、`declared:`、`locked:`。

## 项目解析什么

文件声明的，来自项目，不管 shell 的 SubOS 有什么。它没有声明的程序，从 shell 所在的 SubOS、再到 home 的默认 SubOS 解析，
`xlings info <程序>` 会说明这一点（`ambient`）。这样你的编辑器与 `git` 在每个项目里都照常可用。文件声明了 `[policy]`、
在进入的 SubOS 里、以及 `XLINGS_CLOSED=1`（CI 用）时，这条回退关闭：项目没有声明的程序是 `scope.not_in_subos`，并给出声明它的两种做法。

项目里运行的是项目声明的版本：在项目里 `xlings use` 另一个版本会被拒绝（`xvm.pinned_by_declaration`：
`xlings install <包>@<版本>` 改声明；或 `-g` 作用于 shell 所在的 SubOS），声明了而没装的版本不会让别的版本顶替（`xlings install` 装上它）。

## 创建并进入项目

```bash
xlings subos new --project   # writes xlings.toml here; `xlings install <package>` fills it
xlings subos use             # a shell in the project's SubOS: (app) before the prompt
```

`subos new --project [目录]` 把目录变成项目，已经是项目的目录保持原样。在项目里不带名字的 `subos use` 启动一个 shell：
PATH 以项目的程序为先，不从 shell 的 SubOS 里取任何东西；提示符是 `[app]` 而不是 `(app)` 时它是沙箱。
`xlings subos info` 说明一个目录里的命令作用于哪个 SubOS。

## 并列的 SubOS

一个项目可以有不止一个 SubOS：`xlings.toml` 是默认的，同目录的 `xlings.<name>.toml` 是另一个。变体建立在默认的之上，
所以只写不同的部分：

```toml
# xlings.ci.toml: everything xlings.toml declares, and the test tools
[subos]
name = "app-ci"

[dependencies]
pytest = "8"
gcc    = ">=16.1"        # held together with xlings.toml's "^16": ">=16.1 <17"
```

```bash
xlings subos new ci --project        # writes xlings.ci.toml, built on xlings.toml
xlings install --subos ci pytest     # into xlings.ci.toml and xlings.ci.lock
xlings subos use ci                  # a shell in it: (app-ci) before the prompt
```

文件用 `[dependencies]` 下的 `name = { path = "<文件>" }` 说明它建立在什么之上（同目录的文件）：这会取代默认的；
`[subos] standalone = true` 则不建立在任何东西之上。被建立其上的 SubOS 贡献它的包、变量、runner、绑定和索引；身份与
`[policy]` 是文件自己的。同一个包上的每一条约束必须同时成立；没有版本能满足时（一个文件写 `demo` 为 `"1.0.0"`，
另一个写 `"2.0.0"`），这个 SubOS 停下并点出两处的行（`env.dependency_conflict`），默认的和其他变体照常。SubOS 的锁是
自己的文件 `xlings.ci.lock`，从它所建立其上者的锁里的版本出发。一个项目的 SubOS 共用它的存储，一个包在磁盘上只有一份；
`subos list` 列出它们，`subos info ci` 说明它建立在哪些文件之上。[条款 XT-40 到 XT-47](../specs/xlings-toml.md)。

## 边界

项目写了 `[policy]`，它运行的每个程序都在隔离中启动（Linux）：

```toml
[policy]
extends = "private"                 # a preset: dev, private, locked
net     = "none"                    # host, nat, none, proxy
mounts  = [".:rw", "${home}/Android/Sdk:ro"]
grants  = ["gpu"]                   # within what the preset allows
```

它的程序看到系统的程序与 xlings home（只读）、自己的 `/home` 与 `/tmp`，以及点名的路径；项目的 `.xlings/` 对它们只读。
预设不允许的授权会被拒绝（`env.grant_not_allowed`）。与 `[envs]` 相同，它在 `xlings install` 时生效。机器上没有能强制它的后端时
（无法建立沙箱的 Linux，或在 macOS 与 Windows 上）程序不启动（`env.isolation_unavailable`），从不不隔离地运行。home SubOS 的
`subos/<name>/xlings.toml` 用同样的方式声明它。

## 有 `.xlings.json` 的项目

为更早的 xlings 写的项目里有人写的 `.xlings.json`。它照旧可用。第一个写项目的命令（`install`、`use`、`remove`）从它写出 `xlings.toml`，
用一行说明，并把项目的状态移到 `.xlings/` 里它的位置。此后不再读 `.xlings.json`；等项目里没有人再用更早的 xlings 时删掉它（更早的 xlings 不认识 `xlings.toml`）。
`xlings.toml` 里没有位置的键（个人设置、`projectScope`）不会被转换，并会被点名。

## 常见用法

- **两个项目，两个编译器** — 一个用 gcc 14，一个用 gcc 16，并排。
- **团队** — `xlings.toml` 与 `xlings.lock` 纳入版本控制；克隆后 `xlings install`，每个人得到同样的版本。
- **CI** — `xlings install --locked` 用开发者构建时的那一套版本构建。
