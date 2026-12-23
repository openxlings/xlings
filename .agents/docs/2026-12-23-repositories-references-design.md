# 仓库的读取、载荷的引用与入口

- 日期：2026-12-23。状态：随 xlings 2026.12.23.1 实现。决策 D221 到 D230，验证 V146 到 V161。
- 规范：[索引分发](../../docs/specs/index-distribution.md) §6，[存储的引用](../../docs/specs/store-roots.md) §1，
  [升级与兼容](../../docs/specs/upgrade-and-compatibility.md) §1、§2，[`.xlings.json`](../../docs/specs/xlings-json.md)。

## 1. 仓库由 xlings 自己读取（D221）

**现状。** 以 git 仓库保存的索引与以 `.git` URL 为来源的包，都经机器上的 `git` 读取。机器没有 git 时先安装 `xim:git`；
代理、信任根、超时与取消各有一套，取消只能结束进程，进度不可见。

**决策。** 仓库在本进程内读取（`luban.git`，libgit2 建立在 `mcpplibs.tinyhttps` 的连接之上）。连接、代理、信任根与上限同其他下载。
机器的 git 只用于库不提供的情形，由失败的种类决定：

| 失败的种类 | 是否求助机器的 git |
|---|---|
| 地址的方案不由库提供（ssh） | 是；没有时安装 |
| 远端要求登录，或证书不受信任 | 机器上有 git 时 |
| 网络、不存在的分支、磁盘、取消 | 否：两者相同 |

以 Git LFS 保存的文件由机器的 git 取得；没有这样的 git 时保留指针并说明。`XLINGS_COMPACT_GIT_BIN` 指明的 git 读取全部仓库。

**边界。** `xlings.core.xim.git_source` 是唯一的入口，索引同步与源的下载都调用它；`xlings.compat.git` 只含机器的 git 的两项操作。
源的下载原有两份暂存克隆（可取消与不可取消），合为一份。已有的副本在原地前移；含子模块的副本重新克隆，因为前移不改变子模块。
系统没有信任根时，仓库与归档一样采用 home 中的 `ca-certificates`（`xlings.core.xim.trust`）。为 Windows 本身构建的程序只读取
目录：libgit2 在那里建立在 WinHTTP 之上，等待不应答的服务器没有上限；发布的形式是镜像，不受影响。

**不采用。** 以 HTTP 取托管站点的归档代替克隆：不含子模块，且每个站点一种地址。

## 2. 项目是载荷的使用者（D222）

**现状。** `self clean` 只读取各 SubOS 的登记，只被项目使用的载荷因此被删除。`remove` 的引用扫描读取本 home 的 SubOS 与当前项目；
其他项目的载荷未被删除，仅因为项目的 `xlings.toml` 被当作无法读取的工作区文件。

**决策。** home 的配置记有经它安装过的项目（`knownProjects`）。项目的状态（`.xlings/.xlings.json`）与 SubOS 的登记同为引用：
收集、`remove`、`remove --unused` 与代际释放读取同一组范围（`profile::load_project_snapshots`）。

- 声明不是引用：声明写明项目要什么，状态写明为它安装了什么。
- 状态已不存在的项目不使用任何载荷；状态无法读取的项目所使用的载荷是未知的：收集拒绝，`remove` 保留载荷，两者都写明修复的命令。

## 3. TLS 的版本（D223）

`mcpplibs.tinyhttps` 精确钉在 Mbed TLS 3.6.1。0.3.10 改为范围 `^3.6.8`：3.6.2 到 3.6.8 修复了 51 个已公布的漏洞，
且一次构建只能含一份 Mbed TLS，精确的版本与 libgit2 所要求的不可调和。

## 4. 镜像中的连接上限（D224）

ok 镜像的 C 库在非阻塞的套接字上也等到连接有结果才返回。`tinyhttps` 0.3.9 在自己的线程上进行这次调用，
`connect_timeout` 与取消因此在镜像中同样成立；探测（`probe_latency`）不再跳过镜像。

## 5. 入口所带的 okrun（D225）

**现状。** 入口以自己链接的 libokrun 运行 ok 程序，条件是程序所要求的版本不高于它。该版本是 xlings 源码中的常量 `0.8.0`，
与入口实际链接的 0.8.6 不一致；入口与 xlings 分别升级时，常量也不能说明磁盘上的入口。

**决策。** 入口陈述它所带的 okrun：构建程序从 mcpp 解析到的 openkal-run 取得版本，写为标记 `XLINGS_DOOR_OKRUN=<版本>`；xlings 从入口的
文件读取。以 okrun 为入口的 home 取其载荷的版本。没有标记的入口按 0.8.0 处理，即入口所链接过的最低版本。入口的 okrun 不满足
条件的程序由已安装的 okrun 启动。

入口链接 openkal-run 0.9.1（openkal 0.27.4）：以 openkal 0.18 及以后构建的镜像在其上运行。

**名字 `okrun`（D226）。** 入口以 `okrun` 之名被调用时，一直由它自己链接的 okrun 回答，与所安装、所选择的版本无关。镜像被拒绝时给出的
补救是 `xlings install okrun`，安装之后运行的仍是入口的旧版本。改为：SubOS 中的 `okrun` 与其他名字一样是其包的程序，运行该处选择的版本；
只有没有包提供它、或入口被复制到 home 之外时，才由入口自己回答。
加载器的命令 `okrun --argv0=<名字> -- <镜像>` 不在此列，由入口回答：镜像启动另一个镜像时使用运行着它的加载器，openkal-run 0.9.1
以 `okrun` 之名启动该加载器，与其文件名无关。

## 6. Windows 上的仓库（D227）

**现状。** 发布的 xlings 在 Windows 上是 ok 镜像：对 libgit2 它是 POSIX 程序，而名字是 `C:/…` 或 `D:\…`。libgit2 解析仓库目录时
在末尾加分隔符，C 库的 `realpath` 拒绝卷下的这种名字，因此一个仓库也打不开；反斜杠的路径与 `file:///C:/…` 的地址被当作相对名字；
用户的 `.gitconfig` 不在 POSIX 程序查找的位置，其中的代理与 `insteadOf` 不生效。

**决策。** 每处差异由它所属的层处理，xlings 不含这方面的代码：

| 差异 | 所属的层 |
|---|---|
| 卷下的名字以分隔符、`.`、`..` 结尾或经过它们 | openkal-musl 0.31.3 的 `realpath` |
| 路径与 `file://` 地址的写法、git 配置文件的位置 | `luban.git` |

用户的 git 配置（`url.<base>.insteadOf`、`http.proxy`、`http.sslCAInfo`）在每个系统上生效，从不写入：克隆自身的设置只写进该仓库的配置。

Windows 不陈述 `HOME`，Git Bash 与 CI 的 bash 步骤陈述它。libgit2 把 `C:\Users\me` 读作 `C` 与 `\Users\me` 两个目录，并以其中不存在的文件
占据用户配置的位置，真正的 `.gitconfig` 因此不再被接受。镜像中的 libgit2 不再自行查找，git 的文件都由 `luban.git` 指明。

## 7. 库的输出与未变化的配置（D228）

**现状。** 两个命令同时使用一个 home 时，链接 libxlings 的程序在自己的标准输出上得到一行 `[xlings] waiting for another xlings …`：
`Home::create` 在打开 home 之前写入声明，这一步没有观察者。`mcpp self env --format json` 的文档因此不能解析。`pin_runtime` 对已生效的
运行时也重写整个配置（测得的 home 为 3.8 MB），构建工具在每次构建前调用它，同时运行的命令因此互相等待。

**决策。** `Home::create` 的每一步都由其 `Call` 的观察者听到；程序打开 home 之后，没有观察者的行写到标准错误。等待是"仍在进行"的一行
（`LogEvent::passing`）：终端只保留最后一行并在其后计时，日志在等待时间每次加倍时写一行。已生效的运行时不写入。

## 8. 升级之后的 shim（D229，#800）

**现状。** Windows 上的 shim 是入口文件的硬链接，每次升级以新文件替换入口，旧的 shim 随之指向旧文件，需要重新链接。重新链接只针对能确认属于
xlings 的文件，依据是文件中的一段陈述。2026.12.17.1 起 home 的入口是 door，它没有这段陈述，因此升级后的 shim 全部被读作"不属于
xlings 的文件"：`self update` 不处理，`self doctor` 把每一个都报告为 `file not ours`。陈述又写在 libxlings 中，链接它的程序（mcpp）因此被误认为
xlings。CI 的 Windows 用例以本地构建的 xlings 作为入口，没有以 door 作为入口的升级，所以没有发现。

**决策。** 每一种作过入口的文件都由它自己的陈述识别。标记 `xlings:multicall-shim:…` 只有一处定义（`xlings.entry.resolve`），由 xlings 程序与
door 携带；在此之前的 door 由装载协议 `XLINGS_DOOR_LOADER_V1` 识别（2026.12.17.1 起的每个 door 都有）。带有标记并且陈述了 door 发布版本
（`XLINGS_DOOR_BUILD`）的文件是 door：旧的 door 以自身的装载器启动，不移交给入口，所以算作运行旧代码的 shim。库在查找时拼出文本，自身不含标记。

新版本在升级 home 时（`__upgrade-finish`，或新版本第一次改动 home 的命令）重新链接每个 bin 目录中的 shim，项目的也在内：替换入口的是旧版本，
它不认识这些 shim，而新版本认识。已经处于该状态的 home 因此在升级到这一版本时恢复，不需要命令。

**系统根中的 xlings（D231）。** 系统根把程序链接到载荷中同名的文件。ok 载荷只有镜像，启动器在 okb 之内；`xlings use` 在切换之前取出它，
`xlings install` 是另一份代码，在根写成之后才取出，`xim:xlings` 自 2026.12.18.1 起是 ok 格式，系统中的 `/usr/bin/xlings` 因此指向不存在的文件。
两者现在经过同一步 `ready_to_activate`：启动器进入载荷，并由 home 将要使用的入口装载镜像。安装此前以旧入口试运行，需要更新的 openkal 的版本会被它拒绝。
根的规则只有一条：系统能够原样启动的文件直接链接，其余的程序保留 shim，由它补上参数、环境或 runner，或说明缺少的文件；xlings 的 shim 是该世代
版本的启动器。

## 9. home 配置中的笔误（D230，#797）

**现状。** `<home>/.xlings.json` 由 xlings 写入，也由人编辑。严格的读取对有一处笔误的文件什么也不给出，于是写入它的命令从空文档开始：镜像、
索引、SubOS 的登记与版本记录一起丢失，没有副本。只读的命令给出一行提示与修复命令；三处写入（`update_home_config`、`self init` 的默认值、
`self install` 的镜像）把无法读取的文件当作空文档，没有遵守"无法读取不等于空"的规则。

**决策。** 读取、修复与写入使用同一份读数。

| 情形 | 处理 |
|---|---|
| 注释、多余的逗号 | 略过，没有损失 |
| 一处笔误 | 逐个读取最外层的成员，只损失笔误所在的那一个；括号不配对时以行的缩进判断成员的开始 |
| 版本记录、SubOS 的登记不完整 | 取自 `data/versions.json` 与 `subos/`，home 在那里另有一份 |
| 只读的命令 | 以读数执行，结束时给出一行：文件、行列、没有生效的设置；不写文件 |
| 改动 home 的命令 | 先把文件原样留存，写入读数，给出一行，然后继续 |
| 系统不允许读取，或版本记录在任何一处都没有 | 未知，不猜测：在改动开始之前停下，一行说明并给出日志的路径 |

修复是确定的（写入的就是正在生效的读数）并且可以撤回（原文件在旁边），所以不要求执行命令。`self doctor --fix` 是同一修复。入口与 shim 使用同一个
读取器（`xlings.entry.loose_json`），与 xlings 看到同一个 home。程序以 libxlings 管理的 home 没有人编辑：丢失了设置的配置由 `Home::open` 以
`libxlings.home_unreadable` 说明，`Home::create` 重新陈述并修复。

**没有采用。** 改动的命令停下并要求先执行 `self doctor --fix`：修复没有需要人判断的部分，多一步没有收益。保留最近一次写入的完整副本并从中恢复：
会以旧值替换人刚刚写下的其他设置。

## 10. 验证

| 编号 | 内容 | 结果 |
|---|---|---|
| V146 | 机器上没有 git：官方索引与三个子索引以 `source = git` 首次同步，再更新两次 | 通过；首次 10.6 s，更新 3.4 s |
| V147 | `GitSource.*`：仓库、子模块、ssh、指明的 git | 通过；前两项中机器的 git 未被调用 |
| V148 | `luban.git` 以 ok 镜像运行：分支、标签、提交、整段历史、更新、不存在的仓库 | 通过；浅克隆 xim-pkgindex 4.5 s，机器的 git 4.2 s |
| V149 | 只被项目使用的载荷经过 `self clean` 与 home 中的 `remove` | 保留；最后一个使用者移除后删除 |
| V150 | 项目的状态无法读取时的收集 | 拒绝，写明项目与修复的命令 |
| V151 | `EntryResolve.TheEntryStatesTheOkrunItCarries`：标记、没有标记的入口、okrun 载荷、不是入口的文件 | 通过 |
| V152 | 构建的入口以 okrun 的身份回答的版本与其标记一致（`tools/ci/okb_package.sh door`）；以它启动 openkal 0.26 构建的 gitany | 通过 |
| V153 | home 中以 `xlings install okrun@0.8.6` 选择另一版本：`okrun` 运行 0.8.6，入口自带的是 0.9.0；入口在 home 之外的副本回答自己的版本 | 通过 |
| V154 | `GitSource.WindowsPathsAndThePersonsGitConfigurationAreRead`：反斜杠的 home、`file://C:/…` 的地址、`insteadOf`（`HOME` 未陈述与已陈述） | Windows 的 CI 通道；`.gitconfig` 前后相同 |
| V155 | `luban.git` 的用例以镜像在 Windows 的 okrun 0.9.0 上运行（wine） | 8 项通过；openkal-musl 0.31.2 上克隆的各项全部失败 |
| V156 | `LibxlingsHome.*`：home 被占用时 `Home::create` 的输出与观察者；`pin_runtime` 前后配置的修改时间。mcpp 的 200 次并发 `self env --format json` | 标准输出与标准错误为空，等待由观察者听到；修改时间不变 |
| V157 | `LibxlingsRunner.*`：入口为 runner 的 home 中安装带有别名的程序；此前别名的清单以警告级别记录，mcpp 在安装失败的信息中把它写在原因之前 | 没有警告；清单只在详细输出中 |
| V158 | 入口为 door 的 home 替换入口：`ShimIdentity.*`（单元），`shim_identity_test.sh` S7，`Upgrade.EveryShimStartsTheNewEntry`（Windows 上以发布的形式运行） | 升级后每个 shim 与入口是同一文件；构建的 xlings 中标记 1 处、door 的装载协议 0 处 |
| V159 | `LooseJson.AMemberAwayFromTheSlipIsNeverLost`：对一份 home 配置的每个位置删除、重复一个字符，或替换为 `"{}[],x` 之一 | 与该处不相邻的成员全部保留 |
| V160 | `HomeHealth.*`，`FaultIsolation.AChangeMendsABrokenHomeConfigAndGoesOn`：多余的逗号、没有引号的值、类型不符的登记、空文件，各经过 `config`、`subos new`、`subos remove`、`self init` | 命令成功，一行说明，原文件留存，其余设置不变；修改之前这些命令写入只含自身设置的新文件 |
| V161 | `HomeHealth.UnknownRecordsStopTheChange`，`FaultIsolation.UnknownRecordsStopAChangeWithALog` | 文件不变，一行说明与日志；日志中有 `home.config.unrepaired` |
| V162 | `EntryProbe.TheNextVersionIsLoadedByTheEntryTheHomeWillHave`，`RootProgramEnv.WhatTheSystemCannotStartKeepsItsShim` | 通过 |
| V163 | `ShimArgv.TheLoadersCommandIsTheEntrysUnderTheNameOkrun`：home 选择了另一版本的 okrun，加载器的命令仍由入口回答，其余命令由所选择的版本回答 | 通过 |
