# 生态级统一设计：mcpp × openkal × xlings × Luban OS —— 职责划分、作用域与命令的事实、轻量环境、程序格式与运行器、仓库拆分、openkal 格式分发

- 日期：2026-12-11。状态：**实施中**（各仓库的拆分分支 `eco/split`，§26）。补充四（`2026-12-13-ecosystem-convergence-design.md`）给出自下而上的收敛与实施路线，取代 §26.6 的"主线"。补充五（`2026-12-14-version-graph-and-native-entry-design.md`）给出版本拓扑与原生入口；补充六（`2026-12-14-subos-service-and-layering-design.md`）给出 SubOS 服务、术语与分层，并修订补充四的 D82。
- 决定见 §20：R1 到 R10、D1 到 D21、D25、D26 已定；D22 到 D24 是随本文评审的建议；D27 到 D30（分层与责任归属：
  进程、终端、设备与 GPU）在子设计 `2026-12-11-openkal-layered-architecture-design.md`；各层之间的连接方式（被授予的
  端点与有版本的协议、携带句柄的通道、openkal 不命名环境的种类、全程序的停止字、沉淀到 `mcpplibs.os` 的通用能力，以及按
  大节点推进与跑 CI 的计划）在子设计 `2026-12-11-ecosystem-reference-architecture-design.md`，都是随评审的建议。
- 本文把两份设计合成一份，并取代它们：
  - `2026-12-06-ecosystem-xlings-luban-openkal-design.md`：职责、拆分、格式与运行器、入口。它的正文在这里沿用，
    §0 到 §20 的章号不变。
  - `2026-12-10-scope-records-input-design.md`：xlings [#761](https://github.com/openxlings/xlings/issues/761)、
    [#763](https://github.com/openxlings/xlings/issues/763)、[#764](https://github.com/openxlings/xlings/issues/764)、
    [#765](https://github.com/openxlings/xlings/issues/765)、[#766](https://github.com/openxlings/xlings/issues/766)
    与 mcpplibs/cmdline [#21](https://github.com/mcpplibs/cmdline/issues/21)。那份文档是在现有结构上逐个修；
    这里改为由架构回答：每个问题对应结构上的一个缺口（§2.6），在那块结构建成的 checkpoint 解决（附录 C）。
- 前置材料：#764、#763 的逐步分析与 PR #762 的审查（评审记录，不进仓库）；它们的结论已写进本文（§2.5、§9.4）。
- 范围：`openxlings/xlings`、`openxlings/libxpkg`、`openxlings/xim-pkgindex`、`luban-os/*`（两个新仓库、一个子索引、
  `luban-os-ci`）、`mcpp-community/mcpp`、`mcpplibs/cmdline`，以及按缺口向 `mcpplibs/{openkal,openkal-image,os,mtest}`
  提的改动。
- 约束：
  - Luban 是建在 openkal 体系上的用户态操作系统；xlings 是包管理器，只带"版本视图"这一种轻量环境。
  - xlings 这一轮就以 openkal 格式分发。
  - 通用设计：默认在生态内闭环（openkal），但格式与运行器不写死，可以选择、可以配置。
  - 每个仓库尽量一个 PR，用 commit 做 checkpoint；架构上不留过渡方案，不拆到以后。
  - 问题从结构上解决：不加只为绕开某个现象的判断、提示或开关。
- 依据：xlings `main`（aff3a679）的代码阅读与计数；openkal 0.26.1 的 `SPEC.md` 与 `SURFACE.txt`；openkal-image 的
  说明；一个已发布的 openkal 包（gitany 2026.12.4.1）在一台 Linux 开发机上的实测（§2.4）；xlings `main`
  （8d436ebe，协议 1.20）上作用域、记录、结果相关代码的阅读，与在已安装的 xlings 上的一次实测（§2.5）；
  cmdline `main`（0.4.1）的解析循环。
- 取代：`2026-10-20-luban-os-wuxian-workspaces-and-polish-design.md` §16（Luban 依赖 xlings 的基础模块）中的依赖方向；
  `2026-10-09-subos-architecture-design-part3.md` §4.3 的"本轮不接入 openkal"。两者的模型（内容 × 视图 × 承载、
  `Ports`、Intent）保留并在这里走到底。

- 结构：§0 到 §4 总览与分层；§5 到 §12 设计；§13 到 §19 仓库、命令、兼容、测试、联动、风险与检查；§20 决定；
  §21 到 §23 隔离、机器与生态的全图；§24 规范；§25、§26 实施计划、任务依赖与实施方式；附录；补充一（Luban OS 的
  仓库划分与平台无关的桌面，修订 §13.1 的仓库数）；补充二（openhal 的设备模型：一个设备的完整实现、放置、接口描述与
  生成）。

## 0. 一句话与文档地图

**xlings 决定一个环境里有什么；Luban 决定环境是什么、怎么运行；openkal 规定程序从环境收到什么。三者之间只有写成
规范的接口，默认实现在生态内，每一处都可以换。每条命令都作用在一个说得出名字的作用域上，报告的是做完之后的事实。**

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
| 先做什么、什么依赖什么 | §25 的任务表 | §25 |
| 一条命令作用在哪个作用域上 | 作用域的解析（一个函数） | §5.2 |
| 一个项目声明的东西写在哪 | `xlings.toml`（人写的）；命令写的状态在 `.xlings/` | §5.3 |
| 一个作用域里生效的是什么、来自哪一层 | 内容表（一个函数合成，每一条带来源） | §5.4 |
| 一条记录指的是哪份载荷 | 记录里的身份，由 store 解析成路径 | §5.5 |
| 一条命令做成了没有 | 作用域事务的事后检查 | §5.6 |
| 一个环境带哪些变量、由谁放进进程 | 内容表（包的 `envs` 与人写的 `vars`）；呈现者应用 | §5.7 |
| 一棵受限的进程树由谁启动 | 轻量环境的 kit（base）；xlings、Luban、agent 程序是使用者 | §5.8 |
| 命令的结果是什么形状 | 能力声明的记录；前端只渲染 | §6.3 |
| 一个词是选项还是数据 | cmdline（库） | §14.2 |
| 一处变化由谁跟进 | 联动表 | §17.4 |
| 一个环境是什么、隔离到哪一档 | 环境模型：一种声明，四个档位 | §5.8 |
| 一句提示长什么样 | `Diagnostic`：码、结论、来源、可运行的出路 | §6.4 |
| 一个通用能力用哪个库 | mcpp-index 里的那一个 | §13.4 |
| agent 怎样用这一切 | 对照表 | §14.3 |
| 在哪条分支上做、怎样评审、谁依赖谁的哪条分支 | 核心仓库的开发分支与一个 PR；通用仓库的修复合入并发布 | §26 |
| 隔离与机器能不能不靠外部工具 | 按程序的种类分（分析） | §21 |
| Linux 的软件在别的系统上由谁运行 | 格式表里的一行；默认是机器里一个真的内核 | §21.8 |
| 一台机器最少是什么 | 管理程序的后端、机器剖面、作为包的内核 | §22 |
| 真的内核是不是一定要一台机器 | 不一定：也可以托管在一个接口上；本轮只核对，不实现 | §21.9 |
| 生态的五个部分各负责什么 | openkal 与 openhal、mcpp、xlings、共用仓库、Luban OS | §23 |
| 有哪些规范、怎样写 | 规范清单、共同的写法、三处新内容的草案条款 | §24 |
| Luban OS 分几个仓库、桌面怎样与平台无关 | base、luban、xdesk、hal 四个仓库；openhal 的规范在 openlifa；桌面下边 openhal、上边 opensal | 补充一 |
| 一个设备怎样实现、程序怎样用 | 接口加用户态部分（必须）加内核态部分（可选），放置由实现者选；一份接口描述生成 C++、编码、用例 | 补充二 |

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
7. **命令说事实**：一条命令作用于哪个作用域、store 与作用域各发生了什么、最后生效的是什么，都是结构化的结果；
   退出码由做完之后的检查得出。#764、#765、#766、cmdline#21 是这一条的四个缺口；#763 是内容维度上缺的一项
   （变量）；#761 是系统边界上按平台而不是按能力判断的一处（§2.6）。

### 1.2 不做

- 不把第三方软件（gcc、node、Qt）变成镜像：它们是各平台的原生格式，由 `native` 这一行服务。
- 不把必须用内核专有接口的程序做成镜像：`luban-init`（机器的第一个进程）、沙箱与机器的本机后端、Luban OS 应用、
  xdesk 与 `xlings-gui`（图形栈）。它们是原生程序，但可移植的部分同样写在 openkal 上；所以 xlings 与 Luban 的库
  都要能按两种方式构建（镜像，以及把 openkal 的实现链接进去的原生程序）。
- 不定义 openkal 之外的新内核接口：openkal 不定义的（权限与所有者、身份、挂载）留在宿主之门（§9），设备（伪终端、GPU）归 openhal（D27、D28），
  需要进规范的按上游的方式提案。
- 不在本轮实现 `native`、`ok` 之外的格式的运行器；机制用一个测试用的第三种格式验证（§7.6）。
- 不做按操作系统分别取值的变量；`JAVA_HOME` 这类由包拥有的变量仍由配方声明（§5.7）。
- 不做批量更新（#766 没有要求）；不改 `subos exec` 的语义，它移给 Luban（§14.1）。
- 机器只做最小模型（§22）：不做网络、显示、块设备、快照；不做 openkal 直接建在机器剖面上的 guest；不取代现有
  的 `wsl2`、`vz`、qemu 成为默认。
- 不做 Linux 内核 ABI 的兼容层（§21.8）。
- 不实现 openkal 自己的内核（D21）：规范里只留它的位置（§23.3）。也不做"把 Linux 内核移植到 openkal 上"的托管
  形态（§21.9），只核对公开的实现能不能作表里的一行（V27）。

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

### 2.5 作用域、记录、结果与输入的现状

| 作用域 | 记录在哪 | 继承 | 命令名怎么上 PATH | 怎么进入 |
|---|---|---|---|---|
| home SubOS `<n>` | `~/.xlings/subos/<n>/.xlings.json` | 无 | 自己的 `subos/<n>/bin` | `subos use` / `subos exec` |
| 项目（匿名，无 `subos` 键） | `<p>/.xlings/.xlings.json` | 叠在当前 home SubOS 上 | `project_contributions()` 放进 PATH 上的 `bin` | 在项目目录里 |
| 项目（命名，`"subos": "<n>"`） | `<p>/.xlings/subos/<n>/.xlings.json` | 不继承 | **无**：`project_contributions()` 只读匿名那份（`src/core/xself/init.cpp:593`） | 在项目目录里 |

- **作用域**：选作用域的次序是 `--subos` / `-g` > 项目 > `XLINGS_ACTIVE_SUBOS` > home 的 `activeSubos`。读一个作用域
  内容的代码不止一处：`Config` 的项目加载（`src/core/config.cpp:1019`、`:1036`）、`project_contributions()`；层的
  次序在 `merged_workspace` 与 `version_origin` 里各写了一遍；"作用域有这个版本"由 `filter_to_subos_installed_`
  按 `installed[]` 回答，不看载荷。
- **文档与实现相反**：`docs/04-projects.md:47` 把 `"subos": "<n>"` 写成"home 里的同名 SubOS，共享"；实现是项目本地、
  不继承。两棵同名的树（`<p>/.xlings/subos/develop` 与 `~/.xlings/subos/develop`）是 #764 的现场。
- **记录**：登记记录的 `path` 是一个字符串，可以带 `${XLINGS_HOME}`（`src/core/xvm/db.cpp:744`），也可以是绝对路径；
  #765 的项目状态里就是另一个 home 的绝对路径。`kind = "files"` 的记录已经规定"两端都是相对路径"，理由写在代码里
  （`src/core/xvm/types.cppm:36`：载荷由多个 SubOS 共用，绝对路径只对写它的那个成立）；这条规则没有推广到 `path`、
  `includedir`、`libdir`。
- **声明与状态**：项目的 `.xlings.json` 从不被命令改写（`save_workspace` 的规则），`use` 写的是项目的状态文件。但生效
  次序里状态的 `active` 排在 `.xlings.json` 的钉版之后，后写的赢：人改了钉版，状态里留着旧的 `active`，改动不生效。
- **项目能带来什么**：项目文件可以声明自己的索引（`index_repos`，`src/core/config.cpp:991`），配方的钩子在
  `xlings install` 时运行。所以在一个项目里 `install`，今天就已经是信任这个项目的那一步。
- **结果**：30 个能力的 `outputSchema` 都只声明了 `exitCode`；约 50 种数据事件里，`styled_list`、`table`、
  `info_panel`、`tip`、`help` 是渲染用的。`search_packages` 先发记录 `packages` 再发 `styled_list`；`list_packages`
  只发 `styled_list`（#766）。`--json` 出现在十来条命令上，各自定义（有的写 stderr，有的每行一个对象）。
- **变量**：包声明的 `envs` 只在 `subos use`、`subos exec` 的激活代码里生效（`apply_subos_env_`），经 shim 运行一个
  程序时不带；人没有地方给一个环境记变量（#763）。
- **输入**：cmdline 的解析循环只把恰好两个字符的 `-x` 当成短选项（`src/cmdline.cppm:1097`），更长的 `-…` 词落进
  位置参数；补全的 `classify()`（`src/complete.cppm:55`）是同一条规则的另一份实现。实测：`xlings list -av` 把
  `-av` 当成过滤词，打印 `no packages installed in current subos` 并退出 0。mcpp 自己写了一段预处理来拆 `-j4`。
  生态内的版本也不一致：xlings 用 0.3.0，mcpp 用 0.4.1，mtest 的引擎用 0.0.2。
- **平台**：无权限的 Windows 上解包时建文件符号链接失败（#761）；修复 PR #762 按卷测到的能力决定是否复制，但开关
  只由"Windows 的安装器"打开，钩子里的 `fs.extract` 没有。

- **环境的几种做法**：home 的 SubOS、匿名项目、命名项目各有自己的目录布局与读法；项目今天的隔离是"视图"这一档
  （自己的环境、索引与 store，`docs/04-projects.md`），进程级的沙箱只有 home 的 SubOS 能用（`subos use --sandbox`、
  `subos exec`）；钩子沙箱与 `subos` 各自从 `confine` 组装（`src/core/xim` 与 `src/core/subos` 各一处导入）。
- **提示**：`src/core/diag.cppm` 已有 `Diagnostic`（级别、稳定的码、结论、来源、事实、出路——每条是一句话加一条可
  运行的命令），并用 `validate` 要求每条都有出路。但机器接口的 `error` 事件只带 `E_*`、`message` 与一个 `hint`
  字符串（`src/runtime/event.cppm:101`），结构在出核心时丢了；luban 没有这个类型。
- **自己写的通用库**：`modules/libs` 里有 `sha256`、`sha512`、`json`、`tinyhttps`；`apps/xdev` 里有一个自己写的
  TOML 解析器（`xlings.xdev.toml`）。mcpp-index 里有 `nlohmann.json`、`mbedtls`、`tinyhttps`、`marzer.tomlplusplus`。

### 2.6 六个问题与结构上的缺口

| 缺口 | 表现 | 问题 | 在哪里补 | checkpoint |
|---|---|---|---|---|
| ① 作用域不是一个类型，读它的代码有好几处 | 命名项目的命令不上 PATH；文档与实现各说一套；doctor 对每棵树都说"一致" | #764 | §5.2、§5.3 | S2、X3a |
| ② 记录存的是位置；声明、选择、派生状态排在同一个"后写的赢"里 | 另一个 home 的路径仍算已安装；状态盖过钉版 | #765 | §5.4、§5.5 | X3a、X3g、X4a |
| ③ "做成了"是由"没有哪一步报错"推出来的 | 报告里 `use`、`install -u` 没有切换却退出 0（E0 未复现，V14）；钉版被状态里的选择盖过（E0 复现）；"is in the store" 之后就结束 | #765 | §5.6 | E0、X3g |
| ④ 结果在核心里渲染 | `list` 没有记录 | #766 | §6.3 | X3c |
| ⑤ 参数语法不完整，解析与补全各有一份规则 | `-av` 成了过滤词，得到一个假结果 | cmdline#21 | §14.2 | U5、X2c |
| ⑥ 内容维度里没有"变量" | 只能每次 `--env`，或者为三个变量写一个包 | #763 | §5.7 | X3h、X5b |
| ⑦ 平台差异按系统判断，不按能力 | 无权限的 Windows 解不出文件链接 | #761 | §9.4 | #762 先合入；X2a |
| ⑧ 同一种能力有几份实现 | 环境有三种目录布局、两处组装沙箱；两份层序；解析与补全两份规则；自己写的解析器与哈希 | 以上各个问题的共同来源 | §5.8、§13.4 | X2a、X2c、X3d、X3i |
| ⑨ 提示的结构出不了核心 | agent 拿到的是一个 `hint` 字符串；luban 另写一套 | 对照 agent 的用法 | §6.4 | X2d |

①到⑤是同一类缺陷：**命令作用在了人没打算的东西上，并且不说。** 它们与拆分不是两件事：作用域、内容表、记录、
结果记录正是接口 A、B 要写成规范的东西（§6），变量与受限的进程树正是轻量环境的机制（§5.8）。所以不在现有结构上
先修一遍：先把拆分后的基础架构做出来，每个问题在它的结构建成的那个 checkpoint 解决（D8，附录 C）。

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
8. **作用域是一个值**。命令、分发、doctor、接口 A 拿到的是同一个解析函数给出的 `Scope`；除了它的模块，没有代码
   自己拼作用域文件的路径（lint）。
9. **声明归人，选择归命令，其余都是派生的**。声明盖过选择；派生状态可以随时由前两者与 store 重建，不参与决定。
10. **记录存身份，不存位置**。一条记录指向 store 里的一个身份；路径在使用时由本 home 解析。
11. **结果是事后的事实**。写作用域的命令在做完之后重新读一遍，再回答"做成了没有"；退出码与结果记录都来自这次读。
12. **核心给记录，前端渲染**（`AGENTS.md` 已有这条，这里补上检查）：每个能力声明它的记录；渲染用的事件不能是一个
    能力唯一的输出。
13. **语法归库**。一个词是选项还是数据由 cmdline 决定，规则是 POSIX 的；应用只声明命令树。
14. **按能力，不按平台**。"这个卷能不能建链接"由系统层回答；代码里不出现"是 Windows 就怎样"的安装逻辑。
15. **机制在基础设施，产品在它上面**。按内容表、变量与意图启动一棵受限的进程树，是 base 里的一个 kit；xlings、
    Luban、agent 程序都是它的使用者。
16. **两个名字，两种作者**。人写的是 `xlings.toml`，命令写的是 `.xlings.json`，在每一层都一样。
17. **一种能力只有一份实现**。通用的在库里（来自 mcpp-index），两个产品共用的在 base，产品只按场景使用；发现
    第二份就收掉，不并存。
18. **提示是一个形状**。命令对人或 agent 说的每一句需要对方知道或去做的话，都是同一个记录：码、结论、来源、
    可以原样运行的出路。
19. **做不到就停下并说出路，不降档**。声明要的隔离、版本、变量给不了时，程序不启动，不会悄悄换一种方式运行。
20. **模块实现，头文件收在一个封装模块里，封装模块优先来自 mwrap**（D25）。生态内每个项目的代码都是 C++ 模块
    （`.cppm` 与它的实现单元），不写自己的头文件。用到一个头文件形态的库（C 库、mcpp-index 的 `compat.*`、C 标准
    库）时，依赖的是它的 mwrap 封装模块（`mcpplibs.mwrap.<库>`，仓库 `mcpplibs/<库>-m`，按 mcpp-index 的 mwrap 规范）；
    mcpp-index 里还没有的，按同一规范新建一个 `-m` 仓库发布，供所有仓库复用，而不是在某个项目里各写一份。只有
    不可复用的（系统的内核接口、某个程序自己的平台后端）才在项目里写封装模块，每个库一个，头文件只出现在它的
    一个文件里，别处 `import` 它。测试也是这样：全部测试走 mtest（§16.1），测试代码与夹具都是模块，测试树里
    没有头文件。**代码里不写预处理分支**：按平台的分支是 `if constexpr` 加 `mcpplibs.os` 的编译期常量
    （`os::is_windows`、`os::ARCH`；镜像里是 `os::can_run_on`/`os::host()`）；只有一个系统有的接口照
    `mcpplibs.os` 的做法处处声明、只在它的系统上定义，由 manifest 的 `[target.<系统>.build] sources` 选择那个
    系统的实现单元（被丢弃的分支不使用它，分支之外的误用是链接错误），整个文件只属于一个系统的测试由
    `[target.<系统>.test] discover` 的 `!` 排除。头文件的配置宏（`WIN32_LEAN_AND_MEAN`）写在 manifest 的
    `cxxflags` 里。
21. **为 openkal 而设计，ok 镜像是首选的分发**。生态内每个仓库（xlings、base、luban、mcpp 生态的库）从设计时就
    能构建到 `<arch>-openkal`：系统接口经 `mcpplibs.os`（openkal 之上），平台差异按原则 20 的方式表达，不依赖
    只有某个系统的 C 库或头文件才有的东西。发布与安装首选 ok 镜像（一个架构一份字节，§2.4）；原生构建是镜像
    还做不到时的出路，做不到的那一项记成 openkal 或 `mcpplibs.os` 的缺口（U3），而不是在项目里留一条原生专用
    的路。新写的封装模块同样给 openkal 目标一个实现单元：能经 `mcpplibs.os` 做到的照做，做不到的回答"不支持"
    （`errc::not_supported`），让用到它的用例按能力跳过，而不是让镜像链接失败。测试也构建为镜像（§16.2）。
    拆分之后以 openkal 平台为主：构建、二进制、分发都先是镜像，平台的特殊处理压到最少。一项系统能力按这个次序取：
    ①openkal 体系的统一做法，经 `mcpplibs.os` 取得（镜像里由 `host()`、`conventions()` 在运行时回答，原生构建里是
    目标的常量）；②`mcpplibs.os` 还没有的，补到 `mcpplibs.os` 或 openkal（通用的能力进上游，§26.1），不在项目里
    写；③只有项目自己的东西（命名空间与挂载、机器的 `/etc`）才留在项目，且只写一份。不为镜像另写第三份实现：
    一个区域在原生上有自己的 POSIX、Windows 实现而镜像链接不上时，做法是把这个区域整体换到 `mcpplibs.os`，
    三个目标与镜像共用一份，而不是再加一个 openkal 单元。原生构建在 X5c 之后只剩 Linux 上的 asan 一条。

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
│   kit：subos（轻量环境）、confine、hostdoor、journal、guard、          │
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
| mcpp 生态 | 构建与打包；系统层库；测试系统；命令行的语法（cmdline） | 安装到用户的机器上 |
| 共用仓库 | 两边都链接的规范声明与 kit；轻量环境的机制（内容表、变量、意图到一棵受限的进程树，§5.8） | 包、机器、任何产品 |
| xlings | 包从索引到 store 到一个作用域；名字到程序；作用域的内容（包、版本、变量）与关于它的事实 | 沙箱、根、机器的生命周期 |
| Luban OS | 环境、系统、机器、桌面 | 包的解析与获取（它请 xlings 做） |

## 5. SubOS 模型与作用域

### 5.1 三个维度上的一条线

沿用第三部分的模型，把"承载"改名（它与 openkal 里"携带镜像的本机程序"是同一个英文词）：

| 维度 | 取值 | 归 xlings | 归 Luban |
|---|---|---|---|
| 内容 | workspace、变量、策略、身份、用户数据 | workspace（哪些包、哪些版本）、变量（§5.7）、store | 策略、身份、环境里的用户数据 |
| 视图（档位，§5.8） | `overlay`、`sandbox`、`root`、`machine` | `overlay`；声明了隔离的环境经 base 的 kit 用 `sandbox` 的机制 | 有名字、长驻的 `sandbox`；`root`、`machine` |
| 内核（原"承载"） | 本机、`wsl2`、`vz`、`native` | 本机 | `wsl2`、`vz`、`native` |

- **SubOS 仍是唯一的名词**，它是共用模型的名字，也是规范的名字（opensubos）。xlings 实现它的 overlay 这一级，
  Luban 实现其余各级。面向用户：xlings 说"环境"，Luban 说"系统"与"机器"。
- **xlings 的"轻量环境"**：全局、每个项目各一份的版本视图；以及经 base 的 kit 启动的受限进程树（§5.8）——今天只
  用于配方的钩子（§10）与声明了 `[isolation]` 的环境（§5.8）。
- **Windows、macOS 上的 Linux 内容**需要另一个内核，属于 Luban；xlings 在这些系统上管理它们自己格式的包与 ok 镜像。
- **不变量**（沿用 VIEW-CARRIER-EQ，改名 VIEW-KERNEL-EQ）：同一份内容声明在每一种内核上得到相同的 root 视图。
  现在它是规范的符合性用例。

### 5.2 作用域是一个类型（缺口①）

"一条命令作用在哪里"今天散在 `Config` 的若干成员与路径拼接里。把它做成一个值：

```
Scope {
  id         home:<名字> | project:<目录>
  declares   人写的文件 xlings.toml（项目：项目根，必有；home 的全局层与各个环境：可选）
  state      命令写的目录（home：subos/<n>/；项目：<p>/.xlings/）
  base       它叠在哪个作用域上（§5.3）；没有 base 的项目只有自己这一层
  presenter  overlay，或一个呈现者的名字（§6.1）
}
```

- **一个解析**：`view::resolve(命令行, 环境, 当前目录) → Scope`。次序不变：`--subos` / `-g` > 项目 >
  `XLINGS_ACTIVE_SUBOS` > `activeSubos`。
- **一个读写的地方**：作用域的文件只由 `view` 模块打开。`Config` 的项目加载、`project_contributions()`、分发、
  doctor、接口 A 都改成先拿到 `Scope` 再问它；`tools/lint_scope_paths.sh` 检查没有别处拼这些路径。
- **一条链**：`view::chain(Scope)` 给出自上而下的层（项目层、base、home 的全局层、内置）。§7.1 的格式表、§5.4 的
  内容表、§5.7 的变量都按这条链叠。
- **PATH 上的名字**：本 home 的各个环境与已知项目的内容表里的程序名，唯一的写者仍是 `sync_shim_tables`；一个
  名字分发到哪个版本由调用时的作用域决定，这个作用域对它没有主张时交还宿主的 PATH（§8.3）。命名项目的命令不上
  PATH（#764 的第二个缺陷）因此消失：不再有"另一份只会读匿名项目的代码"。
- 模块是 `src/core/view`（§13.2 里视图与内容表留在 xlings 的那一份）；类型与规则的声明在 opensubos 的"作用域"
  一章（§6.2），进 base，Luban 用同一个 `Scope` 说"装进哪个系统"。

### 5.3 项目的声明：`xlings.toml`，自己的一层加一个 base（缺口①，D1）

今天项目文件里的 `"subos": "<n>"` 实际含义是"项目本地、不继承"，名字却和 home 的环境在同一个命名空间里，指的又
不是同一个东西；用户文档则把它写成了 home 的那个。#764 是照文档操作得到的。模型里缺的是一个词：项目**叠在什么
上面**。同时，声明是人写的、进版本库的文件，而它今天和命令写的状态文件同名、同格式、都是隐藏文件。

**文件：两个名字，两种作者，每一层都一样。**

| 文件 | 谁写 | 在哪 |
|---|---|---|
| `xlings.toml` | 人，或者替人起草的 agent | 项目根（有它才是项目）；home 的全局层 `~/.xlings/xlings.toml` 与某个 home 环境 `~/.xlings/subos/<n>/xlings.toml`（都可选） |
| `.xlings.json` | 命令 | 每个环境自己的状态目录里：选择与记录 |

- `xlings.toml` 看得见，可以写注释，与 `mcpp.toml`、`mtest.toml` 一致。它在每一层的含义相同：声明盖过同一层的
  选择（§5.4）。home 的 `xlings.toml` 里写了 `mirror`，再运行 `xlings config --mirror` 得到的就是和钉版一样的那条
  提示。
- 所以这不是"把 `.xlings.json` 改名"。命令写的那些文件名字不动、格式不动、不需要迁移；变的是人写的那一份有了
  自己的文件。唯一需要转换的，是项目根里那份由人写的 `.xlings.json`。
- 声明的各段（`base`、`[workspace]`、`[vars]`、`[isolation]`、`[runners]`）写在 opensubos 的"声明"一章里：xlings
  读它合成内容表，轻量环境的 kit 读 `[isolation]`，Luban 与 agent 程序读的是同一份。

```toml
# 这个项目用的工具
base = "develop"        # 不写：叠在 shell 所在的环境上；"none"：只有本文件声明的

[workspace]
mcpp = "2026.12.7.2"
node = { linux = "24.21.0", default = "22.11.0" }

[vars]
ANDROID_HOME = "${home}/Android/Sdk"

[runners]
ok = "xim:okrun@0.7.3"

[isolation]             # 不写：工具直接在宿主上运行（§5.8）
network = true
write   = ["."]
```

其余的键（项目自己的索引等）与 `.xlings.json` 一一对应，对照表在规范 `docs/specs/xlings-toml.md` 里（S2）。

**base。**

| `xlings.toml` | base | 含义 |
|---|---|---|
| 不写 | shell 所在的 home 环境 | 今天的匿名项目 |
| `base = "none"` | 无，也不叠 home 的全局层 | 只有这个文件声明的东西（今天 `"subos": "<n>"` 的实际行为） |
| `base = "<名字>"` | home 的那个环境，不管 shell 在哪个环境里 | 文档原来许诺的"用 home 的那个环境"；项目的钉版仍在项目自己那层 |

- **写永远落在项目自己那层。** 两个项目以同一个环境为 base 时互不影响；base 只被读。要往 home 的环境里装，仍是
  `--subos <n>` 或 `-g`。
- **项目没有名字。** 状态目录固定是 `<p>/.xlings/`；同名的两棵树不再出现。
- base 必须是一个 overlay 的 home 环境：不存在时是现有的 `xim.subos_absent`；是一个 Luban 系统时拒绝，并给出
  对应的 `luban` 命令（项目的作用域只能是 overlay，§6.1）。

**`.xlings.json` 的有限兼容。**

1. 有 `xlings.toml`：读它，同目录的 `.xlings.json` 不再作为声明读。
2. 只有 `.xlings.json`：照旧可用。认的是规范里列出的键；`"subos": "<n>"` 读作 `base = "none"`，状态从
   `<p>/.xlings/subos/<n>/` 读。
3. **自动生成**：新客户端在这个项目里第一次运行写作用域的命令（`install`、`use`、`remove`）时，由 `.xlings.json`
   生成 `xlings.toml` 并说一行，同时把项目状态带到新布局（一次、幂等，记在状态的 `schema` 里）。只读的命令与分发
   从不写项目目录。遇到对照表里没有的键时不生成，点名那个键（不丢内容）。`self doctor --fix` 做同一件事。
4. **过期提示**：两个文件并存时，写命令说一行——`.xlings.json` 在这里已不再读，团队里没有人用更早的 xlings 之后
   可以删掉；两者的 `workspace` 不一致时把这一点写进提示。doctor 的发现项是 `legacy_project_file`。xlings 不回写、
   不同步 `.xlings.json`：它只维护一个文件。`.xlings.json` 在版本库里，由人删。
5. **旧客户端**不认识 `xlings.toml`：只有它的目录对旧客户端不是项目，命令会作用在 home 的环境上。所以提示里写的
   是"都升级之后再删"，而不是"现在删"。

文档第 04 章（中英）、agent 手册、`AGENTS.md` 里的 `.xlings.json` 随之改写；生态内各仓库与 CI 的跟进见 §17.4。

### 5.4 三类数据与一个生效次序（缺口②，D2）

| 类 | 谁写 | 在哪 | 例子 |
|---|---|---|---|
| 声明 | 人 | 各层的 `xlings.toml`（项目的那份进版本库） | 钉版（`workspace`）、`vars`、`runners`、`base`、`isolation`、设置 |
| 选择 | 命令，替人写 | 作用域的状态文件（JSON） | 登记了哪些版本、`use` 选的版本、`config --var` 写的变量 |
| 派生 | 任何流程，可以重建 | 状态目录、`bin/` | 内容表、shim 表、世代 |

- home 的全局层与各个环境可以有声明，也可以没有；没有时全部是"选择"，和今天一样。
- **生效次序由一个函数给出**：`view::compose(chain) → 内容表`。自上而下，每一层里声明先于选择：
  `项目（声明、选择）> base（声明、选择）> home 的全局层（声明、选择）> 内置`。表里每一条带 `origin`（哪一层、哪个文件、哪个键）。
- `merged_workspace`、`version_origin`、分发、`list` 的 `active`、`info`、doctor 都读这张表，层序不再各写一遍。
- **派生状态不参与决定**：手改了声明，派生的记录就过期，重新合成。§8.3 的"记录过期时走完整镜像"是同一条规则在
  分发处的形式。
- **这张表就是接口 B 交给呈现者的那张**（§6.1）：overlay 把它写成 shim 表，Luban 把它写成 `/usr` 的世代。"这个
  作用域里生效的是什么"在 xlings 与 Luban 是同一个回答。

**声明盖过选择，以及它怎样告诉人**（D2）。目标在项目的声明里被钉住时，`use` 不能让另一个版本生效，所以它不报告
成功，而是说出原因和两条出路：

```
$ xlings use mcpp 2026.12.7.2
error[xvm.pinned_by_declaration]: mcpp is pinned to 2026.11.22.1 by this project
  where:                  ~/app/xlings.toml  [workspace] mcpp
  to change the project:  edit that line, then run `xlings install`
  to switch outside it:   xlings use mcpp 2026.12.7.2 -g
```

| 情形 | 说什么 |
|---|---|
| `use` 一个被钉住的目标 | 上面的错误（非零）。`--agent` 下是一条错误事件，带 `origin`（文件、键）与 `fix`（两条命令） |
| `use X`（不带版本，列候选） | 被钉的那一行标出 `pinned by xlings.toml` |
| 钉的版本还没装 | 现有的 `xvm.pinned_version_missing`，下一步是 `xlings install`（一条命令装齐声明的） |
| 状态里留着的旧选择被钉版盖过 | 不是错误。`xlings info X` 与 `list` 的记录里 `origin` 写明生效的版本来自声明；`self doctor --fix` 清掉这条不再生效的选择 |
| 没有被钉的目标 | `use` 照常，写项目的选择 |

### 5.5 记录存身份，不存位置（缺口②，D9）

- 一条登记记录写的是**身份**（哪个 store、包、版本）与**相对载荷根的路径**（程序的 `file`，与 §7.2 是同一个字段；
  头文件与库目录同理）。没有绝对路径，也没有带 home 前缀的路径：

  ```json
  { "package": "xim:mcpp", "version": "2026.12.7.2", "store": "home",
    "programs": { "mcpp": { "file": "bin/mcpp" } } }
  ```

- **一个解析**：`store::locate(身份) → 路径 | 不在`，在合成内容表时调用，结果不写回记录。
- 后果：
  - 另一个 home 写的记录在本 home 里只有两种结果：解析得到（store 里有这个身份，项目原样可用），或者"本 home 的
    store 里没有"。后者就是普通的"需要安装"，`install` 走正常的路径。没有"悬空的注册"这第三种状态，也不需要在每个
    读记录的地方加一次路径检查。
  - home 搬家、项目目录搬家、由系统层的 store 提供载荷，都是同一条规则。
  - §7.5 的运行器记录、`kind = "files"` 的记录已经这样写；这里把它推广到每一条登记。
- 指向 store 之外的登记（用户登记的一个宿主程序）是另一种身份 `external`，路径就是它的身份，它不跨 home。借来的
  注册（今天的 `layer.home`，Luban 的用户视图）用 `store` 指明是哪一个 store。这两种的写法在 S1 定下（V15）。
- **格式只变一次**：身份与相对路径，同 §7.2 的 `file`、`format`、`runner` 一起，在 X4a 换成一个新的 `schema`。读旧
  记录时，路径在本 home 的某个 store 之下的换成身份；不在的，按 store 的目录形状认出身份，认不出则这条记录是
  "读不了"，点名并给出修法（"读不了"不是"空"）。home 的记录由迁移步骤一次带过去（`xlings.home.format`），项目的
  在第一次写时带过去。`layout` 是否上升由上一个发布的客户端读新 home 的实测决定（V9、V16）。

### 5.6 作用域事务与六条事实（缺口③）

写作用域的命令（`install`、`remove`、`use`、`update`、`config --var`、`self doctor --fix`）都经过一个函数
`view::transact(scope, want)`：

1. **`want`**：请求的终态——哪些身份在 store 里、被这个作用域登记、哪个程序由哪个版本服务、哪些变量。
2. **现状三问**：store 里有没有；作用域登记了没有；内容表里生效的是不是它。三项都满足才是"无事可做"；由差得出
   要做的步骤。
3. 执行步骤（下载、落地、登记、选择）。
4. 重新合成内容表，换代，调用呈现者（接口 B）。
5. **事后检查**：拿新表对 `want`。不满足就是失败，带诊断码与原因（被声明钉住、载荷不在、呈现者失败）。
6. 发出 `scope_change` 记录（§6.3）；退出码由第 5 步得出。

命令的实现与前端都不自己决定"成功"：没有经过第 5 步的写路径无法返回 0。这也是接口 A"把一份计划装进一个作用域"
的实现，Luban 请 xlings 往一个系统里装包时走的是同一个函数。#765 里"没有切换却退出 0"的那条路径至今没有复现
（V14），所以修法不依赖找到它：E0 先把现象钉住，再让所有写路径都过事后检查。

六条事实。它们是 opensubos 里 overlay 级的符合性用例，Luban 的各级呈现者用同一组（F6 除外，它属于 cmdline）：

| | 事实 | 由什么保证 |
|---|---|---|
| F1 | **说出作用域。** 作用域不是 shell 所在的 home 环境时，写命令的第一行说出它（`in project ~/app (over develop)`）；每条结果记录带 `scope` | `Scope` 是结果的一部分（§6.3） |
| F2 | **登记解析不到载荷，就不算已安装** | §5.5 的 `store::locate` |
| F3 | **"store 里有"与"作用域里有"是两个事实**；`install` 从不只凭前者结束 | 事务的第 2 步 |
| F4 | **装进去的就能跑到**：内容表里的每个程序名，在 PATH 上的某个 `bin` 里有 shim，分发读的是同一张表 | §5.2 的唯一读者；doctor 查的就是这一条 |
| F5 | **退出码说真话** | 事务的第 5 步 |
| F6 | **像选项的词不会变成数据** | §14.2 |

`self doctor` 的发现项由"内容表与事实的差"生成，每条事实一类（F4 对应 `project_commands_unreachable`，F2 对应
`payload_not_in_store`）；`--fix` 重建派生状态。OK 行写出检查的是哪个作用域：
`OK — project ~/app (over develop): workspace, shims, and payloads are all consistent`。

### 5.7 变量是内容（缺口⑥，#763，D3、D4）

**模型（拆分之后的样子）。** 变量和包一样是内容：xlings 存它、把它合进内容表；**应用它的是呈现者**。

| 谁 | 做什么 |
|---|---|
| 内容（xlings） | 两个来源分开存：包声明的 `envs`（包被移除时清掉它自己那段）、人给作用域的 `vars`。合成时按优先级进同一张内容表 |
| overlay 的呈现者（xlings） | 经 shim 运行一个程序时，分发把这个作用域的变量放进它的环境（§8.3）；`subos use` 的激活代码读同一张表 |
| 轻量环境与 Luban 的呈现者 | 从接口 B 的表里取，放进那棵进程树或那个会话的环境（§5.8、§12.2） |

今天包的 `envs` 只在 `subos use`、`subos exec` 时生效，经 shim 不带，这是同一个缺口：一起补上，不出现"`vars` 走
分发、`envs` 不走"两套规则。

- **存哪**：按 §5.4。项目的写在 `xlings.toml` 的 `[vars]`（声明，人写）；home 环境的由命令写进它的内容文件。
- **写法与包的 `envs` 相同**：赋值（`NAME = "值"`）与前置（`PATH = { prepend = "${projectdir}/tools" }`）。值是
  字面量，可以用现有的占位符（`${home}`、`${subosdir}`、`${xlings_home}`），项目里加 `${projectdir}`。
- **优先级**：`vars`（上层先于 base）> 进程里已有的值 > 包的 `set`（只填空着的名字）；`prepend` 照旧拼在前面。
  包不能盖掉人的导出；人写在这个环境上的值盖过宿主里偶然导出的同名变量。
- **接口**：接口 A 的能力 `scope_vars`（读、写一个作用域的变量）；`xlings config --var` 与 Luban 给系统设变量的
  命令调的是同一个。`subos_env` 的每个变量带 `source`（`user` / `package`）。

**项目的变量与信任——一条规则**（D3）：**项目的声明要改变程序怎样运行，只经 `xlings install`。**

- 声明里会改变运行的部分（装哪些版本、带哪些变量）只在 `install` 时落成派生状态；分发只读派生状态。
- 一个克隆下来、还没有在里面装过的目录：被钉的程序报现有的 `xvm.pinned_version_missing`，下一步是 `xlings install`，
  而不是悄悄用别处的版本；它的 `[vars]` 不进任何程序的环境。
- 声明变了之后（例如拉取）：钉版照常重新解析，它只是在已登记的版本里选；`[vars]` 等下一次 `install`，分发在这
  之前用的是上一次装时的变量，并说一行。`install` 的摘要列出这个项目设置的变量名（`-v` 带值）。
- 没有单独的确认步骤，也没有另一个参数。依据是现状：项目文件本来就可以带自己的索引（`index_repos`，
  `src/core/config.cpp:991`），配方的钩子在 `install` 时运行，所以 `install` 已经是"信任这个项目"的那一步；变量
  挂在同一步上，不另立机制。
- **没有按名字的限制。** 人写的变量与包的变量是同一种写法，能设的名字也一样；边界只有上面那一条。要把一个
  项目能做的事限住，用声明里的 `[isolation]`（§5.8）：那是对这个环境里每个程序都成立的边界，不靠一张名字表。

**命令**（D4）：`xlings config --var K=V`、`--unset-var K`、`--vars`，写 home 的环境（`--subos <n>`、`-g` 可以指定），
写完按 F1 说出写到了哪里。在项目目录里它不改项目文件，而是指出 `./xlings.toml` 的 `[vars]`（命令不写声明）。

变量不附带挂载：值是宿主的绝对路径而环境里看不到它时，进入时说一行，不阻止；`--env-pass` 仍然只负责放行。

### 5.8 一个环境模型：一种声明，四个档位，机制只有一份（D4、D11）

今天"环境"有好几种做法，各有自己的代码：

| 今天 | 它自己的做法 | 之后 |
|---|---|---|
| home 的 SubOS | `subos/<n>/` 与它的读法 | 一个环境，档位 `overlay` |
| 匿名项目 | `.xlings/.xlings.json`、`.xlings/subos/_/`、`project_contributions()` | 一个环境，档位 `overlay`，不写 `base` |
| 命名的项目 SubOS | `.xlings/subos/<n>/`，另一条读的路径 | 一个环境，`base = "none"` |
| `subos use --sandbox`、`subos exec` 的沙箱 | 策略、会话，自己从 `confine` 组装 | 一个环境，档位 `sandbox`；机制在 kit |
| 配方钩子的沙箱 | `xim` 自己从 `confine` 组装 | kit 的一次运行 |
| Luban 的系统与机器 | rootfs 种类的实例 | 一个环境，档位 root、machine |

它们是同一种东西：

```
环境 = 声明（xlings.toml） + 内容（xlings 合成的内容表：程序、变量） + 档位（由谁呈现给进程）
```

| 档位 | 进程看到什么 | 机制 | 机制在哪 | 怎样选 |
|---|---|---|---|---|
| `overlay` | 宿主的一切，加上这个环境的程序名与变量 | shim 表 | xlings | 声明里不写 `[isolation]` |
| `sandbox` | 只有授权的目录与网络 | 一棵受限的进程树 | base 的 kit `subos`（建在 `confine` 上） | 声明里写 `[isolation]` |
| `root` | 自己的根：`/usr` 的世代、`/etc`、身份 | 根与会话 | Luban，建在 kit 上 | 由 `luban` 创建的系统 |
| `machine` | 另一个内核 | 机器 | Luban | 同上 |

- 项目今天已经有的隔离是 `overlay` 这一档；`sandbox` 这一档今天只有 home 的环境用得上。之后它们由同一份声明选择，
  项目与 home 的环境写法相同、行为相同。这不是加一个功能，是把已有的几种做法收成一个。

**机制只有一份（base 的 kit `subos`）。**

```
Environment { 内容表, 变量, 意图：可读可写的目录、要不要网络、属于哪个作业 }
run(Environment, argv, 三个流) → 退出码
```

- 它做的事只有一件：按一张内容表、一组变量和一份意图，启动一棵受限的进程树并等它结束。它不知道"包"，也不知道
  "机器"（base 的准入规则，R1）；内容表是别人交给它的。
- 后端仍是 §10 的那张表：`kal`、外部程序（bwrap、proot）、环境已经提供的；本机后端由 Luban 经同一个 SPI 注册。
- 钩子沙箱与 `subos` 今天各自组装沙箱的两处代码收成这一个入口。

**上层按场景使用。**

| 使用者 | 场景 | 自己加什么 |
|---|---|---|
| xlings | 配方的钩子；声明了 `[isolation]` 的环境（项目、home 的环境）里经 shim 运行的每个程序 | 内容：包、版本、变量（它是内容表的来源） |
| Luban OS | 系统与机器；有名字、长驻、可以进入的沙箱 | 策略（预设、规则、策略包与判定）、根、长驻的会话与 broker、另一个内核、桌面 |
| agent 程序与运行时 | 给一个 agent 或一次任务一个运行环境 | 内容经接口 A 请 xlings 装；隔离直接链接 kit，或者只写一份声明交给 xlings |

- **分工的线**：xlings 只做"声明了隔离，就让这个环境的程序在隔离里启动"。进入一个 shell、启动与停止、往里拷
  文件、策略预设、GPU、身份，是 `luban` 的命令（R8 不变）。依赖仍是一条线：base、xlings、luban。
- **代码的线**：今天会话代码里"一次运行"的部分进 kit；"长驻与判定"的部分是 `luban.env`。文件一级的清单由 X3d
  给出（V21）；切不干净时回到本文修订，不在 kit 里留一个只有 Luban 用的入口。

**`[isolation]`：声明的是意图，不是策略。**

```toml
[isolation]
network = true
write   = ["."]                         # 相对声明所在的目录；默认只有它
read    = ["${home}/Android/Sdk"]       # 默认：只读的 store 与系统的运行时
```

- 没有新命令：分发启动目标程序时带上恰好这些授权。已经在这个环境里时不再套一层（现有的 layer-only）。
- 它只会收紧，同样只经 `install` 生效（§5.7）。
- **做不到就停下**：声明要隔离，而这台机器上没有一个后端能强制它时，程序不启动，提示说出缺什么与怎样装上
  （§6.4）；不会悄悄不加隔离地运行。各系统上能强制到什么程度在 X3d、X3i 得到结论（V2、V22）。

**运行环境与 agent。** 一个 agent 要一个运行环境，就是在一个目录里写一份 `xlings.toml`（工具、变量、隔离），运行
`xlings install --agent`，然后在里面运行；用完删掉目录。不需要专门的命令，也不需要另一种环境。链接 kit 的 agent
运行时可以不经 xlings 的分发：它经接口 A 拿到内容表，自己调 `run`。

#### 5.8.1 X3d 的切分（V21 的结论）

**今天的两处组装。** 会话（`src/core/subos/sandbox.cpp`）：实例的策略加调用 → `confine::compile` → 规格 →
`launch_argv`、`process_env`、pasta、代理 → 监督者经 `luban.confine` 启动。钩子（`src/core/xim/lua_boundary.cpp`）：
钩子的策略加调用 → `confine::compile` → 规格，**然后在规格上再改**：运行时与标准加载器路径的挂载、payload 的影子
目录、钩子日志、"透明的根"、Landlock 的可写清单、私有的 `HOME`/`TMPDIR` → 自己拼命令、环境、pasta、代理 →
`platform::worker` 启动（openkal 上经宿主之门）。第二处组装就是这些编译之后的改动：它们绕过了意图（opensubos
§5.1：后端不读策略，意图是唯一的降级），也是钩子与会话行为不一致的来源。

**切分（决定）。**

| 部分 | 去处 | 理由 |
|---|---|---|
| 家的布局 `HomeView`、接口 `Ports`、宿主能力 `Caps` 与探测 | kit `subos` | 一次运行要知道的事实；不知道包与机器 |
| 策略的数据与它的文件（`policy`、`policy_store`）、调用（`Request`）、意图与降级（`intent`）、规格（`spec`） | kit `subos` | opensubos 第 4、5 章；同一个降级给钩子与会话 |
| 后端表：编译、实现、门（`gates`）、bwrap/proot/Landlock/家重定向、提供者（今天的 `modules/confine`） | kit `subos` | §5.8 的 SPI；`kal` 一行在 V2 之后加在表首（X3i） |
| 代理的转发（`network`） | kit `subos` | `net=proxy` 是意图的一部分，钩子与会话都用 |
| 唯一的入口 `prepare(策略, 家, 能力, 调用) → {规格, 命令, 环境, pasta, 代理}` 与经 `luban.confine` 的启动 | kit `subos` | "源码里只有一处组装沙箱" |
| 会话：监督者、broker、线路、`Launch`、session-init；局面（`situation`） | 暂留 `modules/subos` | xlings 的 `subos use/exec/start` 今天还用它们；移进 `luban/env` 会让 `src/` 导入 `luban.*`。随会话命令移到 `luban`（R8，X4）一起移 |
| 实例的模型与 home 的视图（`model`、`roles`、`home_view`、`ports`）、清单（`manifest`）、对外的身份（`persona`） | kit `subos`（D68，X9 的 Y1） | xlings 与 Luban 都读写同一个实例目录；不知道"包"与"机器" |
| 宿主之门的客户端、外部程序表 | base 的 kit（D68，X9 的 Y4） | 两边都问宿主 |
| 标准加载器、图形与 GPU 的事实、根的视图 | Luban（D68，X9 的 Y3） | 关于"系统"的知识，kit 的准入规则（R1）不收 |

包名就是模块的根：`luban.subos`（模块 `luban.subos.*`）与 xlings 的 `xlings.subos` 是两个包（D69；同名包的
链接缺陷 UP-C2 的原因在使用的一侧：裸键 `i18n` 的标识是 `mcpplibs.i18n`，按完整标识声明依赖即可，mcpp#1088 请求拒绝这种声明）。

**步骤。**

1. **钩子的改动进调用**：运行时挂载、影子目录、日志、透明的根、可写清单、私有目录写成 `Request` 的授权，由
   `compile` 产生；`lua_boundary` 不再改规格。intent-eq 的金样加上钩子的几种调用（只增，已有的逐字节不变）。
2. **一个入口**：`prepare` 给出两处今天各自拼的东西；钩子的 worker 与会话都由它取命令、环境、pasta、代理。
3. **进 base**：上表 kit 一行的文件移到 `base/kits/subos`，改名为 `luban.subos.*`；`xlings.platform` 的用处
   换成 `mcpplibs.os`（缺的进 `mcpplibs.os`，§26 的上游规则）。xlings 的 `xlings.subos` 以 using 声明说它的
   词汇（与 `climodel` 相同的做法）。
4. **kal 一行**：V2 有结论后加在后端表首（X3i）。

验收与 X3d 一行相同：钩子的隔离不弱于今天（现有的 e2e 与 intent-eq）、kit 不导入 `xlings.*`、源码里只有一处组装。

## 6. 接口与 opensubos 规范

### 6.1 四个接口

| 接口 | 方向 | 内容 | 现状 |
|---|---|---|---|
| A 包 | 环境的拥有者调 xlings | 把一份计划装进一个作用域；移除；查询；预演；取作用域的内容表 | 已有（`xlings interface`、NDJSON 事件）；补"内容表"、以 `Scope` 为参数、每个能力声明它的结果记录（§6.3） |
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
| 作用域 | 身份、声明与状态各在哪、base 与链、解析的次序；F1 到 F5 及其用例（§5.2 到 §5.6）。声明文件见"声明"一章 | `Config`；`docs/04-projects.md`；`docs/specs/xlings-json.md` |
| 记录 | 登记记录的 `schema`：身份与相对路径；读旧记录的规则（§5.5） | `src/core/xvm/db.cpp` |
| 声明 | `xlings.toml`：每一层含义相同；共用的各段（`base`、`[workspace]`、`[vars]`、`[isolation]`、`[runners]`）。xlings 自己的键与 `.xlings.json` 的对照在它的 `xlings-toml.md`（§5.3） | `docs/specs/xlings-json.md` |
| 变量 | `vars` 与 `envs`、优先级、由呈现者应用、项目的声明何时生效（§5.7） | `xlings-json.md` 的 `envs` |
| 轻量环境 | 四个档位；`Environment`（内容表、变量、意图）与 `run` 的语义；`[isolation]` 到意图；后端的 SPI；做不到时的行为（§5.8） | 会话的代码；`confine` |
| 结果记录 | 每个能力发出的记录种类与字段；渲染用的事件不是契约（§6.3） | `interface-ndjson-v1.md` §7 |

- **符合级别**：`overlay`（xlings）、`sandbox`、`root`、`machine`（Luban）。每一级有符合性用例（`mcpplibs.mtest.cts`
  的条款覆盖）；现有的 intent-eq 基准与角色表测试成为其中两组。
- 规范只依赖标准库；它的声明是一个包（`opensubos`），两边链接同一份。

### 6.3 结果是记录（缺口④，#766，D10）

- **规则**：每个能力在 `outputSchema` 里声明它发出的记录种类。渲染用的事件（`styled_list`、`table`、`info_panel`、
  `tip`、`help`）不在其中，规范注明它们不是契约；文本由前端从记录渲染，所以文本与 JSON 同源。
- **检查由能力表生成**：遍历注册表，每个效果为 `read` 的能力在隔离的 home 上运行一次，必须发出它声明的记录；
  只发渲染事件的能力是失败。今天会红的有 `list_packages`（#766），其余由这条检查列出，在同一个 checkpoint 补齐。
- **`installed_packages`**（`list_packages` 发出，`styled_list` 之前）：

  ```json
  {"kind":"data","dataKind":"installed_packages","payload":{
    "scope":{"kind":"subos","name":"default"},
    "packages":[
      {"package":"xim:mcpp","namespace":"xim","name":"mcpp","version":"2026.12.9.1",
       "active":true,"programs":["mcpp"],"subos":["default"],"requested":"mcpp@latest"},
      {"package":"xim:mcpp","namespace":"xim","name":"mcpp","version":"2026.12.4.1",
       "active":false,"programs":["mcpp"],"subos":["default"]}]}}
  ```

  | 字段 | 来源 |
  |---|---|
  | `package`、`namespace`、`name`、`version` | 坐标，与 `search_packages` 的 `packages` 同形 |
  | `active` | 内容表里本行版本是否在为它的某个程序服务；没有程序的包不带此字段 |
  | `programs` | 配方声明的程序 |
  | `subos` | 持有它的 SubOS（不加 `--all` 也给） |
  | `degraded` | 原因；没有则不出现 |
  | `system` | 由系统层的 store 提供（Luban 的用户视图） |
  | `requested` | 安装时用的别名，`update` 按它走（协议 1.20） |
  | `scope` | `kind`（`subos` / `project`）、`name`；项目带 `dir` 与 `base`。F1 在机器接口里的形式 |

  `list_packages` 增加 `all` 参数。
- **`scope_change`**（每个写作用域的能力发出，§5.6 的第 6 步）：

  ```json
  {"kind":"data","dataKind":"scope_change","payload":{
    "scope":{"kind":"project","dir":"~/app","base":"develop"},
    "targets":[{"package":"xim:mcpp","version":"2026.12.7.2","store":"present","registered":"added",
                "active":{"mcpp":{"from":"2026.11.22.1","to":"2026.12.7.2"}}}],
    "generation":42,"satisfied":true}}
  ```

  默认输出由它渲染：`xim:mcpp@2026.12.7.2 is in the store; registered in project ~/app; mcpp 2026.11.22.1 ->
  2026.12.7.2`。`install_summary`、`remove_summary`、`update_summary` 带同一个 `scope` 对象。
- **`--json` 是一条规则**（D10）：命令表里效果为 `read` 的命令都接受 `--json`，stdout 是它的能力的记录（一个 JSON
  文档），诊断走 stderr；可以和命令自己的选项、过滤词一起用。这条规则在命令树的模型里（`climodel`），
  所以 `luban` 的查询命令是同一条。现有十来处各自定义的 `--json` 里，留在 xlings 的按规则收齐（V19 逐个列出差别），
  移给 Luban 的随命令过去。
- **版本**：新增的记录与能力（`installed_packages`、`scope_change`、`scope_vars`、`subos_env` 的 `source`）只增不改。
  X3c 把版本配合改用 opencaps，它们是 provides 里的名字；`interface-ndjson-v1.md` 的协议表补上这一版，并把 1.20
  的"(next)"改成 2026.12.5.3。

### 6.4 提示是一个形状（缺口⑨）

`Diagnostic` 已经在 `src/core/diag.cppm` 里，并且要求每条都有出路。这里做三件事：让它成为唯一的形状，让它完整地
到达机器接口，让它进 base。

| 部分 | 含义 | 文本里 | 记录里 |
|---|---|---|---|
| 级别与码 | note、warn、error；码稳定、可搜索、有文档 | `error[xvm.pinned_by_declaration]:` | `level`、`code` |
| 结论 | 一行，发生了什么 | 第一行 | `summary` |
| 来源 | 约束从哪里来：哪个作用域、哪个文件、哪个键 | `where:` | `scope`、`origin` |
| 事实 | 判断所依据的值 | 加 `-v` 时 | `facts` |
| 出路 | 每条是"达到什么"加一条可以原样运行的命令 | `to …:  <命令>` | `actions[{label, command}]` |
| 没动 | 存储的状态确实没有被改 | — | `nothingChanged` |

- **唯一的形状**：拒绝是它（error），"做了，但你应该知道"也是它（note、warn）——F1 那一行、"is in the store"
  之后发生了什么、`.xlings.json` 的过期提示、声明的变量还没生效。doctor 的发现项是同一个形状加上严重程度。
- **完整到达机器接口**：`error` 与新增的 `notice` 事件带整条记录。现有的 `hint` 字符串保留，它是 `actions` 的
  文本形式（只增不改）。`--agent` 下是同一条记录；需要回答的地方不询问，`actions` 里就是回答它的那个参数。
- **一处实现**：类型与渲染进 base（和 `climodel` 一起），xlings 与 luban 的每一句提示是同一个形状。码表（码、
  含义、出路）是一张表，文档与 agent 手册里的"出错怎么办"由它生成。
- **由码表生成的检查**：每个码有一个用例，在触发它的场景里把每条 `actions[].command` 原样运行一遍，并达到
  `label` 说的结果。提示里的命令不能运行，是测试失败，不是文案问题。

本文新增或改写的提示：

| 码 | 级别 | 何时 | 出路 |
|---|---|---|---|
| `xvm.pinned_by_declaration` | error | `use` 或 `config` 改一个被声明定住的值 | 改声明的那一行再 `install`；或者 `-g` |
| `xvm.pinned_version_missing`（已有） | error | 声明的版本还没装 | `xlings install` |
| `scope.elsewhere` | note | 命令作用的环境不是 shell 所在的那个（F1） | 要作用在另一个上的写法（`--subos <n>`、`-g`） |
| `scope.legacy_project_file` | warn | 项目里还有人写的 `.xlings.json` | 何时可以删；两个文件不一致时指出哪一项 |
| `scope.declaration_pending` | note | 声明的变量或隔离变了，还没有 `install` | `xlings install` |
| `env.isolation_unavailable` | error | 声明要隔离，这台机器强制不了 | 装上后端的命令；或者改声明 |
| `xim.payload_not_in_store` | error | 登记的身份在本 home 的 store 里没有（F2） | `xlings install <包>@<版本>` |
| `cli.unknown_option` | error（退出 2） | 像选项的词不是选项（F6） | 相近的选项；要把它当值时写在 `--` 之后 |

#### 6.4.1 码表与它的检查（X2d 的落地）

- **码表**：`xlings.core.diag.codes`（`src/core/diag_codes.cppm`）里一张表，一行一个码：级别、含义（一句）、
  出路。每条出路是 `label`、命令的形状（`xlings install {target}`：`{…}` 是发出时填入的部分）与它在哪里运行。
  发出的提示由 `codes::check` 对照这一行：码在表里，级别相同，每条出路的 `label` 是这一行的，命令合乎形状、
  没有 `<…>` 占位、不是一句话。`emit` 对不符合的在 debug 级报告（与 `validate` 一样：提示照常给用户）。
- **出路在哪里运行**：`here`（就在提示出现的地方）；`elsewhere`（`label` 说的别处：管理员、宿主、能回答的终端、
  有网络的机器，宿主上的另一个程序如 `luban upgrade` 也是）。`here` 的出路由场景用例原样运行并达到 `label` 说的
  结果；停在一个没人能回答的确认上的，按它自己的提示（`cli.needs_confirmation` 的出路，带 `-y` 的同一条命令）
  回答。`elsewhere` 的命令由它那个程序的命令树检查（`sudo` 一词除外：命令路径存在，写出的每个选项是那个命令的），
  它在别处的运行是那里的测试的事（broker、宿主之门、`self install`）。
- **记录可得**：`XLINGS_TRACE=diag` 把每条提示的整条记录（`to_json`）写到 stderr（`[trace:diag] {…}`），
  在命令解析之前发出的也一样；操作日志开着时同一条记录是它的 `diagnostic` 行（`xlings self log` 读得到）。
  场景用例读这条记录，不解析文本。
- **文档由表生成**：`xlings --diagnostic-codes-json`（plumbing，与 `--command-reference-json` 同类）生成
  `docs/generated/diagnostic-codes.md`；脚本检查它不过期，并按两棵命令树检查每个形状的命令路径。
  `docs/specs/diagnostics.md` 与 agent 手册指向它。
- **表与源码一致**：单元用例扫描产品源码里写出的每个码，与表比对，两边都不能多。
- **每行有证明**：有出路的行写明证明它的场景用例（`proof`）；那个用例结束时断言它运行过这一行的每条出路。
  没有出路的行（note）不需要场景。

落地时改正的出路（它们不能原样运行）：主题的三个码把"用什么代替""合法的槽""颜色的写法"放进事实，出路是
`xlings config --theme default`；`cli.needs_confirmation` 的出路是加上 `-y` 的那条命令本身，不是"re-run with -y"；
`self.upgrade_pending` 的 `details` 是 `xlings self doctor`，日志的路径是事实；`xim.download_*` 与
`subos.interactive_in_agent_mode` 填入真实的包名与 SubOS 名，不留 `<package>`、`<name>`；`xim.subos_unreadable`
的 `self doctor` 从结论里移到出路；同一个码的同一种出路只有一个 `label`（`subos.owner_only`、`cli.bad_ui_mode`、
`xim.ambiguous_target`）。场景还找到：`config --ui-mode <坏值>` 总被全局选项先拒绝，它的 `set one` 从未出现过
（全局的拒绝现在两条都给）；`xvm.not_in_subos` 的 `switch there` 没有调用方填它（删去）；`cli.<键>_needs_value`
是随键变化的码（合成 `cli.setting_needs_value`，键是事实）。

还不是这个形状的：命令里直接打印的错误与 `ErrorEvent`（例如包名有歧义时的候选、视图里"系统的索引不可用"），
它们有出路但不是 `Diagnostic`、不在码表里。改成提示是 X2d 的余下部分（与 luban 的提示改用同一个类型一起）。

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
`xlings.toml` 能选运行器，不能带来命令。

解析在登记与每次 `install`/`use`/配置变更时做（`sync_shim_tables`，唯一的写者），结果写进 shim 表的那条记录；
分发时不解析，只读记录（§8.3）。

### 7.5 绑定、保活、可见

- **绑定**：记录里存的是运行器的身份（包、版本）与由它展开的命令，不是绝对路径；home 搬家后照常成立。
- **保活**：被一条记录引用的运行器版本是 store 的一个引用；垃圾回收不删它；`xlings remove` 它时说出谁在用。
- **可见**：`xlings info <包>` 显示每个程序的格式与解析到的运行器及原因；`self doctor` 检查每条记录的运行器在不在、
  满不满足，`--fix` 重算派生的记录。
- **配置**：`runners`（`{ "ok": "xim:okrun@0.7.3" }`），三个作用域都可以写（项目写在 `xlings.toml` 里）；它是配置，不新增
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
- **记录里的环境变量**是内容表里这个作用域的变量（§5.7：人写的 `vars` 与包的 `envs`，已按优先级合好）。分发把它们
  放进目标程序的环境，对每个作用域都一样，包括项目；项目的变量是上一次 `install` 时的那一份。
- **分发镜像**（`xshim.oke`，只含分发）：选作用域（项目 > SubOS > 全局，规则不变），查一条记录，把决定写到入口
  给它的一条流上，然后结束。它不做版本解析。两件依赖运行时 PATH 的事仍在这里做：这个作用域对这个名字没有
  主张时交还给宿主的 PATH，以及一个 alias 在 PATH 上的查找。
- **记录过期时走完整镜像**：记录带着它所依据的文件（各层的 workspace 文件）的大小与修改时间。不一致（例如
  手改了项目的 `xlings.toml`）时，分发镜像把这次调用交给完整镜像，由它按今天的逻辑解析、执行并写回记录。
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
| openkal 不定义的 | 身份与所有者、提权、宿主的登记（shell 配置、用户的 PATH）、命名空间、挂载 | 宿主之门的动词，由原生程序实现；设备（伪终端、GPU）是 openhal 的（D27、D28） |
| 没有第三层 | — | 系统头文件只出现在原生程序里（lint 不变，范围缩小） |

`modules/platform` 因此消失：process、os、net、fs 约 7 700 行改用 `mcpplibs.os`；isolation 约 1 600 行按动词分到
宿主之门的两个实现里（§9.3）。`if constexpr (platform::is_windows)` 改用 `mcpplibs.os` 的编译期常量。

X2a 按区域进行，每个区域的做法相同：`mcpplibs.os` 回答的，在 `platform` 里实现一次（例如 `src/os/os.cpp`）；它不回答的
（进程自己的环境、所有者与用户库、终端背景的询问、替换运行中的程序、Windows 的目录联接、老版本也在用的锁）是宿主
之门的动词，X2b 之前由每个目标一个单元提供（`src/os/host/{posix,linux,macos,windows,openkal}.cpp`），名字只在接口里
声明一次，由清单按目标选择单元，没有预处理分支。系统的约定（列表分隔符、可执行文件后缀、空设备、索引里的系统名）
不再是按目标选择的常量：`platform::path_separator()`、`exe_suffix()`、`null_device()`、`os_name()` 一份实现，问
`mcpplibs::os::host()` 与 `conventions()`，镜像里是加载它的系统的答案；需要在编译期决定代码的分支用
`mcpplibs.os` 的编译期常量（`platform::is_windows` 等），镜像里把它们换成运行时的询问是镜像线（X5c）的事。
有持久状态或跨版本约定的（文件身份写进了槽位记录、锁与老版本互斥），换到 `mcpplibs.os` 前先核对两边一致；不一致的
留在宿主单元。

按这个做法，`modules/platform` 已没有预处理分支：每个区域（os、文件系统、网络、进程与 worker、隔离、机器的 /etc）
的系统一侧都是 `src/os/host/` 里按目标选择的单元，Linux 与 macOS 共用 POSIX 的那一份，两者不同的几处（close_range、
pidfd、SIGPIPE 的写法、本地套接字的长路径与报文、共享内存）各是 `host/linux.cpp`、`host/macos.cpp` 里的一个函数；架构
的差别是 `mcpplibs::os::ARCH` 上的 `if constexpr`。镜像（openkal）的单元已有 os、文件系统、流式运行、套接字（暂答
"镜像里还没有"）。镜像现在整个编译通过，链接停在进程一族（约 45 个名字：启动与等待、管道与轮询、信号、终端、本地
套接字与描述符、worker）。按原则 21，这一族不另写镜像单元，也不在 xlings 里留一层 POSIX 形状的表面：平台差异由
`mcpplibs.os` 屏蔽，xlings 直接用 openkal 体系的概念，调用方写的就是这些概念；平台的特殊处理只在 `mcpplibs.os`
里，且压到最少。对照如下：

| 今天 `:process` 的说法（POSIX） | openkal 的概念（`mcpplibs.os`） |
|---|---|
| `fork_process` 加 `exec_program`、`wait_process`、`exit_code` | `process::spawn(spawn_options)`、`wait` / `try_wait`、`exit_status::shell_code()` |
| 进程组、`send_signal_group`；连同它启动的一起结束 | 单元：`own_unit`、`owned_unit`，整个结束 |
| `run_argv_with_timeout`（过期杀掉；运行时终端的前台交给它的进程组） | 带时限的等待，过期结束单元；前台交给单元是下面的缺口之一 |
| 随本进程一起结束的子进程（parent-death） | `bound_lifetime` |
| `environment()`、`setenv` 后由子进程继承、`unset_env_variable` | `env::get`；子进程的环境在 `spawn_options.env` 里写明，本进程的环境不改 |
| `redirect_stdio`、`open_null`、给子进程的管道 | `spawn_options` 的 `stdio::inherit / pipe / null` |
| `route_signals`、`pending_signals`、`ignore_signals` | `interrupt::requested / wait / end_as_requested`（openkal 的停止字） |
| `last_error`、`error_text` | `os::error`、`errc` |
| `is_terminal`、`stdout_is_terminal`、`in_terminal_foreground`、`make_terminal_raw`、`terminal_size` | `terminal::interactive / foreground / raw_mode / size` |
| 本地套接字 | `ipc` 的连接与监听 |

没有对应概念的有四项：没有控制终端的会话、伪终端、在连接上传递描述符、单元运行时持有终端的前台（作业控制：
单元在自己的进程组里，碰终端就被系统停下，shell 的做法是把前台交给它，结束后收回）。按 openkal 的定位（可移植的
内核 ABI）与 openhal 的两个视角分开归位：没有控制终端的会话、单元持有终端的前台、启动时按名字授予的流是内核
ABI，按 openkal 自己的准入规则补进 openkal（SPEC 7.11、7.1、6.2），再由 `mcpplibs.os` 包装；伪终端是一个设备，
归 openhal 的终端设备（HAL 视角的提供者，在它上面启动程序是提供者的操作）；运行中的句柄传递暂留宿主之门（SPEC
第 11 节第 9 条）。都不在 xlings 里写。分层、归属规则与这几项的形状见子设计
`2026-12-11-openkal-layered-architecture-design.md`（D27 到 D30，任务 O1 到 O4、H1 到 H3）。用到它们的调用方等它们发布后再换。`become_user`、`give_to`、控制终端属宿主
之门的动词（身份与所有者，X2b）。按这张表改调用方：xlings 核心里的用法（带超时运行、无终端的 shell、Lua worker、
环境、终端、文件、错误、身份）随 X2b；SubOS 会话与 broker、Luban 的机器与桌面随 X3d 与 Luban 一侧的任务，在 U3 的
三项进了 `mcpplibs.os` 之后。改完，`:process` 与它的 POSIX、Windows 单元一起删去，`modules/platform` 只剩项目自己的
机制（命名空间与挂载、机器的 `/etc`），最终随宿主之门去 base（§9.3）。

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
| Luban 的 `luban-init`（同一个原生程序的另一个名字） | 上面这些，加：命名空间、挂载、Landlock、设备授予（GPU 与设备节点，D30）、运行中的句柄传递（暂留，D29）、虚拟机 | Luban 的镜像 |

- 外部程序仍然来自一张表（T0、T1、T2 的规则不变），管理员权限仍然只经一个入口并记日志；在没人能回答的地方
  从不询问。
- **宿主之门不提升权限**：它以调用者的身份运行，能做的就是调用者自己能做的；"提权启动"是向人或系统的提权工具
  请求，和今天一样。它不是一个常驻的服务，没有别的程序可以连接的端点。

### 9.4 按能力，不按平台（缺口⑦，#761，D5）

- **规则**：链接、硬链接、可执行位这类差异，由"这个卷能不能"回答（openkal 对硬链接已经是这样，§2.4），不由"是不是
  Windows"回答。做不到时有一条写明的替代，替代也做不了就失败停下。
- **PR #762** 的核心与这条一致，已合入 main（D5）：按卷测到的能力决定；不能建链接时，把"目标是本次解包写出的普通文件"的链接复制
  成文件，目录链接、悬空链接、指向解包根之外的仍然失败。CI 上三个系统的
  构建与单测全绿，红的四个作业都是 `xim:busybox` 下载失败（外因，重跑即可）。
- **收口**：PR 里的开关只由 Windows 的安装器打开，这是一处按平台的判断，钩子里的 `fs.extract` 也因此没有被覆盖。
  审查里另外三处（缺一条"能建链接时不复制"的测试、链接目标只读了宽字符接口、应复用 `contained_()`）与它一起，
  在 X2a 统一处理：凡是为安装而做的解包（安装器的三处、钩子的 `fs.extract`）都用同一组解包选项，只看目标卷的
  能力；开关与"是 Windows"的那一行删除。
- `fs_caps` 随文件系统一起进 `mcpplibs.os`（同在 X2a）；它没有"按卷回答能否建符号链接"时是 U3 的一条缺口。
  需求 `EXTRACT-FILE-LINK-COPY` 随测试过去。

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
- "用恰好这些授权启动这个进程"不只钩子需要。它连同"看到哪张内容表、带哪些变量"是 base 里的 kit `subos`（§5.8）：
  钩子沙箱是它的一个使用者，Luban 的会话、项目级的隔离环境、agent 的运行环境是另外几个。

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
- Luban 的呈现者从内容表里取变量放进会话的环境（§5.7），并对它的各级视图满足 F1 到 F5（§5.6）：`luban` 的命令
  同样说出作用于哪个系统，装进系统的程序在系统里跑得到。这些是 opensubos 各符合级别共用的用例。

### 12.3 Luban 是 ok 格式为原生格式的系统

- 每个 Luban 系统带运行器，并按格式表把 `ok` 注册为内核可以直接启动的格式（Linux 上是 binfmt_misc）；
  `.oke` 在里面可以直接执行。
- 格式表来自同一份声明（§7.2）：一个版本模板装了哪个运行器的包，这个系统就原生运行哪种格式。
- 内核今天是 Linux，以后可以是自己的；内核相关的语义对齐 openkal（沿用第三部分 §4）。

## 13. 仓库、包与命名

### 13.1 仓库

| 仓库 | 内容 | 依赖 |
|---|---|---|
| `luban-os/base`（新） | 规范 `opensubos`、`opencaps`；kit `subos`、`confine`、`hostdoor`、`journal`、`guard`、`climodel`、`i18n`。准入规则：xlings 与 Luban 都链接，且不知道"包"也不知道"机器" | mcpp 生态、openkal |
| `openxlings/xlings` | 包管理；入口与两个镜像；`apps/gui`、`apps/xdev`（去掉测试部分）；自己的测试、文档、发布 | base |
| `luban-os/luban`（新） | 规范 opensal、openhal、openas、openwx、openbus；其余 kit；xbus；xdesk；`os/`、`host/`；环境与机器的实现；测试（含 `luban-os-ci` 的场景）；`docs/luban`；Luban 的设计文档 | base；运行与测试时需要一个已发布的 xlings |
| `luban-os/xim-pkgindex-luban`（新） | `luban:` 子索引：`pkgs/luban`（36 个配方）、`libs/luban*.lua`、`tools/res/luban`、它的文档 | 由主索引声明 |
| `openxlings/xim-pkgindex` | `xim:`；声明子索引；`xim:xdesk` 改到 `luban:xdesk` | — |
| `openxlings/libxpkg` | xpkg 规范与标准库：`file`、`format`、`runner`、`runs`、`presents` | — |
| `mcpplibs/cmdline` | 命令行的语法与解析、补全、帮助、agent 手册的载体（§14.2）。应用只声明命令树 | — |
| `luban-os/luban-os-ci` | 场景并入 `luban-os/luban` 后归档 | — |

依赖顺序是一条线：openkal 与 mcpp 生态，base，xlings，luban。仓库一级没有环：luban 对 xlings 的需要只在运行
与测试时，用的是已发布的版本。

（补充一 D45 修订本节：`luban-os` 下是四个代码仓库，base、luban、xdesk、hal；openhal 的规范在 `openlifa/openhal`。
下面的表与这一段说的是修订前的划分，xlings、libxpkg、索引各行不变。）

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
| `xlings.cli.cmdline`（命令树到 cmdline 的转换）、由命令树生成的语法检查与 `--json` 规则 | 随 `climodel`；base 钉一个 cmdline 版本，xlings 与 luban 经它得到同一个解析器 | base |
| `src/core/view` 的类型与规则（`Scope`、内容表、登记记录的 `schema`、事务的终态与 `scope_change`） | 声明进 `opensubos`；实现留在 xlings | base；xlings |
| 会话代码里"一次运行"的部分（由意图启动一棵进程树、放变量、等它结束） | kit `subos`（轻量环境，§5.8）；"长驻与判定"的部分按下面的行去 `luban.env` | base；luban |
| `xlings.i18n`、`luban/kits/i18n` | `luban.i18n`（一个） | base |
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

### 13.4 库的来源：一种能力一个库，来自 mcpp-index

规则：通用的能力（任何程序都可能用到、不含 xlings 或 Luban 的领域知识）只有一个实现，它是 mcpp-index 里的一个
支持模块的库。仓库里自己写的那一份删除。mcpp-index 里还没有的，先作为库提上去（子设计在库的仓库里），不在
本仓库写第二份。领域代码留在产品里。

| 能力 | 现在 | 之后 |
|---|---|---|
| JSON | `xlings.libs.json` | `nlohmann.json` |
| TOML（`xlings.toml`、`mtest.toml` 等） | `apps/xdev` 里自己写的解析器 | mcpp-index 的 TOML 库（`marzer.tomlplusplus`；X0 核对它在 openkal-musl 上的构建与模块形态，V20） |
| 哈希（sha256、sha512） | `modules/libs` 里自己的实现 | `mbedtls`（`mcpplibs.mwrap.mbedtls`） |
| HTTPS 客户端 | `modules/libs` 里的 `tinyhttps` | mcpp-index 的 `tinyhttps`（X0 核对两者的关系） |
| 命令行的语法、补全、帮助 | `mcpplibs.cmdline` 0.3.0，加各程序自己的补丁（mcpp 的 `-j4`） | `mcpplibs.cmdline` 0.5.0，一个版本（§14.2） |
| 系统层 | `xlings.platform` | `mcpplibs.os`（建在 openkal 上，§9） |
| 测试 | gtest、`XTEST`、`testkit`、xdev 的分片与报告 | `mtest`（§16） |
| 配方格式与钩子 API | `xpkg` | `xpkg`（不变） |
| 归档、Lua、终端界面 | `libarchive`、`capi.lua`、`ftxui` | 不变；在 openkal-musl 上的构建由 X0 核对（V1） |
| 没有对应的库的（例如 ELF 读取） | `modules/libs` | 留在用它的那个仓库；第二个使用者出现时提成库 |

**用最新的版本。** 拆分分支上的库依赖取 mcpp-index 里的最新发布，工具（mcpp 等）取 xim 索引里的最新发布；每个
checkpoint 开始前升一次，升级带来的变化在那个 checkpoint 里处理，不钉在一个旧版本上绕开。xlings 的 `.xlings.json`
（之后是 `xlings.toml`）与 CI 里的 mcpp 随之更新。

**头文件收在封装模块里，封装模块优先来自 mwrap**（原则 20，D25）。次序是：上游自己提供命名模块的，用上游的模块（`compat.<库>` 的 `modules` 特性，例如 ftxui 7 的 `import ftxui;`）；mcpp-index 里有模块形态的（`nlohmann.json`、
`mcpplibs.*`）直接 `import`；同一个库有两种模块形态时（手写的 `mcpplibs.capi.lua` 与 mwrap 的 `mcpplibs.mwrap.lua`）用 mwrap 的那个；头文件形态的库用它的 mwrap 封装（`mcpplibs.mwrap.<库>`）；mcpp-index 里还没有 mwrap 的，按
mcpp-index 的 mwrap 规范（`docs/mwrap.md`：仓库 `mcpplibs/<库>-m`，包 `mcpplibs.mwrap.<库>`，保留上游的名字与命名空间，宏映射在
`<根>.macros`，实现依赖 `compat.<库>`）新建并发布，三个仓库与生态里别的项目一起复用（任务 U7）；只有不可复用的（内核接口、
一个程序自己的平台后端）才是项目里的封装模块，每个库一个。

| 库或接口 | 今天读头文件的地方 | 之后 |
|---|---|---|
| libarchive（`compat.libarchive`） | `src/core/xim` 的 3 个文件 | `mcpplibs.mwrap.libarchive`（mcpp-index 已有） |
| C 标准库（`<cstdio>`、`<ctime>`、`<cstdlib>`、`<clocale>`） | `src/` 与 `modules/` 的几十处 | `import std` 给出的名字；宏（`stdout`、`EOF`、`errno`）用 `mcpplibs.mwrap.libc`（已有，它不链接任何东西，实现是目标的 C 库） |
| Lua | libxpkg 与 xlings 经 `mcpplibs.capi.lua`（一份手写的 C API 封装，名字改成了 `lua::getfield` 这样） | `mcpplibs.mwrap.lua`（已有，lua-m）：上游的名字原样（`lua_getfield`、`luaL_newstate`），宏在 `.macros`；libxpkg（P2）与 xlings（X2a）换过去，`capi.lua` 不再被生态内的仓库依赖 |
| mbedtls、zlib、xz、zstd | 经 tinyhttps 与 libarchive 的 `compat.*`，产品代码不直接读 | 产品代码直接用到时是 `mcpplibs.mwrap.mbedtls`、`.zlib`、`.xz`、`.zstd`（已有） |
| ftxui（`compat.ftxui`） | `src/ui` 的 13 个文件、`src/cli` 与一个测试 | 上游 7.x 自带命名模块：`compat.ftxui` 7.0.3 的 `modules` 特性，`import ftxui;`（U7，已完成）；导入它的单元不再以文本包含任何头文件（gcc 不接受同一单元里两份标准库声明），`stdout` 一类的宏经 `mcpplibs.mwrap.libc` |
| Luban 的图形栈：SDL3、Dear ImGui、FreeType、HarfBuzz、libpng | `luban/os/window`、`xdesk` 的 `native/` | `mcpplibs.mwrap.sdl3`、`.imgui`、`.freetype`、`.harfbuzz`、`.libpng`（已有） |
| Luban 的图形栈：xkbcommon、pixman、wayland-server、wlroots、nanosvg | `xdesk` 的 `native/` | mcpp-index 没有：U7 按 mwrap 规范新建；wlroots 若只有 xdesk 一个使用者且封装不划算，留作 xdesk 的封装模块，理由写进清单 |
| 系统头文件（`<unistd.h>`、`<windows.h>` 等） | `modules/platform` | 随 X2a 消失：可移植的经 `mcpplibs.os`；其余在宿主之门的原生实现与 Luban 的本机后端里，各一个项目内的封装模块（不可复用） |
| 测试的头文件（`xtest.hpp`、e2e 的 `*_support.hpp`） | `modules/testkit/include`、`tests/e2e`、`luban/tests/e2e` | 随 X1 消失：mtest 没有头文件，夹具是模块 |

检查：一条 lint 覆盖每个仓库的整棵源码树（`src`、`modules`、`apps`、`base`、`luban`、`tests`）：`#include` 只出现在
项目内封装模块的清单里的文件中，清单是一张表（库、它的封装模块、为什么不能用 mwrap），新增一行要在 PR 里说明；
`mcpp.toml` 里一个有 mwrap 的库不能以 `compat.<库>` 被产品代码直接依赖；
自己写的头文件（`.h`、`.hpp`）不出现。它取代今天按目录分开的 `lint_c_headers.sh` 与 `lint_platform_headers.sh`。

检查：镜像的链接器已经拒绝 C 库之外的名字；另加一条 lint——三个仓库的 `mcpp.toml` 里，通用库只能来自 mcpp-index，
源码树里没有名字与上表左列相同的自写模块。

### 13.5 仓库之间怎样依赖（本轮）

base 与 luban 在这一轮一起拆出（§17），不分先后轮次。新仓库的接口在拆出的头一段时间里还会动，所以：

| 依赖 | 方式 |
|---|---|
| xlings 依赖 base；luban 依赖 base | 拆分期间：`git` 加分支，指向对方的拆分分支（§26）。合入 main 时换成 commit；**稳定之后** base 打 tag、进 mcpp-index，两边换成版本号 |
| luban 对 xlings（运行与测试时） | 拆分期间：xlings 拆分分支的 CI 产出的候选构建。合入之后：已发布的 xlings |
| 三个仓库对 cmdline、xpkg、mtest、`os`、openkal、TOML、JSON 等 | mcpp-index 的发布版本；其中本轮有改动的（cmdline、xpkg、有缺口的 mcpplibs 库）在拆分期间按 git 加分支，合入前换成发布版本 |

"稳定"的判据（D16）：base 的公开接口（opensubos 的声明、各 kit 的导出）在一次 xlings 发布与一次 luban
发布之间没有不兼容的改动。在那之前，每次改 base 的接口都是三条分支上各一个 commit，由 §17.4 的联动表与各自的
CI 发现没跟上的一方。

## 14. 命令面与用户可见的变化

### 14.1 命令

| 命令 | 之后 |
|---|---|
| `xlings subos new/use/list/remove/info` | 不变（视图） |
| `xlings subos exec/start/stop/cp/config`、`new --rootfs`、`use --sandbox/--gpu/--keep`、`list --all` | 一行拒绝，给出对应的 `luban` 命令；没有装 luban 时再给一行 `xlings install luban:luban`。这是错误信息，不是兼容代码（与移走 `subos boot` 的做法相同） |
| `luban` | 补齐上面每一项的对应命令；命令树、每条命令的效果与作用域、agent 手册、生成的参考同时更新 |
| `xlings install <ok 包>` | 不再需要 `xim:okrun`；`xlings info` 多出格式与运行器 |
| `xlings self update` | 归档里只有 xlings；见 §15 |
| 自述 | xlings：通用的包管理器（任意版本、免 root、多版本并存、去中心化索引、面向 agent）；"OS-like 隔离"这半句是 Luban 的 |
| `xlings install` / `remove` / `use` / `update` | 作用域不是 shell 所在的环境时第一行说出它（F1）；摘要分开说 store 与作用域各发生了什么（§5.6） |
| `xlings use X v`（项目里，X 被钉住） | 拒绝，说出钉在哪个文件的哪个键，并给出两条出路（§5.4 的提示） |
| 项目的声明文件 | `xlings.toml`（§5.3，D1）。只有 `.xlings.json` 的项目照旧可用，第一次写命令时生成 `xlings.toml`；两者并存时提示 `.xlings.json` 已过期 |
| `xlings list`，以及每条效果为 `read` 的命令 | 接受 `--json`（§6.3，D10）；`list` 的记录带 `scope` |
| `xlings config --var K=V`、`--unset-var K`、`--vars` | 新增：home 环境的变量（§5.7，D4）。`config` 在命令表里的作用域由 `home` 改为按作用域 |
| `xlings self doctor` | 发现项按 F1 到 F5 生成，另有 `legacy_project_file`；OK 行写出检查的作用域 |
| `-vq`、`-gu`、`-j4` | 按 POSIX 合写解析；`-1` 这类词要写在 `--` 之后（§14.2） |

### 14.2 输入：语法归 cmdline（缺口⑤，cmdline#21，D6、D7）

规则同 POSIX Utility Syntax Guideline 5 与 `getopt()`；作为 cmdline 仓库的子设计落地（它的 `.agents/docs/`）：

| 输入 | 结果 |
|---|---|
| `-vq` | `-v -q` |
| `-vc FILE`、`-vcFILE` | `-v`，`-c` 的值为 `FILE`：需要值的字符吃掉词的剩余部分；剩余为空时吃下一个词 |
| `-cv`（`c` 需要值） | `-c` 的值为 `v` |
| `-vx`（`x` 未定义） | `unknown-option`：`unknown option: -x (in -vx)` |
| `-version`（`v` 已定义，`e` 未定义） | `unknown-option`；`version` 是长选项时建议 `--version` |
| `-1`、`-5`（没有定义数字短选项） | `unknown-option`，提示 `--` 之后的词按值处理 |
| `-`、`--` 之后的词、trailing 参数填上之后的词 | 不变 |

- 每个字符的查找与现有的两字符分支相同：先查本命令，再查全局。`-gu` 里的全局 `-g` 照常生效。
- 解析与补全的 `classify()` 共用一个拆分函数，两者不再各有一份规则。
- 不加开关：没有已知的使用方需要关掉它，多一个开关就多一条没人测的分支（D6）。
- 版本 **0.5.0**：以前被当作位置参数的词现在要么被解析，要么报错，是行为变化。发布 = 版本号、tag、mcpp-index 的条目。

| 使用方 | 现在 | 之后 |
|---|---|---|
| xlings | 0.3.0 | 0.5.0（X2c，已换：发布的版本号；V17 没有差异） |
| luban | 经 `xlings.cli.cmdline` | 经 `climodel`，与 xlings 同一个版本（X2c） |
| mcpp | 0.4.1，自己拆 `-j4` | 0.5.0，删掉那段预处理（U5，mcpp 的一个小 PR） |
| mtest 的引擎 | 0.0.2 | 0.5.0（U2；X1 之后 xlings 与 Luban 的测试由它运行） |

- **由命令树生成的检查**（在命令树的模型里，xlings 与 luban 各跑一遍）：每条命令，任意两个不带值的短选项合写与
  分开写得到相同的结果；任何以 `-` 开头、不是已声明选项的词是用法错误（退出 2），除非它在 `--` 之后或在 trailing
  参数之后。需求 `CLI-SHORT-CLUSTER`。
- cmdline#21 在上游缺陷登记 xlings#741 里记一条（症状、受影响的命令、上游；xlings 用上 cmdline 0.5.0 时移除）。

### 14.3 agent 原生

不是给 agent 另做一套接口：上面每一条结构都是为"程序来用"成立的，人用的文本是它的渲染。

| agent 需要的 | 由什么给出 |
|---|---|
| 不用猜语法 | POSIX 的语法在库里（§14.2）；命令树是数据，手册由它生成（`--agent-skill-doc`） |
| 不用解析文字 | 每个能力声明它的记录；`--json` 是规则；NDJSON 事件流（§6.3） |
| 知道作用在哪 | 每条记录带 `scope`（F1） |
| 知道做成没有 | 退出码来自事后检查（F5）；`scope_change` 分开说 store、登记、生效各发生了什么 |
| 出错知道下一步 | 提示的 `actions` 是可以原样运行的命令，并且被测试运行过（§6.4） |
| 不会卡在询问上 | `--agent` 从不等输入：失败并给出回答它的那个参数（已有的规则） |
| 先看再做 | 预演与执行是同一个记录：预演给出带 `planned` 的 `scope_change`，执行给出同一个形状 |
| 用文件说要什么 | `xlings.toml` 声明工具、变量、隔离；`install` 把它变成事实，重复运行结果相同 |
| 有自己的运行环境 | 一个目录加一份声明就是一个环境；`sandbox` 档位由 kit 给（§5.8）；做不到时停下并说出路 |
| 换一个产品不用重学 | 命令树的模型、提示、记录的规则都在 base，`luban` 是同一套 |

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
| 只有 `.xlings.json` 的项目 | 照旧可用：认规范里列出的键，`"subos": "<n>"` 读作 `base = "none"`，状态在原处。新客户端第一次在里面运行写命令时生成 `xlings.toml` 并说一行，状态带到新布局；`.xlings.json` 留给人删 |
| `xlings.toml` 与 `.xlings.json` 并存 | 读 `xlings.toml`。写命令提示 `.xlings.json` 已不再读、何时可以删；两者的 `workspace` 不一致时指出。xlings 不回写、不同步 |
| 旧客户端遇到只有 `xlings.toml` 的目录 | 它不认为这是项目，命令会作用在 home 的环境上。所以提示写的是"团队都升级之后再删 `.xlings.json`" |
| home 与各环境里命令写的 `.xlings.json` | 名字不动、格式不动、不迁移。`~/.xlings/xlings.toml` 与环境的 `xlings.toml` 是新增的、可选的声明 |
| 声明了 `[isolation]` 而这台机器强制不了 | 程序不启动，提示说出缺什么（§5.8）。不会不加隔离地运行 |
| 生态内的仓库与 CI | 各仓库的 `.xlings.json` 换成 `xlings.toml`；按这个文件算缓存键的地方（CI、mcpp 的缓存）改键名（§17.4） |
| 登记记录（存位置改为存身份） | 读的一方两种都认；home 的由迁移步骤一次带过去，项目的在第一次写时；`layout` 由 V9、V16 的实测决定 |
| 在两个 home 之间来回使用的项目目录 | 记录在两边都能读：解析得到就用，解析不到就是"需要安装" |
| 依赖"`use` 盖过项目钉版"的用法 | 被拒绝并给出两条出路（§5.4）。有意的变化，写进发布说明（没有找到这样的测试或文档） |
| 克隆之后没有 `install` 过的项目目录 | 被钉的程序报 `xvm.pinned_version_missing` 并指向 `xlings install`；它的 `[vars]` 不生效（§5.7） |
| 把 `-1`、`-av` 这类词当位置参数的脚本 | 用法错误（退出 2），提示写在 `--` 之后。xlings 自己的命令与文档里没有找到这种用法 |
| 结果记录 | 只增不改；`styled_list` 继续发，规范注明它不是契约 |
| 只读 `list` 文本的脚本 | 文本不变；`--json` 是新增 |
| 输出措辞（"is in the store"、doctor 的 OK 行、cmdline 0.4.x 的帮助） | `tests/fresh-install/` 里断言发布文本的套件同步修改 |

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

**全部测试走 mtest，测试里没有头文件**（原则 20，D25）：

- **一个框架**：C++ 的用例是 mtest 的对象（`Suite`/`UTest`/`E2E`），脚本是 `mtest.toml` 的程序（`[discover.*]`、
  `[programs.*]`，第 0 级以退出码为结果），由同一个引擎选择、分片、出报告、过台账。没有 gtest，没有自己的运行器、
  分片器或报告器；`mcpp test` 构建并运行同一批程序。
- **mtest 的写法**：循环里区分"哪一项失败了"用嵌套的用例（`test(name) = [&] { ... };`），不用跟踪宏；
  不满足前提用 `skip(理由)`，能力用 mtest 的能力属性，平台用 `only{}`/`except{}`，需求用 `clause{}`。
- **模块**：测试文件 `import` 被测的模块、`mcpplibs.mtest` 与夹具模块（xlings 的 `xlings.test.support*`，
  Luban 的 `luban.test.support.*`），不写也不读自己的头文件。夹具模块里的函数是模块的普通函数（不是
  `inline`），定义在模块里编译一次。
- **系统接口**：测试要的系统调用先用被测项目的平台模块（xlings 的 `xlings.platform`：`get_pid`、`is_root`、
  环境变量）与 `import std` 给出的名字；C 标准库的宏用 `mcpplibs.mwrap.libc`。一个测试要直接驱动内核接口
  （套接字、伪终端、seccomp、进程信号）时，名字来自测试树里唯一的一个封装模块（`xlings.test.support.sys`），
  头文件只在它按目标的实现单元里，与产品代码的封装模块同一条规则。
- **不写预处理分支**（原则 20）：平台用 `if constexpr` 加 `mcpplibs.os` 的常量，或 mtest 的 `only{}`/`except{}`；
  `xlings.test.support.sys` 的接口单元不读头文件、处处声明，实现单元按目标由 manifest 选择（Linux、macOS 的
  POSIX 单元，Linux 的单元，Windows 的单元；镜像目标的单元在测试镜像的任务里加上，按原则 21 回答"不支持"）。
  只属于一个系统的测试文件由 `[target.<系统>.test]` 排除。`mcpplibs.os` 不改写本进程的环境，所以测试改环境变量
  经封装模块；跑一个程序优先用 `mcpplibs.os` 的 `process`，伪终端与作业控制它还没有（U3 的缺口），留在封装模块。
- **守住它**：覆盖整棵树的头文件 lint（§13.4）把测试树算在内：测试树里只有那一个封装模块的实现单元可以
  `#include`，任何文件不写 `#if`/`#ifdef`/`#define`。

X1 与 X2a 找到的上游缺口（U2 是 mtest 的，U3 是 `mcpplibs.os` 的）。每一项在 xlings 里的替代写在 `tools/ci/tests.py`
、测试的封装模块或 `platform` 的宿主单元里，带着缺口的编号，缺口发布后删掉：

| 缺口 | 现在 | 要的 | xlings 里的替代 |
|---|---|---|---|
| U2 | `mtest.toml` 写了 `[host]` 时每次运行都先 `mcpp test --no-run` | `mtest run --no-host`：只跑 `mtest.toml` 列出的程序（没有构建的脚本 job、gate） | `tests.py --no-host`、`gate`：读一份去掉 `[host]` 的 `mtest.toml` |
| U2 | 主机的参数只在 `[host] args` | 一次运行给 mcpp 的参数（`--profile asan`） | `tests.py --host-args` |
| U2 | 用例里问不到"到目前为止失败了没有" | `current_case_failed()` | 已解决：mtest 0.11.4（mcpp-community/mtest#35），夹具在非致命的失败后也保留 home |
| U2 | 能力的判定只回答真假，跳过的理由是"its test does not hold" | 判定带理由，跳过时写出 | 无；夹具的 `probe()` 有理由，未接到 mtest |
| U2 | `mtest gate` 判一次运行，没有 `--group`；`ci report` 只报告、总是成功（X1 的 `gate --group` 是用法错误，report 每轮都失败） | `gate --group`：一个组的结论 | 已解决：mtest 0.11.6（mcpp-community/mtest#37），并加了台账的 `hosts`、`tags`；`tests.py gate` 用 `mtest gate --group`组里的运行 |
| U2 | `mtest ci coverage` 判一个组的全部程序，不分主机：一个系统的 CI 组里没有另一个系统的运行，只在那里运行的用例都算"没跑" | `coverage --host`：只判本主机该跑的；`[discover]` 的 `exclude`（另一程序运行的脚本） | `tests.py gate`：只在别的系统运行的问题留给那个系统；`run_all.sh` 的 ORPHAN_EXEMPT 以 `--exclude-program` 除去（mtest 0.11.5 起 coverage 才应用它，mcpp-community/mtest#36） |
| U2 | `--shard i/n` 按程序分：一个程序（`tests/unit`，1,810 个用例）整个落在一台机器上 | 按用例分片（一个程序的用例按预计时间分到几台） | `UNIT_SHARDS` 不超过程序数（4） |
| U2 | 期望的消息（`<<` 的右边）不论成立与否都求值（没有宏） | 消息惰性求值（一个返回字符串的函数） | 已解决：mtest 0.11.4 的 `<< [&] { ... }` 只在失败时调用；有代价或有副作用的消息这样写 |
| U2 | 测试程序不认识的选项被忽略，照常跑全部用例 | 不认识的选项是用法错误（退出码 2），`--help` 打印用法 | 无 |
| U3 | `process` 不能在伪终端上启动程序，没有作业控制 | 没有控制终端的会话与单元持有前台进 openkal（D28，任务 O1 到 O3）；伪终端是 openhal 的终端设备（H1） | 前一半已解决：openkal 0.26.3、`mcpplibs.os` 0.4.11（`no_terminal`、`foreground`）；伪终端仍在封装模块与会话的终端一步，等 H1 |
| U1 | `mcpp test` 的模式是名字的子串，没有排除：能选中 `tests/unit` 的模式也选中 `luban/tests/unit`，Luban 的 CI 暂停时它的测试程序照样编译（xlings#741 UP-C3） | 以 `!` 开头的模式排除名字含有其余部分的测试，且不构建它（mcpp-community/mcpp#1087） | 拆仓库解决：`luban/tests` 里 xdesk、hal、base 的库的测试随它们导出（CI 拆分的阶段一、二），Luban 自己的随导出点二离开，此后本仓库只有 `tests/unit`、`tests/e2e`，模式不再有歧义；在那之前 Luban 的 CI 暂停时不构建 `luban-os`、`xdesk-app`（`tools/ci/dev_build.sh`），用例在运行时排除（`--exclude-tag luban`） |
| U1 | 依赖分支移动之后，过期的 `mcpp.lock` 或从缓存恢复的 `~/.mcpp/git` 让一个 git 依赖里的路径依赖与同一个包的 git 依赖冲突（`requested as both a git dep … and a path dep …`，xlings#741 UP-C4） | 一个仓库的包在一次解析里取同一个提交，仓库内的路径依赖与指向它的 git 依赖是同一个包（mcpp-community/mcpp#1089） | CI 的缓存不含 `~/.mcpp/git`，恢复后删除；本地在依赖的分支移动后删除 `mcpp.lock` |
| U1 | 项目索引的 `rev`（`[indices] x = { url, rev }`、`mcpp index pin`）不生效：mcpp 不把它交给 xlings，索引总是取默认分支的最新提交，也不报错；于是索引的分支不能像依赖那样按 git + 提交交叉验证 | mcpp 把 `rev`/`tag` 写进 xlings 的 `index_repos`，xlings 的索引仓库按它取出（取不到时报错） | 无：索引的修复（mcpp-index#1011）要发布后 xlings 的 CI 才用得到 |
| U3 | `ipc` 的连接不能带描述符 | 本地连接上收发描述符 | 已解决：`mcpplibs.os` 0.4.11 的 `channel`（消息带通道与流）、0.4.12 的 `stream::standard`、0.4.13 以交来的流启动程序；会话一族改用它（会话族设计 S4） |
| U3 | `process` 的单元不是一个没有控制终端的会话：子程序要问人时会等在终端上，而不是立刻失败 | `spawn_options` 的"自己的会话" | 已解决：`mcpplibs.os` 0.4.11 的 `no_terminal`；`platform.stream` 一份实现（会话族设计 S3a）。Windows 上它是脱离控制台，后代各得一个控制台（xlings#741 UP-W1），那里不用它 |
| U3 | `process` 启动的程序默认得到的是本程序启动时的环境（openkal 在启动时记下 envp），本程序之后设的变量（`setenv`）不在里面 | 不是 `mcpplibs.os` 的缺口：openkal 的概念里本进程的环境不改，子进程的环境在 `spawn_options.env` 里写明（§9.1 的对照）；xlings 改为写明它，不再 `setenv` | 在调用方改完之前：`platform_impl::live_environment()` 与 `with_live_environment`，需求 `PLATFORM-SPAWN-LIVE-ENV`；随 X2b 删去 |
| U3 | `process` 的标准错误不能直接写到一个文件 | `stdio` 加"到文件" | `platform.duplex` 用一个读线程把它抄进日志 |
| U3 | 锁不一致（已核对）：`fs::lock` 在 Linux 上是 OFD 记录锁（`F_OFD_SETLK`），xlings 与它的老版本用 `flock`，Linux 上两种锁互不排斥，升级时新老两个 xlings 会同时以为自己拿到了锁；文件身份（`identity_of`）与槽位记录里写下的设备号是否同一编码未核对 | `mcpplibs.os` 写明锁的种类；xlings 的过渡是一段时间里同时拿两种锁，之后只拿 `fs::lock` | 宿主单元里的 `FileLock`、`file_identity` |

### 16.2 CI

| 仓库 | 线 |
|---|---|
| base | lint；镜像在 Linux、macOS、Windows 与 aarch64 上测试；opensubos 的符合性；稳定之后发布到 mcpp-index（§13.5） |
| xlings | 一个构建 job（两个架构的镜像）；入口按系统构建；unit 分片与 e2e 在 Linux，测试镜像在 macOS、Windows、aarch64 上运行（不再编译）；一条原生构建的线（Linux，带 asan：既是内存检查，也证明源码没有锁死在镜像上）；shim 与启动的基准；candidate-install；发布后的 fresh-install |
| luban | lint；镜像与 `luban-init`；unit 与沙箱 e2e；桌面线（虚拟显示）；机器线（KVM，原 `luban-os-ci` 的 L2 到 L6）；对钉住的 xlings 发布版必过，对 xlings main 每晚一次只作预警 |
| xim-pkgindex | 现有；加配方检查：`runner` 必须在 `deps` 里、`runs` 的命令模板可展开 |

xlings 的 CI 去掉：`LUBAN_CI` 开关、`xlings-ci-luban-fresh.yml`、各工作流里的 Luban job、沙箱的主机矩阵里属于
隔离的场景（它们随环境的实现到 luban）。

### 16.3 由表生成的检查

缺口①到⑤各是一类问题，不是一处。每一类配一条由数据生成的检查，新加一条命令、一个能力、一种作用域时自动被覆盖：

| 检查 | 由什么生成 | 防的是哪一类 |
|---|---|---|
| 作用域的符合性（F1 到 F5） | opensubos 里 overlay 级的条款；Luban 的各级用同一组 | #764、#765 |
| 能力契约：每个 `read` 能力发出它声明的记录 | 能力注册表 | #766 |
| 命令行语法：合写等价、像选项的词不成为数据 | 命令树 | cmdline#21 |
| 作用域路径的 lint | — | 出现第二处读作用域的代码 |
| 提示的出路：每条 `actions[].command` 原样可运行 | 码表 | 提示里的命令过时或写错 |
| 库的来源 lint | 三个仓库的 `mcpp.toml` 与源码树 | 自己再写一份通用库（§13.4） |
| 头文件的 lint | 封装模块的清单（§13.4） | 头文件散进使用它的单元；自己写的头文件（原则 20） |

新的需求 ID（`tests/requirements.toml`；X1 之后进 mtest 的台账）：`SCOPE-BASE`、`SCOPE-LEGACY-FILE`、
`SCOPE-FOREIGN-RECORD`、`SCOPE-PIN-PRECEDENCE`、`SCOPE-TXN-POSTCONDITION`（含 `use` 与 `install -u` 的退出码）、
`SCOPE-STORE-HIT-REGISTERS`、`SCOPE-VARS`、`SCOPE-VARS-PROJECT-INSTALL`、`RECORD-IDENTITY-MIGRATION`、`LIST-RECORDS`、
`CAPABILITY-RECORD-CONTRACT`、`CLI-SHORT-CLUSTER`、`DOCTOR-SCOPE-REACH`，`ENV-SANDBOX-DECLARED`、`ENV-SANDBOX-UNAVAILABLE`、`DIAG-ACTIONS-RUNNABLE`，以及 #762 带来的
`EXTRACT-FILE-LINK-COPY`。

## 17. 各仓库的 PR、checkpoint 与跨仓库顺序

### 17.1 先在一棵树里把层次做对，再按目录导出

重排在 xlings 的 PR 分支里完成：要去 base 的代码放在顶层 `base/`，要去 luban 的放在 `luban/`，名字已经是最终
的名字，lint 检查导入方向（`base/` 不导入 `xlings.*` 与 `luban.*`；`src/` 与 `modules/` 不导入 `luban.*`；
`luban/` 对 xlings 只经接口）。四个接口先在一个进程里落地，再变成进程之间的协议。这样每一步都有同一套 CI 作
基线，导出只是目录拆分加把路径依赖换成版本依赖。

这两个顶层目录是 PR 分支里的工作布局，不出现在合入后的 main 上：导出完成后 X6 把它们从 xlings 删除。

### 17.2 PR 与 checkpoint

一列车（D8）。六个问题不另开 PR：每一个在它的结构建成的那个 checkpoint 解决，对照见附录 C。cmdline 的改动是一个
上游的小 PR，先合先发。

| 仓库 | checkpoint（每个是一个 commit；除 X0 的镜像线外 CI 必过） |
|---|---|
| 上游（按缺口，各一个小 PR，先合先发） | `cmdline`（U5：POSIX 合写，0.5.0）；`mcpp`（`emit xpkg` 生成 `file`/`format`/`runner`；升到 cmdline 0.5.0）；`mcpplibs.os`、`openkal-image`、`mtest`（X0、X2、X5 列出的缺口） |
| libxpkg（一个 PR） | P1 规范：`file`、`format`、`runner`、`runs`、`presents`；P2 标准库 `xvm.add`；P3 检查与测试 |
| xlings（一个 PR） | X0 试编与缺口清单（镜像线先允许失败）；E0 三组现象的复现；X1 测试转到 mtest（含 `luban/tests`）；S1 `opensubos/SPEC.md`（在 `base/specs/`）；S2 `xlings.toml` 的规范；X2 系统边界：`mcpplibs.os`（带按卷的能力）、宿主之门，`base/kits` 成形（`climodel` 钉 cmdline 0.5.0，kit `subos`）；X3 作用域与内容表、四个接口、作用域事务、变量，胶合层三分，环境的实现移到 `luban/env`，`subos` 命令面收窄，`luban` 命令补齐；X4 格式与运行器，登记记录换一次格式；X5 入口、分发镜像、shim 表、预算基准（镜像线从此必过）；X6 在两个导出点删除 `base/` 与 `luban/`，改为按分支依赖 base（§26.3）；X7 发布流程、CI、文档、`AGENTS.md`；S3、K0 机器的规范与核对（导出点二之前写在 `luban/specs`） |
| base（一个 PR） | B0 在导出点一按目录导出（带历史，§26.3）；B1 清单、lint、`AGENTS.md`；B2 CI（三个系统与 aarch64、符合性）；B3 给出 xlings 与 luban 钉住的提交（稳定后才发布到 mcpp-index） |
| luban（一个 PR） | L0 从同一分支导出（带历史）；L1 依赖换成 base 的版本与已发布的 xlings；L2 镜像与 `luban-init`、格式注册（先试编，列清单）；L3 并入 `luban-os-ci` 的场景；L4 CI 与发布；L5 文档与设计文档的迁入；K1a 到 K1d、K2a、K2b 机器的最小模型（§22.5） |
| xim-pkgindex-luban（一个 PR） | 从主索引导出 `luban:` 的四处；它的检查与发布 |
| xim-pkgindex（一个 PR） | I1 `xim:okrun` 的 `runs`；I2 声明子索引、移走 `luban:`、`xim:xdesk` 改名；I3 ok 包的配方改成 `file`/`format`；I4 xlings 的新版本（发布后） |

### 17.3 合入与发布的顺序

核心仓库本轮不合入 main（§26；通用仓库的修复随各自的 PR 合入并发布）：下面的 1 到 3 在各自的拆分分支上进行，4 到 7 是合入，何时开始另行决定（§26.5）。

列车之外、现在就可以做的（都不是替代品）：#762 合入（D5）；cmdline 的 0.5.0 在它自己的仓库里发布（U5）；在
#764、#765 下回复现在的用法（往 home 的环境里装用 `--subos <n>`）与本设计的链接。六个问题的修复随这一列车的
发布到达，在那之前 main 上没有针对它们的改动。

1. 上游的小 PR 与 libxpkg 的 PR 合入并发布（xlings 的 main 只依赖已发布的版本）。
2. xlings 的 PR 做到 X5：一棵树里全部通过，包括 Luban 的测试（PR 带 `ci:luban`）。
3. 导出 base 与 luban（两个导出点，§26.3）；两个新仓库的 PR 与 xlings 的 PR 一起推进。xlings 与 luban 都按 git 加
   分支依赖 base（§13.5）。luban 的 PR 用 xlings 的 PR 的 CI 产物联调。
4. 三个 PR 都通过，且 candidate-install 在三个系统上通过之后，按这个次序合入：base、xlings、luban（两边钉的是 base main 上的提交）。
   从最后一次导出到 xlings 的 PR 合入之间，xlings 的 main 上不合入碰 `base/`、`luban/` 所对应目录的改动。
5. xlings 发布，推 CN 镜像；索引 PR 的 I1 到 I4；发布列车。
6. luban 发布，推 CN 镜像；子索引的版本。
7. 真实验证（§25.5），通过后才算完成。

### 17.4 生态联动

一处变化由谁跟进、没跟上时由什么发现：

| 变化 | 谁跟进 | 怎样发现没跟上 |
|---|---|---|
| cmdline 发新版本 | base 的 `climodel`（拆分前是 xlings）；mcpp；mtest 的引擎 | 由命令树生成的语法检查，xlings 与 luban 各跑；cmdline 自己的规则表 |
| opensubos 的一章变了 | xlings（overlay 级）；luban（其余各级） | 符合性用例；共读的格式带 `schema`，读到更新的拒绝并说出要升级哪一个 |
| 接口 A 的记录种类或字段变了 | luban 的调用方；agent 手册；文档 | 能力契约检查；握手的 provides 与 needs；luban 对钉住的 xlings 必过、对 main 每晚一次 |
| 登记记录的 `schema` 变了 | xlings；读同一个 home 的 luban | 迁移步骤的测试；上一个发布读新 home 的实测 |
| libxpkg 加字段 | xlings；mcpp（`emit xpkg`）；索引的配方检查 | 索引的 CI；配方版本声明的最低客户端 |
| xlings 发布 | 索引（`bump_index.py`）；CN 镜像；luban 钉的版本 | fresh-install；luban 的机器线 |
| openkal 或 `mcpplibs.os` 的一项能力（例如按卷回答能否建链接） | xlings 的解包；luban 的根 | 按能力写的用例（`EXTRACT-FILE-LINK-COPY`） |
| 项目的声明文件改为 `xlings.toml` | 生态内每个仓库的项目文件；CI 与 mcpp 按这个文件算的缓存键；文档、agent 手册、各仓库的 `AGENTS.md` | `SCOPE-LEGACY-FILE`；doctor 的 `legacy_project_file`；各仓库自己的 CI |
| 轻量环境的 kit 的接口变了 | xlings（钩子）；luban（会话）；链接它的 agent 程序 | kit 自己的用例；两个产品的 CI |
| 上游的缺陷 | xlings#741 的登记 | 条目里的"何时移除" |

## 18. 风险与待核对

每一项写明在哪个 checkpoint 得到答案；答案改变设计时回到本文修订。

| 编号 | 事项 | 何时 |
|---|---|---|
| V1 | xlings 的依赖在 openkal-musl 上能否构建：tinyhttps、mbedtls、cmdline、json 已有先例；ftxui、libarchive、lua、xpkg 未验证。**结论（X0，mcpp 2026.12.7.2、openkal-platform 0.32.3）**：都能编译并链接进一个镜像——capi.lua 与 lua、cmdline、ftxui、nlohmann.json、libarchive 与它的五个压缩库、tinyhttps 与 mbedtls、xpkg。xlings 自己的构建停在 `modules/platform`（系统头文件），它由 X2a 换成 `mcpplibs.os`；第三方一侧没有缺口。X2a 的 os 区域之后（ftxui 7.0.3 也在镜像里编译），它停在 `PATH_SEPARATOR`、`OS_NAME` 这两个构建所为的系统的常量，即镜像线要改成询问 `host()` 的地方（X5c） | X0 |
| V2 | 各系统的 openkal 实现对"授权启动"强制到什么程度（文件、网络），够不够做钩子沙箱的第一后端 | X3d |
| V3 | 身份与所有者在 openkal-musl 上的行为，宿主之门需要的最小动词集 | X2b |
| V4 | 现在的 shim 转发为什么约 115 ms；新的分发能否进预算 | X5b |
| V5 | 同一个进程里先后装载两个镜像（分发镜像之后是目标镜像）是否为 libokrun 支持；不支持时入口替换成自己再装载（POSIX），效果相同 | X5a |
| V6 | Windows：终端界面经 openkal 的终端接口；入口携带 UTF-8 与长路径的清单；跨卷的 shim | X5a |
| V7 | macOS：未签名的入口映射镜像的可执行页（已有的 ok 包在 macOS 上运行，按同样的方式构建入口） | X5a |
| V8 | mcpp 能否在本地用路径覆盖一个按版本声明的依赖；它决定跨仓库开发的成本。**结论（U0，mcpp 2026.12.7.2）**：能。根在 `[dependencies]` 里写 `{ path = "<本地目录>", override = true }`，图里所有按版本的请求（成员的、传递的）都由它回答；换成 `{ git = …, branch = …, override = true }` 同样成立。跨仓库开发不用给 mcpp 提需求 | U0 |
| V9 | 上一个发布的客户端读新 home 时对 `format`、`runner` 字段的处理（决定 `layout`） | X4b |
| V10 | 并行构建下的内存与进程数：`native` 目标在 POSIX 上进程被取代，不应增加；实测确认 | X5b |
| V11 | `luban:` 移到子索引、索引的 floor 上升之后，旧客户端是否如预期停在上一个快照并仍能安装 `luban:` 的包 | I2 |
| V12 | Luban 的哪些部件能做成镜像（`luban` 命令、`xbus` 的路由器与工具）：按 X0 的方式试编 | L2 |
| V13 | 上游的缺口有多少、有没有需要改 openkal 规范的 | G1（X0、X2a 之后复核） |
| V14 | #765 报告的"`use` 与 `install -u` 退出 0、无输出、记录不变"：按 `main` 读代码，`use` 应报 `xvm.not_in_subos`，解释不了这个结果；当时的状态文件已经删除。两个隔离 home 能否复现。**结论（E0，b530d780）**：退出 0 而没有生效的这一半没有复现——`use 2.0.0` 报 `xvm.not_in_subos`，`install -u` 登记进项目并生效；复现的是另外两半：项目钉的版本没有装时，状态里的选择盖过钉版照常运行（不报 `xvm.pinned_version_missing`），指向已删除的另一个 home 的记录仍列为已安装。#764 与 `list -av` 都复现（`tests/e0/e0_probe.sh`） | E0 |
| V15 | 登记记录里指向 store 之外的有哪几种（用户登记的宿主程序、借来的注册 `layer.home`、系统层的 store），身份怎样写它们。**结论（S1）**：三种 `store`——`home`（本 home 的 store；从上游 home 借来的载荷在本 store 里是一个链接条目，也是 `home`）、`system`（用户视图借用的系统的 store）、`external`（用户登记的宿主程序，身份就是绝对路径，只在写它的 home 里有效）；`local:` 命名空间的载荷在 store 里，不是第四种（opensubos 10.3） | S1 |
| V16 | 上一个发布的客户端读存身份的记录时的行为（与 V9 一起决定 `layout`） | X4b。**结论（XC7，以 2026.12.5.2 实测）**：记录在身份（`payload`：`package`、`version`、`store`）与 `dir` 之旁写由身份推出的 `path`（本 home 的绝对路径），每次写时重算；旧客户端只读 `path`，`list`、`use`、`self doctor` 与 shim 照常，`layout` 不上升。`path` 写成 `${XLINGS_HOME}` 形式时旧客户端的 doctor 报"home 已搬迁"，故不采用 |
| V17 | cmdline 从 0.3.0 到 0.5.0 跨过 0.4.x 的帮助渲染变化：`--help`、`docs/generated/`、agent 手册、断言发布文本的套件各差多少 | X2c。**结论**：没有差异——xlings 的帮助、`docs/generated/` 与 agent 手册由它自己的命令树渲染，生成文档、spec 一致性与文档脚本在 0.5.0 上原样通过；变的只有语法：短选项连写按 POSIX 拆开，未声明的 `-x` 是用法错误（退出码 2） |
| V18 | 分发时应用变量多出的时间（今天经 shim 已约 115 ms，V4）；进 R9 的预算 | X3h、X5b |
| V19 | 现有十来处 `--json` 里哪些与规则不同（写 stderr 的、每行一个对象的），收齐时谁受影响 | X3c。**结论（XC2）**：规则由命令表的记录给出（`src/cli/spec.cpp` 的事实表：效果为 `read` 且声明记录的命令得到 `--json`，stdout 是记录，一种记录时是它本身，否则按种类成对象；警告与错误在 stderr）：`list`、`search`、`info`、`why`、`subos list`、`self config`、`profile list`。答案是日志条目序列的（`subos log`、`ps`、`requests`、`self log`）每行一个对象，每条是一条记录；`subos exec --json` 不是读，结果写 stderr（stdout 属于被运行的程序）；`subos info`、`status`、`index list`、`index check` 已是一个文档；`subos diff` 随根档位移到 luban（XC5） |
| V20 | mcpp-index 里的 `marzer.tomlplusplus` 能否在 openkal-musl 上构建；不能时用哪个 TOML 库。**结论（X0）**：3.4.0 能构建，用它 | X0 |
| V21 | 轻量环境的 kit 的边界：今天的会话代码里"一次运行"与"长驻、判定"能否干净分开 | X3d。**结论**：能，按文件分在 §5.8.1；会话（长驻、判定）暂留 xlings，随会话命令移到 `luban`；第二处组装是钩子在编译之后对规格的改动，改成调用里的授权 |
| V22 | `sandbox` 档位经分发启动时每次多出的时间；三个系统上各能强制到什么程度，做不到的那一档怎样说 | X3i |
| V23 | mcpp 的分支依赖：`mcpp.lock` 记不记解析到的提交、怎样更新；CI 里按它算的缓存会不会用到旧的。**结论（U0）**：记，写成 `git+<url>#branch=<分支>@<提交>`；之后的构建一直用这个提交，`mcpp update <包>` 才重新解析。所以拆分分支的 CI 在构建前对分支依赖运行 `mcpp update`，并把 `mcpp.lock` 里解析到的提交写进运行摘要；通过的一组写回联调清单。缓存按锁里的提交算，不会用到旧的 | U0 |
| V24 | 机器的 kit 的可移植部分要的能力 openkal 是否都有；缺的提给上游。核对单按"一个被托管的内核向宿主要什么"来列：处理器与线程、内存与地址空间、定时与空闲、文件、网络、字节通道、随机数（§21.9）。**结论（K0，openkal 0.26.2）**：都有——处理器一个一个 `openkal.task`（等待与唤醒 `kal_task_wait`/`wake`），guest 的内存 `openkal.region`（保留后提交，地址交给 `map`），内核与镜像 `openkal.map`，定时 `openkal.time`/`timeout`，控制通道与控制台 `kal_net_listen_at`（按目录的本地端点），随机数 `openkal.random`。不在 openkal 里的只有五个动词本身，按设计经宿主之门由原生程序实现；控制通道的端点放在只有所有者能进的目录里（权限位是宿主之门的动词），MC-7 由此成立。没有要提给上游的缺口 | K0 |
| V25 | guest 的根用哪种设备给：virtio 的文件共享；或只读的镜像在下、可写层在上、宿主目录另用一个共享协议（§21.9）。比较实现量与性能。**结论（K0）**：根与可写目录都用 virtio 上的 9P2000.L（`virtio-9p`），根只读导出：一种协议一份服务端代码；它建在 `openkal.fs` 上，名字都相对给定的目录解析、`..` 无效，MC-8 由构造成立；内核的包已有 `virtio-9p`（opencaps）。virtio 的文件共享（FUSE 协议）要一个完整的 FUSE 服务端，实现量大一个量级，作为以后的能力；只读镜像加可写层要在每次换代时做镜像，最小模型不需要。性能在 K1c 记录（openhal 8.9） | K0 |
| V26 | macOS 上使用管理程序接口的签名要求；Windows 各版本上打开虚拟化功能的条件 | K2 |
| V27 | 没有硬件虚拟化的宿主上的那一行：托管的真内核加用户代码仿真（公开的实现：要带什么运行时、许可、成熟度、实测速度）对比整机仿真；只核对，不实现。**结论（K0）**：这一轮这一行是整机仿真（现有的 qemu 包，一个声明了 `linux-*` 的运行器行），它成熟、许可清楚；托管的真内核的公开实现约一个月大、内核一侧是 GPL-2.0、只有自己的基准，暂不作为表里的行，等它有稳定的发布再按同一张核对单复核。两者都不在本轮实现 | K0 |
| V28 | CI 的 runner 上有没有硬件虚拟化（Linux 的 `/dev/kvm`；macOS 与 Windows 的管理程序接口）；没有的系统上 K2 与 §25.5 第 20 项怎样在实机上做并留记录。**结论（K0，托管 runner 上实测）**：Linux（ubuntu-24.04，x86_64）有 `/dev/kvm`；Windows（windows-2025）打开了 Hypervisor Platform，`WHvGetCapability(HypervisorPresent)` 回答存在，K2 的 whp 后端可以在 runner 上跑；macOS（15，arm64）的 runner 自己就是虚拟机（`kern.hv_vmm_present=1`），没有 Hypervisor.framework（`kern.hv_support` 不存在），所以 K2 在 macOS 上是实机上的记录，G2 按记录通过。探测的 job 随之删除 | K0 |

风险：

- **规模**：xlings 的 PR 同时换测试框架、系统边界、分发形态并移出约 10 万行。checkpoint 的次序保证每一步之前
  都有绿的基线；X1 之后的每个 checkpoint 都能单独回退。
- **最敏感的代码在移动**：沙箱与策略判定随环境的实现到 luban。intent-eq 基准与角色表用例在移动前后逐字节相同。
- **引导的起点在变**：xlings 是安装脚本的第一步。发布前用 candidate-install 在三个系统上从归档装起；发布后
  fresh-install 与旧 home 的升级是发布的完成条件。
- **有意的不兼容**：`xlings subos` 的隔离命令（§14）。
- **修复随大版本到达**：一列车意味着 #764、#765 的修复要等整个 PR 合入并发布。在那之前能做的只有 §17.3 列的那
  几件；这是选择一列车的代价。
- **最核心的读写路径与最大的移动在同一个 PR 里**：`Config` 的作用域代码、xvm 的记录格式，加上换测试框架与系统
  边界。E0 的三组现象与 X1 之后的全量测试是基线；X3a（只换读者，除 #764 外不改行为）、X3g（事务）、X4a（格式）
  各是独立的 commit，可以单独回退。
- **`xlings.toml` 牵动整个生态**：每个仓库的项目文件、CI 的缓存键、文档与 agent 手册都要跟进；并存期间旧客户端读
  的是 `.xlings.json`，两个文件可能不一致（提示会指出，§5.3）。
- **base 的接口在稳定之前会动**：每次改接口是三条分支上各一个 commit（§13.5）。
- **长期存在的分支会与 main 分叉**：每个 checkpoint 开始前把 main 合进拆分分支；分支依赖会动，所以"一起通过"
  的那一组提交记在联调清单里（§26.1）。
- **机器的最小模型是新的、安全敏感的代码**：它不作任何系统上的默认；设备只有必有的五种，根只读，控制通道按
  用户保护；每个后端声明的能力位有用例。它不在关键路径上，但 G2 以它为条件（§25.3）。
- **本轮的范围在增长**：拆分、作用域与事实、环境模型之外又加了机器的最小模型。约束它的是三条：它只在 luban
  分支；范围写死在 §22.5 的"不在里面"；K2 受阻时 G2 按实机的记录通过（V28）。
- **另外两处有意的不兼容**：项目里 `use` 一个被钉住的目标被拒绝；`-1` 这类词要写在 `--` 之后（§15）。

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
| 事实 | 命令作用在哪、改了什么、做成没有，都是记录与事后检查；F1 到 F6 是符合性用例，xlings 与 Luban 共用 |
| 根本性 | 九个缺口各补在结构上（§2.6）；每一类配一条由表生成的检查（§16.3），不是逐处修 |
| 生态联动 | §17.4：一处变化由谁跟进、由哪条线发现；cmdline 的版本经 base 钉成一个 |
| 基础设施 | 轻量环境的机制在 base，xlings、Luban、agent 程序是使用者（§5.8）；产品不复制机制 |
| 收敛 | 环境是一个模型四个档位；提示是一个形状；通用的库来自 mcpp-index；发现第二份实现就收掉（§5.8、§6.4、§13.4） |
| agent 原生 | §14.3 的对照表：语法、记录、作用域、事实、出路、声明、运行环境 |
| 内核 | 内核有三个位置（宿主的、作为包的、openkal 自己的），对上面是同一个样子；先做哪个不改上层（§23.3） |
| 机器 | 一个接口（运行到停下）、一份机器剖面、内核是内容；后端是表里的行，最小模型不作任何系统的默认（§22） |
| 规范 | 每份规范一个所有者；条款有编号、有用例；按能力不按版本与平台；规范先于实现改（§24） |
| 安全 | 命令只来自已安装的包的声明；宿主之门以调用者的身份运行；隔离强制不了时不启动；机器的控制通道按用户保护，机器的失败不冒充程序的退出码（§24.5） |

## 20. 决定

每项决定写明结论与它排除的做法；正文已按它们写。"已定"的是定下的；"建议"的是本版提出、随本文一起评审的。

### 20.1 R1 到 R10：职责、仓库与发布（已定）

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

### 20.2 D1 到 D11：作用域、记录、结果与列车（已定）

| 编号 | 事项 | 结论 | 排除的做法 |
|---|---|---|---|
| D1 | 项目怎样声明 | 声明文件是 `xlings.toml`，带 `base`；`.xlings.json` 有限兼容、自动生成、提示过期；一次做好（§5.3） | 保留 `"subos": "<n>"`；绑定 home 的环境 |
| D2 | 钉版与 `use` | 声明盖过选择；提示说出原因与出路（§5.4、§6.4） | 状态赢，只加提示 |
| D3 | 变量 | 是内容，由呈现者应用；项目的声明只经 `install` 改变程序的运行（§5.7） | 名字表加确认加参数；不限制 |
| D4 | 环境的概念放在哪 | 机制在 `luban-os/base`，Luban 是产品，xlings 与 agent 程序是使用者；base 与 luban 本轮一起拆出（§5.8、§13.5） | 环境的实现整个放在 Luban |
| D5 | #762 | 先合入（已合入 main）；其余的在 X2a 统一处理（§9.4） | 让作者改完再合 |
| D6 | cmdline | POSIX 合写，不加开关，0.5.0（§14.2） | 拒绝；做成开关 |
| D7 | xlings 用上 cmdline 的修复 | 在列车里（X2c） | 单独的 PR；先在 xlings 里拦 |
| D8 | 列车 | 一列车，先做拆分后的基础架构，问题在各自的结构建成处解决（附录 C） | 两列车；先修后重做 |
| D9 | 登记记录 | 存身份与相对路径，在 X4a 换一次格式（§5.5） | 保留路径再加检查 |
| D10 | 结果 | 每个能力声明记录；`--json` 是规则（§6.3） | 只给 `list` |
| D11 | 项目级隔离 | 本轮做：不是新功能，是把已有的几种环境收成一个模型、四个档位，机制只有一份（§5.8） | 推后单独立项 |

三条总的要求贯穿这些决定：这次做彻底、不用折中的做法；基础能力复用、上层按场景使用、重复的实现收敛；用到的
通用库走 mcpp-index。它们写成了原则 17 到 19 与 §13.4。

### 20.3 D12 到 D16：落实时的五处选择（已定）

把 §20.2 的结论写成设计时选定的细节，连同各自的代价与未选的做法。

**D12 `xlings.toml` 的范围：每一层都可以有；命令写的 `.xlings.json` 不改名。**
规则是两个名字、两种作者：人写的 `xlings.toml` 在项目根（必有）、home 的全局层与各个环境（可选）含义相同；命令
写的 `.xlings.json` 留在每个环境的状态目录里。**代价**：用户会同时看到两种文件，文档要说清"人写的是 TOML"；home
多了一种可选的声明，`xlings config` 改一个被它定住的设置时会被拒绝（和钉版同一条提示）。**未选**：连命令写的
文件也改名或改成 TOML——没有语义上的收益，却要迁移每一个 home（一次布局的升级），而且旧客户端读不到状态就会
当成空的。

**D13 自动生成发生在第一次写命令时，不在只读命令与 shim 分发时。**
`install`、`use`、`remove` 与 `self doctor --fix` 会由 `.xlings.json` 生成 `xlings.toml`。只读的动作不往别人的版本库
里写文件。**代价**：只读不写的人在有人运行一次写命令之前，看到的是每次的过期提示。

**D14 变量没有按名字的限制。**
边界只有两条，都是结构上的：声明只经 `install` 生效；要限住一个项目，用 `[isolation]`。**代价**：一个装过的项目
可以给它目录里经 shim 运行的每个程序设 `LD_PRELOAD`，这与它能在钩子里运行代码是同一级的信任，但更不显眼；
`install` 的摘要会列出变量名。**未选**：在 overlay 上禁止项目设 `PATH`、`LD_*`、`DYLD_*` 的名字表——`install`
已经是信任这个项目的那一步（项目能带自己的索引，钩子在那时运行），再加一张名字表既拦不全，又和"包的 `envs` 与
人的 `vars` 是同一种东西"不一致。

**D15 声明了隔离而强制不了时，程序不启动。**
不降成不隔离地运行，也不按系统悄悄换一种较弱的方式。**代价**：同一份声明在一台没有可用后端的机器上会让这个
环境的工具都跑不起来，直到装上后端或改声明；提示给出这两条出路。各系统上到底能强制到什么程度要到 X3d、X3i 才
知道（V2、V22），结论可能是某个系统上 `sandbox` 档位暂时不可用。

**D16 base"稳定"的判据。**
base 的公开接口在一次 xlings 发布与一次 luban 发布之间没有不兼容的改动，之后打 tag、进 mcpp-index。**代价**：合入
之后、稳定之前，xlings 的 main 上有一个 git 加 commit 的依赖（这是一处有意的例外；cmdline、xpkg 等合入前换成
发布版本）。**未选**：更松（第一次三个仓库都发布之后）；更紧（两个发布周期）。

### 20.4 D17 到 D21、D25、D26：实施方式与隔离、机器的范围、头文件与 openkal（已定）

| 编号 | 事项 | 结论 | 排除的做法 |
|---|---|---|---|
| D17 | 拆分分支与新仓库 | 核心仓库（xlings、libxpkg、`luban-os` 下的仓库）的开发分支是 `eco/split`，各一个草稿 PR，本轮不合入；通用仓库（mcpp-index、cmdline、xim-pkgindex、mwrap 与 `mcpplibs` 下的库、mcpp）的修复达到合入标准就合入并发布（§26.1）。`luban-os/base`、`luban-os/luban`、`luban-os/xim-pkgindex-luban` 在实施开始时创建：公开，与组织里现有的仓库一致；main 上只有一个初始提交（§26.1、§26.2） | 逐个 checkpoint 合入 main；按 commit 依赖 |
| D18 | 导出的时机 | 两个导出点（§26.3）：三个仓库的边界、CI 与分支依赖越早真实运行，边界上的错越早暴露；以后每次改 base 的接口走的也是这条跨仓库的路 | 全部做完再一次导出（附录 A16 原来的做法） |
| D19 | 隔离与机器做到哪 | 第一层（`sandbox` 走 openkal）与第二层（生态内程序的 `root` 走 openkal）本轮做；第三层（机器）做最小模型，openkal 与 openhal 一起考虑（§21.7、§22） | 第三层整个推后；第三层整个放进本轮 |
| D20 | "都走 openkal 体系"的范围 | 生态内的程序。xlings 管理的第三方原生软件不在其内：它们要的是自己那个内核，怎样在别的系统上运行见 §21.8 | 把第三方软件也改造成对 openkal 编程 |
| D21 | openkal 自己的内核 | 本轮不实现。规范里留它的位置（openkal 符合性的一个档；它站在 openhal 的机器剖面上），机器的任务不为它做任何实现（§23.3） | 本轮做一个只运行生态内程序的 guest |

| D25 | 头文件与封装模块 | 全部项目用模块实现，不写自己的头文件。上游自带命名模块的库用上游的模块（ftxui 7）；头文件形态的库用 mcpp-index 的 mwrap 封装模块；没有的按 mwrap 规范新建 `-m` 仓库发布，供各仓库复用（U7：Luban 图形栈里缺的几个）；只有不可复用的（内核接口、程序自己的平台后端）才在项目里写封装模块，每个库一个（原则 20、§13.4）。落在 X1（测试的头文件）、X2a（系统头文件、libarchive 与 C 标准库换成 mwrap）、U7（ftxui 换成上游的模块）、X2c（base 的 kit）、L2（Luban 的图形栈），由一条覆盖整棵树的 lint 守住 | 按目录放宽 `#include`（今天的两条 lint 的做法）；第三方的头文件在用到的地方直接 `#include`；有 mwrap 的库仍直接依赖 `compat.<库>`；每个项目各写一份同一个库的封装 |
| D26 | openkal 优先、没有预处理分支 | 生态内每个仓库从设计时就能构建到 `<arch>-openkal`，发布首选 ok 镜像；平台差异是 `if constexpr` 加 `mcpplibs.os` 的常量，只有一个系统有的接口处处声明、按目标定义，由 manifest 选择实现单元或排除测试文件；做不到的记成 openkal 或 `mcpplibs.os` 的缺口（原则 20、21）。落在 X1（测试树）、X2a（产品代码随 `platform` 换成 `mcpplibs.os`）、X2c、L2，由头文件 lint 的同一条规则守住 | 以 `#if defined(_WIN32)` 分支；原生专用的构建与分发路径长期保留；平台专有的名字只在该平台声明 |
| D27 | 分层与责任归属（建议） | openkal 是可移植的内核 ABI，openhal 是双视角的设备规范（HAL 视角：用户态设备服务，类比 AOSP 的 HAL；内核视角：机器给内核的设备），两者并列；平台差异只在 openkal 的实现、openhal 的提供者与宿主之门；一项能力按 R1 到 R5 归位，"openkal 现在没有"不等于需要权限（子设计 §2、§3） | 产品里留平台机制；把 openkal 没有的东西一律放进宿主之门 |
| D28 | 内核 ABI 的三项进 openkal（建议） | 没有控制终端的会话、单元持有终端的前台、启动时按名字授予的流，按 openkal 的准入规则进 openkal，一份子设计、一个次版本；伪终端是 openhal 的终端设备（子设计 §4.1、§4.2） | 伪终端作为宿主之门的动词或进 openkal；xlings 里保留 POSIX 与 Windows 两份实现 |
| D29 | 运行中的句柄传递暂留宿主之门（建议） | 调用方先改为启动时授予；剩下的需要再按 SPEC 7.11 议（子设计 §4.1） | 立即在 openkal 定义一般的句柄传递（三个系统的自然形状不同） |
| D30 | GPU 的三件事（建议） | 描述与授予的语义在 openhal，环境的能力在 opencaps，执行在宿主之门；机器与 ok 镜像经同一种命令流（virtio-gpu 的 virgl、venus）由原生渲染者执行；镜像里不加载驱动（子设计 §4.2） | 产品里的 bwrap 设备绑定作为唯一做法；让镜像加载原生 GPU 驱动 |
| D67 | 下载按内容命名（#769） | 一次下载落在 `<runtimedir>/downloads/<sha256>/<文件名>`（描述没有 sha256 时用 URL 的哈希代替），先写临时名、校验后改名，落定的文件不再被替换；安装用这次下载交回的路径解包。同一个 URL、同一份内容仍命中缓存；两个归档同名、内容不同的包各有各的文件。旧的 `<runtimedir>/<文件名>` 是派生状态，不再读，`self clean` 可删 | 按 URL 最后一段命名、锁只在下载期间持有（现状：同一事务里同名归档的包会解出别的包的源码，且没有任何报错）；锁持有到解包结束（同名的安装被串行化，问题仍在缓存的替换上） | 采纳 |
| D68 | 先把依赖理成单向，再导出 Luban | 依赖只朝一个方向：openkal 与 `mcpplibs.os` ← base ← xlings ← Luban；xdesk 只依赖 base。Luban 对 xlings 只经接口 A（`Port`：装包、`store_query`、`scope_vars`、策略、会话；接口的类型在 base），不 import xlings 的模块。按归属搬家：`platform` 的余下给 `mcpplibs.os`（缺口记上游）；宿主之门的客户端（`subos.door`）与外部程序表（`subos.tools`）给 base 的 kit；系统的根（`rootfs`、`root_etc`、`root_check`、`boot`、`edition`、`library_cache`、`located`）、机器镜像（`image`）、载体（`carrier`）与 `src/core/subos` 里根、域、载体的编排给 Luban（X3b、X3e）；`xlings subos` 的隔离命令改为一行提示（X3f）。xlings 自己留下包管理（xim、xvm）、home 与它的格式、作用域与内容表、钩子沙箱（经 `luban.confine`）。xlings 的 GC 与 shim 需要知道的根的引用，改为根登记的引用记录（派生状态），不读根的布局。之后 `luban/DEPENDENCIES.toml` 的 `shared` 层为空，lint 拒绝 Luban import `xlings.*` | 先导出，Luban 按 git 依赖 xlings 的内部模块（边界固化在错误的地方：xlings 改内部会打断 Luban，xlings 也背着环境的实现出 openkal 版本） | 采纳 |
| D69 | 目录按角色划分，不设 `kits/` | 一个目录说一个角色。base：`specs/`（opensubos，以及迁往 openlifa 之前的 opencaps、opensal、openbus）、`subos/`（opensubos 的实现，base 的核心子系统，一个包 `luban.subos`：实例、清单、策略与对外身份 `luban.subos.*`，进沙箱的唯一入口 `luban.subos.confine`；后端表与网络转发随 X3d 进来）、`hostdoor/`（`client/`、`host/`，一份协议的两端）、`services/`（xbus）、`libs/`（不知道 SubOS、包与机器的库：i18n、term、diag、journal、telemetry、climodel、guard）。luban：`hal/`（openhal 的提供者 openhal-host、openhal-emu，导出为 `luban-os/hal`，D47）、`adapters/`（opensal-wlr）、`libs/`（cursor、imkit、tray），没有 `specs/`。包名就是它的模块的根（`luban.subos`、`luban.i18n`、`luban.term`），不带角色或 kit 的后缀；命名空间区分两个同名的包（`luban.subos` 与 `xlings.subos`，`luban.i18n` 与 `xlings.i18n`），依赖按完整标识声明（UP-C2：裸键按名解析，mcpp#1088）。模块名不变 | 保留 `kits/`：子系统、服务的两端与小库同在一层，目录说不出架构；subos 单独成仓：规范在 base，两个使用者的版本一起走，没有第三个使用者之前多一个发布的协调点 | 采纳 |
| D70 | 规范在 openlifa 的就从 openlifa 依赖 | openas：删掉 `luban/specs/openas`（0.1.0，过时的副本），改依赖 mcpp-index 的 `openlifa.openas` 0.2.1。openhal：规范迁到 `openlifa/openhal`，0.6 的结构改造（DM3）在那里做，本仓库删除副本，开发期按 git 加提交依赖它（J3）。opensal、openbus、opencaps、openwx 在下一个版本稳定之后再迁（opensal 0.8 的 `Toplevel` 随 J6）；opensal 不归 xdesk：Luban 的窗口、机器与 guest 也说它，放进 xdesk 会让 Luban 构建依赖 xdesk | openas 继续用副本；所有规范现在一起迁（规范还在变时每次改动都跨仓库） | 采纳 |
| D71–D75 | xlings 只留包管理；Luban 的代码、测试、CI 与通用基础模块拆到 `luban-os` 的仓库，`luban-os` 不依赖 xlings 的代码（补充三） | 导出点在 X3、Y2–Y5 之后；Luban 经 `DEPENDENCIES.toml` 用 xlings 的两层 | 采纳 |

### 20.5 D22 到 D24：机器（建议）

**D22 xlings 管理的 Linux 软件在 macOS、Windows 上靠什么运行：机器里一个真的 Linux 内核，内核是一个包；在格式表
里它是一行运行器。**
兼容性完整；"额外的内核"只是索引里几十 MB 的一个包；以后有兼容层或要用仿真，是表里多一行。**代价**：要有
管理机器的程序（§22），宿主要能用硬件虚拟化。**未选**：
- 在 openkal 上做 Linux 内核 ABI 的兼容层，不带内核（§21.8）：它省不掉硬件虚拟化，与 openkal"不描述一个操作系统"
  的定位相反，而且 xlings 管理的工具链正是最难兼容的一类。
- 两者都做：有了真的内核，兼容层只在"不想要 guest 内核的那点内存与启动时间"时才有意义。
- 把真的 Linux 内核托管在 openkal 上，不要机器（§21.9）：不要硬件虚拟化，不要管理员；代价是维护内核的一个移植
  并跟随上游，用户代码是仿真的速度。本轮不做，只把公开的实现当作"没有硬件虚拟化时"的一行来核对（V27）。

**D23 机器的机制放在哪：luban 仓库里一个独立的 kit，作为运行器的包发布；xlings 经格式表用到它，不导入它。**
base 的准入规则（R1：不知道包也不知道机器）不用改，内核专有的原生代码不进 base。**代价**：xlings 要运行 Linux 的
包时，安装计划里会多出这个运行器的包。**未选**：放进 base 作为它的虚拟化模块——要改 R1，base 里会有三个系统的
管理程序后端这类原生代码，而且机器是长驻的（不能每次调用都启动），和 base"只做一次运行"的那条线（§5.8）不
一致。

**D24 最小模型的范围：规范（S3）与核对（K0）；Linux 上用 KVM 把"一份内容表到机器里的一条命令"走通（K1a 到
K1d）；macOS 与 Windows 的后端各启动同一个内核到输出一行，用来验证接口的形状（K2a、K2b）。**
网络、显示、块设备、快照、openkal 自己的内核、取代现有后端成为默认，都不在里面（§22.5）。**代价**：即使最小，
管理机器的程序也是一段不小的、安全敏感的新代码，文件共享是其中最大的一块。**未选**：更小（只做规范与两个后端
的探明，不做 K1——规范有了，但没有一条走通的路来证明它）；更大（K1 在三个系统上都做完并成为默认——等于把
第三层整个放进本轮）。

## 21. 分析：隔离与机器能不能都走 openkal 体系

问题：Luban 是用户态的操作系统，它底下的"虚拟化"能不能不用 WSL、bwrap 这些外部工具，而是基于 openkal 自己搭，
或者按每个系统的内核、按 openkal 加 openhal 来建模，让生态内的东西从底到顶都走 openkal（第三方软件除外）。

结论先说：**方向成立，而且有一大半今天就有了。边界不在"哪个系统"，而在"哪一种程序"：生态内的程序可以完全
走 openkal；外部工具与另一个内核，只为第三方的原生软件存在。**

### 21.1 "虚拟化"是三件事

对应 §5.8 的三个档位：`sandbox`（限制一棵进程树能碰什么）、`root`（给进程一个自己的根）、`machine`（另一个内核）。
今天各自靠的是：

| 档位 | Linux | macOS | Windows |
|---|---|---|---|
| `sandbox` | bwrap、proot、进程内的 Landlock | 无（要先有机器） | 无（要先有机器） |
| `root` | 挂载命名空间（`root_mount`、`domain_mount`），或 bwrap | 机器里 | 机器里 |
| `machine` | qemu 加 `/dev/kvm` | Virtualization.framework | `wsl.exe`（WSL2） |

其中 Virtualization.framework 是系统的接口，不是外部工具；真正的外部工具是 bwrap、proot、WSL2、qemu。

### 21.2 核对到的事实

- **openkal 自己有"把一个程序限制在它的授权里"**（规范 0.23 起，条款 7.13 与第 11 章第 53 条）：
  `kal_process_spawn` 只把授予的目录与三个流交给被启动的程序；`KAL_SPAWN_CONFINE` 要求环境把它限制在这些授权与
  权利之内，"即使它不经这个接口去碰文件"。声明了 `KAL_PROCESS_PROP_CONFINE` 的实现在程序的第一条指令之前做到；
  没有声明的拒绝这个标志，并且什么都不启动。
- **实现的程度**：openkal-linux 用 Landlock 做到；openkal-macos 用系统的沙箱做到；openkal-windows 目前拒绝这个标志。
- **这条限制管的是目录与权利**；规范里没有找到它对网络的规定。
- **ok 镜像只能导入 `kal_*` 与别的镜像导出的名字**（条款 12.2）：它经运行器看世界。这是链接层面的保证；对一段
  故意绕开的机器码，强制仍然要靠宿主内核的设施或者硬件的虚拟化。
- **openkal 不定义**：权限与所有者、身份、挂载、伪终端；也没有管理程序（hypervisor）的接口。
- **不经宿主系统的实现**：mcpp-index 里有 `openkal-uefi`、`openkal-opensbi`；它们覆盖到什么程度没有核对。
- **openhal 今天是设备清单**（一台机器有哪些 GPU、显示、音频、输入设备，各能做什么），不是一台虚拟机的硬件契约。

### 21.3 按程序的种类分

| | 生态内的程序（ok 镜像：xlings、luban、mcpp、gitany 等） | 第三方的原生软件（gcc、node、闭源软件：直接用宿主内核的 ABI） |
|---|---|---|
| `sandbox` | openkal 的实现自己强制，不需要 bwrap。Linux、macOS 已有；Windows 缺 | 同一个标志对它同样成立（规范的原话就是为它写的）。不需要 bwrap |
| `root` | **不需要内核的挂载，也不需要 Linux**：它看到的"根"就是运行器交给它的那几个授权目录，内容表直接变成它的根。三个系统上一样 | 需要一个真的根：它自己按绝对路径找装载器与库。Linux 上是挂载命名空间；别的系统上需要一个 Linux 内核，也就是一台机器 |
| `machine` | 可以不要 Linux：guest 是 openkal 不经宿主系统的那种实现，只运行 ok 镜像 | 需要它自己的内核。管理机器的程序可以换，guest 换不了 |

这张表就是对"第三方软件除外"的回答：它们直接用内核的 ABI，openkal 管不到它们怎样看世界，只能从外面限制
（`sandbox`），或者给它们一个真的内核。

### 21.4 外部工具逐个看

| 工具 | 今天用来做什么 | 能不能不用 | 条件与代价 |
|---|---|---|---|
| bwrap | Linux 上的 `sandbox` 与 `root` | 能。`sandbox` 换成 `kal` 后端；`root` 用进程内的挂载命名空间，代码里已经有 | 宿主禁用非特权用户命名空间时（默认配置的 Ubuntu 24.04），bwrap 靠的是一个 root 拥有的程序加一份 AppArmor 配置。换成自己的，就是我们自己的一个 root 拥有的帮手加配置：同样要一次管理员步骤，并且这段安全敏感的代码由我们负责 |
| proot | 没有命名空间时的 `root`（改写每个系统调用里的路径） | 生态内的程序不需要它。第三方软件在这种宿主上只有这一类办法，或者一台机器 | 自己重写一个没有收益；它留作表里的一行 |
| WSL2 | Windows 上的 Linux 内核 | 生态内的程序不需要它。第三方的 Linux 软件需要一个 Linux 内核，可以由自己的程序在 Windows 的管理程序接口上启动 | 同样要求打开系统的虚拟化功能（管理员、重启），可用性并不比 WSL2 好；换来的是三个系统用同一个程序管理机器、不依赖发行版的管理 |
| qemu | Linux 上的机器与 GL | 小的机器可以由自己的程序直接用 KVM；仿真别的架构仍然是它的事 | 见 §21.5 的第三层 |

### 21.5 "基于 openkal 自己搭一套"的三层

**第一层：`sandbox` 完全走 openkal。** 可行，今天大半已经有。做法是 §10 的后端表里 `kal` 排第一，bwrap、proot 只
留给 `root` 档位的第三方软件。缺口有两个，都提给上游：openkal-windows 的 `KAL_SPAWN_CONFINE`（U6）；这条限制对
网络的规定（先由 V2 核对各实现实际做到什么，不够时提给 openkal 的规范）。

**第二层：对生态内的程序，`root` 也走 openkal。** 可行，是这次分析里收益最大的一点。对 ok 镜像，`root` 档位不需要
挂载、不需要 Linux、不需要管理员，三个系统行为一致。意思是：一个 Luban 系统里属于生态内的部分（xlings、luban、
ok 格式的应用）在 macOS 与 Windows 上可以直接在宿主上运行，只有系统里的第三方 Linux 软件才需要机器。要补的是
规范里的一句（对 ok 程序，内容表怎样成为它的授权目录），以及 openkal 不定义的那几样（身份、`/etc` 里的约定）对
ok 程序怎样给。

**第三层：`machine` 走 openkal——自己的管理机器的程序，加 openkal 作 guest 的内核。** 架构上成立，是长期的方向：

- 管理机器的程序要调各系统专有的管理程序接口（KVM、Hypervisor.framework、Windows Hypervisor Platform）。按本文
  的规则，这部分是原生的后端，经宿主之门；它上面的设备（块、网络、文件共享、控制台、显示）是可移植的代码。
- guest 有两种：Linux（为第三方软件）；openkal 不经宿主系统的实现（为生态内的程序——启动快，只有一种程序格式，
  隔离靠硬件）。后者是 openkal 自己的内核，本轮不实现（D21）。
- **"openkal 加 openhal"还缺一块**：openhal 今天只说"有哪些设备"，没有说"一台机器给 guest 哪些设备、怎样驱动"。
  §22.2 的取法是两者各一半：openhal 长出"机器剖面"说必有什么，设备怎样驱动采用 virtio。
- 代价：管理机器的程序、一组设备、三个系统的后端、guest 一侧的实现、显示。全部做完是一个与本轮规模相当的
  项目；本轮做的是它的最小模型（§22.5）。

### 21.6 可用性与跨平台

| | 今天 | 第一、二层之后 | 第三层之后 |
|---|---|---|---|
| Linux | bwrap 或 Landlock；受限的宿主上要管理员步骤 | `sandbox` 不需要外部程序；生态内程序的 `root` 不需要命名空间，受限的宿主上也可用 | 直接用 KVM |
| macOS | 要先有机器，才有任何环境 | 生态内的程序直接在宿主上有 `sandbox` 与 `root` | Hypervisor.framework |
| Windows | 要先有 WSL2 | 生态内程序的 `root` 直接在宿主上；`sandbox` 等 openkal-windows 的实现 | 仍然要打开系统的虚拟化功能 |

可用性的改善主要来自第一、二层：它们让"没有管理员权限、没有虚拟化功能"的机器也能用上生态内的环境。第三层
改善的是一致性（三个系统同一套），不是可用性。

### 21.7 结论

1. **本轮做第一层**：`kal` 是 `sandbox` 档位的默认后端（写进 X3d），bwrap、proot 降为 `root` 档位对第三方软件的行。
   Windows 的缺口作为 U6 提给 openkal-windows；在它完成之前，Windows 上 `sandbox` 档位按"做不到就停下"处理。
2. **本轮把第二层写进规范并让 kit 支持**（它本来就是按授权目录工作的）。Luban 的系统在 macOS、Windows 上是否
   因此不经机器运行生态内的部分，是 Luban 的下一个设计：它涉及身份、`/etc` 与服务，不只是隔离。
3. **第三层做最小模型**（D19）：规范、接口、一条走通的路，见 §22。

### 21.8 xlings 管理的 Linux 软件：兼容层，还是一个真的内核

问题：第三方的 Linux 软件要的是 Linux 内核的 ABI。能不能由底座的虚拟化模块基于 openkal 提供这个 ABI，从而不用
另带一个 Linux 内核？还是就运行一个 Linux 内核？

**先分宿主。** 在 Linux 上没有这个问题：内核就是 Linux，要的只是"自己的根"。问题只在 macOS 与 Windows 上：
Linux 的程序发出的系统调用，宿主的内核不认识。

**四条路。**

| 路 | 怎么做 | 先例 | 兼容性 | 要不要硬件虚拟化 | 工作量 |
|---|---|---|---|---|---|
| A 兼容层 | 截住 Linux 程序的每个系统调用，翻译成宿主上的操作（这里是翻译成 openkal 的） | WSL1（在内核里做）；gVisor；FreeBSD 的 Linux 兼容；Noah（macOS 上的研究项目） | 永远是子集：系统调用之外还有 `/proc`、`/sys`、ioctl、信号、`fork` 的语义 | **要**：在用户态截住另一种系统的系统调用只有两种办法——让程序跑在硬件虚拟化的上下文里，或者逐条指令仿真 | 没有尽头；微软做了几年之后改成了带内核的 WSL2 |
| B 托管的真内核 | 把 Linux 内核本身编译成宿主上的一个程序（内核的一个 `arch` 移植）；用户程序的指令由链接在它里面的处理器仿真执行 | UML（只在 Linux 宿主上）；LKL（不运行没改过的程序）；把内核编译成宿主上的普通程序的公开实现（§21.9） | 完整：系统调用由内核自己的代码回答 | 不要 | 维护内核的一个移植并跟随上游；用户代码是仿真的速度 |
| C 机器里一个真的内核 | 内核是一个包；根由内容表给出；机器像进程那样启动 | WSL2、Docker Desktop、Lima、Firecracker、libkrun | 完整，按定义 | 要 | 一次性：管理机器的程序（§22） |
| D 整机仿真 | 不靠硬件虚拟化，逐条指令执行 | qemu 的仿真模式 | 完整 | 不要 | 现成；慢一到两个数量级，只能作没有虚拟化时的退路 |

**三个判断。**

1. **兼容层省不掉硬件虚拟化。** "不用额外的内核"听上去是少了一层；但在 macOS、Windows 上要截住 Linux 程序的系统
   调用，本身就得靠硬件虚拟化（或者仿真）。机器既然已经在那里，往里放一个真的内核是索引里几十 MB 的一个包；
   往里放一个自己写的兼容层，是一个没有尽头的项目。
2. **它与 openkal 的定位相反。** openkal 明说自己不描述一个操作系统：没有 `fork`（只有启动加等待），没有伪终端，
   不定义身份与权限，没有挂载。Linux 的 ABI 恰恰是这些。在 openkal 上实现它，要么 openkal 长成 Linux，要么
   兼容层绕过 openkal——两头都不是"走 openkal 体系"。
3. **xlings 管理的恰好是最难兼容的一类软件。** 编译器的驱动、构建系统、解释器、调试器：大量的 `fork` 与 `exec`、
   伪终端、`ptrace`、文件监视、`/proc`。只照顾单进程应用的兼容层对它们没有用。

**结论：运行一个真的 Linux 内核，把它当成一个包；不做兼容层。** "额外提供一个内核"的成本很小：它和 gcc 一样是
索引里的一个包，由 xlings 安装，许可证的义务按包处理。真正的成本在管理机器的程序，而它选哪条路都得有。

没有硬件虚拟化的宿主上，退路在 B 与 D 之间选：B 只仿真用户程序的指令，内核的那一半是原生的——按 §21.9 里的
数字，系统调用这一半比 D 快一个数量级；用户代码两者都是仿真的速度（V27）。

**但把这个选择留成可以换的**（原则 3）。在 §7 的格式表里，"另一个内核的程序"是一种格式：

- 在 Linux 宿主上，Linux 的程序是 `native`，内核直接执行。
- 在 macOS、Windows 上，它的运行器是一个声明了 `runs` 的包，默认是机器（§22）。以后有人做出够用的兼容层，或者
  要用仿真，是表里多一行，上面什么都不改。
- 跨架构是同一张表：x86_64 的 Linux 程序在 arm64 的机器上，运行器是机器里的翻译层，仍然是一行。

所以 xlings 自己不需要知道"机器"：它在 macOS 上要运行一个只有 Linux 产物的包时，安装计划里出现的是"能运行这种
格式的那个包"，和一个 ok 包需要运行器时一样。

**Linux 宿主上唯一值得自己做的"截系统调用"**：受限的宿主（没有非特权命名空间）上给第三方软件一个根。它不是
兼容层——内核还是真的，只把带路径的那几十个系统调用改写之后交还给内核（proot 做的事；内核的 seccomp 通知比
ptrace 快，代码里的 `net_notify` 已经在用这种机制）。它可以取代 proot 这个外部工具，是 Luban 的一个本机后端，
不在最小模型里。

### 21.9 托管的内核：真的内核不一定要一台机器

§21.8 的 C 把内核放在（虚拟的）硬件上。还有一种结构：内核站在一个窄接口上，由宿主给它处理器时间、内存、
定时、文件与网络。公开的实现里有两类：

- 把 Linux 内核编译成宿主上的一个普通程序（内核的一个 `arch` 移植，带真的页表）；用户程序是没改过的二进制，
  由链接在内核里的处理器仿真执行，做系统调用时回到原生的内核代码。
- 把一个系统的内核作为模块装进另一个系统的内核，经一个只有整数与不透明句柄的接口向它借资源；两边的进程在
  同一组处理器上原生运行，中间没有管理程序。

**这种结构说明的两件事。**

1. **要另一种系统的程序，就带上那个系统真的内核，不重写它的 ABI。** 重写系统调用的方案，覆盖多少取决于它实现了
   多少；带上真的内核，行为按定义一致。这与 §21.8 的结论相同。
2. **真的内核不一定要一台机器。** 内核可以站在一个接口上，而不是站在硬件上。所以 §21.8 的 B 是一条走得通的路，
   不需要硬件虚拟化，也不需要管理员。

**"基于 openkal 提供 Linux 内核 ABI"因此有一种站得住的形态**：不是在 openkal 上重写 Linux 的 ABI，而是把真的
Linux 内核托管在 openkal 上——openkal 处在那个窄接口的位置，ABI 由内核自己的代码给出。但内核仍然在（它是一个
包，"不用另带内核"不成立）；要维护内核的一个移植并跟随上游；用户代码要么仿真、要么仍然需要一个硬件的执行
上下文。本轮不做（D22）。

**量级**（公开实现自己报告的，本项目没有复现，由 V27 实测）：内核到第一个用户进程是几十毫秒；系统调用的开销
接近原生，比整机仿真低一个数量级；纯计算的用户代码明显慢于原生。

**取的做法。**

| 做法 | 对本文 |
|---|---|
| 接口的纪律：宿主与被托管的内核之间只有整数与不透明的句柄，任何一方的结构体都不越过接口；接口带版本号与能力位 | 与 openkal、宿主之门、"按能力不按平台"（§9.4）是同一条；写成规范的写法第 6 条（§24.2）。V24 的核对单按"被托管的内核向宿主要什么"来列 |
| "运行，直到停下，说出原因"：用户上下文停在系统调用、缺页、异常、中断；机器的处理器停在设备访问 | §22.3 的接口是同一个形状的两种剖面；仿真是这个接口的一个不需要特权的后端 |
| 根的给法：只读的镜像在下，改动落在可写层，宿主的目录另挂 | 正是"内容只读、作用域的状态可写"；V25 的第二个候选 |
| 通道是字节流：每个会话一个伪终端；等待的一方由对方唤醒，不轮询；guest 里的程序可以调宿主登记的命令 | §22 的控制通道取字节流；"guest 调宿主的命令"是宿主之门在机器里的那一头，仍然只有这一个门 |
| 机器怎样结束是可以区分的：正常关机、超时、内核崩溃、运行时出错 | F5（退出码说真话）在机器这一级：§24.5 的 MC-5 |
| 保存与恢复一台机器 | 以后缩短启动时间的做法；不在最小模型里 |
| 许可证的线画在接口上：两侧各自的许可，只在接口相遇；不能分发的内容不进仓库，由用户自己提供 | 内核是 GPL 的包，义务按包处理；机器的 kit 与内核之间只有机器剖面（virtio），不链接 |
| 长驻由服务管：作为系统服务运行，内核崩溃后重启，每次运行的日志留存 | D23：机器的长驻与生命周期属于 Luban 的服务 |
| 图形经 virtio-gpu 到宿主的 GPU | 与现有机器的 3D 做法一致；不在最小模型里 |
| 另一种架构的程序由 guest 里的翻译层运行 | 跨架构是格式表里的一行（§24.6） |

**不取的。**

- 托管的内核若以一个语言的运行时为宿主，运行器就要带上那个运行时；用户代码是仿真的速度，编译器这类重计算的
  程序不适合拿它作默认。它适合的位置是"没有硬件虚拟化、没有管理员"时的退路。
- 内核模块的形态要管理员，并且绑定宿主内核的版本与架构，与"没有管理员也能用"的目标相反；只取它的接口纪律。
- 这类实现都还新，接口与数字会变。本文不依赖其中任何一个；V27 只做核对。

## 22. 机器的最小模型：openkal 与 openhal 一起

隔离与机器的第三层做最小模型（D19）。这一章是它的架构；实现的范围在 §22.5。

### 22.1 一台机器是什么

```
         生态内的程序（ok 镜像）              xlings 管理的第三方 Linux 软件
guest    openkal-linux                        直接用内核的 ABI
         ───────────── Linux 内核（一个包） ─────────────
         （以后：openkal 直接建在机器剖面上，只运行 ok 镜像，不要 Linux）
═════ 机器剖面：怎样启动，最少有哪些设备（openhal 的第二部分；设备按 virtio 驱动） ═════
host     机器的 kit：各设备在宿主一侧的实现、内容表成为 guest 的根、控制通道（可移植，写在 openkal 上）
         管理程序的接口 ── 原生的后端：kvm（Linux）｜hvf（macOS）｜whp（Windows）｜仿真（退路）
```

一台机器 = 管理程序的后端 + 机器剖面 + guest 的内核（它是内容，一个包）+ 机器里的第一个进程（`luban-init`）。
它是 `machine` 档位的机制。用它的有两处：Luban 的机器与系统；格式表里"另一个内核的程序"的运行器（§21.8）。

### 22.2 三份规范各管什么

| 规范 | 今天 | 加什么 |
|---|---|---|
| openhal | 设备清单：一台机器有哪些设备、各能做什么 | 第二部分"机器剖面"：一台最小的机器必有什么（处理器与内存怎样给、中断与时钟、控制台、文件共享、控制通道、随机数），可选什么（网络、块设备、显示、输入）；怎样启动（直接把内核放进内存启动，不经固件，不要磁盘镜像）。**设备怎样驱动不另写，采用 virtio**：它是开放的标准，每个内核里都有驱动，以后 openkal 直接建在机器剖面上的实现也只需要写一次。guest 里仍用 openhal 现有的清单接口问"这台机器有什么" |
| openkal | 程序与环境之间的接口；各宿主系统上的实现；两个不经宿主系统的实现 | 接口不变。两处核对：机器的 kit 的可移植部分要的能力是否都有（把一段内存映射成 guest 的内存、线程、等待事件，V24）；"建在机器剖面上的实现"作为符合性的一个档，留给以后的 ok guest |
| opensubos | 四个档位 | `machine` 档位写实：内容表经文件共享成为 guest 的根；内核是内容的一部分；VIEW-KERNEL-EQ（同一份内容在每种后端上得到相同的 root 视图）是它的符合性用例 |

openkal 与 openhal 的分工因此是一句话：**openkal 是程序看到的那一面（内核 ABI），openhal 是设备那一面**——它有两个
视角：机器给内核的设备（内核视角，第二部分），与程序经总线使用的设备服务（HAL 视角，第一、三部分；openhal 0.5，
子设计 `2026-12-11-openkal-layered-architecture-design.md` D27）。 中间夹着
Linux 内核时，openkal-linux 把上面接好；以后不要 Linux 时，是 openkal 自己直接接到 openhal 的机器剖面上。两份
规范之间不需要第三份。

### 22.3 管理程序的接口

五个动词，三个系统各自的接口都能直接对上：

```
create(内存大小, 处理器个数) → 机器
map(机器, guest 的地址, 宿主的一段内存)       // guest 的内存是宿主内存的一段映射
vcpu(机器, 序号) → 处理器
run(处理器) → 退出的原因                       // 读写了某个设备、停机、出错
interrupt(机器, 中断线, 电平)
```

- 原生的后端各自实现这五个动词（它们是内核专有的接口，经宿主之门，§9.3）。它上面的一切——设备在宿主一侧的
  实现、启动、控制通道——是可移植的代码，三个系统用一份。
- 后端是表里的行（原则 3）：`kvm`、`hvf`、`whp`。现有的 `wsl2`、`vz`、qemu 是同一张表里已有的行，不因为新行出现
  就删掉；哪一行是某个系统上的默认，由它在那个系统上的符合性与性能决定。
- 这个接口的形状是"运行，直到停下，说出原因"（§21.9）。同一个形状有两种剖面：**机器**（停在设备访问上，guest
  的内核在里面）与**用户上下文**（停在系统调用与缺页上，内核在外面）。最小模型只做机器这一种；接口不为另一种
  做任何事，只是不把"停下的原因"写死成设备访问。
- 仿真是一个不需要硬件虚拟化的后端，仍然是表里的一行，不是另一套机制。

接口的条款（停下的原因、能力位、谁解释设备）见 §24.4。

### 22.4 放在哪（D23）

- 规范：openhal 在 luban 仓库（§13.1）。
- 机制：luban 仓库里一个独立的 kit（`machine`），不导入产品的代码，作为运行器的包发布。
- xlings 不导入它：xlings 只认格式与运行器（§7、§21.8）。
- 一台最小的机器启动的量级是一两百毫秒（K1b 实测），而一次构建里编译器会被调用成千上万次。所以运行器不是
  每次调用起一台机器：第一次调用把这个环境的机器启动起来，之后的调用经控制通道在里面执行，空闲后退出
  （§24.5 的 MC-6）。这段长驻的管理属于 Luban（§5.8 的分工）。

### 22.5 最小模型的范围（D24）

| 步 | 内容 | 完成标准 |
|---|---|---|
| S3、K0 | 规范：openhal 的机器剖面、执行上下文的接口、opensubos 的 `machine` 档位、格式的全名（§24.3 到 §24.6）；四项核对 | 评审通过；V24、V25、V27、V28 有结论 |
| K1a 到 K1d | 管理程序的接口；`kvm` 后端；直接启动一个作为包的 Linux 内核；控制台；内容表成为 guest 的根；控制通道；`luban-init` 在里面执行一条命令并带回退出码；机器自己的失败（后端不可用、启动超时、内核崩溃、通道断开）各有提示码 | Linux 上"一份内容表 → 在机器里运行一条命令"走通；VIEW-KERNEL-EQ 在这一行上通过 |
| K2a、K2b | `hvf` 与 `whp` 后端各启动同一个内核，到控制台输出一行 | 三个系统的接口都对得上这五个动词；对不上时改接口，再回到 K1a |
| 不在里面 | 网络、显示、块设备、快照；openkal 直接建在机器剖面上的 guest；取代 `wsl2`、`vz`、qemu 成为默认 | — |

文件共享用 virtio 上的 9P：根只读导出，可写目录另一个导出，一份服务端代码（K0 的结论，V25；openhal 8.9）。

**代价。** 即使是最小模型，管理机器的程序也是一段不小的新代码（启动、内存、几种设备、三个后端），文件共享是
其中最大的一块；它由本生态自己维护，是安全敏感的代码。换来的是：三个系统同一个机制，不依赖 WSL 的发行版管理
与 qemu，机器像进程一样启动。

### 22.6 硬件虚拟化在哪里可用

| 宿主 | 条件 | 没有时 |
|---|---|---|
| Linux | 能打开 `/dev/kvm`（硬件支持、设备的权限；容器里与不开嵌套虚拟化的云主机里常常没有） | 不需要机器：第三方软件用命名空间，或受限宿主上的路径改写（§21.8） |
| macOS | 系统自带；程序要带虚拟化的授权签名（具体要求由 K2 核对，V26） | — |
| Windows | 打开系统的虚拟化功能，要管理员并重启一次（各版本上的情况由 K2 核对，V26） | 托管的真内核加用户代码仿真，或整机仿真；都慢，哪个作这一行由 V27 定 |

所以最小模型改善的是一致性与对外部工具的依赖；"没有管理员权限、没有虚拟化"的机器靠的仍是第一、二层（§21.5）。

## 23. 生态的全图：五个部分各负责什么

§4 是分层图。这一章从"一个大生态的各个部分"来看同一件事：每个部分只负责一种功能，别的部分经它的接口用它。

### 23.1 五个部分

| 部分 | 一句话 | 给别的部分什么 | 用别的部分什么 | 不做 |
|---|---|---|---|---|
| **openkal 与 openhal**（接口） | 两份契约：程序与环境之间（openkal），机器与内核之间（openhal） | 规范与符合性用例；各宿主系统上的实现；ok 镜像格式与装载；机器剖面 | 由 mcpp 构建，由 xlings 分发 | 不是一个操作系统：不强制隔离、不定义身份、不知道包。自己的内核本轮不实现（D21） |
| **mcpp**（平台开发工具） | 把源码变成可以分发的产物 | 构建、测试（mtest）、打包、`emit xpkg`；mcpp-index 里的库；面向一个目标出产物（某个宿主系统，或 ok） | 工具链经 xlings 取得；ok 目标的运行时来自 openkal | 不安装到用户的机器上；不管程序在什么环境里运行 |
| **xlings**（软件生态） | 把产物送进一个作用域，让名字指到程序 | 索引、store、版本视图、格式与运行器表、作用域的声明（`xlings.toml`）；生态里每个部分的分发（mcpp、工具链、内核的包、Luban 自己） | 共用仓库；由 mcpp 构建；libxpkg | 不做沙箱、根、机器的生命周期 |
| **共用仓库**（机制） | 两个产品都链接的那一层 | 轻量环境、宿主之门、诊断、命令模型；规范 opensubos、opencaps | openkal、mcpp 生态的库 | 不知道包，也不知道机器 |
| **Luban OS**（用户态的操作系统） | 把内容组成环境、系统、机器与桌面 | 四个档位的实现；会话与服务；桌面；机器的 kit（§22） | 内容来自 xlings；机制来自共用仓库；接口是 openkal 与 openhal | 不解析也不获取包；不是内核 |

"用户态的操作系统"的意思：Luban OS 是内核之上的那一半——环境、身份的约定、服务、桌面——而下面的内核可以换：
宿主的内核（Linux、macOS、Windows，经 openkal 在各系统上的实现）、机器里的一个 Linux 内核，以后是 openkal 自己
的内核。能换，靠的是生态内的程序只对 openkal 编程。

### 23.2 两条环

**构建的环。** mcpp 构建生态里的每个部分（包括它自己与 xlings）；xlings 分发生态里的每个部分（包括 mcpp 与
它自己）。这条环在发布处断开：每个部分只用另一个部分**已发布**的版本来构建与取得工具（项目的声明文件里钉着），
仓库一级没有环（§13.1）。

**运行的路。** 一个对 openkal 写的程序 → mcpp 构建成 ok 镜像并打成包 → xlings 装进一个作用域 → Luban 在某个
档位的环境里运行它 → openkal 在那个内核上的实现。这条路上每一段只认上一段给它的那个产物（镜像、包、内容表、
环境），不认上一段的内部。

第三方的原生软件走的是同一条路的后三段：它不经 mcpp，也不对 openkal 编程，所以它要的是它那个内核（§23.3）。

### 23.3 内核在生态里的三个位置

| 位置 | 是什么 | 谁用 | 本轮 |
|---|---|---|---|
| 宿主的内核 | 用户机器上已有的 | 生态内的程序经 openkal 的实现用它；第三方的原生软件直接用它 | 第一、二层（§21.5） |
| 作为内容的内核 | 一个真的 Linux 内核，是索引里的一个包 | 别的系统上的第三方 Linux 软件：在机器里（§22），或者托管在一个接口上（§21.9） | 机器的最小模型；托管只核对（V27） |
| openkal 自己的内核 | openkal 不经宿主系统、直接站在 openhal 的机器剖面上的实现 | 以后只运行生态内程序的环境 | **不实现**（D21）。规范里留一个符合性的档；机器剖面按"它以后也要站在上面"来写，所以设备采用 virtio |

三个位置对上面是同一个样子：生态内的程序看到 openkal；Luban 看到"一个能运行这种格式的地方"；xlings 看到格式表
里的一行。所以哪一个位置先做、哪一个后做，不改上面的任何东西——这是本轮可以不实现 openkal 自己的内核的理由。

### 23.4 一样新东西出现时放在哪

| 新东西 | 放在哪 | 不放在哪 |
|---|---|---|
| 程序需要环境的一项新能力 | openkal 的规范与各实现；C++ 一侧是 `mcpplibs.os` | 某个产品里的 `#if` |
| 机器要给内核的一种新设备 | openhal 的机器剖面（驱动按 virtio） | 某个后端的私有约定 |
| 一个通用的库 | mcpp-index | 某个产品的 `libs/` |
| 一个程序或工具（包括内核、运行器、工具链） | 索引里的一个包 | 产品的发布包里夹带 |
| 一种新的程序格式，或"另一个内核的程序" | libxpkg 的 `format` 加一个声明了 `runs` 的运行器包 | xlings 或 Luban 里按名字写的分支 |
| 一种新的隔离手段 | 共用仓库里后端表的一行 | 调用方 |
| 一种新的管理程序，或一种托管内核的办法 | Luban 的机器 kit 里后端表的一行 | 共用仓库；xlings |
| 两个产品都要、与包和机器都无关的机制 | 共用仓库（按准入规则） | 两边各写一份 |
| 人写的声明 | `xlings.toml` 的一节 | 命令写的状态文件 |

这张表与 §17.4 的联动表是一对：这里说新东西放在哪，那里说它变了以后谁跟进。

### 23.5 这一轮之后各部分还欠什么

| 部分 | 本轮做到 | 留到以后 |
|---|---|---|
| openkal 与 openhal | Windows 上启动时的限制（U6）；限制对网络的规定（V2）；机器剖面（K0） | 自己的内核；机器剖面的可选设备 |
| mcpp | 分支依赖与锁（V23）；cmdline 0.5.0 | 稳定后各部分改用 mcpp-index 的版本 |
| xlings | 作用域、记录、结果、变量、格式表（含格式的全名，§24.6）；拆出共用仓库 | 宿主没有本平台的产物时取另一个平台的产物来安装；没有硬件虚拟化时运行 Linux 软件的那一行（V27 之后定） |
| 共用仓库 | 准入规则下的 kit 与两份规范 | 发布到 mcpp-index |
| Luban OS | 环境的统一模型；机器的最小模型 | 新后端成为默认；网络、显示、快照；生态内的部分在 macOS、Windows 上不经机器运行（§21.7 第 2 条） |

## 24. 规范

这一轮新写或改动的规范、它们共同的写法，以及四处新内容的草案条款。条款的最终文字在各自的规范任务里定（§25.2 的
S1 到 S3、P1 到 P3）；这里给出它们必须说清的东西。

### 24.1 规范清单

| 规范 | 规定什么 | 所有者 | 本轮的改动 | 任务 |
|---|---|---|---|---|
| openkal | 程序从环境收到什么；镜像格式与装载 | `mcpplibs/openkal` | 启动时的限制在 Windows 上的实现；这条限制对网络的规定；"站在机器剖面上的实现"这一符合档只留位置 | U6 |
| openhal | 第一部分：一台机器有哪些设备、各能做什么。第二部分（新）：机器剖面与执行上下文的接口 | `luban-os/luban` 的 `specs/openhal` | 新增第二部分（§24.3、§24.4） | S3 |
| opensubos | 环境：作用域、声明、记录、变量、轻量环境、四个档位、四个接口、结果记录 | `luban-os/base` 的 `specs/opensubos` | 十四章成文（§6.2）；`machine` 档位的条款（§24.5） | S1、S3 |
| opencaps | 能力的声明与握手 | `luban-os/base` 的 `specs/opencaps` | 握手改用它 | X2c、X3c |
| opensal、openas、openwx、openbus | 系统服务、应用、窗口、总线 | `luban-os/luban` 的 `specs/` | 内容不改，随仓库迁移 | L0 |
| xpkg | 包的描述 | `openxlings/libxpkg` | 新增 `file`、`format`、`runner`、`runs`、`presents`；格式的全名（§24.6） | P1 到 P3、S3 |
| `xlings.toml` | 人写的声明，每一层含义相同 | xlings 的 `docs/specs/xlings-toml.md`；共用的各段在 opensubos 的"声明"一章 | 新写 | S2 |
| 结果记录与提示码 | 每个能力发出的记录；每个码的结论与出路 | 由能力表与码表生成（`docs/generated/`） | 生成与检查（§6.3、§6.4、§16.3） | X2d、X3c |
| 升级与兼容 | home 的格式怎样向前；旧客户端读新 home | xlings 的 `docs/specs/upgrade-and-compatibility.md` | 记录换格式与 `layout` 的结论（V9、V16） | X4b |
| 联调清单 | 一起通过的一组提交 | xlings 拆分分支的 `tools/train.toml` | 新写（§26.1） | T0 |

### 24.2 规范的写法

对上面每一份都成立：

1. **条款有编号**，用"必须""不得""可以"三个词；说明性的文字与条款分开。
2. **每条"必须"至少有一个符合性用例**，用例的 ID 写在条款旁，与需求台账里的是同一个；没有用例的"必须"在评审
   时退回。
3. **可选的部分是有名字的能力。** 实现声明它有哪些，使用者按能力判断，不按版本号，不按平台（§9.4）。
4. **共读的格式带 `schema`。** 读到比自己新的，拒绝并说出要升级哪一个；"读不到"不是"空"。
5. **规范不写实现的名字。** 后端、运行器、格式是表里的行，规范规定行的形状。
6. **跨进程、跨内核的接口只用整数、字节串与不透明的句柄。** 任何一方的内部结构不越过接口；接口带版本号与
   能力位（§21.9）。
7. **规范先于实现改。** 同一个 PR 里规范的 commit 在实现它的 commit 之前；实现与规范不一致时先改规范。
8. **一份规范一个所有者。** 出现第二个实现者时，规范搬到独立的仓库（§13.1）。
9. **规范有符合级别。** 一个实现声明它符合到哪一级；符合性用例按级别分组。

### 24.3 openhal 第二部分：机器剖面（草案）

| 条款 | 内容 |
|---|---|
| MP-1 处理器与内存 | 机器给 guest 一到多个处理器与一段内存；个数与大小由启动它的一方给定，guest 从启动信息里读到 |
| MP-2 启动 | 内核被直接放进内存启动：不经固件，不要磁盘镜像。启动信息（内存布局、命令行、设备在哪）按该架构的启动约定给出 |
| MP-3 中断与时钟 | 用该架构的标准中断控制器与时钟，由后端或 kit 提供；guest 不需要为这台机器专写驱动 |
| MP-4 必有的设备 | 控制台；随机数；根（只读）；一个可写的共享目录；控制通道（字节流）。都按 virtio 驱动 |
| MP-5 可选的设备 | 网络、块设备、显示、输入、声音。每一种是一个有名字的能力；guest 用第一部分的清单接口发现 |
| MP-6 发现 | 设备怎样被内核找到按架构的惯例，由 S3 逐个架构写明；剖面规定的是"找得到哪些" |
| MP-7 结束 | guest 可以请求关机与重启；机器把它怎样结束的交给宿主一侧（§24.5 的 MC-5） |
| MP-8 不规定 | 设备在宿主一侧怎样实现；用哪一种管理程序；guest 里运行什么内核 |

设备的驱动方式采用 virtio 而不另写，理由是两条：每个内核里都有它的驱动；以后站在这份剖面上的别的实现只需要
写一次。

### 24.4 执行上下文的接口（草案）

动词是 §22.3 的五个。停下的原因：

| 原因 | 含义 | 剖面 |
|---|---|---|
| `io` | guest 访问了一个设备的地址；带地址、方向、数据 | 机器 |
| `halt` | guest 的处理器在等中断（后端自己等的时候不交回） | 机器 |
| `shutdown` | guest 请求关机或重启 | 机器 |
| `interrupted` | 宿主一侧要求这个处理器停下 | 两种 |
| `fault` | 后端自己处理不了的错；带后端给的原因 | 两种 |
| `syscall`、`pagefault` | 用户上下文做了系统调用、缺页 | 用户上下文（保留编号，本轮不实现） |

| 条款 | 内容 |
|---|---|
| EC-1 | 接口上只有整数、字节区间与不透明的句柄；宿主系统的类型不出现在接口上 |
| EC-2 | 后端声明版本与能力位（处理器个数的上限、能不能在另一台机器里运行、支持哪种剖面）；做不到的在 `create` 处拒绝并说出缺什么，不在运行中途失败 |
| EC-3 | `run` 可以被另一个线程打断，打断后以 `interrupted` 返回 |
| EC-4 | 除 MP-3 的中断控制器与时钟外，后端不解释设备：设备的访问一律作为 `io` 交回，由可移植的代码回答 |
| EC-5 | 仿真是一个后端，声明的能力位里没有"硬件"；它与硬件后端经同一组用例 |

### 24.5 `machine` 档位（草案，写进 opensubos）

| 条款 | 内容 |
|---|---|
| MC-1 | 内容表是 guest 的根：同一份内容表在 `root` 与 `machine` 上给出相同的 root 视图（VIEW-KERNEL-EQ） |
| MC-2 | 内核是内容的一部分：它是内容表里的一个包，版本随环境的世代确定 |
| MC-3 | 变量由机器里的第一个进程放进被运行的程序。`[isolation]` 的意图在 `machine` 上的强制不弱于 `sandbox`；满足不了的声明（例如机器没有网络设备而声明要网络）按 D15：不启动，并给出路 |
| MC-4 | `run(Environment, argv, streams)` 的语义与其他档位相同：程序的退出码原样带回 |
| MC-5 | 机器自己的失败是提示，不冒充程序的退出码：`machine.backend_unavailable`、`machine.boot_timeout`、`machine.kernel_panic`、`machine.channel_lost`。每个码有可运行的出路；进程的退出码取规范的退出码表里保留的一段 |
| MC-6 | 一台机器属于一个环境：第一次运行启动它，之后的运行经控制通道进入，空闲后退出；同时到达的第一次运行只启动一台。它的生命周期由 Luban 的服务管理 |
| MC-7 | 控制通道只接受启动这台机器的那个用户：宿主一侧的端点按该用户的权限保护 |
| MC-8 | 宿主一侧只把内容表里的路径与声明的可写目录给 guest；guest 给出的任何路径都不能走出它们 |

### 24.6 格式的全名（草案，写进 xpkg 与格式表）

| 条款 | 内容 |
|---|---|
| FM-1 | 每个平台的原生格式有一个全名 `<系统>-<架构>`（`linux-x86_64`、`macos-arm64`、`windows-x86_64`）；`native` 是当前环境所在的内核上那个全名的别名 |
| FM-2 | 运行器的包用 `runs` 声明它能运行哪些全名，写法与声明 `ok`、`jar` 相同；它在哪些宿主上可用由它自己的平台块决定 |
| FM-3 | 解析不变（§7.4）：一个全名不是当前宿主的 `native` 时，它没有内置行，默认运行器是作用域里声明能运行它的那个程序 |
| FM-4 | 跨架构是同一条：`linux-x86_64` 在 arm64 的机器上由声明了它的运行器运行 |
| FM-5 | 本轮只定名字与声明，机制由测试用的格式验证（§7.6）；"宿主没有本平台的产物时取另一个平台的产物来安装"不在本轮 |

## 25. 实施计划与任务依赖

### 25.1 任务组与波次

任务按性质分四组；先后由波次决定。两者不是一回事：导出在重排的中途发生两次（§26.3），所以"重排"与"导出"两组
的任务在时间上是交错的。

| 组 | 做什么 | 在哪里 |
|---|---|---|
| 探明 | 试编、上游的缺口、规范成文、xpkg 的字段、现象的复现、机器的核对 | xlings 的拆分分支、libxpkg、上游的库 |
| 重排 | 测试换框架；系统边界；四个接口；作用域、记录、变量、档位；格式与运行器；入口与分发 | xlings 的拆分分支；导出之后涉及的部分在 base、luban 的分支 |
| 导出与新仓库 | 两个新仓库与子索引；各自的 CI 与发布流程；机器的最小模型 | base、luban、xim-pkgindex-luban 的拆分分支 |
| 收口 | 合入、发布、索引、真实验证 | 全部（不在本轮的实施之内，§26.5） |

| 波次 | xlings 分支 | base 分支 | luban 分支 | 其他分支 | 结束的标志 |
|---|---|---|---|---|---|
| 0 探明 | X0、E0、S1、S2；S3、K0（规范写在 `luban/specs`） | — | — | U0；U5（cmdline）；P1 到 P3（libxpkg）；U1（mcpp）；T0 | 闸 G1 |
| 1 立基础 | X1；X2a、X2b、X2c、X2d；X3d；J1、J2（都在 `base/` 目录里成形） | — | — | U2、U3、U6（缺口）；U7（ftxui 的上游模块）；U8、U9（openkal 0.27 的收敛、`mcpplibs.os`） | `base/` 的 lint 通过 |
| 导出点一 | X6a | B0、B1、B2 | — | — | base 分支三个系统上通过；xlings 分支换依赖后全量通过 |
| 2 作用域与接口 | X3a、X3b、X3c、X3e、X3f；J4（`luban/hal/` 目录）；J1b 的 `luban/` 一侧 | 随改；J5；J1b 删除 `luban.sysio` | — | J3 与 DM3（`openlifa/openhal`）；DM1、DM2（`openlifa/openidl`） | `luban/` 对 xlings 只经接口（lint） |
| 导出点二 | X6b | — | L0、L1；J8（xdesk、hal 两个仓库） | N1 | luban、xdesk、hal 分支在新仓库里通过 |
| 3 并行 | X3g、X3h、X3i；X4a、X4b；X5a、X5b、X5c | 随改；B3；DM7 | L2、L3、L4、L5；呈现者一侧；K1a 到 K1d、K2a、K2b；xdesk 分支 J6a 到 J6e，J7；hal 分支 DM5、DM6 | I1 到 I3；U4；DM4（`openlifa/openhal`） | 闸 G2 |
| 4 验证 | X7；候选产物 | — | 对候选的机器线 | — | 闸 G3 |
| 5 合入 | M2 | M1 | M3 | 上游库先合先发；索引 I4 | 另行决定（§26.5）；闸 G4 |

### 25.2 任务表

"依赖"是必须先完成的任务；同一行里没有互相依赖的任务可以并行。

**探明**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| X0 | 按 `x86_64-openkal` 试编 xlings；CI 加一条允许失败的镜像线 | — | 缺口清单进 PR 说明：编不过的依赖、链接不上的名字，各自的去处（V1） |
| U0 | 核对 mcpp 能否在本地用路径覆盖按版本声明的依赖（V8） | — | 有结论；不能则给 mcpp 提需求并记下开发时的做法 |
| P1–P3 | libxpkg：`file`、`format`、`runner`、`runs`、`presents` 的规范、标准库、检查 | — | 发布一个版本，进 mcpp-index |
| U1 | mcpp：`emit xpkg` 由 `mcpp-package.json` 的 `launch` 生成新字段 | P1 | 发布；gitany 的配方可以重新生成 |
| S1 | `opensubos/SPEC.md`：§6.2 的十四章（含作用域、声明、记录、变量、轻量环境、结果记录），符合级别，条款编号；F1 到 F5 写成 overlay 级的条款 | — | 评审通过；每个接口有消息的例子与退出码表；V15 有结论 |
| S2 | 项目文件的规范 `docs/specs/xlings-toml.md`：键、与 `.xlings.json` 的对照表、生成与并存的规则（§5.3） | — | 评审通过；生态内各仓库现有的 `.xlings.json` 都能按对照表转换 |
| E0 | 在现在的 main 上复现三组现象：#764 的原步骤；#765 两个隔离 home 的六条命令；`list -av`。脚本留在 PR 分支，X1 之后成为 mtest 用例 | — | 三组各有结论；没有复现的写明（V14） |
| S3 | 机器的规范：openhal 第二部分"机器剖面"（§24.3）；执行上下文的接口（§24.4）；opensubos `machine` 档位的条款（§24.5，写进 S1 的文本）；格式的全名（§24.6，写进 P1） | — | 评审通过；每条"必须"旁有用例的 ID |
| K0 | 机器的四项核对：openkal 的能力够不够写 kit 的可移植部分（V24）；根用哪种设备给（V25）；没有硬件虚拟化时的那一行（V27）；CI 的 runner 上有没有硬件虚拟化（V28） | S3 开始后 | 四项各有结论并写回 §22 与 §24；缺口提给上游 |
| U5 | cmdline：子设计（它的 `.agents/docs/`），拆分函数（解析与 `classify()` 共用），发布 0.5.0；mcpp 升到它并删掉 `-j4` 的预处理 | — | §14.2 表里每一行有测试；mcpp-index 里有 0.5.0；xlings#741 记一条，X2c 之后移除 |

**重排**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| X1 | 全部测试转到 mtest（xlings 388 个文件，`luban/tests` 43 个）；`mtest.toml` 的 set、分片、台账；删除 `testkit` 与 xdev 的测试部分；测试的头文件（`xtest.hpp`、`*_support.hpp`）改成模块，测试读的系统头文件收进 `xlings.test.support.sys`，预处理分支改成 `if constexpr` 与 mtest 的平台属性（D25，§16.1） | X0 | 转换前后用例数与需求覆盖相同；三个系统的 CI 用时不长于转换前；测试只经 mtest 运行；测试树里除那一个封装模块的实现单元外没有 `#include`，没有预处理分支（`ftxui` 的一个测试随 U7） |
| U2 | mtest 的缺口（§16.1 的表）；它的引擎升到 cmdline 0.5.0（§14.2） | X1 开始后 | 发布；`tools/ci/tests.py` 里对应的替代删掉 |
| X2a | `platform` 的 process、os、net、fs 改用 `mcpplibs.os`，逐个区域一个 commit；自己写的通用库换成 mcpp-index 的（§13.4），加库的来源 lint；libarchive 与 C 标准库的宏改用 mwrap（`mcpplibs.mwrap.libarchive`、`.libc`），头文件的 lint 覆盖整棵树（D25）。文件系统这一区域带上按卷的能力（`fs_caps`）；解包的链接策略收成按能力的一条规则，覆盖钩子的 `fs.extract`（§9.4） | X1 | 每个区域换完全量测试通过；`lint_platform_*` 的范围缩到原生程序；`EXTRACT-FILE-LINK-COPY` 扩到钩子，安装的解包路径上没有按平台的判断 |
| U3 | `mcpplibs.os` 的缺口（X0、X2a 列出） | X0 | 发布 |
| X2b | 宿主之门：协议、客户端（`base/kits/hostdoor`）、入口一侧的动词；`elevation`、`tools` 并入 | X2a、S1 | 身份、所有者、提权、宿主登记都经它；V3 有结论 |
| X2c | `journal`、`guard`、`climodel`、`i18nkit`、`subos`、`opencaps` 进 `base/`，改名。`climodel` 带着命令树到 cmdline 的转换、由命令树生成的语法检查与 `--json` 规则，base 钉 cmdline 0.5.0（V17 的差异清单在这里吸收）；`opensubos` 的声明（`Scope`、内容表、记录、变量的类型）一起进来 | X2a、U5 | `base/` 不导入 `xlings.*`、`luban.*`（lint）；`CLI-SHORT-CLUSTER`，xlings 与 luban 的命令行各通过由命令树生成的检查；合入前 cmdline 是版本号 |
| X2d | 提示的形状：`Diagnostic` 与它的渲染进 `base/kits`（和 `climodel` 一起）；机器接口的 `error`、`notice` 带整条记录；码表，以及由它生成的文档与检查 | X2c | `DIAG-ACTIONS-RUNNABLE`：每个码的每条出路原样可运行；luban 的提示用同一个类型 |
| X3a | 作用域与内容表：`Scope`、解析、唯一的读写、链、`compose`（条目带来源与变量）；项目文件 `xlings.toml` 的读取、由 `.xlings.json` 的生成、`base`；作用域路径的 lint。接口 B：世代、呈现者的声明与调用；`overlay` 作为内置的呈现者 | S1、S2、X2c | E0 里 #764 的现象不再出现（`SCOPE-BASE`、`SCOPE-LEGACY-FILE`）；视图与根走同一条路；intent-eq 与角色表用例逐字节不变 |
| X3b | 胶合层三分：视图与内容表留在 `src/core/view`；与包无关的并入 `luban/env`；系统的编排并入 `luban/os/service` | X3a | `src/` 里没有策略、会话、根的代码；`luban/` 对 xlings 只经接口 A（lint） |
| X3c | 接口 A：每个能力以 `Scope` 为参数并声明它的结果记录；`installed_packages`；能力契约检查；`--json` 规则；内容表的查询、`store_query`、`scope_vars`；接口 C 成文并由 `luban/env` 实现；握手改用 opencaps | X3a | `[migrating]` 清空；`Port` 里没有 `kMinProtocol`；`LIST-RECORDS`、`CAPABILITY-RECORD-CONTRACT`；V19 有结论 |
| X3d | `confine` 与轻量环境的 kit `subos`（内容表、变量、意图到一棵受限的进程树，§5.8）进 `base/kits`：意图、SPI、后端表（`kal` 排第一，§21）。钩子沙箱与 `subos` 今天各自组装沙箱的两处代码收成 kit 的一个入口；本机后端与"长驻、判定"的部分进 `luban/env`。在导出点一之前完成 | X2b、X2c、S1 | V2、V21 有结论；钩子的隔离不弱于今天（现有的 e2e）；kit 不导入 `xlings.*`、`luban.*`；源码里只有一处组装沙箱 |
| X3e | `machine`：`modules/carrier` 与 `luban/os/vm` 合并改名 | X3b | VIEW-KERNEL-EQ 通过 |
| X3f | `xlings subos` 的隔离命令改成一行提示；`luban` 补齐对应命令；命令树、agent 手册、生成的参考、文档测试 | X3b | 每条被移走的命令有一条 e2e：提示里的 `luban` 命令原样可运行 |
| X3g | 作用域事务：终态、三问、事后检查、`scope_change`；`install`、`remove`、`use`、`update` 经过它；声明盖过选择与它的提示（D2）；F1 那一行；doctor 的发现项由 F1 到 F5 生成 | X3a、X3c | E0 里 #765 的现象不再出现；`SCOPE-TXN-POSTCONDITION`、`SCOPE-STORE-HIT-REGISTERS`、`SCOPE-PIN-PRECEDENCE`、`DOCTOR-SCOPE-REACH`；没有绕过事务返回 0 的写路径 |
| X3h | 变量：`vars` 与包的 `envs` 一起进内容表；overlay 的呈现者在分发与激活时应用，kit 与 Luban 的呈现者放进进程树与会话；项目的声明只经 `install` 生效；`config --var` 与能力 `scope_vars`；`subos_env` 的 `source` | X3a、X3g、X3d | `SCOPE-VARS`、`SCOPE-VARS-PROJECT-INSTALL`；V18 实测 |
| X3i | 环境的档位：声明里的 `[isolation]` 对项目与 home 的环境一样生效；分发启动程序时经 kit；已经在环境里时不再套一层；强制不了时不启动并给出路 | X3d、X3h | `ENV-SANDBOX-DECLARED`、`ENV-SANDBOX-UNAVAILABLE`；V22 实测，三个系统各有结论 |
| X4a | 格式表与运行器：登记、解析、绑定、保活、`runners` 配置。登记记录在这里换一次格式：身份与相对路径（§5.5，D9），加上 `file`、`format`、`runner`；读旧记录、home 的迁移步骤、项目状态的迁移 | P1–P3、S1、X3a | §7.6 的用例（含测试用的第三种格式）；代码里没有以 `ok`、`okrun` 为条件的分支（lint）；`SCOPE-FOREIGN-RECORD`、`RECORD-IDENTITY-MIGRATION` |
| X4b | `info`、`self doctor`、`remove` 对运行器的显示与检查；V9 与 V16（上一个发布的客户端读新 home 与新记录）决定 `layout` | X4a | 用上一个发布的二进制实测，结论写进 `docs/specs/upgrade-and-compatibility.md` |
| X5a | 入口：找镜像、落盘、按名字选镜像、装载器、执行决定；签名校验；开发构建的标记 | X2b | V5、V6、V7 有结论；三个系统上从一个孤立的入口文件启动成功 |
| U4 | openkal-image 的缺口（X5a 列出） | X5a 开始后 | 发布 |
| U6 | openkal-windows 的 `KAL_SPAWN_CONFINE`；这条限制对网络的规定（先核对各实现做到什么，不够时提给 openkal 的规范，§21） | X3d 开始后 | 上游的分支上通过它的符合性用例；或者写明哪个系统上 `sandbox` 档位暂不可用 |
| U7 | 封装模块的来源（D25）：ftxui 升到 7.0.3，用上游自带的命名模块（`compat.ftxui` 的 `modules` 特性，`import ftxui;`），不另建 `ftxui-m`；Luban 图形栈里 mcpp-index 还没有的（xkbcommon、pixman、wayland-server、nanosvg；wlroots 按复用价值决定）各一个 `-m` 仓库；各自的 CI、发布与 mcpp-index 的条目 | X2a 开始前（ftxui）；L2 开始前（图形栈） | ftxui：xlings 里没有 ftxui 的 `#include`，三个系统构建通过；图形栈：每个封装在 mcpp-index 里有条目，三个系统上的 mwrap 检查通过；使用它的仓库不再直接 `#include` 这个库 |
| X5b | 分发镜像与 shim 表：记录里有程序与变量（X3a、X3h 已定），这里把它预先算好并移进 `xshim.oke`（快的路径、过期时走完整镜像）；查清现在的 115 ms（V4） | X4a、X5a、X3h | R9 的两个预算是 CI 里的基准用例（含应用变量的那次，V18）；V10 实测 |
| X5c | 全部产品代码按镜像构建并在三个系统上通过；镜像线改为必过；原生线只留 Linux（asan） | X2–X5b | 闸 G2 |

**导出与新仓库**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| T0 | 导出脚本：按目录带历史导出，可重复运行 | — | 对同一个提交运行两次结果相同 |
| B0–B3 | base 仓库（拆分分支）：在导出点一导出、清单与 lint、CI；xlings 与 luban 按 git 加分支依赖它（§13.5、§26） | X2a 到 X2d、X3d、T0 | 三个系统与 aarch64 上测试通过；opensubos 的符合性用例通过；xlings 分支换成依赖它之后全量通过 |
| L0–L1 | luban 仓库（拆分分支）：在导出点二导出；依赖 base 的拆分分支与 xlings 拆分分支的候选构建 | X3b、X3c、X3e、X3f、T0、B0 | 在新仓库里测试通过 |
| L2 | `luban` 与 `xbus` 的镜像；`luban-init`（stage-0 与宿主之门）；系统里注册 ok 格式 | L1 | 试编清单处理完；一个系统里 `.oke` 可以直接执行 |
| L3 | 并入 `luban-os-ci` 的 L2 到 L6 场景，由 mtest 运行；原仓库归档 | L1 | 机器线在新仓库的 CI 里通过 |
| L4–L5 | CI（对钉住的 xlings 必过，对 main 每晚一次）、发布流程、文档与设计文档迁入 | L2、L3 | 发布流程在一个预发布标签上演练成功 |
| K1a | 执行上下文的接口与 `kvm` 后端：`machine` 的后端表（X3e）里新的一行 | X3e、L1、S3、K0；D22 到 D24 已定 | 一段手写的 guest 代码运行到停机；后端声明的能力位有用例 |
| K1b | 内核的包（子索引里的一个配方：固定的最小配置，两个架构）；直接启动；控制台 | K1a、N1 | 内核启动到控制台输出；启动用时进基准记录 |
| K1c | 根：内容表成为 guest 的只读根，加一个可写的共享目录（按 V25 的结论） | K1b、K0 | guest 里看到的根与 `root` 档位相同（VIEW-KERNEL-EQ 在这一行上通过） |
| K1d | 控制通道与 `luban-init` 的执行：在机器里运行一条命令，带回输出与退出码；机器的四种失败各有提示码（§24.5）；长驻与空闲退出 | K1b、L2 | "一份内容表到机器里的一条命令"走通；`MACHINE-RUN-EXIT`、`MACHINE-FAILURE-CODES`；同时到达的第一次运行只启动一台 |
| K2a | `hvf` 后端：启动同一个内核的包到控制台输出一行 | K1b | 五个动词对得上；对不上时先改 §24.4 再回到 K1a；V26 有结论 |
| K2b | `whp` 后端：同上 | K1b | 同上 |
| N1 | 子索引仓库：导出 `luban:` 的四处、检查、发布 | T0 | 一个新客户端从子索引解析并安装 `luban:luban` |
| I1–I3 | 主索引的 PR：`runs`、子索引的声明与移出、ok 包的新写法 | P1–P3、U1、N1 | 索引的 CI 通过；V11 有结论 |
| X6 | 分两步，各在一个导出点：X6a 删除 `base/`，按分支依赖 base；X6b 删除 `luban/`，归档里不再有 Luban 的程序，迁移步骤（§15） | X6a：B0；X6b：L0 | 用上一个发布做出的 home（带一个 Luban 系统）用候选产物升级的 e2e 通过 |
| X7 | 发布流程（一个打包 job、入口按系统构建、签名、okb）、CI 的最终形态、文档、三个仓库的 `AGENTS.md` | X6 | candidate-install 在三个系统上通过 |
| X8 | 下载按内容命名（#769，D67）：`downloader` 的目标路径、临时名与改名、`installer` 用下载交回的路径；镜像（GLOBAL、CN）与同 URL 的缓存命中不变 | — | 用例：一个事务里装两个归档同名、内容不同的包，各自解出自己的源码；同一个包装第二次命中缓存；带旧缓存的 home 升级后照常安装 |
| X9 | 依赖理成单向（D68），分五步各一次 CI：Y1 接口 A 的类型进 base，Luban 的 `store`、`session`、`policy`、`policy_store`、`home_view`、`ports` 改经 `Port`；Y2 Luban 的 `platform` 改用 `mcpplibs.os`；Y3 根、镜像、载体及其编排移进 `luban/env`、Luban 的机器（并入 X3b、X3e），`xlings subos` 隔离命令改提示（X3f）；Y4 `door`、`tools` 进 base 的 kit；Y5 Luban 的测试只用自己的支持库。完成后导出 Luban、xdesk、hal（导出点二，X6b、J8） | X3d | `luban/DEPENDENCIES.toml` 的 `shared` 为空，`tools/lint_layer_deps.sh` 拒绝 Luban import `xlings.*`；xlings 的全量与镜像线通过；现有 Luban 用例不变 |
| X10 | 目录按角色（D69）与规范从 openlifa 依赖（D70）：base 的 `kits/` 拆成 `subos/`、`hostdoor/`、`libs/`，luban 的 `kits/` 拆成 `hal/`、`adapters/`、`libs/`；`luban/specs/openas` 换成 `openlifa.openas`；openhal 迁到 `openlifa/openhal`（J3） | X9 的 Y1 | 构建、lint 与现有用例不变；`lint_layer_deps.sh` 按新目录判；本仓库没有 openas、openhal 的副本 |

**仓库与桌面（补充一 §11，D45 到 D51）**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| J1 | 断开 luban 对 xdesk 的两条反向依赖：`xdesk.term`、`xdesk.os` 移进 base（`luban.term`、`luban.sysio`）；lint | — | 完成 |
| U8、U9 | openkal 0.27 第一步收敛（D62：handle 的释放 `kal_close` 与属性 `kal_props`、一套传输 `openkal.conn`、取流 `kal_stream_of`、匿名文件、构建的信息 `openkal.buildinfo`），带迁移说明与迁移表；`mcpplibs.os` 改用它（补充一 §4.7；原生值不由下层交出，D63） | — | 发布并进索引 |
| J1b | xdesk 与 opensal-wlr 改用 `mcpplibs.os`，删除 `luban.sysio`；合成器自己的协议由任务读、经 `Server::post` 进入循环，Wayland 需要的描述符只在 Wayland 的绑定模块（D63） | J1、U9 | base 里带系统头文件的只有宿主之门的提供者 |
| J2 | opensal、openbus、xbus、telemetry 进 `base/`（`luban.telemetry`、`luban.xbus.*`），openwx 随 xdesk；§3.4 的分仓规则进 `lint_layer_deps` | J1 | 完成 |
| J3 | openhal 的规范迁到 `openlifa/openhal` 0.6，本仓库改按 git 加提交依赖 | 组织的权限 | 一致性套件在组织的仓库通过 |
| J4 | `luban/hal/`：openhal-host、openhal-emu 移入；从 `os/window` 抽出 `luban.hal.window`；虚拟 display | J2 | `HAL-WINDOW-DISPLAY`；V30 |
| J5 | opensal 0.8 `Toplevel` | J2（导出点一之后在 base 分支） | `OPENSAL-TOPLEVEL` |
| J8 | xdesk 与 hal 在导出点二与 L0 一起导出；各自的 CI | J1 到 J4、X3b、X3c、X3e、X3f、T0 | 两个新仓库通过；luban 按分支依赖 hal |
| J6a–J6e | xdesk 分支上：V31 与画面基线；输出改为 openhal display；切出 wm、core、shell；Wayland 收成来源；嵌套运行 | J8；J6b 要 J4，J6d 要 J5 | `XDESK-FRAMES-EQ`、`XDESK-CORE-PORTABLE`、`XDESK-NESTED`；交互用例不变 |
| J7 | xdesk、hal、luban 的 CI 终态；luban 的桌面场景用 xdesk 分支的产物 | J6e | G2 的条件之一 |

**设备模型（补充二 §13，D53 到 D60）**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| DM1 | openlifa 公共模型（草案）与接口描述 0.1 | — | 评审通过；与现成接口语言的比较写明 |
| DM2 | 生成器 0.1：C++ 模块（类型、concept、编解码、直接绑定、channel 的两端）、JSON 投影、用例骨架 | DM1 | 三个平台构建；样例的用例通过 |
| DM3 | openhal 0.6 的文本（模型、设备类、资源接口、机器剖面、授予、一致性与生成），随 J3 | — | 评审通过 |
| DM4 | 六类写成接口描述，生成的模块替换手写的，使用方同时改，不留旧编码 | DM2、DM3 | 现有的 Luban 与 xdesk 用例不变 |
| DM5 | 六类的一致性用例；hal 的三个提供者在 S 与 X 两种放置上通过 | DM4、J8 | `HAL-CLASS-CONFORMANCE` |
| DM6 | 登记处：有名字的授予、运行目录的汇合、链接式 | DM4 | `HAL-REGISTRY-REACH`；V32 |
| DM7 | openbus 承载：生成的桥，xdesk 与 luban 改用生成的客户端 | DM4、J2 | 现有显示、输入、剪贴板用例经桥通过 |

**收口**

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| M1 | 合入 base（何时开始另行决定，§26.5） | 闸 G3；合入的决定 | xlings 与 luban 钉的是它 main 上的提交 |
| M2 | 合入 xlings；发布；CN 镜像；索引 I4；发布列车 | M1 | fresh-install 在三个系统上通过，用的是新快照 |
| M3 | 合入 luban；发布；CN 镜像；子索引的版本 | M2 | 机器线对已发布的 xlings 通过 |
| M4 | 真实验证（§25.5）；关闭相关 issue；本文加实施记录 | M2、M3 | 闸 G4 |

### 25.3 依赖图与关键路径

一张图：任务之间的先后，按波次与分支分组。E1、E2 是两个导出点（§26.3）；图里没有画的上游缺口（U2、U3、U4）在
列出它们的任务开始之后进行；U7 的 ftxui 在 X2a 之前，图形栈的封装在 L2 之前。

```mermaid
flowchart LR
  subgraph W0[0 探明]
    X0; E0; S1; S2; S3; U5; P[P1-P3]; U0; T0
    S3 --> K0
  end
  subgraph W1[1 立基础 · xlings 分支的 base/ 目录]
    X1 --> X2a --> X2b --> X3d
    X2a --> X2c --> X2d
    X2c --> X3d
    J1 --> J2
  end
  X0 --> X1
  S1 --> X2b
  U5 --> X2c
  X3d -.-> U6
  X2d & X3d & J2 & T0 --> E1{{导出点一: B0-B2, X6a}}
  subgraph W2[2 作用域与接口 · xlings 分支]
    X3a --> X3b --> X3e
    X3a --> X3c
    X3b --> X3f
  end
  E1 --> X3a
  S1 & S2 --> X3a
  J2 --> J4
  E1 --> J5
  U8 --> U9 --> J1b
  J1 --> J1b
  X3c & X3e & X3f & J3 & J4 --> E2{{导出点二: L0-L1, X6b, N1, J8}}
  subgraph W3d[3 · xdesk 分支 · 桌面]
    J6a --> J6b --> J6c --> J6d --> J6e --> J7
  end
  E2 --> J6a
  J4 --> J6b
  J5 --> J6d
  subgraph W3x[3 · xlings 分支]
    X3g --> X3h --> X3i
    X4a --> X4b
    X5a --> X5b --> X5c
  end
  subgraph W3l[3 · luban 分支]
    L2 --> L45[L4-L5]
    L3 --> L45
  end
  subgraph W3k[3 · luban 分支 · 机器]
    K1a --> K1b --> K1c
    K1b --> K1d
    K1b --> K2a & K2b
  end
  E2 --> X3g & X4a & X5a & L2 & L3 & K1a
  S3 --> K1a
  K0 --> K1c
  L2 --> K1d
  P & S1 --> X4a
  P --> U1 --> I[I1-I3]
  E2 --> I
  X3h --> X5b
  X4a --> X5b
  X3i & X4b --> X5c
  E1 --> B3
  subgraph W3h[3 · openlifa 与 hal · 设备模型]
    DM1 --> DM2 --> DM4 --> DM5
    DM3 --> DM4
    DM4 --> DM6
    DM4 --> DM7
  end
  E2 --> DM5
  X5c & L45 & I & B3 & K1c & K1d & K2a & K2b & J7 & DM5 & DM6 & DM7 --> G2{G2} --> X7 --> G3{G3} --> M[5 合入: M1, M2, M3, M4]
```

- **关键路径**：X0，X1，X2a，X2c，X3d，导出点一，X3a，X3b，X3f，导出点二，X5a，X5b，X5c，G2，X7，G3。最长的两段是 X1
  （机械但量大）与 X2a（系统边界，决定缺口有多少）。
- **并行**：波次 0 的各条分支互不等待，libxpkg 与 mcpp（P、U1）、规范（S1 到 S3）与 X0、X1 同时开始；导出点二
  之后 xlings 分支上的三条线（事务与变量与档位、格式与记录、入口与分发）与 luban 分支上的三条线（镜像、场景、
  机器）同时进行。
- **X5a 可以提前**：它只依赖 X2b（宿主之门），导出点一之后就能开始；图里把它放在波次 3 是为了让入口与分发连着
  做。
- **机器的线不在关键路径上**：它在 luban 分支，只在 G2 汇入；它的规范（S3）、核对（K0）与 D22 到 D24 是 K1a 的
  前提，不是 G1 的条件。K2 需要有硬件虚拟化的机器；托管的 runner 上没有时，
  按 V28 的结论在实机上做并留下记录，G2 不等 runner。
- **仓库与桌面的线（补充一）**：J1、J2 与 X2c、X2d、X3d 同时进行，是导出点一的条件，工作量是移动与改名；J3、J4、J5
  与波次 2 同时进行，J3、J4 是导出点二的条件；合成器的重构（J6a 到 J6e）在导出之后的 xdesk 分支上，不挡导出点二，
  与 X5 的线、机器的线同时进行并在 G2 汇合。它可能是导出点二之后最长的一条，J6a 的结论出来时估计，长于 X5 的线时
  写进 §26.6。
- **上游的缺口**（U2、U3、U4、U6）与 mwrap 封装（U7）不在关键路径上的前提是它们小；一个缺口需要改 openkal 的规范时，它成为关键
  路径上的任务，在 G1 或发现它的 checkpoint 处单独评审。
- **六个问题的位置**（附录 C）：E0、S2、U5 在波次 0 与其余并行；cmdline#21 在 X2c，#761 的收口在 X2a，#764 在 X3a，
  #766 在 X3c，#765 在 X3g 与 X4a，#763 在 X3h 与 X5b。它们在 X2c → X3a → X3g → X3h 这条线上，X3h 之后汇入 X5b；
  这条线会不会成为最长的一条取决于 X3a 的工作量，在 G1 估计。

### 25.4 闸

| 闸 | 何时 | 通过的条件 | 不通过时 |
|---|---|---|---|
| G1 | X0、U0、S1、S2、E0 之后 | 每个编不过的依赖都有去处（上游修、换一个库、去掉）；规范评审通过（含新增的六章与 `xlings.toml`）；E0 的三组现象各有结论 | 回到本文修订受影响的章节，再开始波次 1 |
| G2 | X5c 与 L2 到 L5 之后 | 联调清单上的同一组提交在三条拆分分支上全部通过（三个系统）；R9 的预算通过；§16.3 的检查全绿；E0 的三组现象不再出现；机器的最小模型 K1a 到 K1d、K2a、K2b 完成（K2 在没有硬件虚拟化的 runner 上时是实机上的记录，V28）；桌面的线到 J7（`XDESK-FRAMES-EQ`、`XDESK-CORE-PORTABLE`、`XDESK-NESTED`、`HAL-WINDOW-DISPLAY`、`OPENSAL-TOPLEVEL`、`LAYER-REPO-RULES`；V30、V31 有结论）；设备模型到 DM7（`HAL-CLASS-CONFORMANCE`、`HAL-REGISTRY-REACH`；V32、V33 有结论）；V2 到 V7、V9、V10、V14 到 V28 都有结论 | 不进入验证；在分支上解决 |
| G3 | 各仓库的 PR 就绪（都未合入） | §26.4 的每个角度在它的平台上通过；candidate-install 在三个系统上通过；luban 的机器线对 xlings 的候选通过；每个 PR 一次多视角自我 review，没有未处理的发现 | 不提请合入 |
| G4 | 发布之后 | §25.5 的每一项通过 | 修复并发补丁版本；不关闭 issue |

### 25.5 真实验证（发布后，用发布的产物）

拆分期间没有发布：下面各项先用候选产物在分支上做一遍（§26.4，G3 的条件）；合入并发布之后用发布的产物再做
一遍（G4）。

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
9. 干净的机器上按 #764 的原步骤走一遍，旧文件（`.xlings.json` 里的 `"subos": "develop"`）与新文件（`xlings.toml`
   里的 `base = "develop"`）各一次：旧文件的那次生成了 `xlings.toml` 并提示；装完在项目目录里 `node -v` 是装的
   版本；`luban` 进 `develop` 看到的与安装摘要说的一致。
10. 两个 `XLINGS_HOME` 轮流使用同一个项目目录（#765）：记录在两边要么解析正确，要么报"需要安装"并装上；在钉了版
    的项目里 `use` 非零，提示里的两条命令原样可运行。
11. #766 里的 `xlings list --json | jq` 管道；`search --json`、`info --json`。
12. `xlings list -av`、`xlings install -gu <包>`、`mcpp build -j4`。
13. `config --var` 盖过宿主导出的 `JAVA_HOME`；一个克隆下来的项目，`install` 之前它的 `[vars]` 不生效，之后经 shim
    生效；改了 `[vars]` 之后到下一次 `install` 之前用的是旧值，并有一行提示。
14. 用上一个发布做出的 home 与项目（存路径的记录）升级：迁移一次，原有的包照常运行，`self doctor` 正常；再用上
    一个发布的客户端读它（V16）。
15. 无权限的 Windows 上安装 #761 里的两个源码包，其中一个在钩子里解包。
16. 一个声明了 `[isolation]` 的项目：它的工具写不了项目目录之外，`network = false` 时连不上网；在一台没有可用
    后端的机器上工具不启动，提示里的命令原样可运行。home 的一个环境用同一段声明，行为相同。
17. 按 agent 的方式走一遍：在空目录里写 `xlings.toml`，`xlings install --agent`，只读事件流与退出码完成安装、
    一次被拒绝的 `use`（按 `actions` 里的命令改正）、`list --json`；全程没有解析过渲染的文字。
18. 每个新增的提示码，照它的 `actions` 原样运行，达到它说的结果。
19. 机器的最小模型（Linux，能用 `/dev/kvm`）：一份内容表在机器里运行一条命令，输出与退出码正确；同一份内容表
    在 `root` 档位看到的根相同；结束机器的进程之后，下一次运行报 `machine.channel_lost` 并能重新启动。
20. macOS 与 Windows 上各启动同一个内核的包到控制台输出一行（有硬件虚拟化的机器；记录机型与系统版本）。

### 25.6 工作方式

- 每个 PR 的说明里维护一张 checkpoint 表：做了什么、对应本文哪一节、与本文的偏差。偏差先改本文再改代码。
- 只改文档的 commit 不等 CI；有代码的 checkpoint 必须在三个系统上通过才进入下一个。
- 通用的缺口进上游的库（`mcpplibs.os`、mtest、openkal-image、mcpp），不在本仓库里垫一层。
- 资源：本地构建与测试不超过机器的八成；磁盘不够时删除过期的临时缓存。
- 发布后的 CN 镜像、索引 PR、main CI 的重跑按现有的发布流程。
- **先骨架，后问题。** 六个问题不在现有结构上先修一遍：每一个等它的结构建成（附录 C），在那个 checkpoint 上
  解决并带上它的用例。E0 先把现象钉住，G2 检查它们不再出现。
- **哪些现在就能定，哪些要等骨架**：与拆分怎样落地无关的，现在定（D2、D6、D9、D10、`xlings.toml` 的格式）；取决于
  骨架长成什么样的，在骨架建成的那个 checkpoint 复核，结论改变设计时回到本文修订——轻量环境的 kit 切在哪里
  （X3d，V21）、变量经分发应用的开销（X3h，V18）、内容表跨进程时的形状（X3a）、项目级隔离是否可行（D11，V2）。

## 26. 实施方式：核心仓库一条开发分支、一个 PR；通用仓库的修复合入并发布

### 26.1 规则

- **两类仓库，两种做法。** 核心是 xlings 与 Luban：`openxlings/xlings`、`openxlings/libxpkg`，以及 `luban-os`
  下的仓库（base、luban、xdesk、hal、luban-os、xim-pkgindex-luban），以及随本轮从本仓库迁出的规范
  `openlifa/openhal`（补充一）。它们在开发分支上进行，每个仓库保留一个 PR，本轮不合入。
  其余是通用的仓库——`mcpplibs/mcpp-index`、`mcpplibs/cmdline`、`openxlings/xim-pkgindex`、`mcpplibs/mwrap`、
  为 mwrap 新建的 `mcpplibs/<库>-m`、`mcpplibs` 下其他的库（`os`、`mtest`、`openkal-*`）：
  它们的 PR 修的是自己的缺陷或补的是自己的能力，达到合入标准（CI 通过、评审过）就合入并发布，核心仓库再用
  发布的版本。`mcpp-community/mcpp` 例外（2026-12-13 起）：本轮不改它的代码，缺口只提 issue、记进上游缺陷的
  登记（xlings#741），在使用的一侧解决并写进对应的文档。这样核心仓库的 CI 用到的都是已发布的上游，不必把上游的分支钉进去（索引按提交钉住在 mcpp 里
  还不生效，§16.1 U1）。
- **一条开发分支（核心仓库）。** 每个核心仓库一条分支（`eco/split`，新仓库也是）。开发的每个 checkpoint 是这条
  分支上的一个 commit；不合入 main。
- **一个 PR（核心仓库）。** 每个核心仓库一个从开发分支指向 main 的草稿 PR：它用来看改动、跑 CI、留评审意见。
  PR 的说明里维护 checkpoint 表（做了什么、对应本文哪一节、与本文的偏差）。通用仓库的 PR 照它自己的流程走，
  一个缺口一个 PR，合入后在核心仓库的 PR 说明里记下它的编号与发布的版本。
- **索引条目的国内镜像（通用仓库）。** mcpp-index 与 xim-pkgindex 的条目引用的资源由 gitany 补到 GitCode：
  mcpp-index 的库在 `mcpp-res/<库>`，xim-pkgindex 的包在 `xlings-res/<包>`，以版本号为标签。一个计划
  （`gitany mirror --plan`：先建发布，再传资源，资源带 sha256）传上去，`--verify` 与一次匿名的 GET 核对字节相同，
  然后条目才写成 `{ GLOBAL = 上游, CN = GitCode }`（sha256 不变）。新增的版本在它的索引 PR 里就带上 CN；已发布的
  版本补 CN 时按索引的规则升 `revision`。
- **索引的 PR 按索引的规范合入。** mcpp-index 与 xim-pkgindex 的 PR（新版本、镜像、配方的修复、为旧客户端
  做的兼容）按各自仓库的规范走：它的 CI 通过、修订与镜像的检查通过，就合入（Sunrisepeak，squash，说明带
  Co-authored-by）；合入后等发布与 CDN 生效，再让依赖它的核心仓库的 CI 重跑。不等核心仓库的 PR。
- **周边项目的小改动随到随合。** 实施中周边项目（xim-pkgindex、mcpp-index、mtest，openkal 及其 `openkal-*`
  实现，`mcpplibs` 下其他的库）需要的改动，按规模分两类：
  - 小范围的适配或缺陷修复（一个缺口、一个回归、一处接口补齐，影响面能说清）：按该仓库的规范开 PR，CI 通过、
    评审过就合入并发布，核心仓库随即改用发布的版本，不等核心仓库的 PR；
  - 大规模的改动（跨多个模块的重构、改变对外的约定）或做法还不明确的：写进 §16.1 的缺口表或该仓库的子设计，
    推迟到它的方案定下来，核心仓库先用表里记下的替代。
  判断的标准是能不能让 xlings 与 Luban OS 的实施更顺地往前走：小改动挡住了实施就先合；拿不准的不硬做。
- **决定不停下实施。** 实施中遇到有几种做法的问题（取舍、时机、范围），不停下来等回答：取推荐的做法并继续，
  在提交说明与核心仓库 PR 的说明里写明选了什么、为什么推荐它、其余做法的代价，留给评审改。只有越出本文范围的
  事（合入核心仓库、发布、删除用户的数据、对外公开的新东西）才先问。
- **按分支依赖。** 仓库之间用 mcpp 的 `git` 加 `branch` 指向对方的拆分分支（`tag`、`branch`、`rev` 三选一，mcpp
  `docs/05-dependencies.md`）：

  ```toml
  base = { git = "https://github.com/luban-os/base.git", branch = "eco/split" }
  ```

- **依赖与工具用最新的发布**（§13.4）：每个 checkpoint 开始前，库依赖升到 mcpp-index 的最新版本，mcpp 升到 xim 索引
  的最新版本。
- **main 照常前进。** main 上的事（#762、修复发布）在每个 checkpoint 开始前合进拆分分支；冲突在分支上解决。
- **可复现。** 分支依赖会动，所以每次 CI 在运行摘要里写出各仓库解析到的提交；"一起通过"的一组提交记在 xlings
  分支的联调清单 `tools/train.toml`（仓库、分支、提交）里，各道闸按清单判定。`mcpp.lock` 对分支依赖记下什么、
  怎样更新，由 U0 核对（V23）。
- **提交的写法。** `<type>(<scope>): <description>`，描述以 checkpoint 的编号开头（`refactor(base): X2c -- ...`）；
  一个 checkpoint 一个 commit，规范的 commit 在实现它的 commit 之前（§24.2）。每个新用例 `covers` 需求台账里的
  一个 ID；本文里出现的用例 ID 就是台账里的 ID。
- **联调清单的格式。** 每个仓库一段，闸按它判定：

  ```toml
  [[repo]]
  name   = "luban-os/base"
  branch = "eco/split"
  commit = "<一起通过的那个提交>"
  ```

- **偏差。** 实现与本文不一致时先改本文（在 xlings 的拆分分支上），再改代码；PR 说明的 checkpoint 表里记下这
  一条。
- **合入是另一步**，何时开始另行决定（§26.5）。

### 26.2 仓库、分支与 PR

| 仓库 | 拆分分支上做什么 | 按分支依赖谁 |
|---|---|---|
| `mcpplibs/cmdline` | U5：POSIX 合写 | — |
| `openxlings/libxpkg` | P1 到 P3：`file`、`format`、`runner`、`runs`、`presents` | — |
| `mcpp-community/mcpp` | U0、U1（`emit xpkg`）；升到 cmdline 的分支，删掉 `-j4` 的预处理 | cmdline |
| `mcpplibs` 里有缺口的库（`os`、`mtest`、`openkal-image`、`openkal-windows`） | U2、U3、U4、U6，只有确实有缺口的才开分支 | — |
| `openkal-org/openkal` 与各实现（linux、macos、windows、emscripten、dos、uefi、posix、freebsd、svr4、opensbi）、openkal-musl、openkal-llvm-runtime、openkal-image、openkal-platform（2026-12-13 从 `mcpplibs` 迁来，各自的 PR #1） | U8：openkal 0.27 的收敛；随后 `mcpplibs/os` 的 U9 | openkal |
| `mcpp-community/mcpp`（第二个 PR） | U8 用到的 `observes`：构建程序被告知 kernel-abi 层而不需求它（`openkal.buildinfo`） | — |
| `mcpplibs/<库>-m`（新，mwrap）与 `mcpplibs/mcpp-index` | U7：Luban 图形栈缺的封装；各自的条目 | `compat.<库>` |
| `luban-os/base`（新） | B0 到 B3 | cmdline；有缺口的 mcpplibs 库 |
| `openxlings/xlings` | E0、S1、S2、S3、K0、X0 到 X7（S3 的 openhal 部分在导出点二随 `luban/specs` 去 luban 仓库） | base、libxpkg；cmdline 经 base |
| `luban-os/luban`（新） | L0 到 L5；呈现者一侧的变量、档位、F1 到 F5；机器的最小模型 K1a 到 K1d、K2a、K2b | base、hal；xlings 分支的候选构建；桌面场景取 xdesk 分支的产物 |
| `luban-os/hal`（新） | J8 导出；J7 的 CI | base；`openlifa/openhal` |
| `luban-os/xdesk`（新） | J8 导出；J6a 到 J6e；J7 | base、hal |
| `openlifa/openhal`（新） | J3、DM3 到 DM6 的规范一侧 | `openlifa/openidl` |
| `openlifa/openidl`（新） | DM1、DM2：公共模型、接口描述、生成器 | — |
| `luban-os/xim-pkgindex-luban`（新） | N1 | — |
| `openxlings/xim-pkgindex` | I1 到 I3 | 用 xlings 的候选构建做检查 |

新仓库的 main 上只有一个初始提交，拆分分支带着导出的内容，所以它的 PR 里看得到全部内容。

### 26.3 两个导出点

| 导出点 | 何时 | 这一步做什么 |
|---|---|---|
| 一：base | xlings 分支上 X2a 到 X2d 与 X3d 完成：`base/` 目录里已经是全部要去 base 的东西（opensubos 与 opencaps、`climodel`、提示、`hostdoor`、轻量环境的 kit 与 `confine`、`journal`、`guard`、`i18nkit`；补充一 J2 的 opensal、openbus、xbus、telemetry、term） | T0 带历史导出到 base 的拆分分支（B0）；B1、B2；同一个 checkpoint 里 xlings 分支删除 `base/`、改为按分支依赖（X6a） |
| 二：luban、xdesk、hal | X3b、X3c、X3e、X3f 完成：`luban/` 对 xlings 只经接口 A、B、C（lint）；补充一的 J3、J4 完成 | T0 导出到 luban 的拆分分支（L0、L1），同一个 checkpoint 导出 xdesk 与 hal（J8）；xlings 分支删除 `luban/`，归档不再带 Luban 的程序（X6b）；子索引导出（N1） |

- 导出之后，改 base 就是 base 分支上的 commit；涉及 Luban 一侧的工作（呈现者把变量放进会话、`sandbox` 之上的
  档位、F1 到 F5 在 root 视图上）是 luban 分支上的 commit。
- 导出之后才发现该去 base 的东西：导出脚本把那些路径带历史追加到 base 的分支，同一个 checkpoint 里两条分支各
  一个 commit。没有哪段代码同时活在两个仓库里。
- 这改了附录 A16 的"做完再导出"，理由见 D18。

### 26.4 测试、CI 与验证：角度乘平台

**CI 的接法。**

- 每个草稿 PR 在每次 push 时跑它仓库的 CI。xlings 的 PR 只在改到 Luban 的那次 push 带 `ci:luban`，asan 在 main 上
  跑（或临时加 `ci:asan`）。
- **CI 的成本靠拆仓库降下来（2026-12-13）。** 一次 push 的 Linux 工作流墙钟约 90 分钟、235 个 job 分钟，其中 Luban、
  xdesk、hal 与 base 的构建和测试程序都在 xlings 的 CI 里。分四个阶段：阶段零，Luban 的 CI 暂停时不构建
  `luban-os`、`xdesk-app`，PR 不常带 `ci:asan`、`ci:luban`；阶段一，base 带历史导出到 `luban-os/base`，连同它的
  测试与 CI（导出点一）；阶段二，xdesk 与 hal 导出到 `luban-os/xdesk`、`luban-os/hal`；阶段三，Luban 导出（导出点
  二）。各仓库用同一套可复用的工作流，跨仓库的联调按日程跑。`mcpp test` 的模式分不开 `tests/unit` 与
  `luban/tests/unit`（§16.1 的 U1 一行），这也由拆仓库解决。
- base 分支 push 之后触发 xlings 与 luban 分支的 CI；触发不到时由每晚一次的定时运行兜住。xlings 分支的 CI 产出
  候选构建（三个系统、两个架构），luban 与索引的分支取它来测。
- 每次运行在摘要里写出各仓库解析到的提交；通过的那一组写回联调清单。
- 本机没有的机器（macOS、Windows、aarch64、KVM、长时间的构建）不在本机凑：开一个临时的草稿 PR，用它的 CI 测试或
  验证，结论记进对应的 checkpoint 或设计，PR 用完关闭（不合入）。核心仓库的 PR 本身也是这样一台"远端的机器"。

**每个角度在哪些平台、由哪条分支的 CI 回答。**

| 角度 | 内容 | 平台 | 分支 |
|---|---|---|---|
| 单元与 e2e | mtest 全量 | Linux x86_64 与 aarch64、macOS、Windows（镜像在 Linux 上构建一次，其余只运行） | xlings、base、luban |
| 规范符合性 | opensubos 四个档位的条款、F1 到 F5、VIEW-KERNEL-EQ、intent-eq | `overlay`、`sandbox`：三个系统；`root`、`machine`：Linux（KVM）、macOS（vz）、Windows（wsl2） | base、xlings、luban |
| 由表生成的检查 | 能力契约、命令行语法、提示的出路、作用域路径、库的来源（§16.3） | 与平台无关的在 Linux；提示的出路在三个系统 | xlings、luban |
| 原生构建 | 带 asan；证明源码没有锁死在镜像上 | Linux | xlings |
| 性能预算 | R9；应用变量、`sandbox` 档位的分发开销（V18、V22）；首次落盘 | Linux 设门槛；macOS、Windows 记录 | xlings |
| 兼容与升级 | 上一个发布做出的 home 与项目，用候选产物升级；上一个发布的客户端读新 home（V9、V16）；`.xlings.json` 项目生成 `xlings.toml` | 三个系统 | xlings |
| 安装的起点 | candidate-install：从归档装起；一个孤立的入口文件 | 三个系统与 CentOS 7 | xlings |
| 受限的宿主 | 不能用非特权命名空间的 Ubuntu 24.04；无权限的 Windows；项目与 home 不在一个卷的 Windows | 对应的 runner | xlings、luban |
| 隔离的强度 | 授权之外写不了；`network = false` 连不上；强制不了时不启动 | 三个系统，各自写明结论 | base、xlings |
| 桌面与机器 | 虚拟显示；机器线（原 `luban-os-ci` 的 L2 到 L6） | Linux | luban |
| 桌面的平台无关（补充一） | xdesk 核心的单元测试（假窗口来源）；hal 的提供者一致性与 `window` 的无头运行；嵌套运行；画面逐字节相同；分仓的依赖规则 | 核心与 hal：三个系统；Wayland 来源与嵌套：Linux | xdesk、hal、base |
| 机器的最小模型 | K1 的那条路、VIEW-KERNEL-EQ、机器的失败码；K2 的启动 | K1：Linux（KVM）；K2：macOS、Windows 上有硬件虚拟化的机器（runner 没有时是实机上的记录，V28） | luban |
| agent 走查 | §25.5 第 17 项：只读事件流与退出码 | Linux、Windows | xlings、luban |
| 生态联动 | 用候选的 xlings 安装并运行 mcpp、gitany、mcppls；索引分支的配方检查 | 三个系统 | xim-pkgindex、xlings |
| 多视角自我 review | 架构、安全、兼容、跨平台、成本；每个仓库的 PR 各一次，发现写进 PR 说明 | — | 每个 PR |

**验证用什么产物。** 分支上没有发布，所以 §25.5 的各项先用候选产物做一遍（升级用候选归档加索引分支上的快照）；
这是 G3 的条件。合入并发布之后用发布的产物再做一遍，那一遍才是完成的条件（G4）。

### 26.5 合入（不在本轮的实施之内）

G3 通过之后本轮的实施到此为止；核心仓库的合入何时开始另行决定（通用仓库的 PR 不等这一步，§26.1）。开始合入时的次序：
上游的库（cmdline、mcpp、有缺口的 mcpplibs 库）已随各自的 PR 合入并发布；libxpkg 合入并发布；各分支上对它们的依赖
换成发布版本；base 合入，xlings 与 luban 对它的依赖换成 commit；xlings 合入并发布；
luban 合入并发布；索引。新仓库的拆分分支带着历史，合入方式（保留历史还是压成一个提交）那时再定。

### 26.6 本轮实施的状态（2026-12-11）

**完成的 checkpoint。** xlings 的拆分分支：docs、E0、S1、S2、S3 与 K0、T0、U0、X0、D25 与 D26、U7、X1、X2a。
各 checkpoint 的提交与偏差见 xlings 的 PR 说明。上游一侧按 §26.1 合入并发布的有：cmdline 0.5.0（U5）、
mtest 0.11.4 与 0.11.5（U2 的一部分，§16.1）、mcpp-index 的 compat.libarchive（X2a 在 macOS 上找到的缺口），
以及两个索引里对应的条目与 CN 镜像。核心仓库的 PR 开着：libxpkg（P1 到 P3、声明式配方的重定位）、mcpp（U1、U5）。

**CI。** xlings 的 PR 在 Linux（x86_64、aarch64）、macOS、Windows 上通过。报告任务对本轮 CI 组里的每次运行做
`full` 的闸，三本台账全满，覆盖只判本系统该跑的程序。镜像线（`image`）按 X0 允许失败，停在
进程一族的链接（§9.1 的 A、B 两组）；系统的约定已改为问 `mcpplibs.os`，镜像整个编译通过。它在 X5c 之前不改为必过（§25.2）。

**本轮找到并修复的产品缺陷**（都带测试）：

| 缺陷 | 影响 | 修复 |
|---|---|---|
| 没有 `install()` 的配方（spec 3，声明式）不做重定位 | 已发布的 2026.12.5.3 里 d2x 不能启动 | libxpkg 把节点的上下文交给 `apply_elfpatch_auto`；已发布的客户端由索引里的空 `install()` 兜住 |
| 无人可答的一次性沙箱设置只写日志 | 经接口（luban、carrier 的 guest）调用时只有一个没有细节的退出码 2 | 错误事件写出这项设置和 `xlings self doctor --isolation --fix -y`（UX-AGENT-NO-PROMPT） |
| carrier 的 guest 失败却没有错误事件 | 调用方只看到接口的兜底一行 | 宿主替它说，并给出 guest 输出所在的日志（CARRIER-RELAY-EVENTS） |
| 下载批次的最后状态在一个时间窗里发两次 | 一次安装打印两遍下载的起止行（间歇） | 最后状态只在循环没发过时发；接口规范写明"一次" |

**未决，状态已定：**

| 项 | 状态 |
|---|---|
| busybox 的 GLOBAL 地址在 AWS 上的 runner 下载失败（xlings#741 UP-B1） | 延后。索引的守卫不许替换已发布的地址，即使摘要相同；放宽守卫还是让客户端快速转到 CN，是索引与客户端的策略，不属本设计的范围。在那之前按偶发失败重跑 |
| `image` 线 | 按计划到 X5c |
| 合入 | 不在本轮之内（§26.5）。xlings 合入前，`mcpp.toml` 对 libxpkg 分支的依赖要换成它发布的版本 |

**下一步**：见本节末的"主线"。

**2026-12-12 的进展。**

- **宿主之门（X2b，参考设计 M4）**：`base/kits/hostdoor`、`hostdoor-host`（`luban.hostdoor*`），客户端
  `xlings.subos.door` 与 `__door`；身份、所有者、提权、结束程序、`confine_start` 经它。M5（H2）：`devices` 动词给出
  这台机器的 GPU（Linux；其他系统说明理由），沙箱与根只绑定它给的，没有时列为降级 `gpu`、`--no-degrade` 时拒绝；
  opencaps 登记 `gpu`。
- **会话一族（M7、X3d 的进程族部分，`2026-12-12-session-family-design.md`）**：S1–S6 与 C1 完成。启动进沙箱只有
  `luban.confine` 一处；会话的连接是 `mcpplibs.os` 的通道，没有程序被写入描述符号码；终端的模式经 `raw_mode`；脱离
  终端的监督者是启动的程序 `__session-supervise`，Launch 与根视图的状态经通道分段交出；镜像链接、打包时 `okld check`
  无拒绝、经运行器回答，CI 的镜像作业改为必过。
- **base（X2c、X2d，D42、D44）**：opencaps（`luban.opencaps`）、guard（`luban.guard`）、命令行的模型（`luban.climodel`、
  `luban.climodel.cmdline`；xlings 的命令树以 using 声明说它的词汇）、事件模型与日志（`luban.journal`，原
  `xlings.observe`）、i18n 的 kit（`luban.i18n`，包名 `luban.i18nkit`）、提示的形状（`luban.diag`：类型、文本、记录与
  约束，以及码表的行与检查）进 `base/`。机器接口的 `diagnostic` 数据事件带整条记录（特性 `diagnostics`）。
  码表（§6.4.1）：xlings 的 38 个码各是一行，`docs/generated/diagnostic-codes.md` 由它生成；`test_diag_actions` 的
  13 个场景触发每个码、原样运行每条出路（`DIAG-ACTIONS-RUNNABLE` 不再豁免）；`XLINGS_TRACE=diag` 与日志的
  `diagnostic` 行给出整条记录。cmdline 0.5.0：短选项连写等于
  分开写，未声明的短选项退出 2（`CLI-SHORT-CLUSTER`）；V17 没有差异。
- **测试（X1c，D43）**：需求是 mtest 的台账文件（`tests/ledgers/`、`luban/tests/ledgers/`，一行一个，说明在上方的
  注释），未实现的经 `mtest.toml` 的 waiver 写明原因；每本台账由证据所在的 CI 组判定（台账的 `hosts`、`tags`，
  mtest 0.11.6）：xlings 与 Luban 的需求由 Linux 工作流的组，只有 Windows 能证明的由 Windows 工作流自己的组；门禁是
  `mtest gate --group`。`tests/` 下的自定义目录归入标准布局。
- **上游**：openkal 0.26.4 一族、openkal-platform 0.32.6、`mcpplibs.os` 0.4.12 与 0.4.13、mtest 0.11.6 已发布并进
  两个索引（CN 镜像已读回）。找到并带测试修复的：Windows 上流式运行的子程序脱离控制台（UP-W1）；被忽略的信号留给经
  openkal 启动的每个程序（改为接住再放下）；`execveat` 启动的程序在执行审计里没有名字；同名的两个路径包有一个不进
  链接（UP-C2，kit 改名绕开）。

- **项目的声明（X3a 的第一步，§5.3）**：`xlings.toml` 由 `src/core/view/declaration` 读（mcpp-index 的 toml++），
  在一个目录里先于 `.xlings.json`；`base` 的三种（不写、`"none"`、`"<名字>"`）决定项目下面的那一层，base 只被读；
  base 不存在是 `xim.subos_absent`，是 Luban 系统时是 `scope.base_not_overlay`。读不了的、不认识的键与这个版本还不
  应用的段（`[vars]`、`[runners]`、`[isolation]`）让作用在项目上的命令与分发停下（`scope.declaration_unreadable`，
  指出那一行），从不忽略。人写的 `.xlings.json` 照旧可用；第一次写项目的命令由它写出 `xlings.toml`（toml++ 写），
  把命名环境的状态带到 `.xlings/`（命名项目的命令从此在 PATH 上，#764），两个文件并存时说一次。`SCOPE-BASE`、
  `SCOPE-LEGACY-FILE` 不再豁免。JSON 一律直接用 mcpp-index 的 `nlohmann.json`（`xlings.libs.json` 删除）。
- **声明先于选择（X3g 的一部分，§5.4）**：项目这一层里声明在它的选择之后合并，所以项目声明的就是运行的；`use` 一个
  声明不钉的版本是 `xvm.pinned_by_declaration`（两条出路：改声明再 `install`，或 `use … -g`，`use` 因此有了
  `-g`）；声明了而在项目里没装的版本不会由别处登记的载荷代替运行（#765）。`SCOPE-PIN-PRECEDENCE` 不再豁免。
- **作用域是一个值（X3a 的第二步，§5.2）**：`src/core/view/scope` 的 `Scope`（home 的环境或项目、声明文件、写的
  目录、base、呈现者 `overlay`）、`view::resolve`（`--subos` / `-g` > 项目 > `XLINGS_ACTIVE_SUBOS` > 所在的 Luban
  系统 > `activeSubos`）与 `view::chain`（项目层、它的 base；home 的环境一层）。`Config` 的作用域、shell 所在的环境与
  项目的 base 层都由它们回答，行为不变；人写的 `.xlings.json` 里有名字的本地环境读作 `base = "none"`（与合并一致，
  `version_origin` 不再指向不参与合并的那一层）。项目的位置只由 `view::ProjectPlace` 说，`tools/lint_scope_paths.sh`
  检查别处不拼（XT-4）；home 环境的位置是 `xlings.subos.home_view` 的。
- **每一层的声明（X3a 的第三步，XT-3）**：home 环境的 `subos/<n>/xlings.toml` 声明 `[workspace]`，在它那一层里先于
  选择（作用在这个环境上的 `effective_workspace`、`use` 的拒绝、`version_origin`；项目的 base 是这个环境时一样）；
  项目之外不带包名的 `install` 装好它；环境的目录不是项目根。home 的 `xlings.toml` 声明设置（`mirror`、`lang`、界面、
  索引），先于 `config` 写的，`config` 改它是 `cli.setting_declared`。读不了的环境声明让作用在它上面的命令与分发停下；
  home 的则每条命令都说出来并用选择（与 home 配置同一个失败域）。分发缓存的指纹改为链上每一层的声明与选择（此前以
  名字为 base 的环境的选择不在指纹里）。
- **作用域的位置只说一次（XT-4）**：xlings 与 Luban 的代码里 home 环境的位置（`subos/<n>`、`config/subos`、
  `run/subos`）都经 `HomeView`（加了 `config_root`、`run_root`），项目的经 `view::ProjectPlace`；
  `tools/lint_scope_paths.sh` 两者都查（测试从外面描述布局，不查）。`info` 的 `from` 写明生效版本的来源（XT-8 的一半）。

**2026-12-13 的进展：openkal 0.27（U8、U9）。**

- **收敛**（openkal 的子设计 `2026-12-13-openkal-0.27-convergence-design.md`）：175 个名字到 146 个。释放一个 `kal_close`
  （`struct kal_handle`，字与种类）、接口的属性一个 `kal_props`、资源的流一个 `kal_stream_of`、到另一个程序的传输一个
  `openkal.conn`（打开时定形状：流、流带 handle、消息、消息带 handle；替换 `openkal.net` 与 `openkal.channel`）、没有名字的
  文件 `KAL_OPEN_ANONYMOUS`；`kal_process_channel` 改名 `kal_process_pipe`。名词每个只有一个意思（`docs/model.md`）：`link`
  只指文件系统的链接，`channel` 不再使用。迁移说明与机器可读的迁移表，`check-surface --migration` 确认旧名字不再导出。
- **构建的信息**（条款 6.8）：`openkal.buildinfo` 由 openkal 的 `build.mcpp` 为每次构建生成——规范版本、构建解析到的实现的
  包、它声明的接口、目标——让程序以 `if constexpr` 选代码，没有声明时问 `kal_interfaces`。规范不能 `requires` 一个实现
  （库只从规范构建），所以 mcpp 加了通用的 `observes = ["mcpp:kernel-abi"]`（被告知而不需求，mcpp 2026.12.13.1）。
  构建程序以引擎的接口写成（`import mcpp;`、`import std;`，不含头文件）；openkal 0.27 与平台 0.33.0 声明
  `mcpp >= 2026.12.13.1`，一族的 CI 使用该版本。不加命名的接口集合（条款 3.3）。
- **mcpp 2026.12.13.2**（待发布）：描述项目（`emit build-database`）时，构建程序的子构建读取项目的锁，经 git 分支到达的
  依赖取锁定的提交，离线亦然。mcpp-plugins 的编辑器检查在 `mcpplibs.os` 以分支联调期间依赖它。
- **实现与验证**：openkal-linux 的一致性 469 项成立、0 项不成立（构建信息为已声明）；macOS、Windows、emscripten、dos、uefi、posix、freebsd、svr4、
  opensbi 的导出面经交叉编译与 `check-surface --complete --migration` 一致；openkal-image 的运行器绑定新的面，`conn`、`weak`、
  `later`、`names` 镜像在本机运行；openkal-musl 0.31、openkal-llvm-runtime 0.22、`mcpplibs.os` 0.4.14 的测试通过。
- **仓库**：openkal 一族的 15 个仓库迁到 `github.com/openkal-org`（历史与标签全部推送；包的标识不变，仍是 `mcpplibs.*`），
  各自的 PR #1 带全部改动；`mcpplibs` 的旧 PR 关闭并指向新的，旧仓库之后归档。原因是 CI 的并发：一个组织共用一份 runner
  额度，openkal 一族的矩阵与其他库排在一起。
- **发布前的联调**：平台的层（C 库、C++ 运行时）在平台的版本组发布前，由使用方按键替换为分支（os 的托管检查、
  openkal-macos 的无 SDK 链接）；平台的构建程序经 `mcpp.plugins` 用 `mcpplibs.os` 0.4.5（只接受 0.27 以前的 openkal），
  根以 `override` 给它 os 的分支。ok 镜像经平台构建的那一条（os 的 images 作业）要 mcpp.plugins 与 openkal-platform 0.33.0
  的发布，排在发布顺序里。

**余下。** X2c 的 SubOS kit（随 X3d）；X2d 的余下（命令里直接打印的错误与 `ErrorEvent` 改成提示，luban 的提示用同一个类型）；
X3a 的余下（状态文件只由 `view` 打开、`list` 的来源与 doctor 的清理（XT-8，随 X3g）、接口 B 的世代与呈现者）；X3b–X3i；X4a、X4b；X5a–X5c 与宿主之门的 D5；导出点一、二（B0–B3、L0–L5）。

**2026-12-13 的状态。** 补充一（D45 到 D52）与补充二（D53 到 D60）定下，J1 到 J8、U8、U9、J1b、DM1 到 DM7 进入 §25 的波次与依赖图。本机的测试环境补齐之后，
沙箱、根、域与用户视图的用例在本机全部运行（此前按"由 CI 判定"跳过）；本机仍跳过的只有三个需要 `/dev/net/tun` 的
`nat` 用例（CI 的 linux-nat-root 与 unit-1 运行它们）与 Windows 布局的 CrossVolume。

| 任务 | 状态 |
|---|---|
| 探明：E0、S1、S2、S3、K0、T0、U0、X0、U5 | 完成 |
| P1–P3（libxpkg）、U1（mcpp） | 核心仓库的 PR，CI 通过；xlings 对 libxpkg 按分支依赖，合入前换成它发布的版本 |
| X1（含 X1c 的台账与组闸）、X2a、X2b | 完成；X2b 的 D5 随 X5a |
| U2、U3、U7 | U3 完成（`mcpplibs.os` 0.4.11 到 0.4.13）；U2 解决了三项（mtest 0.11.4 到 0.11.6，含 `gate --group`），`coverage --host`、按用例分片、`--host-args`、判定的理由、不认识的选项五项仍用 §16.1 的替代；U7 完成 ftxui，图形栈的封装在 L2 之前 |
| X2c | 完成，除轻量环境的 SubOS kit（随 X3d） |
| X2d | 码表、整条记录、`DIAG-ACTIONS-RUNNABLE` 完成；余下命令里直接打印的错误与 `ErrorEvent`、luban 的提示 |
| X3d | 进程一族完成（会话 S1–S6、C1：进沙箱只有 `luban.confine` 一处）；余下轻量环境的 kit（内容表、变量、意图到进程树）与本机后端进 `luban/env` |
| J1、J2、J1b | 完成（2026-12-13）；J1b 依赖 `mcpplibs.os` 0.4.14（U9 发布后由分支换成版本，镜像的平台组 openkal-platform 0.33.0） |
| U8 | 发布（2026-12-13）：openkal 0.27.1 一族按依赖方向合入、改为按版本依赖、打标签、镜像到 GitCode，顺序是 openkal 0.27.1（规范；测试依赖 os，发布时不解析）→ 各实现（linux 0.28.1、macos 0.25.1、windows 0.24.1、freebsd 0.3.1、dos 0.4.0；emscripten 0.16.0、posix 0.3.0、uefi 0.14.0、svr4 0.4.0、opensbi 0.11.0 先前已标签）→ `mcpplibs.os` 0.4.14 → openkal-image 0.8.0 → openkal-musl 0.31.0 → openkal-llvm-runtime 0.22.0、mcpp.plugins 0.29.0 → openkal-platform 0.33.0 → mcpp-index 一个 PR 同时加入全组（之前标签对使用者不可见）。合入前的复审发现 `kal_event_write` 在 epoll、kqueue 上按一次就绪完成部分字节，与条款 7.4（写完整个缓冲区或报告原因）和 7.24（与同名操作同一结果）不一致：实现改为保留进度、整块完成，一致性套件加入大于管道容量的写（Linux 修复前不成立、修复后成立；macOS、Windows 的 CI 成立），未进索引的版本号不变、标签移到修复后。各仓库 README 精简到 150 行以内，细节移到 `docs/` |
| U9 | `mcpplibs.os` 0.4.14（os#35）：已有 API 不变，后端用 `openkal.conn`、`kal_close`、`kal_process_pipe`；新增文件与映射、带句柄的连接（文件与管道的一端）；托管检查以分支的 C 库与 C++ 运行时验证，发布随 U8（mcpp-index#1035）；xlings 的清单都改为按版本依赖 |
| 新仓库 | `luban-os/base`、`luban`、`xdesk`、`hal`、`xim-pkgindex-luban` 与 `openlifa/openhal` 已建（初始提交）；`openlifa/openidl` 未建 |
| 导出点一（B0–B2、X6a） | 未开始 |
| X3a | 三步完成（项目的声明、作用域是一个值、每一层的声明）与 XT-4；余下见上 |
| X3g | 声明先于选择完成（`SCOPE-PIN-PRECEDENCE`）；事务未开始 |
| X8 | 完成（#769，D67）：下载放在 `downloads/<sha256>/<名字>`（没有摘要的放在 `url-<地址的摘要>`），旧版放在 `runtimedir/<名字>` 的归档按摘要相符照常使用；`DOWNLOAD-BY-CONTENT` |
| X9 | Y1 的一部分完成：SubOS 的模型（`home_view`、`model`、`roles`、`ports`、`persona`、`manifest`、`policy`、`policy_store`）移进 base 的 `subos/model`（包 `luban.subos`，模块 `luban.subos.*`，读写文件经 `mcpplibs.os`），xlings 与 Luban 都从 base 引用它，`luban/DEPENDENCIES.toml` 不再列这些模块。余下：Luban 的 `store`、`session` 经 `Port`，以及 Y2–Y5 |
| X10 | 完成（2026-12-13）：base 与 luban 按角色分目录（D69），`luban.subos` 一个包（模型与 `luban.subos.confine`），包名即模块的根，依赖按完整标识声明（UP-C2 的原因是裸键，mcpp#1088）；openas 改用 `openlifa.openas` 0.2.1；openhal 带历史迁到 `openlifa/openhal`（0.5.0，规范自己的一致性测试与 CI），本仓库按提交依赖，删除副本（J3）。xdesk 的 linux-gnu 载荷以 gcc-runtime 16.1.0 为运行时上限（xim-pkgindex 加入 16.1.0）；下一次 Luban 发布的版本在 edition 里钉 gcc-runtime 16.1.0。走 ok 镜像的程序用 clang 与 openkal-llvm-runtime，不受此限 |
| Z1–Z4 | 完成（2026-12-13，补充三）：通用模块（platform、sha、elfread、http、runtime、testkit）与 xlings、Luban 都用的 SubOS 部分（根的格式、沙箱、会话、镜像、载体、worker）移进 base 并改名 `luban.*`；Luban 不再 import `xlings.*`（自己的话经 `luban.i18n`）；带历史导出到 `luban-os/base`、`hal`、`xdesk`、`luban`（各自 `eco/split` 与第一个 PR，清单、账本、lint、CI）；xlings 删除 `base/`、`luban/` 与 Luban 的测试、作业、发布步骤、文档，按 git 依赖 base。依赖按完整标识声明（UP-C2）。`mcpp test` 的模式问题由拆仓库消失（U1 一行） |
| Z5 | 进行中：base 的 CI 有"依赖方"作业（xlings、hal、xdesk、luban 的 `eco/split` 用刚推送的 base 构建）；luban 的 CI 用已发布的 xlings 跑 unit 与 e2e，被测的 luban、luban-os 是本仓库的构建（`luban.test.support.programs`，不再取 xlings 旁边的 luban），xdesk 由 `XDESK_BIN` 给出；luban 的集成工作流取 xlings CI 的候选（`tools/ci/xlings_candidate.sh`）：集合 `integration`（含 `luban_init_test`，按 luban 自己的归档）、xdesk 构建后的桌面用例、xlings 的主机矩阵框架跑 Luban 的场景（`run.sh --suite --luban`），`systems` 作业跑启动系统的脚本（`luban_image_test`、从 xlings 移来的 `rootfs_boot_test` 与它的五条要求）；`tools/luban_release.sh` 在本仓库构建 luban（Linux 静态，带 `luban-init`），`LUBAN-TOOL-SHIPPED` 不再豁免。待接：窗口与 WSL 2（`luban_carrier_test` 仍要求 xlings 归档里的 luban）、aarch64 镜像（xim:mesa 没有 aarch64 产物，xdesk 与 luban 暂无 aarch64 线）、Luban 发布的工作流与 `xim-pkgindex-luban`（N1）、§15 的迁移步骤（旧归档留在 home 的 `bin/luban`、`luban-init`、`xbus` 交给 `luban:luban`，随 Luban 的发布；xlings 已不再在入口旁放置它们）；xlings 的根档位命令在 home 的 `bin` 里有 `luban-init` 时才导出机器镜像 |
| X3b、X3c、X3e、X3f、X3h、X3i、X4、X5、J3 到 J8、DM1 到 DM7、L、K、N1、I | 未开始 |

**主线。** 按关键路径，每段一个 checkpoint、一次 CI：

1. **导出点一就绪**：J1、J2 已完成；X2d 的余下 → X3d 的轻量环境 kit（连同 X2c 的 SubOS kit），这是导出点一之前最大的
   一块。同时在上游：U8（openkal 0.27 的收敛与各实现）→ U9（`mcpplibs.os`）；J1b 已在导出点一之前完成。
2. **导出点一**：建 `luban-os/base`，T0 带历史导出（B0 到 B2）；xlings 分支删除 `base/`，按分支依赖它（X6a）；三个系统
   与 aarch64 全量通过。
3. **作用域与接口**（xlings 分支）：X3a 的余下 → X3b → X3c、X3e、X3f；同时 J4（`luban/hal/`）、J5（base 分支）、J3 与
   DM3（`openlifa/openhal` 0.6 的文本）、DM1 → DM2（公共模型、接口描述与生成器）。
4. **导出点二**：luban、xdesk、hal 三个仓库（L0、L1、J8）、X6b、N1。
5. **并行到 G2**：xlings 分支 X3g → X3h → X3i、X4a → X4b、X5a → X5b → X5c；luban 分支 L2 到 L5 与机器 K1、K2；xdesk 分支
   J6a 到 J6e → J7；设备模型 DM4 → DM5、DM6、DM7；索引 I1 到 I3。然后 X7、G3。

需要先问的（§26.1，对外公开的新东西）：openhal 迁入 openlifa 按组织的流程（J3）。

## 附录 A：多角度检查的记录

每条发现写明处理；"已修订"的已经改进正文。A1 到 A22 检查的是 R1 到 R10 定下之前的版本，其中引用的章号
已按本文现在的编号；A23 起检查的是本版。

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
| A20 | 成本 | 上游的缺口数量在 X0、X2a 之前不知道，可能把关键路径拉长 | §25.3 写明：需要改 openkal 规范的缺口单独评审；G1 是为此设的闸 |
| A21 | 成本 | xlings 的 PR 很大（约 10 万行移出，测试全部换框架） | 不拆 PR；靠 checkpoint 的次序与 G1、G2 两个闸控制；X1 之后每个 checkpoint 可以单独回退 |
| A22 | 文档 | xlings 的文档里 11（沙箱与策略）、12（根与世代）、13（macOS 与 Windows）三章讲的是归 Luban 的东西 | X3f 与 L5：这三章移到 Luban 的文档，10 章改写为视图；自述按 §14 |

| A23 | 一致性 | 决定有三种编号（其中一种与 libxpkg 的任务同名） | 已修订 §20：统一为 R1 到 R10 与 D1 到 D24，每项带状态 |
| A24 | 一致性 | 实施计划里有两张依赖图，其中一张注明"两条边已被取代"；阶段表写的是先重排后导出，与两个导出点矛盾 | 已修订 §25.1、§25.3：阶段改为任务组，先后只由波次表决定；依赖图合成一张 |
| A25 | 完整性 | 机器的最小模型在任务表里只有一行，依赖只写到 L1 | 已修订 §25.2：拆成 S3、K0、K1a 到 K1d、K2a、K2b，写出对后端表（X3e）、内核的包（N1）、`luban-init`（L2）的依赖 |
| A26 | 架构 | "真的内核一定要一台机器"的前提不成立：内核也可以托管在一个接口上 | 已修订 §21.8 的 B 行，新增 §21.9；§24.4 不把停下的原因写死成设备访问 |
| A27 | 安全 | 机器这一档没有条款：隔离的强制、控制通道归谁、机器的失败与程序的失败怎样区分 | 新增 §24.5 的 MC-3、MC-5、MC-7；§18 加一条风险 |
| A28 | 跨平台 | K2 需要硬件虚拟化，托管的 runner 上未必有；G2 以它为条件会卡住收尾 | 新增 V28；G2 写明没有 runner 时用实机上的记录 |
| A29 | 职责 | 第三方 Linux 软件在别的系统上要用 Luban 子索引里的运行器，像是包管理依赖了产品 | 不改分层：运行器是索引里的一个包，xlings 只认它的 `runs` 声明、不导入它（D23）；格式的全名写成条款（§24.6）；跨平台取产物的安装路径明确不在本轮 |
| A30 | 根本性 | §19 写的是七个缺口，§2.6 列的是九个 | 已修订 §19 |
| A31 | 成本 | 本轮的范围在拆分、事实、环境模型之外又加了机器 | 不改范围（D19、D24）；机器的线不在关键路径上，范围写死在 §22.5，§18 加一条风险 |
| A32 | 规范 | 新的规范内容散在分析的章节里，没有条款，也没有说明规范怎样写 | 新增 §24：清单、九条写法、四处草案条款 |
| A33 | 文档 | 正文里有过程性的内容（修订的经过、具名的外部项目、未决事项的问句） | 已修订：改为决定记录（结论、代价、未选的做法）与一般性的表述 |
| A34 | 事实 | #762 已合入 main | 已修订 §9.4、D5 |
| A35 | 引用 | 章节移动之后的交叉引用、任务编号、V 与 D 的编号 | 用脚本核对：章节引用都指向存在的标题；依赖图里的任务都在任务表里；V1 到 V28、D1 到 D24 都有定义 |
| A36 | 实施 | G1 把机器的规范与核对当成条件，会让不在关键路径上的线卡住关键路径 | 已修订 §25.2 到 §25.4：S3、K0 与 D22 到 D24 是 K1a 的前提，不是 G1 的条件 |
| A37 | 安全 | 文件共享在宿主一侧是机器里最大的受攻击面，没有条款约束 guest 给出的路径 | 新增 §24.5 的 MC-8 |
| A38 | 一致性、复用 | 现状的问题：两条 lint 按目录允许 `#include`，于是 `src/ui` 与 `src/core` 直接读 ftxui、libarchive 与 C 标准库的头文件，测试有自己的头文件，一个库的宏与声明散在几十个单元里；而 mcpp-index 已有其中多数库的 mwrap 封装模块。不再按目录放宽 | 原则 20 与 D25：模块实现；头文件形态的库用 mwrap，缺的按 mwrap 规范新建 `-m` 仓库（U7），只有不可复用的才在项目里封装；§13.4 的表列出每个库的去处；一条覆盖整棵树的 lint 取代两条按目录的；落在 X1、X2a、X2c、L2 |

没有处理、留给实施时回答的，都在 §18 的 V1 到 V28 里，各自写明了在哪个 checkpoint 得到答案。

## 附录 B：被取代的两份文档与本文的对应

| 12-10 文档 | 本文 | 变化 |
|---|---|---|
| §1 不变量 S1 到 S6 | §5.6 的 F1 到 F6 | 改名（`S1` 在本文是规范的 checkpoint）。从"逐处修到满足"改为由结构保证，并成为 opensubos 的符合性用例 |
| §2 作用域现状 | §2.5 | 补上记录、结果、变量、版本分散的事实 |
| §3 #764 | §5.2、§5.3 | "让 `project_contributions()` 也读命名模式"改为"只有一处读作用域"；命名模式改为 `xlings.toml` 里的 `base` |
| §4 #765 | §5.4、§5.5、§5.6 | 路径检查改为记录存身份；逐条修退出码改为事务的事后检查 |
| §5 #766 | §6.3 | 加能力契约检查与 `scope_change`；`--json` 由一条命令改为规则 |
| §6 #763 | §5.7 | 变量由呈现者应用；项目的变量一起做，信任挂在 `install` 上；包的 `envs` 同样经分发生效 |
| §7 cmdline#21 | §14.2 | 规则不变；加由命令树生成的检查，版本由 base 钉一个 |
| §8 #761 | §9.4 | #762 先合入；按能力的收口在 X2a |
| §9 计划 C0 到 C7 | §25.2 | 不单独成列车：各项并入 X 的 checkpoint（附录 C） |
| §10 D1 到 D7 | §20.2 | 都已定；D1、D3 的做法与那份文档不同 |

| 12-06 文档 | 本文 | 变化 |
|---|---|---|
| §0 到 §4 | 同章 | 文档地图、目标、原则、分层表各加行；新增 §2.5、§2.6 |
| §5 | §5.1 | 新增 §5.2 到 §5.8；"环境的实现"分成 base 里的机制与 Luban 的产品；环境是一个模型、四个档位 |
| §6 | 同章 | 接口 A 的结果是声明过的记录；规范多出作用域、记录、变量、结果记录、轻量环境、声明各章；新增 §6.3、§6.4 |
| §7 | 同章 | 不变（`file` 字段同时是 §5.5 记录里的相对路径） |
| §8 | 同章 | shim 记录里的变量有了来源（§5.7） |
| §9、§10 | 同章 | 新增 §9.4；§10 加一条：钩子沙箱是 kit 的使用者之一 |
| §11、§12 | 同章 | §12.2 加一条：Luban 的呈现者应用变量并满足 F1 到 F5 |
| §13 到 §16 | 同章 | 各加行；新增 §13.4（库的来源）、§13.5（仓库之间怎样依赖）、§14.2、§14.3（agent 原生）、§16.3 |
| §17；原第 21 章 | §17；§25 | 仍是一列车；加 S2、E0、U5、X3g、X3h，改写 X2a、X2c、X3a、X3c、X3d、X4a、X4b、X5b、U2；G1、G2 加条件；§17.4 的联动表 |
| §18、§19 | 同章 | 加 V14 到 V21、四条风险、三个角度 |
| §20 | §20.1 | R1 到 R10 不变；§20.2 到 §20.5 是 D1 到 D24 |
| — | §21 到 §24、§26 | 新增：隔离与机器的分析、机器的最小模型、生态的全图、规范、实施方式 |

## 附录 C：每个问题在哪个 checkpoint 解决

| 问题 | 缺口 | 结构 | checkpoint | 用例 |
|---|---|---|---|---|
| #764 | ① | `Scope`、唯一的读者、`xlings.toml` 与 `base` | S2、X3a | `SCOPE-BASE`、`SCOPE-LEGACY-FILE` |
| #765（版本不对） | ② | 一个生效次序，声明盖过选择 | X3a、X3g | `SCOPE-PIN-PRECEDENCE` |
| #765（另一个 home 的记录） | ② | 记录存身份 | X4a、X4b | `SCOPE-FOREIGN-RECORD`、`RECORD-IDENTITY-MIGRATION` |
| #765（退出 0） | ③ | 作用域事务的事后检查 | E0、X3g | `SCOPE-TXN-POSTCONDITION`、`SCOPE-STORE-HIT-REGISTERS` |
| #766 | ④ | 能力声明记录；`--json` 规则 | X3c、X2c | `LIST-RECORDS`、`CAPABILITY-RECORD-CONTRACT` |
| cmdline#21 | ⑤ | 语法归库；由命令树生成的检查 | U5、X2c | `CLI-SHORT-CLUSTER` |
| #763 | ⑥ | 变量是内容，由呈现者应用 | X3a、X3h、X5b | `SCOPE-VARS`、`SCOPE-VARS-PROJECT-INSTALL` |
| #761 | ⑦ | 按卷的能力 | #762（先合入）、X2a | `EXTRACT-FILE-LINK-COPY` |

不是 issue、但在同一轮收敛的：

| 事项 | 缺口 | 结构 | checkpoint | 用例 |
|---|---|---|---|---|
| 环境的几种做法 | ⑧ | 一个模型、四个档位；kit 是唯一的入口 | X3a、X3d、X3i | `ENV-SANDBOX-DECLARED`、`ENV-SANDBOX-UNAVAILABLE` |
| 提示 | ⑨ | `Diagnostic` 是唯一的形状，在 base | X2d | `DIAG-ACTIONS-RUNNABLE` |
| 自己写的通用库 | ⑧ | 来自 mcpp-index | X0、X2a | 库的来源 lint |
| 每一层的声明 | ①② | `xlings.toml` 在项目、home 的全局层与环境含义相同 | S2、X3a | `SCOPE-PIN-PRECEDENCE`（含 home 的设置） |

## 补充一：Luban OS 的仓库划分与平台无关的桌面（2026-12-12）

全文：`2026-12-12-luban-repos-and-desktop-design.md`（已定，D45 到 D52、D62、D63 采纳）。这里写它改变了本文的什么。

**为什么补充。** 本文 §13.1 把 Luban 定为一个仓库（xdesk 在内），理由是 §2.3 的共改。拆分 base 与 luban 的工作量出
来之后，代码给出了另外两件事：xdesk 依赖系统的规范与服务，系统反过来只借了 xdesk 的两个内部库（`xdesk.term`、
`xdesk.os`）；xdesk 本身已经是 opensal 的消费端、总线可选，openhal 0.3 §6 已经把桌面需要的硬件写成设备。也就是说，
桌面与系统之间的边界已经由规范定义，只差把它落成仓库与检查。共改说明规范还在变，不说明桌面与系统是一个东西。

**改变了什么。**

| 本文 | 补充一 |
|---|---|
| §13.1：两个新代码仓库（base、luban） | 四个：base（平台）、luban（OS 核心）、xdesk（桌面）、hal（openhal 的实现）；openhal 的规范在 `openlifa/openhal`（D45、D47） |
| R1：base 的准入是"两边都链接" | "两个及以上的仓库使用"；opensal、openbus、xbus、telemetry、term 因此进 base（D46） |
| §13.2：openhal-host、openhal-emu 留在 Luban | 移到 hal，加上窗口提供者 `luban.hal.window`（D47、D49） |
| §12、桌面第二部分：xdesk 是一个 wlroots 合成器 | xdesk 是平台无关的桌面：下边 openhal，上边每个窗口是一个 opensal surface（新可选接口 `Toplevel`）；合成器只合成 surface，Wayland 是窗口来源的适配器（D48） |
| 系统调用的位置（R 规则：系统头文件与调用只在平台模块与桌面的后端） | 程序的系统调用只经 openkal 与 `mcpplibs.os`，`luban.sysio` 在 J1b 删除（D52）；下层不为一个 C 库的事件循环交出原生值，合成器自己的协议由任务读，说 Wayland 本身需要的描述符只在 Wayland 的绑定模块（D63） |
| §25：导出点一（B0–B3）、导出点二（L0–L5） | 增加 J0 到 J8（补充一 §11，§25.2 的"仓库与桌面"）：J1、J2 在导出点一之前把新增的包交给 base；J3、J4 在导出点二之前；xdesk 与 hal 在导出点二与 luban 一起导出（J8）；合成器的重构 J6a 到 J6e 在导出后的 xdesk 分支上，与 X5 的线并行，J7 是 G2 的条件。导出点的顺序与条件之外的关键路径不变 |

**不变的。** 依赖仍是一棵树：xlings 只依赖 base；luban 对 xlings 只在运行与测试时依赖已发布的版本；规范归 openlifa
（D41）；命名按 D44。Luban OS 没有桌面也完整可用，桌面是一个系统按会话选择的包。已发布的包名、会话、配置与总线上的
接口名，只有 Luban OS 自己在用的随同一列车改为规范自己的名字，不留别名。

## 补充二：openhal 的设备模型（2026-12-13）

全文：`2026-12-13-openhal-device-model-design.md`（已定，D53 到 D60 采纳）。这里写它改变了本文的什么。

**为什么补充。** 补充一把设备放在 openhal、把平台差异限在提供者里，但没有说一个设备的实现由哪几部分组成、能不能在
内核里、接口以什么为正本。openkal 之下不只是主流系统，还有嵌入式与 openkal 规范的内核；openhal 0.5 却把显示绑在
openbus 上，用 C++ 的 concept 与四种手写的编码定义契约。

**改变了什么。**

| 本文 | 补充二 |
|---|---|
| §22、§24：openhal 的两个视角（HAL、内核） | 视角（谁用）与放置（实现在哪）是两条独立的轴；一个设备的完整实现是接口、用户态部分（必须）、内核态部分（可选），放置 U、R、K、S 由实现者选（D54、D55） |
| §24：规范的写法 | 一份接口描述（openlifa 公共模型的一部分）生成 C++、编码、JSON 投影、用例骨架；openhal、opensal、openbus、openwx 共用（D57）；新仓库 `openlifa/openidl`（D60） |
| openhal 0.5 §6：显示是 openbus 上的端点 | openhal 不依赖 openbus；openbus 经生成的桥承载 openhal（D53） |
| §25：任务 | 增加 DM1 到 DM7（§25.2 的"设备模型"），不在导出点的条件上，在 G2 汇合 |

**不变的。** openkal 不认识设备、不定义驱动接口；平台差异只在 openkal 的实现、openhal 的实现与宿主之门；关键路径与
两个导出点的条件不变；openhal 0.5 的编码与名字只有 Luban OS 在用，随同一列车改，不留兼容。

## 补充三：xlings 只留包管理，其余拆到 luban-os（2026-12-13）

**为什么补充。** 一次 push 在 Linux 上约 90 分钟墙钟、235 个 job 分钟，大半是 Luban、xdesk、hal 与 base 的构建和
测试；`mcpp test` 的模式分不开 `tests/unit` 与 `luban/tests/unit`（U1 一行）。两个导出点原来排在 X3 与 Y2–Y5 之后，
代码在那之前一直在 xlings 的 CI 里。这里把导出提前到现在，并把"导出前做完"的解耦改成"导出时做完"。

**决定。**

| 编号 | 决定 | 取代 |
|---|---|---|
| D71 | xlings 仓库没有 Luban 的代码、测试与 CI。Luban 相关的全部在 `luban-os` 下的仓库：base、hal、xdesk、luban、xim-pkgindex-luban，各一条 `eco/split` 与它的第一个 PR | 导出点二在 Y2–Y5、X3 之后（§26.3） |
| D72 | `luban-os` 的仓库不依赖 xlings 仓库的任何代码：没有 `xlings.*` 的 import、没有指向 xlings 的路径或 git 依赖。Luban 只在运行与测试时用一个 xlings 程序（已发布的版本或 xlings CI 的候选），经它的命令、JSON 事件与 `Port` | `luban/DEPENDENCIES.toml` 的 `base`、`shared` 两层 |
| D73 | 通用的基础模块归 base：`modules/platform` → `base/platform`（`luban.platform`），`modules/libs` → `base/libs/{sha,elfread,http}`，`modules/runtime` → `base/libs/runtime`；测试的通用部分（临时目录、程序、系统绑定）→ `base/libs/testkit`（`luban.testkit`）。xlings 与 Luban 都用的 SubOS 部分归 base 的 `luban.subos`：系统根的格式（`root_etc`、`rootfs`、`root_check`、`library_cache`、`edition`、`boot`、`located`）、外部程序的表（`tools`）、宿主之门的客户端（`door`）、镜像与载体（`image`、`carrier`：`root` 档位在没有 Linux 内核的宿主上的后端） | 平台模块"迁往 `mcpplibs.os` 与宿主之门"在本轮之后（D65）；载体随 Luban 的机器（D65 的一部分） |
| D74 | 只有一边用的随那一边：xlings 的包、索引、仓库、会话、作用域与它的话；Luban 的话（`luban.words`）、系统的服务、机器与桌面。Luban 经 `Port` 取会话与仓库的回答，不 import `xlings.store`、`xlings.subos.session` | Y1 余下的部分 |
| D75 | 依赖方向：openkal 与 mcpp-index 的库 → base → {xlings、hal} → {xdesk、luban}。xlings 按 git 加 `eco/split` 依赖 base，稳定后按版本；hal、xdesk、luban 同样依赖 base 与 hal。跨仓库的联调由每个仓库 CI 里的"依赖方分支"作业与每晚的定时运行承担 | 导出前在一棵树里联调 |

**任务。**

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| Z0 | 本补充；U1 一行与 UP-C3 记"拆仓库解决" | — | 已写 |
| Z1 | 在 xlings 分支上把 D73 的模块移进 `base/`，改名为 `luban.*`，所有使用者改 import；lint 的路径随之改 | — | 全量构建、lint、现有用例不变 |
| Z2 | Luban 不再 import `xlings.*`：话（D74）、会话与仓库经 `Port`、测试只用 `luban.testkit` 与自己的支持库；`luban/DEPENDENCIES.toml` 删除 | Z1 | `grep 'import xlings' luban/ base/` 为空；Luban 的构建与用例在 `LUBAN_CI=on` 下通过 |
| Z3 | 带历史导出：`base/` → `luban-os/base`，`luban/hal` → `luban-os/hal`，`luban/xdesk` → `luban-os/xdesk`，其余 `luban/`、`docs/luban`、Luban 的测试、工具与工作流 → `luban-os/luban`；各自的清单（工作区、依赖改为 git 加分支）、`AGENTS.md`、README、lint、CI；各开第一个 PR | Z2 | 四个仓库的 CI 在三个系统上通过 |
| Z4 | xlings 删除 `base/`、`luban/` 与 Luban 的测试、作业、发布步骤（归档不再带 `bin/luban`）、`docs/luban`；按 git 加分支依赖 base；文档与 `AGENTS.md` 改写 | Z3 | xlings 的 CI 没有 Luban 的作业并全部通过 |
| Z5 | 联调：luban 的 CI 取 xlings CI 的候选程序跑 Luban 的 e2e；base 的 CI 有构建 xlings 分支的作业；结论写回本节 | Z3、Z4 | 两条线各通过一次 |

**仍然不变的。** 规范归 openlifa（D41、D70）；包名是模块的根（D69）；Luban OS 的发布暂停（§3.6），恢复时由
`luban-os/luban` 发布。

## 补充四：自下而上的收敛、xlings 的 ok 形态经 e2e 可用、豁免清零（2026-12-13）

全文：`2026-12-13-ecosystem-convergence-design.md`（D76 到 D88 已定；V34 到 V39）。这里写它
改变了本文的什么。

**为什么补充。** 补充三之后，各仓库的 PR 都通过 CI，但没有一层收敛：openkal 0.27 的运行器（openkal-image 0.8.0 的
`okrun`）没有发布的二进制，索引里的 `okrun` 0.7.5 运行不了 0.27 的镜像；xlings 对 base 按分支依赖 28 处，base、hal、
xdesk、luban、openhal 都没有合入；xlings 的镜像能编译，但 e2e 的被测程序永远是原生构建——okb 不是一个文件，启动器
不传调用名，镜像里 `handoff_exec` 不实现，镜像没有门——所以 ok 形态的可用性没有被测试；xlings 的台账有 30 条豁免，
其中 7 条是用户可见的缺陷。

**改变了什么。**

| 本文 | 补充四 |
|---|---|
| §26.6 的"主线" | 由补充四 §8 的波次取代：W0 工具（mcpp 只提 issue）→ W1 okrun 0.8.0 的发布与索引 → W2 规范（opensubos、opencaps 迁到 openlifa；openhal 合入）→ W3 base 合入、libxpkg 0.0.70 → W4 xlings 的 XC0 到 XC9 → W5 Luban 合入 → W6 综合汇报（D77） |
| §26.5：合入不在本轮之内 | 合入按仓库的类别（D76、D85）：openkal-org 一族（含 okrun）、mtest、libxpkg 在 CI 通过与一次综合 review 后合入并发布进索引；luban-os（base、hal、xdesk、luban）与 openlifa 的规范在 CI 通过与一次综合 review 后合入 main，使用方按 `git` 加提交依赖，不进 mcpp-index（D84）；**xlings 的 PR 不合入**，达到合入标准：四条线全绿（原生与 okb 同一必过名单）、依赖只有版本与 `git` 提交、台账没有 planned 豁免、综合 review 无未处理的发现、PR 说明写明合入的前提 |
| §8、X5a：xlings 自己的入口与装载器 | xlings 的 ok 形态是 okb，由 okrun 运行；本次用于开发与测试（okrun 来自 xim-pkgindex）；面向用户的分发经 xlings 自己的渠道，`xim:xlings` 的 ok 包声明运行器 okrun，由格式与运行器表（X4a）装好，在本次之后（D78）。门是一个小的原生程序 `xlings-door`，门的位置作为参数，base 不再读 `XLINGS_DOOR`（D79） |
| X5c：镜像按三个系统通过 | 四个系统各加一条 okb 线，以 okb 加 okrun 为被测程序运行同一套 e2e；原生线是发布形态，保留（D80） |
| X3b、X3e、X3f | 在拆分后的形状里落地：根与机器档位的编排移到 luban，`xlings subos` 给出提示；xlings 合入时 luban 须可安装（D82） |
| D70：opencaps 等规范稳定后再迁 | opensubos、opencaps 本次迁到 openlifa（xlings 与 Luban 之间的接口），按 `git` 依赖；openbus、opensal 留 base 到 J6（D83） |
| 豁免 | xlings 的 30 条在本次全部处理：清除 26（TK-META 由列表模式的自检、F13 由 `tests.py --caps` 证明，不需要 mtest 的新功能）、随代码移出 3（ROOT-CHECK、ROOT-BOOT-JSON 到 base，VIEW-KERNEL-EQ 随载体到 luban）、删除重名 1。**Luban 的 14 条（K1a–K1d 的机器模型 10 条、桌面与包的形态 4 条）不在本次收敛之内**，留在 G2-L 并写明 luban 自己的检查点：它们是新功能，纳入会让 xlings 等 Luban 的机器与桌面（D81）。这一取舍在综合汇报中再说明 |
| §25.4：G2 | 拆为 G2-x（xlings 达到合入标准）与 G2-L（Luban：L2–L5、K1/K2、J7、DM7 与 14 条豁免），G2-x 不等 G2-L（D86） |
| dirun | 不改动：它的包自带运行器与镜像，0.27 不影响它，使用者只有 openkal-platform 的机器行；有新需要时再发布，仓库不迁移（D87） |

**不变的。** 分层与依赖方向；规范归 openlifa；okb 与 okrun 是 openkal 格式的产物，原生线是当前的发布形态而不是后备。
