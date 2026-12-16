# 以 openkal 为基的分层架构：责任归属与演进 —— 进程、终端、设备与 GPU

- 日期：2026-12-11。状态：**建议，随主设计评审**。
- **名字以 openkal 0.27 为准（2026-12-13）。** 本文写于 0.26，其中 `openkal.channel`、`openkal.net` 的名字在 0.27 收敛为
  `openkal.conn`（消息形状的连接即本文的"通道"）：`kal_channel_*`、`kal_net_*` 的对照见 openkal 的
  `docs/migration/0.27.toml`，模型见 `docs/model.md`。推理不变。
- 是 `2026-12-11-ecosystem-unified-design.md`（下称主设计）§9（系统边界）、§21（按程序的种类分）、§22（机器的最小
  模型）的子设计。主设计的原则 21（openkal 优先）在这里展开成分层、归属规则与演进路线。
- 依据的规范：openkal SPEC 0.26.1（条款 1.1、3.2、6.2、6.4、7.1、7.2、7.11、7.13、7.18、11 的第 4、8、9、15、18、
  20 条、12）；openhal 0.4（第一部分 0.1 到 0.3，第二部分草案）。
- 决定见 §7：D27 到 D30，都是随本文评审的建议。层与层之间用什么相连（被授予的端点与有版本的协议、携带句柄的
  通道、全程序的停止字）在上位子设计 `2026-12-11-ecosystem-reference-architecture-design.md`（D31 到 D36）。

## 1. 问题

openkal、openhal、Luban 的规范（opensubos、opencaps、opensal、openbus）、base、xlings、Luban、mcpp 是一个生态的
不同领域。今天它们之间有四处划分不一致，都会在镜像成为主要形态（原则 21）之后放大：

1. **产品代码里有一层 POSIX 形状的表面。** `xlings.platform` 的 `:process` 用整数描述符、进程组、信号、`setenv`
   后由子进程继承的环境、errno 表达进程与终端，POSIX 与 Windows 各一份实现；镜像链接停在这一族（主设计 §9.1）。
   `mcpplibs.os` 已经用 openkal 的概念回答了其中的大部分。
2. **"openkal 不定义什么"与"什么需要权限"被当成了一回事。** 主设计 §9.3 把伪终端、句柄传递和命名空间、挂载
   一起放进宿主之门；前者不需要任何权限，只是 openkal 当时没有。
3. **设备，尤其是 GPU，没有归属。** openhal 能列出 GPU（`driver` 特征），但"把一个设备交给程序或环境"是它明说没有
   定的事（openhal §7）。今天的做法是 `xlings.subos.gpu` 在 bwrap 里 `--dev-bind` 宿主的 `/dev/nvidia*`、
   `/dev/dri/*`：一个 Linux 与 bwrap 专属的机制，长在产品里。
4. **ok 镜像不加载原生库**（openkal SPEC 12；`mcpplibs.os.library` 在镜像里是空实现）。GPU 的用户态驱动
   （Vulkan、GL 的 ICD）进不了镜像，所以"镜像怎样用 GPU"不能照搬原生程序的做法。

## 2. 分层

```
┌ 产品 ────────────────────────────────────────────────────────────────────────┐
│ xlings（包、版本视图）  Luban（环境、机器、桌面）  mcpp（构建）  第三方 ok 程序     │
├ 环境的语义 ──────────────────────────────────────────────────────────────────┤
│ opensubos（档位：overlay、sandbox、root、machine）  opencaps（能力，含 gpu、设备）   │
├ 组合 ────────────────────────────────────────────────────────────────────────┤
│ mcpplibs.os（openkal 之上的 C++ 组合；不含平台分支）  base 的 kit（confine、subos）   │
├ 两份边界规范，并列 ──────────────────────────────────────────────────────────┤
│ openkal：可移植的内核 ABI            openhal：设备，两个视角                         │
│ （流、文件、进程与会话、终端模式、     · HAL 视角（用户态）：总线上有版本的设备服务，   │
│   时间……）                             程序直接用，不加载驱动（类比 AOSP 的 HAL）     │
│                                      · 内核视角：机器给内核的设备（机器剖面、virtio）、│
│                                        环境得到的设备节点                            │
├ 越过 openkal 的唯一出口 ─────────────────────────────────────────────────────┤
│ 宿主之门（hostdoor，原生，按能力声明动词）：身份、所有者、提权、宿主登记、命名空间、   │
│ 挂载、Landlock、设备节点的授予、机器后端                                          │
├ 宿主系统或内核 ──────────────────────────────────────────────────────────────┤
│ Linux、macOS、Windows；以后：openkal 自己的内核                                   │
├ 机器 ────────────────────────────────────────────────────────────────────────┤
│ openhal 第二部分：机器剖面（virtio 设备）、执行上下文（五个动词）                    │
└──────────────────────────────────────────────────────────────────────────────┘
```

- **openkal 与 openhal 并列，不是上下级。** openkal 是可移植的内核 ABI（它的自我定位）：一个程序从内核得到的
  东西——流、文件、内存、进程与会话、终端的模式、时间。openhal 是设备，有两个视角：**HAL 视角**是用户态的设备
  服务（显示、输入、音频、终端、GPU……），总线上有版本的接口，由提供者实现，程序（包括 ok 镜像）直接用而不加载
  驱动，这与 AOSP 的 HAL 同一种定位；**内核视角**是机器给内核的设备（第二部分的机器剖面，按 virtio）与一个环境
  得到的设备节点。同一种设备在两个视角里各有一个形状：GPU 在内核视角是 virtio-gpu 与设备节点，在 HAL 视角是
  总线上的 GPU 服务；终端在内核视角是 virtio-console，在 HAL 视角是终端提供者。openkal 本身不认识设备。
- **平台差异只在两处**：openkal 的各实现（openkal-linux、-macos、-windows 等）与宿主之门的各实现。`mcpplibs.os`
  在它们之上只做组合；base、产品看不到平台。
- **原生代码只剩提供者**：宿主之门、机器后端、设备的提供者（渲染者、音频、显示）。它们是小的、按能力声明的
  原生程序，各有一个协议；其余全部是 ok 镜像。

## 3. 归属规则

一项能力按下面的次序判定，落在第一条成立的那一层：

| 次序 | 判定 | 归属 | 依据 |
|---|---|---|---|
| R1 | 它是内核给程序的东西（内核 ABI 的一部分：进程与会话、流、文件、内存、时间、终端模式）；在有这种资源的每个环境上自然存在（不需要翻译表、登记表）；不需要权限 | openkal：可选接口，或已有接口的一个属性位；`mcpplibs.os` 包装 | openkal 的定位（可移植的内核 ABI）；SPEC 1.1、3.2、6.2、7.1、7.2 |
| R2 | 它是一个设备：有哪些、能做什么、交给谁、怎样用（HAL 视角），或机器给内核什么（内核视角） | openhal | openhal §1、§6、§8 |
| R3 | 它需要权限，或是某个内核的隔离、挂载机制，或改变不属于调用者的东西 | 宿主之门的动词；openkal 明确不定义 | SPEC 7.2（不假设特权划分）、1.1（越过者自负） |
| R4 | 它是一个环境保证什么（档位、能力、视图） | opensubos、opencaps | 主设计 §6 |
| R5 | 它只是一个产品的策略 | 那个产品 | — |

两条推论：

- **"openkal 现在没有"不等于 R3。** 不需要权限、各系统自然具备的东西，缺了就按 openkal 的规则补进 openkal
  （§6），而不是放进宿主之门或留在产品里。
- **R1 的准入按 openkal 自己的测试。** 要有三个不靠它就写不出来的普通程序（7.11 立下、第 11 节第 20 条沿用的准入先例）；7.1：每个实现都能不建
  兼容层地给出；6.2：做不到的实现用属性位如实说"不支持"；3.2：不进核心集。

## 4. 逐项归属

### 4.1 进程与终端

| 能力 | 今天 | 归属 | 在各系统上的自然实现 | 理由 |
|---|---|---|---|---|
| 启动、等待、退出状态、单元、随本进程结束、写明环境、空设备的流、停止字 | `:process`（POSIX、Windows 各一份） | openkal（已有）；产品改用 `mcpplibs.os` | — | R1，已在 openkal 与 `mcpplibs.os` |
| **没有控制终端的启动**（一个无人值守的程序要问人时立刻失败，而不是等在 `/dev/tty` 上） | `setsid` 加 `/dev/null`（POSIX），Windows 无 | openkal：启动标志，例如 `KAL_SPAWN_NO_TERMINAL` 与属性位 | POSIX：子进程里 `setsid`；Windows：`DETACHED_PROCESS`（不接控制台） | R1；这正是 SPEC 7.13"只收到调用者给的"的精神：控制终端是一个调用者没有给的环境句柄 |
| **伪终端** | `open_pty`、`relay_terminal`（POSIX）；主设计 §9.3 放在宿主之门 | openhal 的终端设备（HAL 视角，§4.2）；openkal 只给它要的内核 ABI：上一行的会话 | — | 伪终端是一个设备（虚拟终端），与虚拟显示同构；Windows 的伪控制台只能在启动时挂上，"在一个终端上启动程序"因此是终端提供者的操作，openkal 不必认识伪终端（7.1） |
| **单元运行时持有终端的前台**（作业控制） | `run_argv_with_timeout` 里 `tcsetpgrp` | openkal.process：启动标志，例如 `KAL_SPAWN_FOREGROUND`，与单元（7.18）一起用 | POSIX：启动时把前台交给单元的进程组，等待或关闭时收回；Windows：没有后台进程组被停下的事，标志不做任何事也成立 | R1；需求已核实：`xlings subos run --timeout` 跑交互程序，层里的 `self init`、`install` 带时限且在终端上画进度 |
| **启动时多给子程序的流** | 按位置放描述符 | openkal.process：按名字授予（与 `kal_preopen` 同形），结束第 18 条 | POSIX：继承加一张名字表；Windows：`PROC_THREAD_ATTRIBUTE_HANDLE_LIST` 加名字表 | R1；第 18 条已写明一致的形状是"有名字的授予"，而不是位置 |
| **运行中把句柄交给另一个程序** | `send_message` 带描述符（SubOS 会话与 broker、Luban 的机器） | 暂留宿主之门（Luban）；先把调用方改成启动时授予，剩下的按 7.11 提入 openkal | 若提入：在 `kal_process_channel` 的通道上传（POSIX：`SCM_RIGHTS`；Windows：`DuplicateHandle` 到对端进程） | 第 9 条：一般形式没有定义，且三个系统的自然形状不同；先消掉需要，再看剩下的是否满足 7.11 |
| 等待多个来源 | `poll_fds` | 不进 openkal；在 `openkal.task` 与带时限的等待之上组合 | — | 第 4 条与 6.3：就绪通知要求实现自建监视，违反 7.1 |
| 复制自身（fork） | `fork_process` | 不进 openkal；调用方改为启动一个程序 | — | 第 8 条：作为操作被拒绝 |
| 身份、所有者、提权、命名空间、挂载、Landlock | `become_user`、`give_to`、`isolation` | 宿主之门 | — | R3 |

### 4.2 设备与 GPU

| 能力 | 今天 | 归属 | 说明 |
|---|---|---|---|
| 一台机器有哪些 GPU、显示、音频、输入，各能做什么 | openhal 第一部分 | openhal（已有） | GPU 的特征补：驱动的接口族与版本（用户态驱动必须与内核驱动匹配，见下） |
| 显示、输入、剪贴板、音频作为设备 | openhal 0.2、0.3，经 openbus | openhal（已有，HAL 视角） | 镜像经 openbus 的流使用，不需要原生库 |
| **终端作为设备** | 伪终端在 `:process`（POSIX）；机器的控制台是 virtio-console | openhal：设备种类 `terminal`，与显示同构：`console`（机器的控制台）、`virtual`（伪终端）、`remote`。HAL 视角的终端提供者：创建虚拟终端、改尺寸、在它上面启动程序（程序以它为控制终端与三个流）、转发；内核视角：机器剖面的控制台（virtio-console） | 各系统的提供者：POSIX 的 `posix_openpt`、Windows 的伪控制台，都是提供者的实现，在 openkal 之下或旁边，不进 openkal |
| **把一个设备交给一个程序或环境**（授予） | 没有定义（openhal §7）；`xlings.subos.gpu` 在 bwrap 里 `--dev-bind` | openhal 定义授予是什么（哪台设备、给谁、能做什么、不可用时的理由）；opencaps 定义环境的能力 `gpu`、`device`；宿主之门执行（设备节点的绑定、权限） | R2 加 R3：说什么在 openhal 与 opencaps，怎样做是宿主之门的动词。`xlings.subos.gpu` 的做法成为宿主之门在 Linux 上的一个实现 |
| 原生的第三方程序在 `sandbox`、`root` 里用 GPU | 同上 | 授予（上一行）加用户态驱动 | 用户态驱动（`libcuda`、Mesa 的驱动）必须与宿主的内核驱动匹配，所以它属于环境的运行时（主设计"运行时属于环境"），由 openhal 的驱动特征决定从宿主投影还是从索引取 |
| **机器里的 GPU** | Luban 机器的 3D 走 qemu 的 virtio-gpu（virgl） | openhal 第二部分：可选设备 `gpu`，按 virtio-gpu 驱动，3D 的命令流取 virgl（GL）与 venus（Vulkan） | 与机器剖面"设备按 virtio"一致 |
| **ok 镜像用 GPU** | 没有（镜像不加载原生库） | openhal 的 GPU 设备流：总线上的 `device/gpu/<n>`，承载与机器相同的命令流（venus、virgl），由原生的渲染者在宿主上执行 | 一种协议服务两种"隔着边界用 GPU"的程序：机器里的 guest 与 ok 镜像；宿主上一个渲染者。镜像里不加载驱动，SPEC 12 不变 |

GPU 的设计因此是三件事分开：**描述**（openhal 的设备与特征）、**授予**（openhal 的语义、opencaps 的能力、宿主之门
的执行）、**命令的通道**（原生程序直接用驱动；隔着边界的程序用 virtio-gpu 与 openbus 上同一种命令流）。按两个视角：
内核视角是 virtio-gpu（机器）与设备节点（`sandbox`、`root`）；HAL 视角是总线上的 GPU 服务（类比 AOSP 图形 HAL 的
位置：程序经一个有版本的接口用 GPU，驱动在服务一侧）。

## 5. 演进

| 阶段 | 运行的东西 | 原生的部分 | 产品看到的 |
|---|---|---|---|
| E1（今天） | 原生的 xlings、Luban；第三方原生软件 | 全部 | `xlings.platform` 的 POSIX 表面 |
| E2（拆分之后） | ok 镜像为主（xlings、luban、mcpp、gitany……） | 宿主之门、机器后端、设备的提供者（渲染者、音频、显示） | 只有 openkal、openhal、opensubos 的概念 |
| E3（机器） | E2，加 Luban 的 `machine` 档位：guest Linux 站在 openhal 的机器剖面上 | E2 的，加执行上下文的后端（kvm、hvf、whp） | 不变 |
| E4（ok guest） | 只运行 ok 镜像的 guest：openkal 直接建在 openhal 机器剖面上的实现（主设计 §22，"以后"） | 宿主上的同上；guest 里没有宿主系统，宿主之门的动词由 openkal 的这个实现直接回答或拒绝 | 不变 |

这条路线成立的条件，就是本文的分层：产品从 E2 起只依赖 openkal、openhal、opensubos 三份规范，所以 E3、E4 换掉的
只是下面的实现，产品不动。反过来，今天任何留在产品里的平台机制（POSIX 表面、bwrap 的设备绑定）都会在 E4 变成
需要重写的东西，这就是把它们按 §3 归位的原因。

## 6. 规范的落地方式

- **openkal**：每一项先成为 SPEC 第 11 节的一条（需求、度量、各实现的自然形状）；通过 7.11 的准入与 7.1 的逐实现
  核对后，成为一个可选接口的操作或属性位（6.2），不进核心集（3.2）；带符合性用例，随一个次版本发布。实现在
  openkal-linux、-macos、-windows、-musl 各自的仓库；`mcpplibs.os` 随后包装（主设计 U3）。§4.1 的内核 ABI 三项合成一份
  openkal 的子设计、一个次版本。
- **openhal**：0.5 加"授予"（语义、不可用的理由、符合性）与 GPU 设备流（端点、命令流的选择、谁执行）；第二部分加
  可选设备 `gpu`。openhal 在 `luban/specs/openhal`，随 Luban 的规范一起演进，导出点二后在 luban 仓库。
- **宿主之门**：动词表按 §4 调整：去掉伪终端（openhal 的终端设备），句柄传递暂留，加设备授予。
- 两份规范都按"做不到就如实说"的同一条规则：openkal 的属性位、openhal 的"不可用及其理由"、宿主之门的"不可用及
  其理由"，不在中途失败。

## 7. 决定

| 编号 | 决定 | 状态 |
|---|---|---|
| D27 | 分层（§2）与归属规则（§3）：openkal 是可移植的内核 ABI，openhal 是双视角的设备规范（HAL 视角、内核视角），两者并列；平台差异只在 openkal 的实现、openhal 的提供者与宿主之门；"openkal 现在没有"不等于 R3 | 建议 |
| D28 | 内核 ABI 的三项进 openkal（一份子设计，一个次版本）：没有控制终端的会话、单元持有终端的前台、启动时按名字授予的流。伪终端是 openhal 的终端设备（HAL 视角的提供者），不进 openkal，也不在宿主之门 | 建议 |
| D29 | 运行中的句柄传递暂留宿主之门；SubOS 会话与 broker、Luban 的机器先改为启动时授予，剩下的需要按 7.11 再议 | 建议；由参考架构子设计的 D33 修订：规划为 openkal 的携带句柄的通道，宿主之门只在它发布前承担 |
| D30 | GPU 分为描述、授予、命令的通道三件事：描述与授予的语义在 openhal，环境的能力在 opencaps，执行在宿主之门；机器与 ok 镜像经同一种命令流（virtio-gpu 的 virgl、venus）由原生渲染者执行；镜像里不加载驱动 | 建议 |

## 8. 任务与依赖

| 任务 | 内容 | 依赖 | 完成的标志 |
|---|---|---|---|
| O1 | openkal 子设计与规范草案：§4.1 的内核 ABI 三项（形状、各实现的自然形状、准入的三个程序、符合性用例），在 openkal 的分支上 | 本文评审 | 规范条款与头文件在分支上 |
| O2 | openkal 次版本：规范条款、属性位、openkal-linux、-macos、-windows 的实现与符合性 | O1 | 发布，进 mcpp-index |
| O3 | `mcpplibs.os` 包装（`spawn_options` 的字段、终端的伪终端）；主设计 U3 的对应行关闭 | O2 | 发布 |
| O4 | xlings 的调用方改用 openkal 的概念：A 组随 X2b，B 组随 X3d 与 Luban 的任务；`:process` 与它的两个单元删去 | O3、X2b | 镜像的链接不再停在进程一族 |
| H1 | openhal 0.5：两个视角写进规范；授予的语义；终端设备（HAL 视角的提供者、内核视角的控制台）；GPU 的驱动特征与 GPU 设备流的端点、命令流 | 本文评审 | 规范与符合性用例 |
| H2 | 宿主之门的设备授予动词（Linux：设备节点与 `/sys` 的绑定，即今天 `xlings.subos.gpu` 的做法）；opencaps 的 `gpu` 能力 | H1、X2b | `sandbox`、`root` 的 GPU 经宿主之门 |
| H3 | 机器剖面的可选设备 `gpu`（virtio-gpu）与原生渲染者；ok 镜像经总线使用同一渲染者 | H1、K1 | Luban 的机器与一个 ok 程序都画到 GPU 上 |

**状态（2026-12-11）。** O1、O2、O3 在各仓库的 `eco/split` 上，以草稿 PR 交给 CI 验证，按 git 加分支互相依赖：
openkal 0.26.3（mcpplibs/openkal#74：条款 7.20、7.21，第 11 节第 68、69 条，符合性套件 0.13.0 与它的 `foreground`
特性；补丁版本，因为每项新增都可以被实现拒绝（规范第 8 条），按 `^0.26` 声明它的 C 环境与平台组因此直接接受，
先按次版本 0.27 编号时它们全部解析失败）、openkal-linux 0.27.5（#64：本机在全部特性下通过套件的 421 项与自身测试，伪终端上的前台用例去掉子进程一侧那一行即失败）、openkal-macos
0.24.4（#57）、openkal-windows 0.23.5（#58）、`mcpplibs.os` 0.4.11（#32：`spawn_options::foreground`、
`no_terminal`、`process::take_foreground`）。O4 的第一片在 xlings 的分支上：`run_argv_with_timeout` 一份实现，
经 `mcpplibs.os` 的启动与单元的前台，POSIX 与 Windows 的两份删去。一处在实现中发现并写进规范：环境保留已结束
的程序直到它被收集时，它在调用者释放句柄（`kal_process_close`）之前仍是单元的成员，前台在那之后收回。
第二片：`run_argv`、`run_shell_command`、交互 shell 的替换各是一份实现（三个目标各一份删去），取镜像单元的做法；
shim 与剪贴板桥的 exec 是 `platform::become`（`mcpplibs.os` 的 `process::exec`：能替换映像的系统上替换，其余系统由
调用者启动并等待，Windows 上程序自己的子进程照旧不随 shim 结束）。迁移中发现两处并修正：一个已被删除的工作目录
没有名字，经 openkal 启动时被当成"找不到程序"（127，钩子的目录已删时生成根的库缓存失败）—— 归 `mcpplibs.os`，
在那里改为从文件系统的根启动（需求 PROCESS-RUN-REMOVED-CWD、SHIM-REMOVED-CWD；xlings 从这样的目录启动时读运行
目录也不再中止）；Windows 的变量名不分大小写，`Path` 须按 `PATH` 找（PROCESS-RUN-BY-NAME）。启动失败时说出系统
给的理由，不只留下 127/126。
`run_shell_unattended` 已核对：它的调用方（`xself` 的修复与 doctor，9 处）都在命令行里把三个流重定向到空设备或日志，
所以外层 shell 的流取空设备，满足 7.21 的拒绝规则；它剩下的一项是 Ctrl-C：今天在等待时截住信号、结束整个组、再按
原信号结束自己。openkal 的形状是停止字（`interrupt::requested`），而停止字一经接管就是整个程序的，只在这一处接管会让
xlings 此后不再因 Ctrl-C 结束。所以它随 X2b 一起换：xlings 启动时接管停止字，一个监视者把请求变成全局的取消，给进行
中的工作一个短的收尾，再按请求结束（130）；`run_shell_unattended` 那时在请求到来时结束它的单元。

第三片：一个程序自己的状态（`exit_code`、`exit_now`、此刻的环境、标准输出是否终端）各一份实现；镜像单元补上
`unset_env_variable`。复核中发现并修正一处：Windows 上一个不带位置的名字经 PATHEXT 可能解析到 `.cmd`、`.bat`，
脚本规则（`command_script_problem`）因此按解析后的程序判断（PROCESS-SCRIPT-BY-NAME）。镜像的链接停在 43 个名字（第一片
之后是 48 个）；它们就是 O4 剩下的部分，按归属：

| 名字 | 归属 | 随 |
|---|---|---|
| `kal_process_job_foreground` | openkal 0.26.3 的操作，装载器的平台发布后即有 | O2 的发布 |
| `worker::*`（12 个：Lua worker 的通道、日志、追踪） | 钩子沙箱的执行者；通道改为启动时按名字授予的流（D28 第三项） | X3d |
| `fork_process`、`exec_program`、`new_session`、`redirect_stdio`、`reset_signals`、`wait_process`、`open_for_read`、`open_for_append`、`open_null`、`close_fds`、`make_pipe`、`poll_fds` | SubOS 会话与 broker、根的检查（`root_check`）：改为启动一个程序（第 8 条拒绝复制自身） | X3d |
| `send_message`、`receive_message`、`unix_connect` | 运行中传递句柄（D29，暂留宿主之门） | X2b、X3d |
| `route_signals`、`pending_signals`、`send_signal`、`send_signal_group`、`sig::*`、`run_shell_unattended` | 停止字（整个程序的）与结束一个不是自己启动的程序（`mcpplibs.os` 尚无，U3 一类的缺口） | X2b |
| `make_terminal_raw`、`restore_terminal`、`is_terminal`、`in_terminal_foreground` | 终端：`mcpplibs.os` 的 `terminal::raw_mode` 与前台；会话的伪终端是 openhal 的终端设备 | X3d、H1 之后 |
| `user_ids`、`error_text`、`last_error` | 身份经宿主之门；错误随所在的进程族一起去掉 | X2b |

H1 在 xlings 的分支上（`luban/specs/openhal`，0.5，第二、三部分为草案）：§1.1 两个视角与每种设备在两个视角里的形状；
种类 `terminal`；特征 `terminal-kind`、`driver-version`、`api`；第三部分 §10 终端（在终端上启动程序是提供者的操作）、
§11 跨边界的 GPU（`openhal.gpu@0.5`，`venus` 或 `virgl` 命令流，与机器剖面 §8.5 新的可选设备 `gpu` 同一种）、§12 授予
（整个授予或不可用并说明理由，按持有者所用的视角成为端点、设备节点或机器的设备；执行在宿主之门或提供者）。C++ 一侧：
`Kind::Terminal`、`GrantRequest`、`Grant`、`Unavailable`、概念 `Granter`、符合性 `check_grants`（需求 HAL-GRANT-WHOLE）；
openhal-host 在三个系统上列出机器的控制台。H2 完成：宿主之门的 `devices` 动词回答这台机器给环境的 GPU 节点与视图
（Linux；其他系统说明理由），沙箱与根的 `--gpu`/授予 `gpu` 只绑定它给的；没有就照常进入并列为降级 `gpu`，
`--no-degrade` 时拒绝；opencaps 登记 `gpu`（luban 在宿主之门给出 GPU 时提供）。H3 未开始。

```
本文评审 ─┬─ O1 ── O2 ── O3 ── O4 ──┐
          └─ H1 ─┬─ H2 ─────────────┤
                 └─ H3 ─────────────┴── X5c（镜像线必过）
```
