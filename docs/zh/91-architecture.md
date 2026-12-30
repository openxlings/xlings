# 架构

[English](../91-architecture.md) | **简体中文**

xlings 是一个用 C++23 模块写成的静态二进制。本章是它的地图：由哪些包构成、东西放在哪里、安装和 SubOS 在内部怎样工作。

## 包

```text
modules/            linked into xlings, one per responsibility
  i18n/             xlings' words over base's i18n
  runtime/          the event model of a running operation: events, streams, capabilities, tasks
  ui/               the terminal's primitives, the renderers, the theme, xlings' catalogues
  home/             the home: its format (layout, steps) and its payload store (GC roots, the retained ledger)
  subos/            the SubOS over base's SubOS subsystem: user data, graphics
libxlings/          libxlings: the package manager as a library -- core (config, xim, xvm, xself, subos, view), the command tree, compat,
                    and its public modules (libxlings/src/libxlings/: what a program importing the library may use)
src/                the xlings binary's sources: the command line, the machine interface (interface A), the entry
apps/door/          the host door an xlings image starts
```

xlings 与 Luban OS 都用的是 [base](https://github.com/luban-os/base)（模块 `luban.*`，按 git 依赖）：平台层
（`luban.platform`：全部系统头文件与系统调用）、SubOS 子系统（`luban.subos.*`：实例的模型、根的格式、沙箱的描述与工具表、
轻量环境的 kit——意图、后端、选择器、唯一的启动——会话、镜像、载体——local、wsl2、vz）、宿主之门，以及各库（sha、okelf、http、runtime、guard、journal、climodel、i18n、
diag、testkit）。[Luban OS](https://github.com/luban-os/luban) 运行 xlings，不链接进它。

各层只向下依赖：`modules/` 从不使用 libxlings，libxlings 从不使用二进制的模块；任何代码都不 import Luban OS。平台用 `if constexpr` 选择，所以每次构建都会编译每个
分支。这些是构建规则（`tools/lint_*.sh`），不是约定。

库的契约是它的公开模块 `libxlings.*`（`libxlings/src/libxlings`），其余模块都是内部的。[libxlings](../specs/libxlings.md) 说明接口，
[接口清单](../generated/libxlings-interface.md)列出每个导出的名字。

## 术语与分层

| 术语 | 含义 |
|---|---|
| Luban OS | 生态与系统概念：环境、系统、机器、镜像、桌面 |
| luban | Luban OS 中管理系统的命令（`luban new`、`enter`、`run`、`rollback`、`export`、`boot`） |
| base | Luban OS 的地基：SubOS 子系统及其服务、平台层、宿主门、公共库 |
| xlings | 通用多版本包管理器，以及 `xlings subos`：base 的 SubOS 服务在视图上的前端 |

一个 SubOS 由三部分构成，每部分只有一个拥有者：**内容**（包、版本、变量及其世代）属于 xlings；
**视图**（内容如何出现在进程眼前：shim 的 `overlay`，或一个根）属于 base；**系统**（种类为 `rootfs` 的 SubOS，
及其生命周期与策略）属于 luban。

```text
luban ----- package operations: interface A, a program it runs -----> xlings
  |                                                                    |
  +------------------------ links ------> base <------ links ----------+
         SubOS service, kit, sessions, roots, carriers, platform, libraries
```

SubOS 服务是子系统的动词（`luban.subos.service`）：`xlings subos` 与 `luban` 是它的两个前端，因此
同一个实例无论由谁创建，行为一致。服务需要包管理器做的事（安装、移除、选择版本、恢复某一代）只经
一个端口 `ContentPort`：xlings 在进程内实现，luban 经接口 A 实现。根由改动其内容的程序在进程内呈现；
拥有者文件指名了呈现者的实例（接口 B）是为 base 不认识的视图留下的扩展点。写同一个实例的程序先取它的锁。

## 数据布局

```mermaid
graph LR
    subgraph "~/.xlings (XLINGS_HOME)"
        CFG[".xlings.json -- the home's configuration"]
        BIN["bin/xlings -- the entry"]
        subgraph data
            XPKGS["xpkgs/ -- payloads, shared"]
            INDEX["xim-pkgindex/ -- indexes"]
        end
        subgraph subos
            DEF["default/"]
            USR["&lt;name&gt;/"]
        end
        CONF["config/subos/&lt;name&gt;/ -- policy, instance"]
        LOGS["logs/ -- audit, destructive, elevation, hooks"]
    end
    XPKGS -->|view| DEF
    XPKGS -->|view| USR
```

## 安装一个包

```mermaid
sequenceDiagram
    participant U as user or agent
    participant R as resolver
    participant D as downloader
    participant I as installer
    participant V as xvm
    U->>R: xlings install gcc@16
    R->>R: the dependency graph, in order
    R->>D: what to fetch
    D->>D: parallel downloads, sha256 checked, failures attributed
    D->>I: archives
    I->>I: by type (package, script, subos); extract; install hook
    I->>V: register versions and programs; configure once per scope
    V->>U: done
```

配方的钩子在一个常驻 Lua worker 里运行；Linux 上有强边界时，只有目标 payload、scratch 和该钩子的日志可写。
每个钩子执行的命令写到 `<home>/logs/hooks/<pkg>.<hook>.log`。

## 版本：数据库、workspace、shim

| | |
|---|---|
| 版本数据库 | 每个目标（程序或库）：已注册的版本、路径、同一发布组成员之间的绑定 |
| workspace | 按作用域（项目 > SubOS > 全局）：每个目标的活跃版本，以及那里装了什么 |
| shim | `bin/<program>` 是指向 xlings 的链接（Windows home 中为 `<program>.exe`）；以某个程序名运行时（取整个名字：`ld.mold` 不是 `ld`），它查到活跃版本并从 payload 运行它 |

在某个作用域里没有安装的版本，在那里不可见，即使数据库知道它。shim 表是只有一个写入者的派生表，每次 install、use、remove 时由 workspace 重建。

## SubOS：内容、视图、承载

| | |
|---|---|
| 内容 | workspace、home、策略（`config/subos/<name>/policy.json`，在实例之外） |
| 视图 | 进程怎样看到它：PATH 叠加；沙箱（策略 → intent → 后端的 argv）；根（`/usr` 是一代链接）；机器（stage-0） |
| 承载 | 它在哪里运行：本机、这个 home 专属的 WSL2 发行版、虚拟机 |

沙箱里 xlings 在本地读，把写操作（`install`、`remove`、`update`）交给外面的 broker，由同一份策略判定。
会话在沙箱外被托管；审计写在沙箱看不到的地方。

能对一个 SubOS 做什么由一张表决定（`roles::check(op, kind, role)`）：正在运行的宿主不能删除，启动项不能删除，视图没有可导出的根。

## 代码地图

| 位置 | 内容 |
|---|---|
| `modules/subos/src/` | `model/`（用户数据）、`sandbox/`（graphics、gpu）——实例的其余部分是 base 的 `luban.subos`（spec、caps、工具表、network、kit 及其意图、后端与平台矩阵、根的代与库缓存、会话） |
| `libxlings/src/core/subos/` | `subos` 命令：生命周期、承载路由、exec、config、审计、`root/`（投影、rollback、boot、export、pack） |
| `libxlings/src/core/xim/` | 解析器、下载器、安装器、目录、索引 |
| `libxlings/src/core/state/` | 家目录装有什么：发布的记录、SubOS 的选择、较早客户端读取的形式（[release records](../specs/release-records.md)） |
| `libxlings/src/core/xvm/` | 版本数据库、workspace、shim |
| `libxlings/src/core/xself/` | 自安装、升级、体检 |
| `tests/ledgers/` | 每项行为的需求，一行一个（mtest 的 ledger）；用例用 `clause{"ID"}` 满足它 |

## 原则

1. **一个二进制**——没有运行时依赖；Linux 发布版是静态的。
2. **同一个 store 上的版本视图**——N 个 SubOS，每个 payload 一份。
3. **派生表只有一个写入者**——shim 表、代、store 的根。
4. **读不出不等于空**——读不出的文件会阻止删除，而不是被当成"什么都没有"。
5. **用户数据只由用户删除**——SubOS 的 home，经询问和确认，并有记录。
6. **一切外部的东西来自索引**——或者来自操作系统本身（[51](51-supported-platforms.md)）。
