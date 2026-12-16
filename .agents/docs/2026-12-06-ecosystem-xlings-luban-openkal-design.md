# 生态级设计：mcpp × openkal × xlings × Luban OS —— 职责划分、仓库拆分、通用的程序格式与运行器、openkal 格式分发

> 已被 `2026-12-11-ecosystem-unified-design.md` 取代（那份文档沿用本文的正文与章号，附录 B 是对照）。

- 日期：2026-12-06。状态：**设计已确认，实施未开始**（§20 的 R1 到 R10 已按建议确认；§21 是实施计划与任务依赖；
  附录 A 是多视角自我 review 及其对正文的修订；本文不含代码改动）。
- 范围：`openxlings/xlings`、`openxlings/libxpkg`、`openxlings/xim-pkgindex`、`luban-os/*`（两个新仓库、一个子索引、
  `luban-os-ci`）、`mcpp-community/mcpp`，以及按缺口向 `mcpplibs/{openkal,openkal-image,os,mtest}` 提的改动。
- 约束（已确认）：
  - Luban 是建在 openkal 体系上的用户态操作系统；xlings 是包管理器，只带"版本视图"这一种轻量环境。
  - xlings 这一轮就以 openkal 格式分发。
  - 通用设计：默认在生态内闭环（openkal），但格式与运行器不写死，可以选择、可以配置。
  - 每个仓库尽量一个 PR，用 commit 做 checkpoint；架构上不留过渡方案，不拆到以后。
- 依据：xlings `main`（aff3a679）的代码阅读与计数；openkal 0.26.1 的 `SPEC.md` 与 `SURFACE.txt`；openkal-image 的
  说明；一个已发布的 openkal 包（gitany 2026.12.4.1）在一台 Linux 开发机上的实测（§2.4）。
- 取代：`2026-10-20-luban-os-wuxian-workspaces-and-polish-design.md` §16（Luban 依赖 xlings 的基础模块）中的依赖方向；
  `2026-10-09-subos-architecture-design-part3.md` §4.3 的"本轮不接入 openkal"。两者的模型（内容 × 视图 × 承载、
  `Ports`、Intent）保留并在这里走到底。

## 0. 一句话与文档地图

**xlings 决定一个环境里有什么；Luban 决定环境是什么、怎么运行；openkal 规定程序从环境收到什么。三者之间只有写成
规范的接口，默认实现在生态内，每一处都可以换。**

| 问题 | 唯一回答者 | 章节 |
|---|---|---|
| 一个作用域里有哪些包、哪些版本 | xlings（xim、xvm、store） | §4、§5 |
| 进程怎样看到这些内容（沙箱、根、机器），谁可以做什么 | Luban（环境的实现） | §5、§12 |
| 两边怎样往来 | opensubos 规范的四个接口 | §6 |
| 一个可启动的文件由谁来启动 | 格式与运行器表（通用，默认 openkal） | §7 |
| 一条命令怎样到达真正的程序 | 入口、分发镜像、shim 表 | §8 |
| 程序怎样接触操作系统 | openkal（经 `mcpplibs.os`）；它不定义的经宿主之门 | §9 |
| 代码放在哪个仓库、叫什么 | §13 的表 | §13 |
| 谁先合、怎样联调 | §17 | §17 |
| 先做什么、什么依赖什么 | §21 的任务表 | §21 |

## 1. 目标与不做

### 1.1 目标

1. **职责清楚**：xlings 回到包管理；隔离、根、机器归 Luban；两边通过规范往来，谁也不导入对方的实现。
2. **地基是 openkal**：自己写的程序是 ok 镜像，一个架构一份字节，在 Linux、macOS、Windows 上相同。
3. **通用而有默认**：程序格式与运行器是一张表。`native` 与 `ok` 是内置的两行，其余由索引里的包声明；默认值让生态内
   的软件不用写任何声明，需要时可以按包、按作用域指定。
4. **无感升级**：旧客户端 `self update` 之后直接可用；旧 home 向前迁移一次、幂等、有记录；旧 home 里已有的 Luban
   系统照常工作。
5. **构建一次**：镜像在 Linux 上构建一次（两个架构），其余系统只运行测试。
6. **测试一套**：三个仓库都用 mtest（库、引擎、需求台账）。

### 1.2 不做

- 不把第三方软件（gcc、node、Qt）变成镜像：它们是各平台的原生格式，由 `native` 这一行服务。
- 不把必须用内核专有接口的程序做成镜像：`luban-init`（机器的第一个进程）、沙箱与机器的本机后端、Luban OS 应用、
  xdesk 与 `xlings-gui`（图形栈）。它们是原生程序，但可移植的部分同样写在 openkal 上；所以 xlings 与 Luban 的库
  都要能按两种方式构建（镜像，以及把 openkal 的实现链接进去的原生程序）。
- 不定义 openkal 之外的新内核接口：openkal 不定义的（权限与所有者、身份、挂载、伪终端）留在宿主之门（§9），
  需要进规范的按上游的方式提案。
- 不在本轮实现 `native`、`ok` 之外的格式的运行器；机制用一个测试用的第三种格式验证（§7.6）。

## 2. 事实

### 2.1 规模（行数，`.cppm`/`.cpp`/`.hpp`）

| 位置 | 行数 | 说明 |
|---|---|---|
| `src/core/xim`、`xvm`、`xself` | 26 890、13 028、12 123 | 包管理、版本与 shim、自身的安装升级 |
| `src/core/subos` | 13 472 | SubOS 的胶合层：34 个文件里只有 4 个小文件不导入 `xim`/`xvm`/`xself`/`config` |
| `modules/subos`、`confine`、`carrier`、`image` | 11 226、1 348、1 106、987 | 不导入 `src/`；`modules/subos` 只有 `rootfs.cpp` 一处导入 `xlings.store` |
| `modules/platform` | 9 936 | process 2 785、os 2 193、isolation 1 571、net 975、fs 701 |
| `luban/` 源码 | 约 55 600 | specs 3 717、kits 7 156、services 3 801、xdesk 19 339、os 13 883、host 7 709；29 个包 |
| 测试 | xlings：unit 43 217、e2e 14 581（388 个文件）；Luban：12 603（43 个文件） | subos、root、carrier 相关约 18 000 行 |

### 2.2 现在的依赖

- **Luban 依赖 xlings**：`luban/os` 与 `luban/host` 导入 28 个 `xlings.*` 模块（基础库与共有格式），另有 4 个记在
  `luban/DEPENDENCIES.toml` 的 `[migrating]` 里（`subos.policy`、`policy_store`、`session`、`store`）。specs、kits、
  services、xdesk 的 22 个包不导入任何 `xlings.*`。
- **xlings 依赖 Luban**：链接上只有 `modules/i18n` 依赖 `luban/kits/i18n`；`tests/unit` 有 3 个文件导入 `luban.*`；
  运行时上 xlings 的归档带 `luban`、`luban-init`、`xbus`。
- **环境现在归 xlings**：`luban` 通过 `Port` 调 `xlings subos exec`、`subos config` 与 `install_packages`、
  `search_packages`、`package_info`、`subos_exec`、`subos_env`；实例、策略、会话、根的世代都由 xlings 持有。
- **接缝已经存在**：`roles.cppm` 在实例创建时声明 `kind`（`view` 或 `rootfs`）；`src/core/subos/root/root.cppm` 把 xvm
  的条目变成 `rootfs::Inputs`，由 `sync_shim_tables` 调用——视图的 shim 和根的世代走同一条路。`ports.cppm` 已经
  让 SubOS 核心"收到而不是导入"它需要的 xlings 能力。

### 2.3 共改（2026-10-12 以来 main 上 64 个提交）

- 实质改动 Luban 的 9 个提交，每个都同时改了 `src/` 或 `modules/`；11 月以来没有实质的 Luban 提交。
- Luban 内部 12 个实质提交：8 个同时改 specs/kits/services 与 `os`，6 个同时改 xdesk 与 `os`，没有一个只改其中一块。
- 29 个提交碰了要离开 xlings 的模块，其中 25 个同时改包管理代码；只看 11 月以来是 22 个里的 8 个与 5 个。
- 结论：Luban 内部一起变，不按种类拆；xlings 约四分之一的提交会跨到共用仓库，跨仓库开发必须便宜（V8）。

### 2.4 openkal 与 ok 格式

- `.oke` 是可执行镜像，`.okso` 是被别的镜像加载的库镜像（规范第 12 章）；okb 是装着各架构镜像的 ZIP（openkal-image
  定义）。镜像只能导入 `kal_*` 与其他镜像导出的名字，C 库与系统自己的名字被拒绝。
- 内核只执行自己的格式，所以镜像由运行器（`okrun`）启动，或由携带它的本机程序启动。
- 一个镜像启动另一个镜像文件时，由启动者的运行器接手（openkal-image 0.7.1 起），等价于
  `okrun --argv0=<名字> -- <镜像> <参数>`。把镜像装在自己身体里、又不指明装载器的本机程序，不能替别的镜像装载。
- openkal 有：文件、符号链接（`kal_fs_link_create`）、硬链接（按卷回答能否）、可执行位、文件锁、进程与作业、网络与
  本地端点、终端。没有、也明确不定义：文件权限与所有者（规范第 11 章第 6 条）、身份、挂载；伪终端没有。
  没有"把自己替换成另一个程序"的操作，只有启动加等待。
- 实测（一台 Linux 开发机，各 30 到 50 次的平均）：

| 运行方式 | 耗时 |
|---|---|
| `/bin/true` | 0.5 ms |
| `okrun gitany.oke --version`（直接指定） | 1.6 ms |
| 包里的 sh 启动脚本（运行器直接可达） | 3.9 ms |
| 原生的 `xlings --version` | 6.9 ms |
| 经 xlings 的 shim 调用 `okrun --version` | 约 115 ms（原因未查，V4） |

- 已有的发布模型（gitany、mcpp-ide、mcppls）：一个 Linux job 构建两个架构的镜像，
  `mcpp pack --target openkal --pkg-format tar,okb`，一个包对所有系统与架构是同一个 sha256；`mcpp-package.json` 里
  `launch.entry` 按架构给出镜像，`launch.runner` 是一条命令模板（`["okrun", "{}"]`）；配方靠 `deps = {"xim:okrun"}`
  拿到运行器，运行时从 PATH 上找它。
- 已有的系统层库：`mcpplibs.os`（建在 openkal 上：进程、文件、环境、终端、约定目录、本地 IPC、编译期平台常量）。

## 3. 原则

1. **一个问题一个回答者**（沿用）。本文新增的回答者：运行器的解析（§7.4）、宿主之门（§9.3）、入口（§8.1）。
2. **向下用库，向上走协议**。xlings 链接共用的规范与 kit；Luban OS 通过协议调 xlings；反过来 xlings 通过协议把内容
   交给环境的拥有者。任何一边都能被另一个实现替换。
3. **默认闭环，处处可选**。每一处"由谁来做"都是一张表里的一行：内置的默认行服务生态内的软件，包与配置可以加行、
   换行。代码里不出现 `okrun`、`luban` 这样的名字作为分支条件。
4. **镜像的链接器就是边界的 lint**。能放进 xlings 镜像的只有 `kal_*` 之上的代码；放不进去的要么属于 Luban 的原生
   部件，要么经宿主之门。
5. **`use` 只决定 PATH 上的名字**。一个包运行时依赖的东西（装载器、运行器、运行时），在安装时绑定到 store 里的
   具体版本。
6. **格式向前走**（沿用）：读的一方容忍上一版布局；迁移步骤一次、幂等、有记录；`layout` 只在旧客户端会撤销新状态
   时上升。两个程序共读的每个格式都写在规范里，带版本。
7. **不留过渡方案**：没有双份产物、没有"先搬后改名"、没有随归档捎带的 Luban。迁移步骤不是过渡方案，它是格式规则
   的一部分。

## 4. 分层与职责

```
┌ 产品 ────────────────────────────────────────────────────────────────┐
│ Luban OS：环境的实现（策略、会话与 broker、根、镜像文件、机器）、       │
│           luban 命令与服务、Luban OS 应用、xdesk、xbus                │
└──────────────▲───────────────────────────────┬──────────────────────┘
        接口 A │ 装包、查询（协议）              │ 接口 B、C（协议）
┌──────────────┴───────────────────────────────▼──────────────────────┐
│ xlings：索引、解析、store、安装与钩子、版本视图与 shim、                │
│         格式与运行器表、自身的安装升级                                  │
└──────────────▲──────────────────────────────────────────────────────┘
               │ 链接（按版本）
┌──────────────┴──────────────────────────────────────────────────────┐
│ 共用仓库（luban-os）：规范 opensubos、opencaps；                       │
│   kit：subos（共用模型）、confine、hostdoor、journal、guard、          │
│        climodel、i18nkit                                              │
└──────────────▲──────────────────────────────────────────────────────┘
               │
┌──────────────┴──────────────────────────────────────────────────────┐
│ mcpp 生态：mcpp（构建、打包、emit xpkg）、mcpplibs.os、mtest、         │
│           cmdline、xpkg、tinyhttps、nlohmann.json ……                  │
├──────────────────────────────────────────────────────────────────────┤
│ openkal：规范、各系统的实现、openkal-musl、C++ 运行时、               │
│          openkal-platform、openkal-image（okld、okrun、okb）          │
└──────────────────────────────────────────────────────────────────────┘
```

| 层 | 负责 | 不负责 |
|---|---|---|
| openkal | 程序从环境收到什么；镜像格式；装载 | 隔离的强制、权限、身份 |
| mcpp 生态 | 构建与打包；系统层库；测试系统 | 安装到用户的机器上 |
| 共用仓库 | 两边都链接的规范声明与 kit | 包、机器、任何产品 |
| xlings | 包从索引到 store 到一个作用域；名字到程序 | 沙箱、根、机器的生命周期 |
| Luban OS | 环境、系统、机器、桌面 | 包的解析与获取（它请 xlings 做） |

## 5. SubOS 模型：三个维度上的一条线

沿用第三部分的模型，把"承载"改名（它与 openkal 里"携带镜像的本机程序"是同一个英文词）：

| 维度 | 取值 | 归 xlings | 归 Luban |
|---|---|---|---|
| 内容 | workspace、策略、身份、用户数据 | workspace（哪些包、哪些版本）、store | 策略、身份、环境里的用户数据 |
| 视图 | `overlay`、`sandbox`、`root`、`machine` | `overlay` | `sandbox`、`root`、`machine` |
| 内核（原"承载"） | 本机、`wsl2`、`vz`、`native` | 本机 | `wsl2`、`vz`、`native` |

- **SubOS 仍是唯一的名词**，它是共用模型的名字，也是规范的名字（opensubos）。xlings 实现它的 overlay 这一级，
  Luban 实现其余各级。面向用户：xlings 说"环境"，Luban 说"系统"与"机器"。
- **xlings 的"轻量环境"**：全局、每个项目各一份的版本视图；以及跑配方钩子用的沙箱（§10），后者不是给用户的功能。
- **Windows、macOS 上的 Linux 内容**需要另一个内核，属于 Luban；xlings 在这些系统上管理它们自己格式的包与 ok 镜像。
- **不变量**（沿用 VIEW-CARRIER-EQ，改名 VIEW-KERNEL-EQ）：同一份内容声明在每一种内核上得到相同的 root 视图。
  现在它是规范的符合性用例。

## 6. 接口与 opensubos 规范

### 6.1 四个接口

| 接口 | 方向 | 内容 | 现状 |
|---|---|---|---|
| A 包 | 环境的拥有者调 xlings | 把一份计划装进一个作用域；移除；查询；预演；取作用域的内容表 | 已有（`xlings interface`、NDJSON 事件）；补"内容表"与以作用域为参数 |
| B 呈现 | xlings 交给作用域的拥有者 | 作用域的内容变了：一张版本化的"逻辑路径到 payload"的表，请拥有者把它变成进程看到的样子 | 现在在进程内（`sync_shim_tables` 调根的适配层） |
| C 代办 | 环境里的 xlings 调外面 | 自己写不了的操作，连同它的 argv 与三个流，交给环境的 broker；由环境的策略判定 | 已有（`subos.broker`），协议未成文 |
| D 宿主之门 | 镜像调本机代码 | openkal 不定义的少数操作（§9.3） | 现在是 `modules/platform` 里的直接调用 |

- **作用域的拥有者**是作用域目录里的一条记录：`presenter` 是 `overlay`（xlings 自己，写 shim）或一个**呈现者的
  名字**。名字由已安装的包声明（`presents = { luban = { command = { "${program}", "__present", "${scope}" } } }`，
  与 §7.2 的 `runs` 同形），xlings 只执行已安装的包声明过的命令模板。记录里不放命令：一个克隆来的项目目录因此
  不能让 xlings 执行它带来的命令。项目的作用域只能是 `overlay`；别的呈现者只在 home 之内的实例目录里有效。
  xlings 不认 `luban` 这个名字；任何声明了 `presents` 的包都可以拥有作用域。
- **接口 B 的次序**：xlings 写好内容表并换代，调用呈现者并等它结束；呈现者失败则本次变更报告失败并保留上一代。
  "装完立刻能用"因此在 root 视图里成立，和今天在进程内的行为一致。呈现者是一个短进程，它不调用接口 A
  （A 的调用方正在等这次变更），规范里写明这一点。
- **`[migrating]` 的四项**（§2.2）：`policy`、`policy_store`、`session` 随环境的实现归 Luban，不再越界；
  `xlings.store` 的查询成为接口 A 的一个能力（`store_query`）。
- **接口 C 的发现**：环境在启动里面的程序时给出 broker 的本地端点（一个环境变量），`situation` 由它回答
  "我在宿主、沙箱还是机器里"。没有这个变量就是宿主。
- **版本配合**两个方向都用 opencaps 的 needs/provides 表达，握手时比较，不满足时说出要升级哪一个。它取代 `Port`
  里的 `kMinProtocol` 加 features。

### 6.2 规范的内容（`opensubos/SPEC.md`，共用仓库的第一个 checkpoint）

| 章 | 定义 | 今天散在哪里 |
|---|---|---|
| 模型 | 内容 × 视图 × 内核；`kind` 与 `role` 表；符合级别 | 设计第二、三部分；`roles.cppm` |
| 实例目录 | 一个 SubOS 在磁盘上的目录：哪些文件属于内容一方、哪些属于环境一方；各自的 `schema` | `instance.json`、`policy.json`、`.xlings.json` |
| 内容表 | 版本化的"逻辑路径到 payload"的表与世代 | `rootfs::Inputs`、generation |
| 策略 | 预设、覆盖、规则、策略包；判定函数的输入输出 | 设计第一部分 §7；`policy.cppm` |
| 意图 | 与后端无关的沙箱意图；授权按 openkal 预打开的形状 | `intent.cppm`；`tests/fixtures/intent-eq` |
| 接口 A、B、C | 消息、事件、退出码、发现方式 | `docs/specs/interface-ndjson-v1.md`；`broker.cppm` |
| 格式表 | 一个环境原生运行哪些程序格式、各由哪个运行器（§7） | 无 |
| 根的格式 | `/usr` 的世代、`/etc` 的规则、`boot.json` | `root_etc`、`rootfs`、`boot` |

- **符合级别**：`overlay`（xlings）、`sandbox`、`root`、`machine`（Luban）。每一级有符合性用例（`mcpplibs.mtest.cts`
  的条款覆盖）；现有的 intent-eq 基准与角色表测试成为其中两组。
- 规范只依赖标准库；它的声明是一个包（`opensubos`），两边链接同一份。

## 7. 程序格式与运行器（通用）

### 7.1 概念

- **程序格式**（`format`）：一个可启动文件的格式名。内置两个：`native`（宿主内核直接执行的格式）、`ok`（openkal
  镜像与 okb）。其余是字符串，由声明能运行它的包引入（例如 `jar`、`wasm`、别的系统或架构的可执行格式）。
- **运行器**（runner）：能启动某种格式的程序，加上一条命令模板。`native` 的运行器是内核；`ok` 的默认运行器是
  启动 xlings 自己的那个入口（§8）。
- **格式表**：格式名到默认运行器的映射，按作用域层叠（项目、SubOS、全局、内置）。

### 7.2 声明

程序登记时（配方的 `config`，由 `mcpp emit xpkg` 生成或手写）：

```lua
xvm.add("gitany", {
    file   = "lib/${arch}/gitany.oke",   -- 相对包根；${arch} 由客户端展开
    format = "ok",                        -- 省略时是 native，即今天的行为
    runner = "xim:okrun>=0.7.1",          -- 可省略；写法与 deps 的版本条件相同
})
```

运行器的包在 `package` 表里声明它能运行什么：

```lua
runs = {
    ok = { program = "okrun", command = { "${program}", "--argv0=${argv0}", "--", "${file}" } },
}
```

- `command` 与 `mcpp-package.json` 的 `launch.runner` 是同一个形状，`mcpp emit xpkg` 直接由它生成。
- 入口自己是一条内置的运行器记录：它声明自己等同于哪个版本的 `xim:okrun`（它由同一份 openkal-run 构建），
  所以下限对它和对一个装上的 okrun 用同一种比较。

### 7.3 三种写法

| `runner` | 含义 | 适合 |
|---|---|---|
| 不写 | 这个格式在当前作用域的默认运行器 | 绝大多数包 |
| 下限或范围（`xim:okrun>=0.7.1`） | 默认运行器满足就用它；不满足则用已装的、满足条件的最高版本；没有就把它放进安装计划 | 依赖某个修复或能力的包 |
| 精确（`xim:okrun@0.7.3`） | store 里的那一个版本，任何配置与 `use` 都不改变它 | 要求可复现的包 |

`runner` 里出现的包必须同时出现在 `deps` 里（配方检查报错），这样安装计划在运行 `config` 之前就知道它。

### 7.4 解析（一个函数，一处代码）

1. 程序写了精确版本：就是它。
2. 否则取候选：作用域配置里这个格式的运行器（项目 > SubOS > 全局），没有则取格式的默认——内置行优先；一个格式
   没有内置行时，是当前作用域里声明能运行它的那个程序的活动版本（所以 `xlings use java 17` 会改变"没有写运行器
   的 jar 由谁运行"，这正是 `use` 的含义）。
3. 候选不满足程序的条件：取已装的、满足条件的最高版本（运行器的新版本多数是修复）；没有则这是一次需要安装的
   失败，说出两边的版本与要运行的那条命令。

配置里写的是包的名字与版本（`{ "ok": "xim:okrun@0.7.3" }`），命令模板只来自已安装的包的声明：项目的
`.xlings.json` 能选运行器，不能带来命令。

解析在登记与每次 `install`/`use`/配置变更时做（`sync_shim_tables`，唯一的写者），结果写进 shim 表的那条记录；
分发时不解析，只读记录（§8.3）。

### 7.5 绑定、保活、可见

- **绑定**：记录里存的是运行器的身份（包、版本）与由它展开的命令，不是绝对路径；home 搬家后照常成立。
- **保活**：被一条记录引用的运行器版本是 store 的一个引用；垃圾回收不删它；`xlings remove` 它时说出谁在用。
- **可见**：`xlings info <包>` 显示每个程序的格式与解析到的运行器及原因；`self doctor` 检查每条记录的运行器在不在、
  满不满足，`--fix` 重算派生的记录。
- **配置**：`.xlings.json` 的 `runners`（`{ "ok": "xim:okrun@0.7.3" }`），三个作用域都可以写；它是配置，不新增
  顶层命令。

### 7.6 不写死的证据

- 代码里没有以 `ok`、`okrun` 为条件的分支：`native` 与 `ok` 是格式表的两行内置数据。
- 一个测试用的运行器包声明第三种格式（`runs = { demo = ... }`），端到端用例覆盖：默认、下限、精确、作用域配置、
  `use` 改变默认、移除被引用的运行器、doctor 的报告。
- Luban 用同一份声明决定一个系统原生运行什么（§12.3）。

### 7.7 生态内的默认

- 一个 ok 包不写 `deps`、不写 `runner` 就能用：运行器是 xlings 的入口。包里给"不经 xlings 直接解压"的人准备的
  sh 脚本与 `.exe` 保留，但 xlings 不经过它们。
- 今天的链路是：shim，包里的 sh 脚本，PATH 上的 `okrun`（又一个 shim），运行器。之后是：shim，分发，镜像。

## 8. 入口、分发镜像与 shim

### 8.1 入口（唯一的原生产物）

`bin/xlings` 是每个系统、每个架构一份的本机程序，由 openkal-run 构建，没有包管理的逻辑。它做五件事：

1. **找到镜像，不找 home**。镜像目录按入口的版本戳命名，取两处之一：入口真实位置旁边的
   `../lib/xlings/<版本戳>/<arch>/`（当 `..` 有 home 的标记文件且可写）；否则是用户缓存目录下的同名目录（只有
   所有者能进）。"这次运行用哪个 home、哪个作用域"仍由镜像里的代码回答，和今天一样；入口不读配置。所以一个被
   拷到别处的入口（Windows 上跨卷的项目 shim）照样能运行。
2. **自带镜像，首次运行落盘**：入口文件后面附着本架构的 okb。镜像目录里没有这个版本戳时，把镜像写进去（先写
   旁边、校验签名与摘要、再改名；同时到达的多个进程只有一个改名成功，其余用它的结果）。于是 `bin/xlings` 仍然
   是一个自足的文件：安装脚本、旧客户端的 `self update`、用户的拷贝、带进一个系统或客户机，都不需要知道镜像
   目录。目录按版本戳分开，所以升级时正在运行的旧进程不受影响；不再被任何入口引用的版本戳由 `self doctor` 与
   下一次升级清理。
3. 按 `argv[0]` 选镜像：叫 `xlings` 就运行完整镜像 `xlings.oke`；别的名字运行分发镜像 `xshim.oke`。
4. 作为装载器：镜像启动镜像时由它接手（它向运行器指明自己是装载器）。
5. 宿主之门（§9.3）与"接着做"（§8.3）。

镜像落盘后是文件映射的：只读页在同时运行的进程之间共享，这是并行构建里大量 shim 同时运行的情形。

### 8.2 shim

- 文件：仍是入口的链接（POSIX 上符号链接，Windows 上硬链接，跨卷时拷贝并记录），`subos/<n>/bin/` 的含义不变
  （"这个名字由 xlings 分发"）。在普通宿主上它必须是内核认得的格式；逻辑不在其中。
- 在把 ok 注册为原生格式的系统里（§12.3），shim 可以不存在或是镜像；这由那个系统的格式表决定，不改 xlings。

### 8.3 分发：镜像只做决定，入口去执行

- **shim 表**：每个作用域一份预先算好的记录（名字到：格式、文件、运行器的命令、环境变量）。唯一的写者是
  `sync_shim_tables`；它是派生状态，可以随时重建。
- **分发镜像**（`xshim.oke`，只含分发）：选作用域（项目 > SubOS > 全局，规则不变），查一条记录，把决定写到入口
  给它的一条流上，然后结束。它不做版本解析。两件依赖运行时 PATH 的事仍在这里做：这个作用域对这个名字没有
  主张时交还给宿主的 PATH，以及一个 alias 在 PATH 上的查找。
- **记录过期时走完整镜像**：记录带着它所依据的文件（各层的 workspace 文件）的大小与修改时间。不一致（例如
  手改了项目的 `.xlings.json`）时，分发镜像把这次调用交给完整镜像，由它按今天的逻辑解析、执行并写回记录。
  快的路径只是一条缓存，正确性不依赖它。
- **入口执行决定**：
  - 目标是 `native`：POSIX 上入口用系统的替换（进程被目标程序取代，与今天相同，作业控制与进程号不变）；
    Windows 上创建进程并等待（与今天相同）。
  - 目标是 `ok` 且运行器就是入口：在同一个进程里接着装载目标镜像，不起新进程。
  - 目标的运行器是别的程序：按它的命令模板，同 `native`。
- 分发镜像没有写决定就结束：它的退出码就是结果（错误信息由它自己写）。
- **预算**（进 CI 的基准用例，§16）：Linux CI 机器上，经 shim 启动比直接启动多出的时间 p95 不超过 3 ms；
  `xlings --version` p95 不超过 10 ms。macOS 与 Windows 上记录同样的数字，先不设门槛。

## 9. 系统边界：openkal、`mcpplibs.os`、宿主之门

### 9.1 三层

| 层 | 内容 | 在哪里 |
|---|---|---|
| 可移植 | 进程与作业、文件与链接、网络、终端、时间、随机数、约定目录、PATH 搜索、原子发布 | `mcpplibs.os`（在 openkal 上）；缺的能力向它提 |
| openkal 不定义的 | 身份与所有者、提权、宿主的登记（shell 配置、用户的 PATH）、命名空间、挂载、伪终端 | 宿主之门的动词，由原生程序实现 |
| 没有第三层 | — | 系统头文件只出现在原生程序里（lint 不变，范围缩小） |

`modules/platform` 因此消失：process、os、net、fs 约 7 700 行改用 `mcpplibs.os`；isolation 约 1 600 行按动词分到
宿主之门的两个实现里（§9.3）。`if constexpr (platform::is_windows)` 改用 `mcpplibs.os` 的编译期常量。

### 9.2 一个镜像里只有一个 C 库

镜像用 LLVM、libc++、openkal-musl（`openkal-platform` 一个版本组）。xlings 在 Linux 上从 gcc + libstdc++ 换到这
一组；macOS 与 Windows 已经用 clang。依赖逐个在这一组上构建（V1）。

### 9.3 宿主之门（kit `hostdoor`）

- **是什么**：一个协议（一行一个 JSON 请求与回答，经原生程序的标准流）加一个客户端库。动词按能力声明：每个实现
  说自己提供哪些，没有的回答"不可用"并给出理由。它取代现在的 `subos.elevation`（提权的唯一入口）、
  `subos.tools`（外部程序的唯一表）与 `platform` 里的内核特性适配。
- **两个实现**：

| 实现 | 提供的动词 | 谁用 |
|---|---|---|
| xlings 的入口 | 身份（谁在运行、是不是管理员）、所有者与权限位（系统层安装）、提权启动、宿主登记（shell 配置、PATH）、外部程序解析 | xlings 的镜像；任何 ok 程序 |
| Luban 的 `luban-init`（同一个原生程序的另一个名字） | 上面这些，加：命名空间、挂载、Landlock、伪终端、句柄传递、虚拟机 | Luban 的镜像 |

- 外部程序仍然来自一张表（T0、T1、T2 的规则不变），管理员权限仍然只经一个入口并记日志；在没人能回答的地方
  从不询问。
- **宿主之门不提升权限**：它以调用者的身份运行，能做的就是调用者自己能做的；"提权启动"是向人或系统的提权工具
  请求，和今天一样。它不是一个常驻的服务，没有别的程序可以连接的端点。

## 10. 钩子沙箱

- xlings 的需要只有一条："用恰好这些授权启动这个工作进程"。输入是**意图**（哪些目录可读可写、要不要网络、
  属于哪个作业），不是策略；意图来自配方声明的需要与用户的配置。
- kit `confine` 留在共用仓库：意图模型、后端的 SPI、可移植的后端。后端是一张表：
  1. `kal`：`kal_process_spawn` 只把授予的目录与流交给子进程，由 openkal 的实现强制（实现声明了这一性质时）；
  2. `bwrap`、`proot`：外部程序（索引里的包），由意图生成参数；
  3. 环境提供的：在一个 Luban 系统里，钩子已经在环境的隔离之内，只加一层（现有的 layer-only）。
- 本机的后端（进程内的 Landlock、命名空间、以后的 Seatbelt 与 AppContainer）是 Luban 的，经同一个 SPI 注册；
  xlings 的镜像里没有它们。
- 今天在不能用非特权命名空间的宿主上（例如默认配置的 Ubuntu 24.04），钩子退到进程内的 Landlock。之后这一档
  由 `kal` 后端承担（openkal-linux 自己用 Landlock 强制授权）。V2 的结论若是它不够（例如不限制网络），
  则由入口提供一个"按意图受限启动"的宿主之门动词，后端表多一行；不回到在 xlings 里直接调内核接口。
- 策略类型（预设、规则、策略包、判定）整体归 Luban。xlings 里不再有 `Policy`。

## 11. xlings 的分发

| 产物 | 内容 | 给谁 |
|---|---|---|
| `xlings-<版本>-<系统>-<架构>.tar.gz`（Windows 是 `.zip`） | `bin/xlings`（入口，附着本架构的 okb）、`.xlings.json`、内置的索引快照、主题 | 安装脚本、旧客户端与新客户端的 `self update`、索引里的 `xim:xlings` |
| `xlings-<版本>.okb` | 两个架构的 `xlings.oke`、`xshim.oke` | 已有运行器的环境（例如一个 Luban 系统的镜像构建）、检查与签名 |

- 资产名与归档里的布局不变；归档里不再有 `luban`、`luban-init`、`xbus`。
- 镜像由一个 Linux job 构建（x86_64、aarch64）；入口按系统与架构构建（它很小，不含逻辑）。
- 镜像带 Ed25519 签名，入口只装载用发布公钥签过的 xlings 镜像（R5）。入口里是一组公钥而不是一把，换钥匙是
  发一个带新公钥的入口；私钥只在发布流程里。开发构建的入口接受未签名的镜像，并在 `--version` 里说明自己是
  开发构建；发布流程检查产物不是开发构建。
- `xlings-gui` 仍是它自己的原生程序与自己的包（图形栈要动态加载）：它按"把 openkal 的实现链接进去"的方式构建
  同一份源码，这也是 §16.2 那条原生 CI 线所检查的。
- 发布后的步骤不变：推 CN 镜像，`bump_index.py` 写索引，索引 PR，发布列车。

## 12. Luban OS

### 12.1 组成

| 部件 | 形态 | 说明 |
|---|---|---|
| `luban`（命令与服务的逻辑） | ok 镜像 | 环境与机器的生命周期、事件；通过接口 A 请 xlings 装包，实现接口 B、C |
| `luban-init` | 原生 | 机器的第一个进程（stage-0）；同一个文件以另一个名字是 Luban 的宿主之门 |
| 环境的实现 | 镜像里的库加原生的后端 | 策略与判定、会话的 supervisor 与 broker、根（内容表到 `/usr` 的世代、`/etc`）、身份、网络 |
| 机器 | 镜像里的库加原生的后端 | 现在的 `luban/os/vm` 与 `modules/carrier` 合成一个概念：一个内容需要另一个内核时，起一台机器并连上它（wsl2、vz、qemu） |
| `xbus` | 路由器与工具是 ok 镜像（目标；它用的共享内存区域能否经 openkal 取得，由 L2 的试编确认（V12）） | openbus 的实现 |
| Luban OS 应用、xdesk | 原生（动态链接图形栈） | 可移植部分写在 openkal 上；应用在进程内链接 `luban.service`，所以这些库按两种方式构建 |

每个 Luban 系统与每台机器的客户机里都有 xlings、luban 与运行器。带进去的是那个架构的入口（一个自足的文件，
§8.1）与版本模板里的 `luban:luban`；现在"把宿主的 `bin/luban` 拷进去"的做法随之消失。

### 12.2 环境的生命周期

- `luban new` 由 Luban 自己创建实例（实例目录、策略、身份），在作用域里写下自己是拥有者，再通过接口 A 请 xlings
  把版本模板的计划装进这个作用域；xlings 每次换代后经接口 B 回到 Luban，由 Luban 写出 `/usr` 的世代。
- 现在 `src/core/subos` 里系统一侧的编排（创建、运行、配置、根的升级与导出、载体镜像）成为 Luban 的代码；它对
  包的每一个需要都是接口 A 上的一次调用。
- 一个 Luban 系统仍然是：内核、xlings、luban。系统里的 xlings 经接口 C 找外面的 broker。

### 12.3 Luban 是 ok 格式为原生格式的系统

- 每个 Luban 系统带运行器，并按格式表把 `ok` 注册为内核可以直接启动的格式（Linux 上是 binfmt_misc）；
  `.oke` 在里面可以直接执行。
- 格式表来自同一份声明（§7.2）：一个版本模板装了哪个运行器的包，这个系统就原生运行哪种格式。
- 内核今天是 Linux，以后可以是自己的；内核相关的语义对齐 openkal（沿用第三部分 §4）。

## 13. 仓库、包与命名

### 13.1 仓库

| 仓库 | 内容 | 依赖 |
|---|---|---|
| `luban-os/base`（新） | 规范 `opensubos`、`opencaps`；kit `subos`、`confine`、`hostdoor`、`journal`、`guard`、`climodel`、`i18nkit`。准入规则：xlings 与 Luban 都链接，且不知道"包"也不知道"机器" | mcpp 生态、openkal |
| `openxlings/xlings` | 包管理；入口与两个镜像；`apps/gui`、`apps/xdev`（去掉测试部分）；自己的测试、文档、发布 | base |
| `luban-os/luban`（新） | 规范 opensal、openhal、openas、openwx、openbus；其余 kit；xbus；xdesk；`os/`、`host/`；环境与机器的实现；测试（含 `luban-os-ci` 的场景）；`docs/luban`；Luban 的设计文档 | base；运行与测试时需要一个已发布的 xlings |
| `luban-os/xim-pkgindex-luban`（新） | `luban:` 子索引：`pkgs/luban`（36 个配方）、`libs/luban*.lua`、`tools/res/luban`、它的文档 | 由主索引声明 |
| `openxlings/xim-pkgindex` | `xim:`；声明子索引；`xim:xdesk` 改到 `luban:xdesk` | — |
| `openxlings/libxpkg` | xpkg 规范与标准库：`file`、`format`、`runner`、`runs`、`presents` | — |
| `luban-os/luban-os-ci` | 场景并入 `luban-os/luban` 后归档 | — |

依赖顺序是一条线：openkal 与 mcpp 生态，base，xlings，luban。仓库一级没有环：luban 对 xlings 的需要只在运行
与测试时，用的是已发布的版本。

为什么是两个新代码仓库而不是一个或更多：一个仓库时 xlings 构建依赖它、它的测试又依赖 xlings 的发布，成环；
按规范、kit、xdesk 再拆则与 §2.3 的共改相反。base 的边界由准入规则与 lint 守住。

### 13.2 模块的去向（搬的同时改名，不另做一次）

| 现在 | 之后 | 仓库 |
|---|---|---|
| `xlings.platform`（process、os、net、fs） | 删除，改用 `mcpplibs.os` | — |
| `xlings.platform`（isolation、身份、提权）、`subos.elevation`、`subos.tools` | `hostdoor`（协议、客户端、动词的声明）；动词的实现在入口与 `luban-init` | base；xlings；luban |
| `xlings.libs.json`、`sha256`、`sha512` | `nlohmann.json`、`mcpplibs.mwrap.mbedtls`（mcpp-index） | — |
| `xlings.observe`、`xlings.guard`、`runtime.cancellation` | `journal`、`guard` | base |
| `xlings.cli.model` | `climodel` | base |
| `xlings.i18n`、`luban/kits/i18n` | `i18nkit`（一个） | base |
| `subos.{home_view, located, manifest, roles, ports, situation, spec, caps, intent}` | `opensubos`（声明）、`subos`（共用模型） | base |
| `xlings.confine`（SPI、可移植后端） | `confine` | base |
| `luban/specs/opencaps` | `opencaps` | base |
| `subos.{policy, policy_store, session, broker 服务端, persona, network, gpu, graphics, userdata, std_loader}`、`subos.{root_etc, rootfs, boot, root_check, library_cache, edition}`、`confine` 的本机后端 | `luban.env.*` | luban |
| `xlings.image` | `luban.image` | luban |
| `xlings.carrier`、`luban/os/vm` | `luban.machine` | luban |
| `src/core/subos` | 分三份：视图与内容表留在 xlings（`src/core/view`）；与包无关的并入 `luban.env`；系统的编排并入 `luban.service` | xlings；luban |
| `xlings.home`、`xlings.store`、`xlings.ui` | 不动 | xlings |
| `modules/testkit`、`apps/xdev` 的测试、分片、报告 | 删除，改用 mtest（§16） | — |

文件一级的清单由 checkpoint 的脚本生成并进 PR 说明（每个文件：去向、理由是哪条规则），不手写。

### 13.3 命名规则

- 规范叫 `open*`；kit 用中性名词；服务叫 `x*`；产品叫 `luban`、`xdesk`、`xlings`。base 里的名字不带 xlings 也不带
  luban。
- "carrier"不再用于"内容跑在哪个内核上"（它在 openkal 里是"携带镜像的本机程序"）：维度叫"内核"，实现叫 machine。
- 资源仓库（GitCode 上的 `xlings-res/*`）不改名：已发布的索引快照里有这些地址。

## 14. 命令面与用户可见的变化

| 命令 | 之后 |
|---|---|
| `xlings subos new/use/list/remove/info` | 不变（视图） |
| `xlings subos exec/start/stop/cp/config`、`new --rootfs`、`use --sandbox/--gpu/--keep`、`list --all` | 一行拒绝，给出对应的 `luban` 命令；没有装 luban 时再给一行 `xlings install luban:luban`。这是错误信息，不是兼容代码（与移走 `subos boot` 的做法相同） |
| `luban` | 补齐上面每一项的对应命令；命令树、每条命令的效果与作用域、agent 手册、生成的参考同时更新 |
| `xlings install <ok 包>` | 不再需要 `xim:okrun`；`xlings info` 多出格式与运行器 |
| `xlings self update` | 归档里只有 xlings；见 §15 |
| 自述 | xlings：通用的包管理器（任意版本、免 root、多版本并存、去中心化索引、面向 agent）；"OS-like 隔离"这半句是 Luban 的 |

## 15. 兼容与无感升级

| 情形 | 行为 |
|---|---|
| 旧的原生客户端 `self update` | 它下载同名的归档，换掉 `bin/xlings`。新入口第一次运行时落盘镜像、跑迁移步骤。旧客户端不需要知道任何新东西 |
| 迁移步骤（一次、幂等、有记录） | 镜像目录；shim 表重建为新的记录格式（派生状态）；随旧归档带来的 `bin/luban`、`bin/luban-init`、`bin/xbus`（见下一行） |
| home 里用过 Luban（有 rootfs 实例或机器） | 升级时安装 `luban:luban` 并由它接管；成功后删除旧的三个文件。安装失败时保留它们，步骤记为未完成，`self doctor` 说出要运行的命令 |
| home 里没用过 Luban | 删除三个文件，说一行"luban 现在是单独的包" |
| 已有的 Luban 系统 | 实例目录不动。属于环境一方的文件由 Luban 的迁移步骤带到新格式（包括机器的 `boot/` 链接）；读的一方容忍上一版 |
| 两个程序共读一个 home | xlings 与 luban 各自链接不同版本的 base；每个共读的格式有 `schema`，读到更新的拒绝并说出要升级哪一个；握手用 opencaps |
| 退回旧客户端 | 旧版本的发布与索引条目都在。`layout` 是否上升由 checkpoint 的实测决定：用上一个发布的客户端读新 home，它撤销或丢掉 `format`、`runner` 字段则上升 |
| 索引与旧客户端 | 用新字段的配方版本声明最低客户端；旧版本的条目保持原样。`luban:` 移到子索引时索引的 floor 上升，旧客户端停在上一个快照（现有机制，V11 核对） |
| 已装的 `xim:xdesk` | 新名字是 `luban:xdesk`。已装的那份继续可用；Luban 的迁移步骤在升级 xdesk 时把登记改到新名字，不重新下载同一个版本 |
| 脚本里的 `xlings subos exec` | 失败并给出替代命令。这是本轮有意的不兼容，写进发布说明与 agent 手册 |

## 16. 测试与 CI

### 16.1 一套测试系统

| 现在 | 之后 |
|---|---|
| gtest 加 `XTEST`（`.covers`、`.area`、`.resources`） | `mcpplibs.mtest`：`UTest`/`E2E` 对象，`clause{}`、tag、`resource{}`、`only{}` |
| `xlings.testkit`（`Home::isolated`、`run`） | `mcpplibs.mtest.e2e` 之上的夹具：xlings 的在 xlings，Luban 的在 luban（一个隔离的 home 加一个已发布的 xlings） |
| `requirements.toml` 加 `xdev report` | `mtest.toml` 的台账与 `mtest gate` |
| `lanes.toml` 加 `xdev test --shard` | mtest 的 set、`--shard`、`mtest ci plan` |
| 规范的 conformance、intent-eq 基准 | `mcpplibs.mtest.cts` |
| `.sh`、`.py`、`.ps1` 与 `luban-os-ci` 的场景 | mtest 的脚本适配器 |

转换是机械的（一条 `XTEST` 对一个对象）；先做，作为之后每个 checkpoint 的基线。

### 16.2 CI

| 仓库 | 线 |
|---|---|
| base | lint；镜像在 Linux、macOS、Windows 与 aarch64 上测试；opensubos 的符合性；发布后自动提 mcpp-index 的 PR |
| xlings | 一个构建 job（两个架构的镜像）；入口按系统构建；unit 分片与 e2e 在 Linux，测试镜像在 macOS、Windows、aarch64 上运行（不再编译）；一条原生构建的线（Linux，带 asan：既是内存检查，也证明源码没有锁死在镜像上）；shim 与启动的基准；candidate-install；发布后的 fresh-install |
| luban | lint；镜像与 `luban-init`；unit 与沙箱 e2e；桌面线（虚拟显示）；机器线（KVM，原 `luban-os-ci` 的 L2 到 L6）；对钉住的 xlings 发布版必过，对 xlings main 每晚一次只作预警 |
| xim-pkgindex | 现有；加配方检查：`runner` 必须在 `deps` 里、`runs` 的命令模板可展开 |

xlings 的 CI 去掉：`LUBAN_CI` 开关、`xlings-ci-luban-fresh.yml`、各工作流里的 Luban job、沙箱的主机矩阵里属于
隔离的场景（它们随环境的实现到 luban）。

## 17. 各仓库的 PR、checkpoint 与跨仓库顺序

### 17.1 先在一棵树里把层次做对，再按目录导出

重排在 xlings 的 PR 分支里完成：要去 base 的代码放在顶层 `base/`，要去 luban 的放在 `luban/`，名字已经是最终
的名字，lint 检查导入方向（`base/` 不导入 `xlings.*` 与 `luban.*`；`src/` 与 `modules/` 不导入 `luban.*`；
`luban/` 对 xlings 只经接口）。四个接口先在一个进程里落地，再变成进程之间的协议。这样每一步都有同一套 CI 作
基线，导出只是目录拆分加把路径依赖换成版本依赖。

这两个顶层目录是 PR 分支里的工作布局，不出现在合入后的 main 上：导出完成后 X6 把它们从 xlings 删除。

### 17.2 PR 与 checkpoint

| 仓库 | checkpoint（每个是一个 commit；除 X0 的镜像线外 CI 必过） |
|---|---|
| 上游（按缺口，各一个小 PR，先合先发） | `mcpp`（`emit xpkg` 生成 `file`/`format`/`runner`）；`mcpplibs.os`、`openkal-image`、`mtest`（X0、X2、X5 列出的缺口） |
| libxpkg（一个 PR） | P1 规范：`file`、`format`、`runner`、`runs`、`presents`；P2 标准库 `xvm.add`；P3 检查与测试 |
| xlings（一个 PR） | X0 试编与缺口清单（镜像线先允许失败）；X1 测试转到 mtest（含 `luban/tests`）；S1 `opensubos/SPEC.md`（在 `base/specs/`）；X2 系统边界：`mcpplibs.os`、宿主之门，`base/kits` 成形；X3 四个接口落地，胶合层三分，环境的实现移到 `luban/env`，`subos` 命令面收窄，`luban` 命令补齐；X4 格式与运行器；X5 入口、分发镜像、shim 表、预算基准（镜像线从此必过）；X6 删除 `base/` 与 `luban/`，改为按版本依赖 base；X7 发布流程、CI、文档、`AGENTS.md` |
| base（一个 PR） | B0 从 X5 之后的分支按目录导出（带历史）；B1 清单、lint、`AGENTS.md`；B2 CI（三个系统与 aarch64、符合性）；B3 发布与 mcpp-index |
| luban（一个 PR） | L0 从同一分支导出（带历史）；L1 依赖换成 base 的版本与已发布的 xlings；L2 镜像与 `luban-init`、格式注册（先试编，列清单）；L3 并入 `luban-os-ci` 的场景；L4 CI 与发布；L5 文档与设计文档的迁入 |
| xim-pkgindex-luban（一个 PR） | 从主索引导出 `luban:` 的四处；它的检查与发布 |
| xim-pkgindex（一个 PR） | I1 `xim:okrun` 的 `runs`；I2 声明子索引、移走 `luban:`、`xim:xdesk` 改名；I3 ok 包的配方改成 `file`/`format`；I4 xlings 的新版本（发布后） |

### 17.3 合入与发布的顺序

1. 上游的小 PR 与 libxpkg 的 PR 合入并发布（xlings 的 main 只依赖已发布的版本）。
2. xlings 的 PR 做到 X5：一棵树里全部通过，包括 Luban 的测试（PR 带 `ci:luban`）。
3. 导出 base 与 luban；两个新仓库的 PR 与 xlings 的 X6、X7 一起推进。xlings 的 PR 上先用 git rev 依赖 base，
   base 发布后改成版本。luban 的 PR 用 xlings 的 PR 的 CI 产物联调。
4. 三个 PR 都通过，且 candidate-install 在三个系统上通过之后，按这个次序合入：base（并发布）、xlings、luban。
   从最后一次导出到 xlings 的 PR 合入之间，xlings 的 main 上不合入碰 `base/`、`luban/` 所对应目录的改动。
5. xlings 发布，推 CN 镜像；索引 PR 的 I1 到 I4；发布列车。
6. luban 发布，推 CN 镜像；子索引的版本。
7. 真实验证（§21.5），通过后才算完成。

## 18. 风险与待核对

每一项写明在哪个 checkpoint 得到答案；答案改变设计时回到本文修订。

| 编号 | 事项 | 何时 |
|---|---|---|
| V1 | xlings 的依赖在 openkal-musl 上能否构建：tinyhttps、mbedtls、cmdline、json 已有先例；ftxui、libarchive、lua、xpkg 未验证 | X0 |
| V2 | 各系统的 openkal 实现对"授权启动"强制到什么程度（文件、网络），够不够做钩子沙箱的第一后端 | X3d |
| V3 | 身份与所有者在 openkal-musl 上的行为，宿主之门需要的最小动词集 | X2b |
| V4 | 现在的 shim 转发为什么约 115 ms；新的分发能否进预算 | X5b |
| V5 | 同一个进程里先后装载两个镜像（分发镜像之后是目标镜像）是否为 libokrun 支持；不支持时入口替换成自己再装载（POSIX），效果相同 | X5a |
| V6 | Windows：终端界面经 openkal 的终端接口；入口携带 UTF-8 与长路径的清单；跨卷的 shim | X5a |
| V7 | macOS：未签名的入口映射镜像的可执行页（已有的 ok 包在 macOS 上运行，按同样的方式构建入口） | X5a |
| V8 | mcpp 能否在本地用路径覆盖一个按版本声明的依赖；它决定跨仓库开发的成本 | U0 |
| V9 | 上一个发布的客户端读新 home 时对 `format`、`runner` 字段的处理（决定 `layout`） | X4b |
| V10 | 并行构建下的内存与进程数：`native` 目标在 POSIX 上进程被取代，不应增加；实测确认 | X5b |
| V11 | `luban:` 移到子索引、索引的 floor 上升之后，旧客户端是否如预期停在上一个快照并仍能安装 `luban:` 的包 | I2 |
| V12 | Luban 的哪些部件能做成镜像（`luban` 命令、`xbus` 的路由器与工具）：按 X0 的方式试编 | L2 |
| V13 | 上游的缺口有多少、有没有需要改 openkal 规范的 | G1（X0、X2a 之后复核） |

风险：

- **规模**：xlings 的 PR 同时换测试框架、系统边界、分发形态并移出约 10 万行。checkpoint 的次序保证每一步之前
  都有绿的基线；X1 之后的每个 checkpoint 都能单独回退。
- **最敏感的代码在移动**：沙箱与策略判定随环境的实现到 luban。intent-eq 基准与角色表用例在移动前后逐字节相同。
- **引导的起点在变**：xlings 是安装脚本的第一步。发布前用 candidate-install 在三个系统上从归档装起；发布后
  fresh-install 与旧 home 的升级是发布的完成条件。
- **有意的不兼容**：`xlings subos` 的隔离命令（§14）。

## 19. 多角度检查

| 角度 | 本设计的回答 |
|---|---|
| 架构 | 四层、四个接口、一张格式表；每个问题一个回答者；依赖一条线 |
| 职责与复用 | 两边都链接的进 base；机制是库，产品走协议；环境的实现只有一份（Luban），xlings 不复制 |
| 通用性 | 格式、运行器、沙箱后端、作用域的拥有者都是表里的行；内置行是默认，不是分支 |
| 稳定性 | 行为基线先于每一步；规范的符合性用例；预算进 CI |
| 兼容性 | 资产名与布局不变；自足的入口；迁移步骤；`schema` 与 opencaps |
| 跨平台 | 一份字节三个系统；差异下沉到 openkal 的实现；Windows 与 macOS 不再编译产品 |
| 一致性 | 一套测试系统、一种分发形态、一个名词（SubOS）、一处解析 |
| 无感升级 | 旧客户端什么都不用知道；用过 Luban 的 home 自动得到 luban 包 |
| 生态演进 | Luban 可以换内核；别的格式加一个包；别的环境实现加一个拥有者；规范有第二个实现者时搬出 |
| 成本 | §18 的规模；一次构建两个架构，换来 macOS 与 Windows 的编译时间 |

## 20. 已确认的决定（2026-12-06）

R1 到 R10 都按建议确认。正文已按它们写；这里只留结论与它排除的做法。

| 编号 | 决定 | 排除的做法 |
|---|---|---|
| R1 | 共用仓库是 `luban-os/base`；准入规则是"两边都链接，且不知道包也不知道机器" | 以规范命名的仓库；把只有一边用的东西放进去 |
| R2 | xlings 的测试在同一个 PR 里全部转到 mtest，作为 X1 | 两套框架并存；`testkit` 留在 xlings |
| R3 | 入口自带本架构的镜像，首次运行落盘 | 入口不带镜像，由安装方另放 |
| R4 | 不发布原生构建；保留一条原生的 CI 线（Linux，带 asan） | 原生包作为退路；完全不构建原生 |
| R5 | 镜像签名；入口只装载发布公钥签过的 xlings 镜像 | 只靠下载时的 sha256 |
| R6 | `luban-os-ci` 的场景并入 `luban-os/luban`，原仓库归档 | 两处测试 |
| R7 | 包声明的精确版本优先；不提供越过它的配置 | 作用域配置覆盖精确版本 |
| R8 | `xlings subos` 隔离命令的变更一次完成，只给一行提示 | 装了 luban 时转发 |
| R9 | 预算：经 shim 多出的时间 p95 不超过 3 ms，`xlings --version` p95 不超过 10 ms（Linux CI 机器）；V4 之后可以收紧 | 不设门槛 |
| R10 | Luban 接着按日期编号，从拆出起与 xlings 不再同号 | 同号发布 |

## 21. 实施计划与任务依赖

### 21.1 四个阶段

| 阶段 | 做什么 | 在哪里 | 结束的标志 |
|---|---|---|---|
| 0 探明 | 试编、上游的缺口、规范成文、xpkg 的字段 | xlings 的 PR 分支、libxpkg、上游 | 闸 G1 |
| 1 重排 | 测试换框架；系统边界；四个接口；格式与运行器；入口与分发 | xlings 的 PR 分支（一棵树） | 闸 G2 |
| 2 导出 | 两个新仓库与子索引；各自的 CI 与发布流程 | base、luban、xim-pkgindex-luban | 闸 G3 |
| 3 收口 | 合入、发布、索引、真实验证 | 全部 | 闸 G4 |

### 21.2 任务表

"依赖"是必须先完成的任务；同一行里没有互相依赖的任务可以并行。

**阶段 0**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| X0 | 按 `x86_64-openkal` 试编 xlings；CI 加一条允许失败的镜像线 | — | 缺口清单进 PR 说明：编不过的依赖、链接不上的名字，各自的去处（V1） |
| U0 | 核对 mcpp 能否在本地用路径覆盖按版本声明的依赖（V8） | — | 有结论；不能则给 mcpp 提需求并记下开发时的做法 |
| P1–P3 | libxpkg：`file`、`format`、`runner`、`runs`、`presents` 的规范、标准库、检查 | — | 发布一个版本，进 mcpp-index |
| U1 | mcpp：`emit xpkg` 由 `mcpp-package.json` 的 `launch` 生成新字段 | P1 | 发布；gitany 的配方可以重新生成 |
| S1 | `opensubos/SPEC.md`：§6.2 的八章，符合级别，条款编号 | — | 评审通过；每个接口有消息的例子与退出码表 |

**阶段 1**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| X1 | 全部测试转到 mtest（xlings 388 个文件，`luban/tests` 43 个）；`mtest.toml` 的 set、分片、台账；删除 `testkit` 与 xdev 的测试部分 | X0 | 转换前后用例数与需求覆盖相同；三个系统的 CI 用时不长于转换前 |
| U2 | mtest 的缺口（X1 列出） | X1 开始后 | 发布 |
| X2a | `platform` 的 process、os、net、fs 改用 `mcpplibs.os`，逐个区域一个 commit | X1 | 每个区域换完全量测试通过；`lint_platform_*` 的范围缩到原生程序 |
| U3 | `mcpplibs.os` 的缺口（X0、X2a 列出） | X0 | 发布 |
| X2b | 宿主之门：协议、客户端（`base/kits/hostdoor`）、入口一侧的动词；`elevation`、`tools` 并入 | X2a、S1 | 身份、所有者、提权、宿主登记都经它；V3 有结论 |
| X2c | `journal`、`guard`、`climodel`、`i18nkit`、`subos`（共用模型）、`opencaps` 进 `base/`，改名 | X2a | `base/` 不导入 `xlings.*`、`luban.*`（lint） |
| X3a | 接口 B：内容表与世代、呈现者的声明与调用；`overlay` 作为内置的呈现者 | S1、X2c | 视图与根走同一条路；intent-eq 与角色表用例逐字节不变 |
| X3b | 胶合层三分：视图与内容表留在 `src/core/view`；与包无关的并入 `luban/env`；系统的编排并入 `luban/os/service` | X3a | `src/` 里没有策略、会话、根的代码；`luban/` 对 xlings 只经接口 A（lint） |
| X3c | 接口 A 补"以作用域为参数"、内容表、`store_query`；接口 C 成文并由 `luban/env` 实现；握手改用 opencaps | X3a | `[migrating]` 清空；`Port` 里没有 `kMinProtocol` |
| X3d | `confine` 进 `base/kits`：意图、SPI、`kal` 与外部程序后端；钩子沙箱只用它；本机后端进 `luban/env` | X2b、S1 | V2 有结论；钩子的隔离不弱于今天（现有的 e2e） |
| X3e | `machine`：`modules/carrier` 与 `luban/os/vm` 合并改名 | X3b | VIEW-KERNEL-EQ 通过 |
| X3f | `xlings subos` 的隔离命令改成一行提示；`luban` 补齐对应命令；命令树、agent 手册、生成的参考、文档测试 | X3b | 每条被移走的命令有一条 e2e：提示里的 `luban` 命令原样可运行 |
| X4a | 格式表与运行器：登记、解析、绑定、保活、`runners` 配置 | P1–P3、S1 | §7.6 的用例（含测试用的第三种格式）；代码里没有以 `ok`、`okrun` 为条件的分支（lint） |
| X4b | `info`、`self doctor`、`remove` 对运行器的显示与检查；V9（上一个发布的客户端读新 home）决定 `layout` | X4a | 用上一个发布的二进制实测，结论写进 `docs/specs/upgrade-and-compatibility.md` |
| X5a | 入口：找镜像、落盘、按名字选镜像、装载器、执行决定；签名校验；开发构建的标记 | X2b | V5、V6、V7 有结论；三个系统上从一个孤立的入口文件启动成功 |
| U4 | openkal-image 的缺口（X5a 列出） | X5a 开始后 | 发布 |
| X5b | 分发镜像与 shim 表（快的路径、过期时走完整镜像）；查清现在的 115 ms（V4） | X4a、X5a | R9 的两个预算是 CI 里的基准用例；V10 实测 |
| X5c | 全部产品代码按镜像构建并在三个系统上通过；镜像线改为必过；原生线只留 Linux（asan） | X2–X5b | 闸 G2 |

**阶段 2**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| T0 | 导出脚本：按目录带历史导出，可重复运行 | — | 对同一个提交运行两次结果相同 |
| B0–B3 | base 仓库：导出、清单与 lint、CI、发布与 mcpp-index | X5c、T0 | 三个系统与 aarch64 上测试通过；opensubos 的符合性用例通过；发布一个版本 |
| L0–L1 | luban 仓库：导出；依赖换成 base 的版本与一个 xlings 的候选构建 | X5c、T0、B0 | 在新仓库里测试通过 |
| L2 | `luban` 与 `xbus` 的镜像；`luban-init`（stage-0 与宿主之门）；系统里注册 ok 格式 | L1 | 试编清单处理完；一个系统里 `.oke` 可以直接执行 |
| L3 | 并入 `luban-os-ci` 的 L2 到 L6 场景，由 mtest 运行；原仓库归档 | L1 | 机器线在新仓库的 CI 里通过 |
| L4–L5 | CI（对钉住的 xlings 必过，对 main 每晚一次）、发布流程、文档与设计文档迁入 | L2、L3 | 发布流程在一个预发布标签上演练成功 |
| N1 | 子索引仓库：导出 `luban:` 的四处、检查、发布 | T0 | 一个新客户端从子索引解析并安装 `luban:luban` |
| I1–I3 | 主索引的 PR：`runs`、子索引的声明与移出、ok 包的新写法 | P1–P3、U1、N1 | 索引的 CI 通过；V11 有结论 |
| X6 | xlings 删除 `base/` 与 `luban/`，按版本依赖 base；归档里不再有 Luban 的程序；迁移步骤（§15） | B3 | 用上一个发布做出的 home（带一个 Luban 系统）升级的 e2e 通过 |
| X7 | 发布流程（一个打包 job、入口按系统构建、签名、okb）、CI 的最终形态、文档、三个仓库的 `AGENTS.md` | X6 | candidate-install 在三个系统上通过 |

**阶段 3**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| M1 | 合入 base 并发布 | 闸 G3 | mcpp-index 里有它 |
| M2 | 合入 xlings；发布；CN 镜像；索引 I4；发布列车 | M1 | fresh-install 在三个系统上通过，用的是新快照 |
| M3 | 合入 luban；发布；CN 镜像；子索引的版本 | M2 | 机器线对已发布的 xlings 通过 |
| M4 | 真实验证（§21.5）；关闭相关 issue；本文加实施记录 | M2、M3 | 闸 G4 |

### 21.3 依赖图与关键路径

```mermaid
flowchart LR
  X0 --> X1 --> X2a --> X2b --> X5a --> X5b --> X5c
  X2a --> X2c --> X3a --> X3b --> X3e
  S1 --> X2b
  S1 --> X3a
  X3a --> X3c
  X2b --> X3d
  X3b --> X3f
  P[P1-P3] --> X4a --> X4b
  S1 --> X4a
  X4a --> X5b
  P --> U1 --> I[I1-I3]
  X3c & X3d & X3e & X3f & X4b --> X5c
  X5c --> B[B0-B3] --> X6 --> X7 --> G3{G3}
  X5c --> L01[L0-L1] --> L2 --> L45[L4-L5] --> G3
  L01 --> L3 --> L45
  N1 --> I --> G3
  G3 --> M1 --> M2 --> M3 --> M4
```

- **关键路径**：X0，X1，X2a，X2b，X5a，X5b，X5c，B，X6，X7，合入与发布。最长的两段是 X1（机械但量大）与 X2a
  （系统边界，决定缺口有多少）。
- **可以并行的三条线**：libxpkg 与 mcpp（P、U1），规范（S1），与 X0、X1 同时开始；X4 与 X3 在 S1 之后并行；阶段 2
  里 base、luban、子索引三条线并行。
- **上游的缺口**（U2、U3、U4）不在关键路径上的前提是它们小；一个缺口需要改 openkal 的规范时，它成为关键路径上
  的任务，在 G1 或发现它的 checkpoint 处单独评审。

### 21.4 闸

| 闸 | 何时 | 通过的条件 | 不通过时 |
|---|---|---|---|
| G1 | X0、U0、S1 之后 | 每个编不过的依赖都有去处（上游修、换一个库、去掉）；规范评审通过 | 回到本文修订受影响的章节，再开始阶段 1 |
| G2 | X5c | 一棵树里全部测试通过（含 Luban 的，三个系统）；R9 的预算通过；V2 到 V7、V9、V10 都有结论 | 不导出；在分支里解决 |
| G3 | 三个代码 PR 与两个索引 PR 就绪 | 全部 CI 通过；candidate-install 在三个系统上通过；luban 的机器线对 xlings 的候选通过；自我 review（各仓库各一次，多视角）没有未处理的发现 | 不合入任何一个 |
| G4 | 发布之后 | §21.5 的每一项通过 | 修复并发补丁版本；不关闭 issue |

### 21.5 真实验证（发布后，用发布的产物）

1. 三个系统与 CentOS 7 上的 fresh-install，用的是新快照。
2. 用上一个发布做出的 home 升级：一个只做包管理的；一个带 Luban 系统（沙箱与机器各一个）的。升级后原有的包
   照常运行，系统能进入，`self doctor` 正常；`bin/` 里旧的三个文件按 §15 处理。
3. 上一个发布的客户端 `self update` 到新版本（不经安装脚本），再运行一个 shim。
4. 一个 ok 包不带 `deps` 安装并运行；另一个声明精确版本的运行器，`xlings use okrun` 换版本之后它不变；
   移除被引用的运行器时说出谁在用。
5. Windows 上项目在一个卷、home 在另一个卷：安装、切换、移除（#755 的场景在新入口下）。
6. 一个 Luban 系统里：`.oke` 直接执行；里面的 xlings 经 broker 安装一个包；宿主把一个包装进系统。
7. 被移走的每条 `xlings subos` 命令：提示里的 `luban` 命令原样可运行。
8. 并行构建（一个真实的 mcpp 项目）经 shim 的总时间与进程数，对比上一个发布。

### 21.6 工作方式

- 每个 PR 的说明里维护一张 checkpoint 表：做了什么、对应本文哪一节、与本文的偏差。偏差先改本文再改代码。
- 只改文档的 commit 不等 CI；有代码的 checkpoint 必须在三个系统上通过才进入下一个。
- 通用的缺口进上游的库（`mcpplibs.os`、mtest、openkal-image、mcpp），不在本仓库里垫一层。
- 资源：本地构建与测试不超过机器的八成；磁盘不够时删除过期的临时缓存。
- 发布后的 CN 镜像、索引 PR、main CI 的重跑按现有的发布流程。

## 附录 A：多视角自我 review（2026-12-06）

review 的对象是本文 R1 到 R10 确认之前的版本。每条发现写明处理；"已修订"的已经改进正文。

| 编号 | 视角 | 发现 | 处理 |
|---|---|---|---|
| A1 | 安全 | 作用域的拥有者原来是目录里的一条命令模板。项目的作用域在工作区里，克隆来的仓库可以带一条，xlings 在安装时会执行它 | 已修订 §6.1：记录里只放名字，命令只来自已安装的包的 `presents` 声明；项目的作用域只能是 `overlay` |
| A2 | 安全 | 同样的问题在 `runners` 配置上：项目的 `.xlings.json` 不应能带来命令 | 已修订 §7.4：配置写包的名字与版本，命令模板只来自包的 `runs` 声明 |
| A3 | 架构 | 入口原来要"找到 home"。找 home 的逻辑有两百多行（标记、配置、环境变量），放进入口就违背"入口没有逻辑"；被拷到别的卷的入口也找不到 home | 已修订 §8.1：入口只找镜像（自己旁边，或用户缓存目录），home 仍由镜像里的代码回答 |
| A4 | 稳定性 | 升级时正在运行的旧进程映射着旧镜像；Windows 上被映射的文件不能替换 | 已修订 §8.1：镜像目录按版本戳分开，旧的由 doctor 与下一次升级清理；同时到达的进程靠改名的原子性 |
| A5 | 正确性 | "分发时只读记录"不成立：手改项目的 `.xlings.json` 后记录会过期；透传给宿主与 alias 的查找依赖运行时的 PATH | 已修订 §8.3：记录带所依据文件的大小与修改时间，过期时走完整镜像；两件依赖 PATH 的事留在分发时 |
| A6 | 性能 | 原来写的是 shim 进程留着等目标程序，并行构建时进程数翻倍 | 正文 §8.3 已是"镜像只做决定，入口去执行"：POSIX 上原生目标仍是进程替换。V10 实测确认 |
| A7 | 一致性 | 下限不满足时取"最低的满足版本"，与"运行器的新版本多数是修复"的理由相反 | 已修订 §7.3、§7.4：取最高的满足版本 |
| A8 | 兼容 | 今天在不能用非特权命名空间的宿主上，钩子退到进程内的 Landlock；镜像里不能直接调它 | 已修订 §10：这一档由 `kal` 后端承担；不够时由入口提供一个宿主之门动词，不回到直接调内核 |
| A9 | 安全 | 宿主之门是一个原生的帮手，容易被读成"有特权的服务" | 已修订 §9.3：它以调用者的身份运行，不是常驻服务，没有端点 |
| A10 | 安全 | 签名只说了"签"，没有说换钥匙与开发构建 | 已修订 §11：入口里是一组公钥；开发构建接受未签名的镜像并在版本里标明；发布流程检查 |
| A11 | 架构 | Luban OS 应用在进程内链接 `luban.service`，`xlings-gui` 也是原生的：这些库必须既能做成镜像也能原生构建 | 已修订 §1.2、§11、§12.1；原生的 CI 线（R4）正好检查它 |
| A12 | 跨平台 | "xbus 是镜像"没有依据：它用共享内存区域 | 已修订 §12.1：标为目标，由 L2 的试编确认（V12） |
| A13 | 兼容 | 把宿主的 `bin/luban` 拷进系统与客户机的做法，在归档不带 luban 之后失效 | 已修订 §12.1：带进去的是自足的入口与版本模板里的 `luban:luban` |
| A14 | 兼容 | `luban:` 移到子索引后，旧客户端怎样看到它没有说 | 已修订 §15，加 V11：floor 上升，旧客户端停在上一个快照 |
| A15 | 兼容 | `xim:xdesk` 改名会动已装的路径 | 已修订 §15：已装的继续可用，升级时由 Luban 的步骤改登记 |
| A16 | 实施 | 原来的次序是先建 base 再改 xlings：要搬的代码同时在被重排，会在两个仓库之间来回 | 已修订 §17：先在一棵树里重排（`base/`、`luban/` 两个工作目录），X5 之后一次导出 |
| A17 | 实施 | 导出之后 xlings 的 main 若再改那些目录，两边会分叉 | 已修订 §17.3：最后一次导出到合入之间不合入这类改动；导出脚本可重复运行（T0） |
| A18 | 接口 | 接口 A 的调用方在等的时候，xlings 调呈现者；呈现者若再调 A 就会互相等 | 已修订 §6.1：呈现者不调用 A，写进规范 |
| A19 | 用户体验 | 第一次运行要写约 20 MB 的镜像 | 不改设计：只发生一次，不输出；CI 的基准记录这次的用时 |
| A20 | 成本 | 上游的缺口数量在 X0、X2a 之前不知道，可能把关键路径拉长 | §21.3 写明：需要改 openkal 规范的缺口单独评审；G1 是为此设的闸 |
| A21 | 成本 | xlings 的 PR 很大（约 10 万行移出，测试全部换框架） | 不拆 PR；靠 checkpoint 的次序与 G1、G2 两个闸控制；X1 之后每个 checkpoint 可以单独回退 |
| A22 | 文档 | xlings 的文档里 11（沙箱与策略）、12（根与世代）、13（macOS 与 Windows）三章讲的是归 Luban 的东西 | X3f 与 L5：这三章移到 Luban 的文档，10 章改写为视图；自述按 §14 |

没有处理、留给实施时回答的，都在 §18 的 V1 到 V13 里，各自写明了在哪个 checkpoint 得到答案。
