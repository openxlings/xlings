# 生态收敛设计：自下而上合入与发布，xlings 的 ok 形态经 e2e 可用，豁免清零

- 日期：2026-12-13。状态：**已定**（D76 到 D88）；验证项 V34 到 V39 见 §6；
  实施计划与任务依赖在 §8、§9。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充四**。本文取代主方案 §26.6 的"主线"、§26.5 的合入
  安排与闸 G2；其余章节不变。
- 范围：openkal-org 一族（含 openkal-image 的 `okrun`）与 dirun；mcpp（只提 issue）、mtest、mcpp-index、xim-pkgindex；
  openlifa 的规范；luban-os 的 base、hal、xdesk、luban；openxlings 的 xlings、libxpkg。
- 依据：各仓库 `eco/split` 与 main 的状态（2026-12-13）；xlings 的 `mtest.toml`（30 条豁免）与 luban 的（14 条）；
  openkal-platform 0.33.0 的清单（`runner`、`carrier`、`[platform.tools]`、各机器行的 `requires`）；openkal-image 0.8.0 的
  说明（`okrun --argv0`、镜像启动镜像）与发布工作流；xim-pkgindex 的 `okrun`、`dirun` 配方；xlings 的 okb 包
  （`mcpp-package.json` 的 `launch`、`runs_on`）；`luban.testkit` 的 `xlings_binary`、`luban.subos` 的 `door::client`；
  xlings CI 的 `image` 作业日志；dirun 0.8.0 在一台 Linux 开发机上的运行。

## 1. 问题

主方案的骨架（分层、无预处理、宿主之门、仓库拆分）已经成立，各仓库的 PR 都通过 CI，但没有一层收敛：

1. **运行器没有发布。** openkal 0.27.1 一族已合入、打标签、进 mcpp-index；它的运行器（openkal-image 0.8.0 的 `okrun`）
   没有发布的二进制，xim-pkgindex 的 `okrun` 停在 0.7.5，不能运行 0.27 的镜像（拒绝 `kal_process_pipe`）。
2. **中间层按分支依赖。** xlings 对 `luban-os/base` 有 28 处 `branch = "eco/split"`，对 libxpkg 按 fork 的分支；hal 对
   openhal 按提交；base、hal、xdesk、luban、openhal 都没有合入 main。
3. **xlings 的 ok 形态能编译，不可用。** 镜像线只在 Linux x86_64 跑 `--version`；e2e 从不经过它（§2.3）。
4. **需求的豁免没有收口。** xlings 30 条、luban 14 条；xlings 的 26 条指向尚未开始的检查点，7 条是用户可见的缺陷
   （#763、#765、#766、F2–F5）。

## 2. 事实

### 2.1 各层现状

| 层 | 仓库 / 包 | 现状 | 未收敛的 |
|---|---|---|---|
| 工具 | mcpp 2026.12.13.2 | 已发布；xlings 钉它 | #1087、#1088、#1089 开着（消费方已绕开）；默认平台仍是 0.32 一组 |
| 工具 | mtest 0.11.6 | 已发布 | U2 余下五项，各有 `tools/ci/tests.py` 中的替代（主方案 §16.1）；没有需求依赖它们（§2.5） |
| openkal | openkal 0.27.1 与 10 个实现、`mcpplibs.os` 0.4.14、musl 0.31.0、llvm-runtime 0.22.0、platform 0.33.0 | 合入、打标签、进 mcpp-index | `mcpplibs/*` 旧仓库未归档；索引配方的 `repo` 仍指旧仓库 |
| openkal | openkal-image 0.8.0（okld、okrun、libokrun） | 合入、打标签 | 没有 release 与各系统的二进制；xim-pkgindex 的 `okrun` 是 0.7.5 |
| openkal 的工具 | dirun 0.8.0 | 已发布，自带运行器与镜像（§2.4） | 无 |
| 规范 | openlifa：openas 0.2.1（mcpp-index）、openhal 0.5.0（未合入的提交）、openmui、openidl | — | opencaps 0.1.0、opensubos（只有 SPEC）、openbus 0.2.0、opensal 0.7.0 在 base 的 `specs/` |
| base | luban-os/base（4.3 万行） | `eco/split`，PR #1 全绿 | 未合入；`luban.subos` 的门客户端读 `XLINGS_DOOR` |
| libxpkg | 0.0.69 在 mcpp-index；0.0.70 在 #58 | PR 全绿 | 未合入、未发布 |
| xlings | `eco/split`，#768 全绿 | 30 条豁免 | 见 §1 |
| Luban | hal、xdesk、luban 各 PR #1 全绿 | luban 14 条豁免（K1a–K1d 10 条、桌面与包的形态 4 条） | 未合入；发布暂停（主方案 §3.6） |

### 2.2 xlings 的 okb 包

`mcpp pack --pkg-format okb` 产出：`bin/xlings`（`mcpp pack` 生成的 POSIX 启动器，48 行 sh）、`bin/xlings.exe`（Windows 的
PE 启动器）、`lib/<arch>/xlings.oke`、`mcpp-package.json`。清单写着 `launch = {entry = {x86_64 = lib/x86_64/xlings.oke},
runner = ["okrun", "{}"]}` 与 `runs_on.with.okrun = [linux-x86_64, macos-x86_64, windows-x86_64, freebsd-x86_64, uefi-x86_64]`：
包把"用哪个运行器"说出来，运行器由安装它的一方提供。这正是主方案格式与运行器表（§7、X4a）的输入：xlings 安装
一个 ok 包时按 `runner` 解析出 `okrun` 并装好它。

POSIX 启动器沿符号链接找到包的目录（不跟随复制），按 `uname` 选架构，`exec okrun <image> "$@"`；它不传 `--argv0`。
okrun 支持 `--argv0=<name>`；镜像启动另一个镜像文件时，运行器以 `okrun --argv0=<argv[0]> -- <image> …` 启动它
（openkal-image 0.7.1 起）。

### 2.3 为什么 e2e 不保证 ok 形态

1. **被测程序永远是原生的。** `luban.testkit::xlings_binary()` 取 `XLINGS_BIN`，CI 的每条线把它设为原生发布构建；
   `release-build` 能力要求"没有解释器的 ELF"。
2. **okb 不是一个文件。** e2e 把被测程序复制进 home 的 `bin/`；复制后的启动器找不到 `../lib/<arch>/xlings.oke`。
3. **shim 靠 `argv[0]` 分派**；启动器不传 `--argv0`，镜像看到的名字不是 shim 的名字。shim 需要时 `handoff_exec` 到目标
   程序，镜像的平台单元对它回答 `nullopt`，这条路径没有用例走过。
4. **镜像没有门。** 镜像里 `door::client()` 只在 `XLINGS_DOOR` 指向一个原生程序时启动它，否则"不可达"；没有东西设置它，
   所以镜像里身份、所有者、提权、沙箱（`confine_start`）、GPU 都不可用。
5. CI 的镜像作业只运行 `--version`。

结论：可用性要靠让 ok 形态成为 e2e 的被测程序（D80），而不是另写几条用例。

### 2.4 dirun 不需要改动

- dirun 0.8.0 是 `--mode self-contained --systems all` 的包：它的镜像与各系统的 okrun 一起在包里，运行时不依赖外部的
  运行器，openkal 0.27 的发布不影响它（开发机上 `dirun --version` 输出 0.8.0）。
- 它的使用者是 openkal-platform 的机器行（FreeBSD、UEFI、DOS 的 `runner`，`requires = ["xim:dirun@0.6.0", …]`，
  `enabled = false`）；xlings 与 luban-os 的代码、测试、CI 都不用它。
- 所以本次收敛不改 dirun（D87）。需要发布的条件：某个机器行要用 dirun 新的能力；dirun 自己要用 0.27 才有的接口；
  它的索引安装测试失败。仓库不迁移。

### 2.5 豁免的分布（xlings）

| 组 | 条目 | 现在指向 |
|---|---|---|
| 作用域的事务与内容表（用户缺陷） | SCOPE-FOREIGN-RECORD、SCOPE-STORE-HIT-REGISTERS、DOCTOR-SCOPE-REACH、SCOPE-TXN-POSTCONDITION、SCOPE-VARS、SCOPE-VARS-PROJECT-INSTALL、LIST-RECORDS | X3c、X3g、X3h、X4a |
| 记录、呈现者、派生状态 | CAPABILITY-RECORD-CONTRACT、SHARED-FORMAT-SCHEMA、CAPS-HANDSHAKE、PRESENTER-BY-NAME、PRESENT-KEEPS-PREVIOUS、DERIVED-REBUILD、RECORD-IDENTITY-MIGRATION | X3a、X3c、X4a |
| 格式与运行器 | RUNNER-SCOPE-CONFIG、RUNNER-RESOLVE、FORMAT-FULL-NAME、FORMAT-NATIVE-REGISTER | X4a、L2 |
| 环境的边界与隔离 | ENV-SANDBOX-DECLARED、ENV-SANDBOX-UNAVAILABLE、ENV-LAYER-ONLY、BROKER-SAME-DECIDE、ROOT-CHECK、ROOT-BOOT-JSON、VIEW-KERNEL-EQ、SUBOS-USERDATA-DELETE | X3b、X3d、X3e、X3i |
| 工具与环境 | TK-META、F13、VIEW-CARRIER-EQ、OPENKAL-COEXIST | mtest、嵌套虚拟化、CI 步骤 |

VIEW-KERNEL-EQ 是 VIEW-CARRIER-EQ 的改名，两条都在；ROOT-CHECK、ROOT-BOOT-JSON 的代码已在 base，其中 `boot.json` 的
`schema` 尚未实现；SUBOS-USERDATA-DELETE 的实现与 lint 已存在；FORMAT-NATIVE-REGISTER 指向另一个仓库的检查点。

TK-META 与 F13 是测试系统的需求，证据不需要 mtest 的新功能：mtest 的列表模式（`MTEST_MODE=list`）在任何用例运行之前
为每个用例报告子句、标签、能力与资源，一个用例以列表模式启动自己的程序即可证明 TK-META；一条线承诺的能力在用例
因缺少它而跳过时使整条线失败，由 `tools/ci/tests.py --caps` 实现、`test_ci_tests.py` 测试，即 F13 的证据。

## 3. 原则

1. **按仓库的类别定义收敛**（D76），自下而上；下一层以合入后的提交或发布的版本依赖上一层。
2. **ok 形态就是被测程序**：可用性由同一套 e2e 在每个系统上证明（D80）。
3. **每条豁免有归宿**（D81）。
4. **一个检查点一次 CI；每个要合入的 PR 合入前有一次综合 review**（D85），记录留在本地的评审目录。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| D76 | **收敛按仓库的类别判定**。**A 发布类**（openkal-org 一族含 openkal-image、mtest、libxpkg）：PR 的 CI 通过、一次综合 review、合入 main、打标签发布（有程序的带各系统二进制）、进索引（mcpp-index 或 xim-pkgindex）且 CN 读回。**B 合入类**（luban-os 的 base、hal、xdesk、luban；openlifa 的规范）：PR 的 CI 通过、一次综合 review、合入 main；使用方按 `git` 加 main 上的提交（`rev`）依赖，不进 mcpp-index。**C 达标类**（xlings）：达到合入标准（D85）但不合入。三类共同的：台账没有指向本次收敛之内检查点的豁免；deferred 的豁免在 xlings#741 有条目 | 以"PR 绿"为完成：使用方一直按分支依赖，用户拿不到 | 已定 |
| D77 | **自下而上的波次**：W0 工具 → W1 openkal 与运行器 → W2 规范 → W3 base 与 libxpkg → W4 xlings → W5 Luban → W6 综合汇报。上一波收敛后，下一波第一个提交改为按提交或版本依赖 | 各层并行、最后一起换依赖：分支依赖与 UP-C4 的缓存问题会持续到最后 | 已定 |
| D78 | **xlings 的 ok 形态是 okb，由 okrun 运行**。本次收敛里它用于开发与测试：CI 与开发机从 xim-pkgindex 安装 `okrun` 0.8.0。面向用户的分发经 xlings 自己的渠道：`xim:xlings` 的 ok 包声明运行器 `okrun`，安装与 `self update` 按格式与运行器表（X4a）同时装好 okrun；这一步在本次收敛之后，以 XC7 的运行器表为前提。不使用平台的 carrier | carrier（每个系统一个原生文件内含镜像）：多一种产物形态，且绕开了格式与运行器表本来要承担的"运行器由安装方提供" | 已定 |
| D79 | **门是一个小的原生程序**：mcpp 目标 `xlings-door`，只含 `luban.hostdoor` 的宿主提供者、`luban.subos` 的环境动词与配方边界的动词，按系统原生构建；okb 包里放在 `libexec/xlings/<os>-<arch>/door[.exe]`（V35）。镜像按包的位置找到它，门的位置由程序在启动时作为参数交给 `luban.subos.door`（D64），base 不再读 `XLINGS_DOOR` | ① 用完整的原生 xlings 当门：一个包里两份完整程序；② 门链接进运行器：运行器是 openkal-image 的通用程序 | 已定 |
| D80 | **ok 形态经 e2e 证明**：Linux x86_64、Linux aarch64、macOS、Windows 各加一条 okb 线，以 okb 包加 okrun 为被测程序运行 e2e 与 unit-e2e 的集合，必过名单与原生线相同；原生线仍是发布形态，保留。`aarch64-openkal` 进 CI。镜像作业从 `--version` 改为这些线的构建步骤 | 另写一组镜像冒烟用例：覆盖面小，两条线各证明一半 | 已定 |
| D81 | **豁免的归宿**：xlings 的 30 条在本次收敛内全部处理（§7）。Luban 的 14 条（K1a–K1d 的机器模型 10 条，桌面与包的形态 4 条）**不在本次收敛之内**，留在 G2-L：它们是新功能，纳入会让 xlings 等 Luban 的机器与桌面；本次只要求每条写明 luban 仓库自己的检查点。这一取舍写进本节、主方案补充四与 W6 的综合汇报 | 一起清零：xlings 的达标绑在 K1 与 openhal 的机器剖面上 | 已定 |
| D82 | **环境的边界在本次收敛内落地**（主方案 X3b、X3e、X3f 在拆分之后的形状）：xlings 留版本视图与声明的隔离（经 base 的轻量环境 kit）；根与机器档位的编排（`src/core/subos/root`、`domain`、`carriers`、`carrier_image`）移到 luban；`xlings subos` 对这些档位的命令给出转到 `luban` 的提示与安装命令。xlings 将来合入并发布时，luban 必须已经可以安装（D85 的合入标准之一） | 本次不动环境：base 带着只有 xlings 驱动的根代码，ROOT-*、BROKER 的豁免留着 | 已定 |
| D83 | **规范的归属**：xlings 与 Luban 之间的接口规范 opensubos、opencaps 迁到 openlifa（各一个仓库，带历史），按 B 类合入；base 与使用方按 `git` 加提交依赖；只有 Luban 用的 openbus、opensal 留在 base 到 J6 | 全部留在 base：两方之间的接口归一方产品；全部迁走：opensal 0.8 还在变 | 已定 |
| D84 | **base 不进 mcpp-index**：base 合入 main 后，xlings、hal、xdesk、luban 按 `git` 加 base main 上的提交依赖；base 之后的改动各自一个 PR，按 B 类合入，使用方随之换提交 | 进 mcpp-index 按版本发布：base 还在随 X3、J 系列变化，每次都要发版 | 已定 |
| D85 | **合入的规则**：A、B 类的 PR 在 CI 通过、一次综合 review（多角度，记录留在本地评审目录）之后合入。**xlings 的 PR 不合入**，达到合入标准：① 三个系统与 aarch64 的 CI 全绿，原生线与 okb 线同一必过名单；② 依赖只有 mcpp-index 的版本与合入后的 `git` 提交（没有 `branch`）；③ 台账没有 planned 豁免；④ 一次综合 review 没有未处理的发现；⑤ PR 说明写明合入时的前提（luban 可安装，D82；libxpkg 的版本，D88） | xlings 一起合入：用户可见的形态变化（根档位移出）要等 luban 的发布 | 已定 |
| D86 | **G2 拆为两个闸**：G2-x（xlings 达到合入标准，§9）与 G2-L（Luban：L2–L5、K1/K2、J7、DM7 与它的 14 条豁免）。G2-x 不等 G2-L。写进主方案补充四与 W6 的综合汇报 | 保持一个 G2：xlings 等桌面与设备模型 | 已定 |
| D87 | **dirun 不改动**（§2.4）：自带运行器，0.27 不影响它；仓库不迁移；出现 §2.4 的发布条件时再发布 | 随一族重建发布：没有使用方需要 | 已定 |
| D88 | **libxpkg 按 A 类**：xlings 的合入标准要求 mcpp-index 的库按版本，libxpkg#58 经综合 review 合入，发布 0.0.70 进 mcpp-index，xlings 改依赖 `mcpplibs.xpkg = "0.0.70"` | xlings 按 libxpkg 的 git 提交：违反"main 上的库按发布的版本"的约定 | 已定 |
| D89 | **D82 的细化：域与载体的机制留在 xlings**。实施 XC5 时读清：产生域的 home（入口的镜像、索引与配置的同步、shim）与把实例的操作送到它所在的 home 或载体，都是 xlings 对自己 home 格式的管理；luban 决定系统建在哪里，经接口 A 传 `--domain`、`--carrier`。移到 luban 的是根的种类与呈现、回滚、导出、自检与启动、根的会话（§5.4）。载体的镜像同理留在 xlings：它是载体那台机器里的 xlings home（`/xlings` 的入口与用户空间），由 xlings 写成并随 xlings 的版本更新；luban 的程序在那台机器里是那个 home 的一个包 | 照 D82 的字面移走 `domain`、`carriers`：luban 要改写 xlings 的 home 格式，违反 D68 | 实施中细化，待汇报 |

## 5. 设计要点

### 5.1 okb 形态的 xlings（D78、D79）

```
xlings-<version>-openkal/                      （一个 okb 包，各系统相同）
├─ bin/xlings, bin/xlings.exe                  mcpp pack 的启动器（POSIX、Windows）
├─ lib/<arch>/xlings.oke                       镜像，x86_64 与 aarch64 各一份，在 Linux 上构建一次
├─ libexec/xlings/<os>-<arch>/door[.exe]       门：各系统原生（V35）
└─ mcpp-package.json                           launch.runner = okrun
运行器：okrun（本次：xim-pkgindex 的 okrun 0.8.0；以后：xlings 的渠道按运行器表装好）
```

- **名字。** shim 的分派要镜像看到 shim 的名字。`mcpp pack` 写的启动器不传它（mcpp-community/mcpp#1090，xlings#741
  UP-C5）；`tools/ci/okb_package.sh` 在打包后把启动行改为 `okrun --argv0="$0"`。POSIX 上 shim 是指向入口的符号链接，
  启动器沿链接找到包；Windows 上 shim 是硬链接（V39）。
- **转交。** 镜像里 `handoff_exec` 回答"由调用者自己运行"：home 的入口 `bin/xlings` 就是这个镜像的启动器，转交只会再次
  启动同一个镜像。
- **系统。** 镜像在加载时才知道自己在哪个系统上运行。`luban::platform::build()` 在镜像里是加载它的系统（`build_os()`
  是镜像的格式 `openkal`），选包与资产名都用它；`on_linux()`、`on_macos()`、`on_windows()`、`on_posix()` 在本机构建是
  常量，在镜像里是加载它的系统。`if constexpr (is_<系统>)` 只留给只有那个系统的构建能编译的主体（会话的沙箱、根、
  域、载体：镜像没有这些内核接口）。
- **门。** 门是 `apps/door` 包（`xlings.door`，目标 `xlings-door`），只依赖 base：宿主的提供者、`luban.subos.door` 的
  环境动词与 `luban.subos.door.worker`（一个受限工人的启动、它的代理中继与执行、网络审计；从 xlings 的钩子边界移入
  base）。镜像在启动时把门的位置交给 `luban.subos.door::use_program`，第一次需要时启动它，不带参数。门只回答需要宿主
  的一半（文件的所有者）；一个宿主路径是不是另一个 home 的分发器，由镜像读文件自己判断。Linux 的门是 6.7 MB 的静态
  程序。门不可达是一个提示码，出路是包里门的位置与 `xlings self doctor --fix`。
- **home。** 格式不变，`layout` 不升；okb 的安装布局（包目录在 store 里，`bin/xlings` 是链接）由 X4a 的登记给出。

### 5.2 e2e 的被测程序（D80）

- `luban.testkit`：`XLINGS_BIN` 可以是一个 ok 包的启动器（`xlings_is_package()`）。`place_entry(<root>/bin/xlings)`
  把被测程序放成一个 home 的入口：本机构建是复制；ok 包按安装后的布局放好启动器、`lib/` 的镜像与 `libexec/` 的门，
  启动器从自己的位置找到它们。线路的运行器目录（`XLINGS_TEST_RUNNER_DIR`）排在测试 home 的 `PATH` 最前。
- 用例不按形态分支：同一个用例在两条线上运行。`static-xlings` 能力只认本机的静态 ELF：要把 xlings 复制进一个根里运行
  的用例在 okb 线上跳过（那是本机分发的性质）。只在 okb 线上不成立的，是门缺一个动词或镜像缺一个实现，按缺口修，
  不加豁免。
- 原生程序的能力：`cap::native_xlings`（被测程序是本机程序：启动沙箱、做根与域、驱动载体）在 okb 线上为否；`userns`、
  `mntns-owner`、`bwrap`、`sandbox`、`pasta`、`landlock` 描述被测程序对宿主隔离的使用，被测程序是 ok 包时同样为否。
  根、域、载体、桌面会话、系统视图的用例带 `cap::native_xlings`；它们随 XC5 移到 luban。
- 跑 e2e 集合找到的镜像缺口，各在其层修正：环回 TCP 经 mcpplibs.os 的 `net`（固定装置的 HTTP 服务，base 的
  `luban.platform`）；镜像里"本程序"是包的入口 `bin/<name>` 而不是镜像（`get_executable_path`，再次运行自己时用）；
  解包后可执行的条目经 `mcpplibs::os::fs::set_executable` 标记（卷不存模式字，libarchive 的 `fchmod` 被拒）；钩子的
  `fs.chmod` 设置请求里的执行部分（libxpkg 0.0.71）；文件的所有者经宿主之门回答（`luban::subos::door::owner`）。
- CI 的依赖载荷缓存按 `runner.arch` 分开：aarch64 的 runner 曾恢复 x86_64 的载荷，规则 M 拒绝了它。
- CI：Linux 工作流的 `image` 作业构建一次 okb 包（x86_64 与 aarch64 的镜像）并附上；`okb`（Linux x86_64）与
  `okb-aarch64` 作业、macOS 与 Windows 工作流的 okb 步骤取同一提交的包，加上本系统的门，经 xlings 安装 okrun 0.8.0，
  以 `tools/ci/okb_lane.sh` 运行 e2e 集合。

### 5.3 运行器的发布（W1）

openkal-image 0.8.0 运行 `release-binaries.yml`（平台 0.33.0），release 带 okrun、okld 的各系统 zip；`mcpp emit xpkg`
生成 xim-pkgindex 的 `okrun` 0.8.0，`repo` 改为 openkal-org；CN 经 gitany 上传并 GET 读回。

### 5.4 环境的边界（D82；XC5、LC1、BC3）

**内容表带着根需要的一切。** xlings 是内容的拥有者：它为一个作用域合成内容表（opensubos 内容表一章），一代一个
文件，`schema` 为 1。表有三部分：

| 部分 | 内容 | 今天在哪 |
|---|---|---|
| `links` | 程序、库、payload 的根、作用域的 sysroot 目录、默认运行时（`luban.subos.rootfs` 的 `Inputs` 的字段） | `subos_root::inputs` |
| `stores` | 根的视图里要可见的 store 目录与它们所在的层（store 的闭包） | `subos_root::store_closure` |
| `workspace` | 这一代的包与版本 | `generations/<N>.workspace.json` |

**根由它的呈现者呈现。** 根实例的拥有者文件写 `presenter`（luban 在创建时写）。xlings 每次变更作用域都写出内容表的
下一代并运行呈现者（接口 B，§6.1 的次序）；xlings 不在进程内写根。呈现者（`luban __present <scope>`）计划并提交
`/usr` 的世代、铺开根树、填写 `/etc` 与用户、刷新库缓存、修剪世代。一个根实例的拥有者文件没有 `presenter` 时，
xlings 拒绝变更它并说出文件与键；luban 在它下一次运行时为自己的系统补上这个键（实例文件是拥有者的）。xlings 的
保留与 GC 读呈现者为每代写下的引用记录，不读根的布局。

**内容的操作留在 xlings，根与机器的操作归 luban。** 一个 SubOS 的包、版本、模板链是内容，由 xlings 经接口 A 操作；
根的种类、呈现、世代、镜像、启动、域与载体是 luban 的。

| 操作 | 归属 | 说明 |
|---|---|---|
| 由模板建作用域（`subos new --from`）、升级模板链（`subos upgrade`）、比较两个作用域的包（`subos diff`） | xlings | 根的作用域照常经接口 B 呈现 |
| 恢复作用域的内容为某一代（`scope_restore`，接口 A） | xlings | luban 的回滚调用它 |
| 根的种类与呈现者（拥有者文件）、主机为根做的准备 | luban | `luban new` 先写拥有者文件，再经接口 A 让 xlings 由版本模板建作用域 |
| 回滚（`rollback`、`history`）、导出（`export`、`__export`）、自检与启动（`check`、`boot`、`__boot`） | luban | 读根的世代与内容表 |
| 决定一个系统建在域里或载体上 | luban | 经接口 A 传 `--domain`、`--carrier` |
| 域与载体的机制：产生域的 home、把一个实例的操作送到它所在的 home 或载体 | xlings（机制在 base） | 域是 xlings 的一个 home：入口、索引、配置、shim 都是 home 的格式 |
| 根的会话（根的 `use`、`exec`、`start`、`stop`、`cp`） | luban | `luban enter`、`run`、`stop`、`cp`，建在 kit 上 |

- `xlings subos` 收到归 luban 的选项或命令时给出一个提示码（`subos.luban_tier`）：原样可运行的 `luban` 命令；
  luban 未安装时加上 `xlings install luban`。退出码 1。
- 一个声明为根（`subos_kind = "rootfs"`）的模板只用于拥有者文件已写明呈现者的实例；否则 xlings 给出同一提示。
  拥有者经 `subos new` 的 `--owner <file>` 交出它的拥有者文件，xlings 把它放到实例所在的 home（域里是域的 home），
  在安装模板的包之前。
- 呈现者是一个包：根的版本模板把声明 `presents` 的包（`xim:luban`）列为它的第一个包，于是实例所在的 home 里有
  呈现者，域里也是。
- 域与载体留在 xlings 的理由：把它们移到 luban 会让 luban 改写 xlings 的 home 格式（入口的镜像、索引、配置、
  shim），与 D68"Luban 对 xlings 只经接口 A"相反。D82 移走的是对根与机器的编排；把一个实例的操作送到它所在的
  home 是 xlings 对自己 home 的管理。
- 域里把一个域当作层来读（`domain_producer_source`）是 xlings 的 home 分层，留在 xlings。
- VIEW-KERNEL-EQ 的证据来自 luban 的 WSL 2 线。

**会话建在 kit 上（BC3）。** 进入一个根与运行一个声明了隔离的环境是同一个机制的两种用法：base 的 kit 按内容表、
变量与意图组装并启动受限的进程树（今天 `src/core/subos/sandbox.cpp` 的组装移入 kit）。luban 的根会话以根树与
`stores` 为内容调用它；xlings 的声明隔离（XC6）以作用域的内容表调用它。根的视图（把 `stores` 绑进根）是 kit 的
一部分。

**留在 xlings。** `overlay` 作用域的全部命令；有名字的沙箱会话在 XC6 换到 kit 之前保持原样；`subos pack`（声明
打成 subos 种类的包）与 `subos runtime`（作用域的运行时绑定）只对 `overlay` 作用域。

**次序。** ① 内容表的三部分与根的呈现（xlings 写表、luban 的 `__present`）；② `luban new` 经接口 A 与
`--owner`、`rollback` 与 `scope_restore`、`export`、`check`、`boot`，xlings 的提示；③ 载体的镜像留在 xlings（D89）；④ BC3 的 kit 与根的视图；
⑤ luban 的根会话与 xlings 的声明隔离（XC6）；⑥ xlings 删去 `src/core/subos` 里根、域、载体与会话的组装，测试与
文档随之移到 luban（主方案 A22 的三章）。每一步 xlings 与 luban 各一个提交，两边的 CI 对彼此的候选通过。

## 6. 验证项

| 编号 | 要回答的 | 方法 | 不成立时 |
|---|---|---|---|
| V34 | okb 经启动器与 okrun 的启动开销，对照 R9（shim p95 ≤ 3 ms、`--version` p95 ≤ 10 ms） | `okprof` 与主方案的基准用例；本次记录在 Linux、macOS、Windows | 本次不设门槛（发布形态仍是原生）；它是面向用户分发 ok 形态之前的门槛，届时以主方案 X5b 的 `xshim.oke` 满足 |
| V35 | `mcpp pack` 能否把各系统原生构建的 `xlings-door` 放进 okb 包 | 在 XC8 试 | 已回答：`mcpp pack` 只放程序的镜像与启动器。门由 `okb_package.sh door` 在每个系统上原生构建并放到 `libexec/xlings/<os>-<arch>/`；面向用户的分发渠道（D78）照这个布局组包 |
| V36 | 启动器传 `--argv0` | 读 `mcpp pack` 的启动器 | 已回答：不传。mcpp-community/mcpp#1090（UP-C5）；`okb_package.sh` 在打包后把启动行改为 `okrun --argv0="$0"` |
| V37 | 门的启动开销与一次运行中的调用次数 | `XLINGS_TRACE=timing` | 合并调用；门常驻于会话的监督者 |
| V38 | macOS x86_64：platform 的 `hosts` 有，openkal-image 的发布矩阵没有 | 在 release-binaries 加一行试跑 | 已回答：打包机器经 xlings 安装 mcpp，xlings 没有 macOS x86_64 的发布（`Unsupported release target: macosx-x86_64`）；发布矩阵不加这一行，macOS 的 okb 线只跑 aarch64 |
| V39 | Windows 上 `xlings.exe` 启动器怎样找包、能否作为 shim 被复制 | 在 XC8 读启动器、跑 shim 用例 | 给 mcpp 提 issue；Windows 的 shim 以 V36 的自写形式 |

## 7. 豁免的归宿（xlings 30 条）

| 条目 | 处理 | 任务 |
|---|---|---|
| VIEW-CARRIER-EQ | 删除：已改名为 VIEW-KERNEL-EQ | XC0 |
| VIEW-KERNEL-EQ | 随载体的编排移到 luban 的台账（D82），deferred：托管 runner 没有客体内核；证据由 luban 的 WSL 2 线给出 | XC5、LC1 |
| ROOT-CHECK、ROOT-BOOT-JSON | 移到 base 的台账，由 base 的用例满足（代码在 `luban.subos` 的 root）；`boot.json` 写出 `schema`，较新的格式被拒绝并说出要升级的程序 | BC1、XC0 |
| SUBOS-USERDATA-DELETE | 加用例：确认的删除才移除 home；派生状态由 `self doctor --fix` 重建 | XC0 |
| OPENKAL-COEXIST | 由 okb 线满足：xlings 经 openkal 运行，启动的原生包带着 glibc、musl 的运行时并存 | XC8 |
| TK-META、F13 | TK-META：一个用例以 mtest 的列表模式启动自己的程序，检查每个用例的元数据先于运行给出；F13：`contract-scripts/test_ci_tests` 的子句（`tests.py --caps`） | XC0 |
| PRESENTER-BY-NAME、PRESENT-KEEPS-PREVIOUS、DERIVED-REBUILD | 主方案 X3a 的余下：呈现者、世代、派生状态只从声明、选择与 store 重建 | XC1 |
| LIST-RECORDS、CAPABILITY-RECORD-CONTRACT、SHARED-FORMAT-SCHEMA、CAPS-HANDSHAKE | X3c：接口 A 的能力与记录、`--json`、共有格式的版本、opencaps 握手 | XC2 |
| SCOPE-TXN-POSTCONDITION、SCOPE-STORE-HIT-REGISTERS、DOCTOR-SCOPE-REACH | X3g：事务、后置条件决定退出码与 `scope_change`；doctor 由内容表与事实的差判定 | XC3 |
| SCOPE-VARS、SCOPE-VARS-PROJECT-INSTALL | X3h：变量进内容表，呈现者在分发与激活时应用 | XC4 |
| BROKER-SAME-DECIDE | 环境的边界（D82）：环境里外同一个 `decide()` | XC5 |
| ENV-SANDBOX-DECLARED、ENV-SANDBOX-UNAVAILABLE、ENV-LAYER-ONLY | X3i 与 base 的轻量环境 kit（X2c、X3d 的余下） | XC6 |
| RUNNER-SCOPE-CONFIG、RUNNER-RESOLVE、FORMAT-FULL-NAME、FORMAT-NATIVE-REGISTER、RECORD-IDENTITY-MIGRATION、SCOPE-FOREIGN-RECORD | X4a、X4b：格式与运行器表、登记的身份与相对路径（#765 的根因） | XC7 |

计数：XC1–XC7 清除 22 条，XC0 清除 3 条（SUBOS-USERDATA-DELETE、TK-META、F13），XC8 清除 1 条，共 26 条；移出 3 条
（ROOT-CHECK、ROOT-BOOT-JSON 到 base，VIEW-KERNEL-EQ 到 luban）；删除 1 条；合计 30 条。收敛之后 xlings 的台账没有 planned 豁免。

## 8. 实施计划

每个任务一个检查点、一次 CI。"合入"指 D85 的规则（CI 通过、一次综合 review）；综合 review 的记录在本地评审目录。

### W0 工具

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| W0b | mcpp 的 issue：启动器传 `--argv0`（mcpp-community/mcpp#1090，UP-C5）；默认平台升到 openkal-platform 0.33.0 的一组 | — | issue 与 #741 条目 |

### W1 openkal 与运行器

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| W1a | openkal-image 0.8.0 的 `release-binaries`（平台 0.33.0）：release 带各系统的 okrun、okld；macOS x86_64 一行（V38） | — | release 资产齐；CN 读回 |
| W1b | xim-pkgindex：`okrun` 0.8.0，`repo` 改为 openkal-org；mcpp-index 中 openkal 一族配方的 `repo` 同改 | W1a | 索引 PR 合入；三个系统 `xlings install okrun@0.8.0` 后运行一个 0.27 的镜像 |
| W1c | openkal-image 的缺口（U4）：XC8 找到的（`argv[0]`、镜像启动程序的转交、签名）按 A 类合入、发补丁版本、索引 | W1a、XC8 的发现 | openkal-image 的 CI 有对应用例 |
| W1d | `mcpplibs/openkal*` 旧仓库归档，README 指向 openkal-org | W1b | 归档完成 |

dirun：不在任务内（D87）。

### W2 规范（B 类）

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| W2a | openlifa：建 `opensubos`、`opencaps` 两个仓库，从 base 的 `specs/` 带历史导出；各自的 CI、一致性检查；PR 合入 | — | 两个仓库 main 上有规范与 CI |
| W2b | openhal：`eco/split` 的改动按 B 类合入 | — | hal 改依赖 openhal main 上的提交 |

### W3 base 与 libxpkg

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| BC1 | base：门的位置作为参数（D79），不读 `XLINGS_DOOR`；删除 `specs/opensubos`、`specs/opencaps`，按 `git` 加提交依赖 openlifa；接收 ROOT-CHECK、ROOT-BOOT-JSON、VIEW-KERNEL-EQ 三条需求与用例 | W2a | base 的 CI 与"依赖方"作业全绿 |
| BC2 | base PR #1 的综合 review，合入 main | BC1 | base main 有这些提交 |
| BC3 | base 的轻量环境 kit（X2c 的 SubOS kit、X3d 的余下）：一个 PR，合入 | BC2 | xlings 的 XC6 使用它 |
| P4 | libxpkg #58 的综合 review，合入，发布 0.0.70 进 mcpp-index、CN（D88） | — | 发布完成 |

### W4 xlings（C 类：达到合入标准，不合入）

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| XC0 | 依赖改为 base main 的提交（`rev`）与 `mcpplibs.xpkg = "0.0.70"`；§7 中 XC0 的六条（清除 3、移出 2、删除 1）；主方案 §26.6 的状态表更新 | BC2、P4 | 清单没有 `branch`；CI 全绿 |
| XC1 | X3a 余下：呈现者、世代、派生状态重建 | XC0 | 三条豁免清除 |
| XC2 | X3c：接口 A、记录、`--json`、共有格式的版本、opencaps 握手（依赖 openlifa 的 opencaps）；`src/cli.cpp` 按职责拆分 | XC1、W2a | 四条清除，#766 关闭 |
| XC3 | X3g：事务与后置条件；doctor 由内容表判定；`doctor.cpp` 按职责拆分 | XC2 | 三条清除 |
| XC4 | X3h：变量进内容表 | XC3 | 两条清除，#763 关闭 |
| XC5 | 环境的边界（D82）：根与机器档位的编排与载体移到 luban（与 LC1 同一组提交），`xlings subos` 给出提示；VIEW-KERNEL-EQ 随之移到 luban 的台账 | XC3、LC1 | 一条清除、一条移出；`src/core/subos` 只剩版本视图与声明的隔离 |
| XC6 | X3i：声明的隔离经 base 的轻量环境 kit；做不到时不启动；环境内不套第二层 | XC5、BC3 | 三条清除 |
| XC7 | X4a、X4b：格式与运行器表（okb 的 `launch.runner` 解析为 okrun）、登记格式（身份与相对路径）、旧记录的迁移；`installer.cpp`、`commands.cpp`、`test_xvm_bindings.cpp` 拆分 | XC3 | 六条清除，#765 关闭 |
| XC8 | okb 形态（D79、D80）：`xlings-door` 目标、镜像的 `handoff_exec`、`luban.testkit` 的包形态、四个系统的 okb 线、`aarch64-openkal`；V34–V39 的结论 | W1b、XC0（门的参数需 BC1） | 四个系统 okb 线的必过名单通过；OPENKAL-COEXIST 清除 |
| XC9 | 合入标准（D85）：一次综合 review、PR 说明（合入的前提、豁免为零、两条线的证据） | XC1–XC8 | G2-x |

### W5 Luban（B 类）

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| LC0 | hal、xdesk、luban 依赖 base main 与 openhal main 的提交；14 条豁免写明 luban 的检查点（K1a–K1d、桌面与包的形态各自的名字） | BC2、W2b | 清单没有 `branch` |
| LC1 | luban 接收 XC5 移来的根与机器档位编排；集成作业对 xlings 的候选通过 | LC0 | luban 的 systems、integration 通过 |
| LC2 | hal、xdesk、luban 的综合 review，合入 main | LC1 | 三个仓库 main 有这些提交 |

### W6 综合汇报

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| RP1 | 汇报每个仓库按 D76 的状态、豁免的去向（xlings 30 条逐条，Luban 14 条与 G2-L 的说明，D81、D86）、V34–V39 的结论、okb 线的证据、xlings 合入时的前提 | XC9、LC2、W1c | 汇报在本地评审目录 |

## 9. 任务依赖与关键路径

```
W0b（mcpp 的 issue，随发现补充）
W1a（okrun 发布）→ W1b（索引）→ W1d
        └→ W1c（openkal-image 补丁）←── XC8 的发现
W2a（opensubos、opencaps）→ BC1 → BC2（base 合入）
W2b（openhal 合入）              │        └→ BC3（轻量环境 kit）
P4（libxpkg 0.0.70）             │                 │
        └──────────────────────→ XC0               │
                                  ├→ XC1 → XC2 → XC3 → XC4
                                  │                ├→ XC7
                                  │                └→ XC5 ─→ XC6 ←── BC3
                                  │                    ↑ LC1
                                  └→ XC8（okb 线，依赖 W1b、BC1）
BC2、W2b → LC0 → LC1（与 XC5 同一组提交）→ LC2
XC1…XC8 → XC9（G2-x）
XC9、LC2、W1c → RP1（综合汇报）
```

关键路径：W2a → BC1 → BC2 → XC0 → XC1 → XC2 → XC3 → XC5（与 LC1）→ XC6（与 BC3）→ XC9 → RP1。okb 线（W1 → XC8）
与 XC1–XC7 并行，不在关键路径上。

### 闸

| 闸 | 何时 | 通过的条件 |
|---|---|---|
| GC1 | W1、W2 之后 | okrun 0.8.0 按 A 类收敛；opensubos、opencaps、openhal 按 B 类合入 |
| GC2 | W3 之后 | base、libxpkg 收敛；xlings、hal、xdesk、luban 的清单没有 `branch` |
| G2-x | XC9 | xlings 达到合入标准（D85 的五条） |
| G2-L | Luban 自己的 | L2–L5、K1/K2、J7、DM7 与 luban 的 14 条豁免（不在本次收敛） |
| — | RP1 | 综合汇报完成 |

## 附录 A：多角度检查

| 角度 | 检查 | 结论与处理 |
|---|---|---|
| 架构 | 依赖方向是否被任何任务反转 | 不反转。base 依赖 openlifa 的规范（规范在最下层）；XC5 把根编排从 xlings 移到 luban，luban 仍不依赖 xlings 的代码（D72） |
| 架构 | 门是否让 xlings 又有一份平台实现 | 没有。门只链接 base 的宿主提供者与环境动词；xlings 只加配方边界的动词 |
| 架构 | okb 的运行器由谁提供 | 由安装方按包的 `launch.runner` 提供（D78），与格式与运行器表一致；本次在 CI 与开发机由 xim-pkgindex 的 okrun 提供 |
| 无过渡 | 保留原生线是不是后备 | 不是。原生是当前的发布形态；okb 是 ok 形态的被测程序。面向用户的 ok 分发以 X4a 与 V34 为前提，在本次之后 |
| 稳定性 | B 类合入后 xlings 仍按提交依赖 | 是：xlings 的 PR 不合入，依赖 base main 的提交；base 后续改动各自 PR、合入，xlings 换提交（BC3、XC6） |
| 跨平台 | aarch64、macOS x86_64、Windows 的 shim | `aarch64-openkal` 进 XC8；V38；Windows 启动器是 V39 |
| 兼容 | home 的格式 | 不变，`layout` 不升；okb 的安装布局由 X4a 的登记给出 |
| 兼容 | 根档位移出 xlings | xlings 不在本次合入；合入时的前提写进合入标准（luban 可安装） |
| 一致性 | 豁免的计数 | 26 + 3 + 1 = 30，与 §7 一致 |
| 一致性 | 编号 | base、Luban 的任务用 BC1–BC3、LC0–LC2，与主方案的 B0–B3、L0–L5 区分；汇报任务记为 RP1，与主方案的决定 R1–R10 区分 |
| 一致性 | 与主方案任务的关系 | XC1–XC7 是 X3a 余下、X3c、X3g、X3h、X3b/e/f、X3i、X4 的拆分后形状；X5a 由 D78 改为 okb 与 okrun，X5b、X5c 随面向用户的 ok 分发在本次之后 |
| agent 原生 | 门不可达 | 提示码与出路；agent 模式不等待；码表在 XC8 加一行 |
| 范围 | Luban 的新功能是否进入 | 没有；G2-L 与 14 条豁免的取舍写在 D81、D86 与 RP1 |
| 隐私 | 个人路径、名字 | 无 |
