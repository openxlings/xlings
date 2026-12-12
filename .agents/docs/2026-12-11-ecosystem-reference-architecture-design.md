# 生态参考架构：被授予的端点与有版本的协议

- 日期：2026-12-11。状态：**建议，随主设计评审**。
- **名字以 openkal 0.27 为准（2026-12-13）。** 本文写于 0.26，其中 `openkal.channel`、`openkal.net` 的名字在 0.27 收敛为
  `openkal.conn`（消息形状的连接即本文的"通道"）：`kal_channel_*`、`kal_net_*` 的对照见 openkal 的
  `docs/migration/0.27.toml`，模型见 `docs/model.md`。推理不变。
- 是 `2026-12-11-ecosystem-unified-design.md`（下称主设计）与 `2026-12-11-openkal-layered-architecture-design.md`（下称
  分层子设计）的上位子设计：分层子设计定了每项能力归哪一层（R1 到 R5），本文定这些层之间**用什么相连**，使 openkal、
  openhal、Luban 的其他规范、`mcpplibs.os`、xlings 与 Luban 各自演进而不互相牵动。
- 依据的规范：openkal SPEC 0.26.3（条款 3.2、3.3、3.4、6.1、6.2、7.1、7.11、7.13、8、12，第 11 节第 9、18 条）；openhal 0.5；
  opencaps、opensal、openbus、openas 的现行版本。
- 决定见 §9：D31 到 D36；D29 由 D33 修订。任务与依赖在 §10。

## 1. 问题

分层子设计把伪终端、设备、GPU 放进 openhal，把身份、提权、命名空间放进宿主之门，把会话的句柄传递暂留宿主之门
（D29）。每一项单看都对，合起来缺一样东西：**它们之间的连接方式**。没有它，每一份规范会各自发明一种传输（宿主之门
是一行一个 JSON 的标准流，openbus 是帧，openhal 的 GPU 是命令流，会话是带描述符的 socket），每一种都要在三个系统和
镜像里各实现一次，E3、E4 换掉下层时各自重写。本文给出一个统一的模型，让新增的设备、服务与宿主能力都只是"多一种
协议"，openkal 不因此改变。

## 2. 统一模型

**一个程序能触及的一切，都是它被授予的一个端点；端点上说一种有名字、有版本的协议。**

- **端点**是一个句柄。程序得到它只有两条路：启动时被按名字授予（openkal 的 preopen 与 D28 第三项的流），或在一个
  已有的通道上收到（§4.2）。程序看不到全局的名字空间，看到的只有被给的东西（SPEC 7.13 的推广）。
- **协议**是一份规范的一部分：名字、版本、消息、错误、"不可用及理由"。同一协议的提供者可以在任何位置（§5.2），
  客户端不区分。
- **文件是最重要的一种端点**，但不被改写成协议：目录句柄与文件句柄留在 openkal 的核心接口里，因为三个系统都原生
  提供它们，且性能与语义都不该多绕一层。设备、终端、GPU、宿主的能力不走"文件加控制码"的路：控制码丢掉了类型与
  版本，正是本模型要避免的。
- **发现**是枚举自己被授予了什么（preopen 的枚举），不是查询一个全局的注册表（SPEC 7.1）。

## 3. 层与接缝

| 层 | 内容 | 向上提供的接缝 |
|---|---|---|
| L0 | 宿主系统与硬件 | — |
| L1 | openkal：核心集（abort、stream、memory）与可选接口（进程、文件、环境、时间、任务……），其中的**能力传输**（句柄、流、携带句柄的通道、按名字授予、发现） | 传输与授予的原语，按版本范围被依赖 |
| L1′ | 提供者：内核侧（设备节点、virtio 设备、机器剖面）与内核上（用户态服务、渲染者、宿主之门的原生程序） | 每个提供者实现一种或几种协议 |
| L2 | 协议族：openhal（设备）、opensal（画面）、openbus（路由与寻址）、opencaps（能力与级别）、openas（主体）、宿主之门（宿主的能力，§6） | 有名字、有版本的协议与符合性 |
| L3 | 库：`mcpplibs.os`（openkal 的 C++ 表面）、各协议的客户端 kit | 产品看到的 API |
| L4 | 环境：SubOS 与 Luban，决定把哪个端点授予谁（§7） | 授予的路由 |
| L5 | 产品：xlings、luban、应用 | — |

规则：

- 下层不认识上层。openkal 不认识 openhal 或任何协议；协议族之间只经 openbus 的寻址相连，不互相导入。
- 一个协议族依赖 openkal 的只有 L1 的传输原语，写成版本范围（例如"openkal ≥ 0.27 的通道"）。新增一类设备或一种
  宿主能力是该协议族的一个新版本，不动 openkal。
- openkal 只在**机制**缺一个通用的东西时才变，并按条款 7.11 准入、按条款 8 可被拒绝。

## 4. openkal：最小的机制

### 4.1 规范与实现的分工

- 规范定"是什么"：语义，且每一项新增都可被实现拒绝（条款 8）。实现定"怎么做"：自然形状（条款 7.1）、可拒绝特性
  的模拟、性能。实现之间不得有语义差异。
- 实现不提供镜像可以导入的私有扩展（SPEC 12.2 已规定，保持）。一个可移植程序需要的东西只有两条路：是机制，进
  openkal（这一轮的终端前台与无控制终端）；不是机制，成为一个协议（设备、伪终端、GPU、宿主能力）。

### 4.2 携带句柄的通道

SPEC 第 11 节第 9 条（句柄在地址空间之间的传递）是本模型唯一缺的机制：协议里要传句柄（GPU 的缓冲与栅栏、终端的
从设备、会话交接的流），而 `kal_process_channel` 只在启动时传一个流。

- 形状（草案，进 openkal 的一个可选接口，属性位声明）：一个通道是一对端点；在一端写一条消息并附若干句柄，另一端
  读到消息与句柄的副本；句柄在写出的一端仍归写者，在读到的一端归读者。消息有上限，句柄数有上限，二者都由属性
  报告。
- 各系统的自然形状：Linux 与 macOS 是本地 socket 上的 `SCM_RIGHTS`；Windows 是把句柄复制进对端进程
  （`DuplicateHandle`，通道的建立者持有对端的进程句柄）；一个 ok guest 的实现由机器剖面的 virtio 传输承担。
- 准入（条款 7.11）：三个程序在上面写不出来——SubOS 会话把终端的流交给加入者、Luban 的机器把画面的缓冲交给窗口、
  一个镜像经渲染者使用 GPU。准入前先量这三处真正需要的消息大小与句柄种类，再定上限。
- 它修订 D29：运行中的句柄传递不再"暂留宿主之门"，而是规划为 openkal 的这一个可选接口；宿主之门在它发布前承担
  今天的用法。

### 4.3 环境的种类不由 openkal 命名

openkal 不定义"配置档"（一组接口的命名集合）。条款 3.3 撤回过唯一的一个（`hosted`）：描述一类环境的名字会被一个
没人想到的环境证伪，它在同一个发布里就被证伪了；条款 3.2 把核心集封闭在 `openkal.abort`、`openkal.stream`、
`openkal.memory`，一个裸机、一个监督者、一段固件因此都能符合。由此：

- 一个程序在自己的包里按目标写出它需要的接口（今天的做法），嵌入式的实现提供核心集与它能提供的接口，按条款 6.1
  由链接器回答缺什么。
- 消费者之间若需要给"一类环境"起名字（例如 Luban 判断一个系统能否承载某个应用），那是 opencaps 的一个能力及其
  级别，是消费者之间的约定，不进 openkal。
- 同一理由也排除了把命名合并成一个"一切皆字节流"的接口（条款 3.4）：本模型（§2）不要求 openkal 统一命名，统一
  的是"被授予的端点加协议"，在 openkal 之上。

### 4.4 openkal 的最小模型

判据只有一条：**能由已有原子组合出来的，不进 openkal**；进 openkal 的必须是机制、可被拒绝（条款 8）、在每个系统上
有自然形状（条款 7.1），并且有三个在它之上写不出来的程序（条款 7.11）。按这条，openkal 为上层（openhal、Luban OS
与它的 agent 系统）留的原子是：

| 原子 | 已有或新增 | 作用 |
|---|---|---|
| 启动一个程序，只给它被授予的东西（按名字的目录、三个流、单元、受限、随本程序结束） | 已有（`kal_process_spawn`，7.13） | 一切隔离等级的起点 |
| 单元：一组程序整体结束、限额、用量；声明的单元有引用，可再打开、观察、退役 | 已有（7.18、0.20 到 0.23） | 一个 agent 的进程树，按引用归属 |
| 停止字、终端前台、无控制终端 | 已有（0.11、0.26.3） | 程序的结束与人的终端 |
| **通道**：一对端点，一条消息带字节与若干句柄 | 新增，可选接口 `openkal.channel` | openhal 的协议、会话、宿主之门都在上面；了结第 11 节第 9 条 |
| **单元持有它的成员**：成员不能自行离开单元 | 新增，属性位 `KAL_PROCESS_PROP_UNIT_HELD` | 上层判断"按单元归属"在这个系统上是否可信 |

**通道的形状与命名**（`openkal.channel`）：

```c
struct kal_channel { kal_uintptr h; };
struct kal_carried { kal_uintptr kind; kal_uintptr h; };   /* KAL_CARRY_STREAM / _DIR / _FILE / _CHANNEL */

int  kal_channel_pair(struct kal_channel* a, struct kal_channel* b);
int  kal_channel_send(struct kal_channel, const void* bytes, kal_uintptr len,
                      const struct kal_carried* handles, kal_uintptr count);
int  kal_channel_receive(struct kal_channel, void* bytes, kal_uintptr room, kal_uintptr* len,
                         struct kal_carried* handles, kal_uintptr slots, kal_uintptr* count);
void kal_channel_close(struct kal_channel);
int  kal_channel_limits(kal_uintptr* bytes, kal_uintptr* handles);
struct kal_stream kal_channel_stream(struct kal_channel);          /* 放到一个启动程序的标准流位置 */
int  kal_channel_adopt(struct kal_stream, struct kal_channel* out); /* 被启动的一方把那个流认作通道 */
```

- 一条消息是一个整体：要么整条收到（字节与全部句柄），要么不收（空间不够时 `kal_err_no_space`，消息留在通道里）。
- 句柄在发送后仍归发送者；接收者得到的是副本，归接收者。可携带的种类是流、目录、文件、通道：都是"被授予的
  东西"，与 7.13 一致；进程与单元不可携带（一个程序不能把"结束另一个程序"的能力交出去，见 `kal_process_open_id`）。
- **到达被启动的程序不需要新的启动形式**：`struct kal_spawn` 冻结（第 11 节第 14 条），所以通道的一端作为流放在
  标准流的位置（`kal_channel_stream`），被启动的一方用 `kal_channel_adopt` 认作通道；其余按名字的授予作为这条通道
  上的消息组合出来。第 11 节第 18 条要的"按名字的授予"因此由组合满足，不进启动结构。
- 各系统的自然形状：Linux 是 `SOCK_SEQPACKET` 的本地 socket 对与 `SCM_RIGHTS`；macOS 没有既保留消息边界又报告对端
  关闭的本地 socket，所以是本地流 socket 对加实现自己的分帧（长度、句柄数、各句柄的种类），描述符随帧头经
  `SCM_RIGHTS`；Windows 是消息模式的管道对，句柄由接收者从发送者那里取出（发送者留一份副本并在消息里写明自己，
  接收者 `DuplicateHandle` 加 `DUPLICATE_CLOSE_SOURCE`）——管道报告的对端是当初打开那一端的进程，那一端交给被启动
  的程序之后仍是它，所以不能按它放进去。都不需要实现自建登记表（7.1）。Windows 的单元是作业对象，不允许脱离，因此
  声明 `KAL_PROCESS_PROP_UNIT_HELD`。

**按名字到达的通道**（同一个可选接口，0.26.3）：一对端点只到达自己启动的程序；会话的加入者、镜像的宿主侧都要
到达一个不是自己启动、也没把一端交给自己的程序。这一项组合不出来（流的按名字会合 `kal_net_listen_at` 给出的是
字节流，Linux 与 Windows 上它不能携带句柄），所以进 openkal，形状照搬第 11 节第 27 条的会合：

```c
struct kal_channel_listener { kal_uintptr h; };
int  kal_channel_listen_at(struct kal_dir base, const char* name, kal_uintptr len, struct kal_channel_listener* out);
int  kal_channel_accept(struct kal_channel_listener, struct kal_channel* out);
int  kal_channel_connect_at(struct kal_dir base, const char* name, kal_uintptr len, struct kal_channel* out);
void kal_channel_listener_close(struct kal_channel_listener);
```

- 名字的规则与第 27 条一致：一个分量；监听者创建它，已在是 `kal_err_exists`（包括已结束的监听者留下的）；关闭不
  删除它；没人监听是 `kal_err_not_found`；目录的卷不声明 `KAL_FS_PROP_LOCAL_ENDPOINT` 时 `kal_err_not_supported`。
- **能到达那个名字就是能连接**：谁能用一个服务，由谁持有那个目录决定，与一切授予同一条规则（7.13）。这与 Fuchsia
  的 `/svc`、Plan 9 的 `/srv` 同一个思路：发现就是枚举被授予的目录（D31）。
- 连接者在被接受之前就可以发送，消息在对端被接受时收到。超时与唤醒不进 openkal：服务在自己的线程里等 `accept`，
  要它停下就连接自己的名字（组合）。
- 自然形状：Linux 是同一种 `SOCK_SEQPACKET` 的监听 socket，绑在 `/proc/self/fd/<dir>/<name>`；macOS 的通道本来就是
  本地流 socket，会合就是 `kal_net_listen_at` 的那一个；Windows 的消息走管道，所以会合是监听者自己的一条消息模式
  命名管道，管道名（随机）写进目录里那个名字的文件：能到达目录才读得到管道名，管道的访问只许创建者的用户。
  会合处不传任何句柄；一个没被接受的连接在监听者关闭或它的程序结束时结束，连接者那一端报告
  `kal_err_closed`，三个系统一致。

**单元持有成员**：Windows 的作业对象天然如此（成员不能离开）；POSIX 的进程组可被成员用 `setsid`、`setpgid` 离开，
openkal-linux、openkal-macos 拒绝这个属性（位为零）。它是一个事实而不是一个操作：上层据此选择隔离等级，而不是
假设一个做不到的保证。

**带 agent 标识的进程完全由组合得到**，openkal 不认识"agent"：

| 要的东西 | 由什么组合 | 在哪一层 |
|---|---|---|
| 这个进程替哪个 agent、替谁运行 | 声明的单元的引用（启动时放进单元），加 openas 的主体（谁、替谁、做了什么） | openkal 单元 + openas |
| 它能触及什么 | 授予（目录、流、通道上的端点）与受限（`KAL_SPAWN_CONFINE`） | openkal |
| 它能用多少 | 单元的限额与用量 | openkal |
| 隔离等级 | 环境的组合：无（本机程序）、`sandbox`（命名空间或 Landlock 的受限进程树）、`root`（自己的根）、`machine`（虚拟机）；由 SubOS 与 Luban 按意图选择，`KAL_PROCESS_PROP_UNIT_HELD` 与 opencaps 的能力是选择的依据 | SubOS、Luban、opencaps |
| 它说的协议 | 通道上的协议族（openhal、宿主之门、openbus） | L2 |

## 5. openhal：第一个协议族

### 5.1 位置

openhal 是本模型第一个落地的协议族：设备的描述（第一部分）、机器剖面（第二部分）、跨边界的设备协议与授予
（第三部分），带符合性。它依赖 openkal 的传输原语，不依赖 openkal 的其他部分；openkal 不依赖它。opensal、openbus、
opencaps、openas 与它并列，按同一条规则（§3）。

### 5.2 两个视角即提供者的两个位置

分层子设计说 openhal 是双视角规范。在本模型里，两个视角是**同一协议的提供者放在哪里**：

| 设备 | 内核侧的提供者（内核视角） | 内核上的提供者（HAL 视角） | 客户端看到的 |
|---|---|---|---|
| GPU | virtio-gpu（机器）、设备节点（`sandbox`、`root`） | 宿主上的渲染者（执行 venus、virgl） | `openhal.gpu` 的端点 |
| 终端 | virtio-console（机器的控制台） | 伪终端的提供者（POSIX 的伪终端、Windows 的伪控制台） | `openhal.terminal` 的端点 |
| 显示与输入 | 机器的帧缓冲与 virtio-input | 窗口系统上的提供者 | opensal 的画面端点 |

客户端不区分提供者的位置；换位置（E2 的宿主服务到 E4 的 guest 设备）不改客户端。

## 6. 宿主之门是一个协议族

主设计 §9.3 的宿主之门（身份、所有者、提权启动、宿主登记、外部程序解析；Luban 一侧加命名空间、挂载、Landlock、
设备授予、虚拟机）在本模型里是 L2 的一个协议族，由原生程序作为提供者回答：

- 镜像经一个被授予的通道使用它，与使用 openhal 的端点同一种方式。
- 动词按能力声明，没有的回答"不可用及理由"（与 openhal §12 同一规则）。
- E4 的 ok guest 里没有宿主系统：同一协议由 openkal 在机器剖面上的实现回答或拒绝，产品不变。
- 它不提升权限、不常驻、没有别的程序可以连接的端点（主设计 §9.3 不变）。

### 6.1 镜像怎样到达宿主之门

镜像只能调用 openkal 声明的名字（SPEC 12.2），宿主之门的动词（身份、所有者、提权、命名空间、挂载）都不在其中，所以
镜像经一个**它自己启动的原生程序**使用宿主之门：用 `spawn_options::input_channel` 把通道的一端放在那个程序的标准
输入，之后一条消息一个请求，需要终端或描述符的动词把它们作为句柄带过去（提权时人的终端、沙箱后端要继承的描述符）。
这正是主设计 §9.3 的形状（"经原生程序的标准流"），通道让它能携带句柄：

- 不常驻：门随请求它的镜像启动、随通道关闭结束；没有按名字的端点，别的程序连不上（主设计 §9.3 不变）。
- 本机构建的 xlings 不启动门：同一组动词在进程内直接调用，镜像与本机走同一个客户端接口，差别只在传输。
- 门的程序是 xlings 本机构建的一个管道命令（`__door`），Luban 一侧是 `luban-init` 的同一组动词加它自己的；动词按
  能力声明，没有的回答"不可用及理由"。
- 会话（X3d）的宿主一侧（bwrap、seccomp、命名空间、按描述符号码传给外部工具的参数）在镜像里由门承担：门的进程
  做监督者，加入者经 §4.4 的按名字到达连接它。按描述符号码与外部工具约定是宿主的事，不进 `mcpplibs.os`，也不进
  openkal（7.13 只把三个流交给被启动的程序）。

### 6.2 协议族的规范归 openlifa

协议族的规范（openhal、opensal、openbus、opencaps、openas、openwx）与 openkal 同一种形状：一份 `SPEC.md`、一个只
导出类型的模块、一套一致性套件、规范许可证（`LICENSE-SPEC`）。openas 与 openmui 已在 `openlifa` 组织下按这个形状
发布，openkal 在 `mcpplibs` 下。组织的准入与版本规则（`openlifa/openlifa` 的章程）沿用 openkal 已验证的一套，
并把两边已有的做法合成一条：

- **演进**：照 openkal 条款 8。补丁版本只加实现可以拒绝的东西（可选的部分、属性位）；破坏兼容的改变升次版本号
  （0.x 期间）；每个版本在 `SPEC.md` 的版本表里写明它加了什么，未定的部分标"草案"。
- **一致性**：每个规范带自己的一致性套件，实现按它声明的可选部分被检查，未声明的不算偏离（条款 6.1 的规则）。
- **依赖**：规范只依赖标准库，或别的规范的版本范围（例如 openhal 第三部分依赖 openkal 的传输原语，D32）；规范
  从不依赖实现，openkal 从不依赖任何协议族。
- **搬迁**：从本仓库搬出是"移走"，不是"复制"：`luban/specs/<name>` 删去，Luban 改依赖组织的仓库（稳定前按 git
  加提交，稳定后经 mcpp-index）。openas 先做（本仓库的 0.1 与组织的 0.2 已经分叉），openhal 随后，在 openkal
  0.26.3 一组发布之后，其余随各自稳定。提供者（`openhal-host`、`openhal-emu`）留在 Luban，有第二个使用者再独立。

### 6.3 按 Luban OS 划分与命名

base 与 Luban OS 的目录、模块与命名从 Luban OS 的架构出发：一个能力属于哪一层、扮演什么角色（协议族的规范、kit、
某个系统上的提供者、服务、环境），就放在那一层、按那个角色命名。xlings 是使用其中一部分能力的程序：它导入 kit、
构造客户端、向环境的 kit 登记自己的需要，但 base 里的东西不以 xlings 的模块命名，也不为 xlings 的结构而切分。

**模块名的前缀。** luban-os 组织下全部项目（base、Luban 与之后导出的仓库）的模块以 `luban.` 开头，包的命名空间是
`luban`，C++ 命名空间是 `luban::`（D44）；xlings 属 openxlings 组织，保留 `xlings.*`。本仓库里 Luban 现有不带前缀的
模块（`telemetry`、`xdesk.*`、`xbus` 等）在各自导出时改名，新写的一开始就带前缀。

以宿主之门为例：协议、客户端与提供者的骨架是 kit `base/kits/hostdoor`（模块 `luban.hostdoor`）；宿主系统上回答身份、
所有者、用户数据库与提权的是提供者 `base/kits/hostdoor-host`（模块 `luban.hostdoor.host`，与 openhal 的 `openhal-host`
同一命名），它带着这些动词在各系统上的单元，xlings 的 `modules/platform` 不再持有它们；外部程序的表是环境（SubOS 的
kit，X3d）登记的动词；xlings 只构造客户端并决定"能不能问人"（agent 模式是调用者的策略）。`luban-init` 用同一个
提供者，再加自己的动词。

## 7. 授予的路由归环境

谁能把哪个端点授予谁，是环境的决定：SubOS（意图到受限进程树，主设计 §5.8）与 Luban（会话、机器、桌面）。
策略的语义在 opencaps（能力与级别）与 Luban 的策略类型，执行在宿主之门（宿主上）或 openkal 的授予（镜像里）。
产品不自己路由：xlings 的钩子沙箱、`--gpu`、`--mount` 都是向环境提出的授予请求，得到"完整"或"不可用及理由"。

## 8. 全程序的停止字

openkal 的停止字（`kal_process_stop_requested`）一经接管就是整个程序的，所以它按程序设计，不按调用处设计：

- xlings 启动时接管停止字，这是程序结束请求的唯一来源；它是 `runtime::cancellation` 那棵取消树的根，所有等待都可
  被取消，进行中的工作有一个短的收尾，然后按请求结束（130、143）。
- 任何地方都不再路由信号：会话把"转发信号给子进程"改为对单元的操作（请求结束、结束整个单元）；
  `run_shell_unattended` 在请求到来时结束它的单元；interface 的取消走同一个停止字（Windows 因此也能取消）。
- 终端上的 Ctrl-C 先到前台单元（子程序），与今天一致；xlings 自己收到时才进入上面的流程。
- `mcpplibs.os` 提供与 `std::stop_token` 互通的停止字令牌，等待因此可以被唤醒，不靠轮询（§8.1）。

### 8.1 沉淀到 `mcpplibs.os` 的通用能力

凡是"任何程序都会遇到"的，放进 `mcpplibs.os`，xlings 删去自己的一份：

| 能力 | 今天在 xlings | 进 `mcpplibs.os` 的形状 |
|---|---|---|
| Windows 命令脚本的参数规则 | `command_script_problem`、`windows_script_command_line` | 启动一个 `.bat`、`.cmd`（含不带位置的名字解析到的）时经系统的 cmd.exe，拒绝 cmd 当作语法读的参数 |
| 停止字的令牌 | interface 的信号管道 | `interrupt::token()`（`std::stop_token`） |
| 携带句柄的通道（§4.2 发布之后） | `send_message`、`receive_message` | 通道的 C++ 表面 |

不进 `mcpplibs.os` 的有两项。结束一个不是本程序启动的程序：openkal 有意拒绝（`kal_process_open_id` 的句柄不能被
`kal_process_terminate`，一个按编号结束的程序可能已是另一个），需要结束的一方改为持有它的单元——声明的单元可按引用
再打开并整体结束（`kal_process_job_open`、`kal_process_job_terminate`），会话族在 X3d 这样做；xlings 里剩下的一处
（2026.10 之前的 keeper）随它的兼容期在 2027.4 删去。按此刻的环境启动程序：openkal 的环境在程序启动后不变，子程序的环境在 `spawn_options.env`
里写明（主设计 §16.1 U3）；xlings 的 `with_live_environment` 是它停止 `setenv` 之前的过渡，随 X2b 删去，不上移。

## 9. 决定

| 编号 | 决定 | 状态 |
|---|---|---|
| D31 | 统一模型（§2）：一切可触及的都是被授予的端点，端点上说有名字、有版本的协议；文件留在 openkal 的核心接口；发现是枚举被授予的东西 | 建议 |
| D32 | 层与接缝（§3）：协议族只依赖 openkal 的传输原语并写成版本范围；openkal 不认识任何协议族；协议族之间经 openbus 寻址相连 | 建议 |
| D33 | openkal 加携带句柄的通道（§4.2），一个可选接口，按 7.11 量过三个使用者后定上限；修订 D29：宿主之门只在它发布前承担运行中的句柄传递 | 建议 |
| D34 | openkal 不命名环境的种类（§4.3，条款 3.2、3.3）：程序按目标写出所需接口；"一类环境"若需要名字，是 opencaps 的能力 | 建议 |
| D35 | openhal 是第一个协议族；两个视角即提供者的两个位置（§5.2）；宿主之门是一个协议族（§6）；授予的路由归环境（§7） | 建议 |
| D36 | 停止字按程序设计（§8）：启动时接管，取消树的根，不再路由信号；通用的部分进 `mcpplibs.os`（§8.1） | 建议 |
| D37 | openkal 的最小模型（§4.4）：能组合的不进 openkal；新增的原子只有可选接口 `openkal.channel`（消息带流、目录、文件、通道的句柄；经标准流的位置到达被启动的程序）与属性位 `KAL_PROCESS_PROP_UNIT_HELD`；随 openkal 0.26.3 这个补丁版本（条款 8 允许新增可选接口与属性） | 建议 |
| D38 | 带 agent 标识的进程由组合得到（§4.4）：声明的单元的引用加 openas 的主体、授予与受限、单元的限额、环境给的隔离等级；openkal 不认识 agent | 建议 |
| D39 | 通道按名字到达（§4.4）：`kal_channel_listen_at`、`kal_channel_accept`、`kal_channel_connect_at`，第 27 条的会合用于通道；能到达名字即能连接，谁能用服务由谁持有目录决定；随 0.26.3 | 建议 |
| D40 | 镜像经它启动的原生门程序使用宿主之门（§6.1）：通道放在门的标准输入，一条消息一个请求，终端与描述符作为句柄；本机构建在进程内直接调用同一组动词；会话的宿主一侧在镜像里由门承担 | 建议 |
| D41 | 协议族的规范归 openlifa（§6.2）：章程沿用 openkal 条款 8 的演进规则与按规范的一致性套件；从本仓库搬出是移走不是复制，openas 先、openhal 在 openkal 0.26.3 一组发布之后 | 建议 |
| D42 | base 与 Luban OS 的目录、模块与命名按 Luban OS 的架构划分（§6.3）：一个能力按它在 OS 里的层与角色命名（协议族、kit、提供者、服务、环境），xlings 是使用其中一部分的程序，不以 xlings 的模块命名或安置 | 采纳 |
| D43 | 测试完全按 mtest 的标准布局与推荐方式（§10.4）：`tests/{unit,e2e,cts,bench}` 与各类型的数据目录，按类型的对象（`UTest`、`E2E`、`CTS`、`Bench`），需求是用例的 `clause` 加 `mtest.toml` 的 ledger 与 waiver，主机要求是 `[ci.coverage]` 的表；不用自定义的配置文件与包装（`tests/requirements.toml`、`tools/ci/tests.py` 的替代层）；适用于 luban-os 组织下的全部仓库与项目 | 采纳 |
| D44 | luban-os 组织下全部项目的模块以 `luban.` 开头（§6.3）：包的命名空间是 `luban`，C++ 命名空间是 `luban::`；xlings（openxlings 组织）保留 `xlings.*`；本仓库里 Luban 现有不带前缀的模块（kit、服务、xdesk）随各自的导出改名 | 采纳 |

## 10. 任务与依赖

按大节点推进：一个节点里有多个小任务与提交，每个提交在本地跑针对它的测试，节点结束时推送一次、CI 跑一次；
需要某个系统中途验证时用临时的草稿 PR。

| 节点 | 任务 | 依赖 | 完成的标志 |
|---|---|---|---|
| M1 | O4 前三片与迁移中发现的修正（分层子设计 §8） | O3 | CI 一次全绿 |
| M2 | 本文；分层子设计与主设计对齐（D29 的修订、R 规则引用 D31） | 无 | 评审 |
| M3 | `mcpplibs.os`（0.4.11，与 openkal 0.26.3 一同发布）：§8.1 的前两项（命令脚本的规则、停止字的令牌）；xlings 改用它们并删去自己的 | M2 | os 的 CI；xlings 的 CI 一次 |
| M4 | X2b：宿主之门作为协议族（客户端 kit、入口一侧的动词、`elevation` 与 `tools` 并入）；全程序的停止字（D36）、`run_shell_unattended`、interface 的取消 | M3 | 身份、所有者、提权、宿主登记都经它；CI 一次 |
| M5 | H2：授予的动词与 opencaps 的 `gpu`；`--gpu` 在没有 GPU 时照常进入并列为降级项，`--no-degrade` 时拒绝 | M4 | CI 一次 |
| M6 | O5（新）：openkal 0.26.3 加 `openkal.channel`（条款与第 11 节条目，了结第 9 条，第 18 条由组合满足）与 `KAL_PROCESS_PROP_UNIT_HELD`；openkal-linux 的实现与符合性；openkal-macos、-windows 随后（可选接口，未提供即拒绝）；`mcpplibs.os` 的通道表面 | M2 | openkal 的符合性套件 |
| M7 | X3d：会话族改为启动程序与单元操作（不再复制自身），句柄经通道；镜像的链接收口 | M4、M6 | 镜像构建通过；CI 一次 |
| M8 | H3：机器的 `gpu` 设备与渲染者；镜像经通道使用同一渲染者 | M6、K1 | Luban 的机器与一个 ok 程序都画到 GPU 上 |

**状态（2026-12-12）。** M1 推送，CI 一次。M2 即本文。M3：`mcpplibs.os`（os#32）有命令脚本的规则（`process::script`，
Windows 上启动 `.bat`、`.cmd` 经系统的 cmd.exe，拒绝 cmd 当作语法读的参数）与停止字的令牌（`interrupt::token()`，一个
等待者阻塞在停止字上，不轮询）；xlings 删去自己的一份。M4 的停止字一项（D36）完成：程序启动时接管，命令有两秒的
收尾，之后按请求结束；interface 用停止回调取消（Windows 也能取消）；`run_shell_unattended` 一份实现；`run_argv`、
`run_shell_command` 像 shell 那样启动作业（单元持有终端前台）。M4 的宿主之门协议族尚未开始。M6：openkal 0.26.3 加
`openkal.channel` 与 `KAL_PROCESS_PROP_UNIT_HELD`（条款 7.22、第 11 节第 70 条，了结第 9 条）；openkal-linux 实现并通过
符合性套件 438 项（含跨启动的通道），openkal-macos（本地流 socket 加分帧）、openkal-windows（消息模式管道，句柄由
接收者从发送者取出；声明单元持有成员）已实现并通过各自的 CI；`mcpplibs.os` 的通道表面（`channel::endpoint`、
`channel::stream`、`spawn_options::input_channel` 与 `endpoint::from_input`）完成，系统上按实现的名字引用，镜像里弱导入，
Emscripten 没有。镜像的构建因此立了一条规则：`mcpplibs.os` 的公共代码只用镜像的版本组里的 openkal 已有的名字，
之后的名字（钥匙串、通道、终端前台）在每个目标自己的单元里；os 的分支只为系统的构建钉 openkal 的分支，镜像与
Emscripten 保留版本范围，xlings 的镜像也就不再需要自己钉 openkal。镜像链接剩 39 个名字，都属 X3d 与 X2b。

```
M1 ── M2 ─┬─ M3 ── M4 ─┬─ M5
          │            └─────────┐
          └─ M6 ─────────────────┴─ M7 ── X5c（镜像线必过）
                    └─ M8（与 K1）
```

### 10.1 发布后的状态（2026-12-12）

M6 发布：openkal 0.26.3 与 openkal-linux 0.27.5、openkal-macos 0.24.4、openkal-windows 0.23.5，openkal-image 0.7.7，
openkal-platform 0.32.5 的版本组，都已合入、发布、镜像到 GitCode 并进了 mcpp-index。发布后平台的 CI 带出两条规则：

- **补丁加进已有接口的操作，消费者不得在链接时要求它。** 较早补丁的实现提供该接口而没有这个操作，仍然符合
  （openkal 条款 8）。okrun 0.7.7 对这类操作弱声明，实现没有时回答 `kal_err_not_supported`；镜像弱导入。
- **版本组成员的工具以版本组构建。** 宿主工具的子构建受发出它的构建的版本组约束，版本组进入工具的存储键
  （mcpp 2026.12.12.1，SPEC-013 §7.5）。默认平台不随 mcpp 改：需要新版本组的项目在 `mcpp.toml` 里选择
  （`[target.<selector>] platform = "openkal-platform@0.32.5"`）。
- **一族的补丁先过平台的 CI 再进索引**（含上一个补丁的导出检查与 FreeBSD、DOS 行）。

### 10.2 后续主线

收口（M3 的发布）：`mcpplibs.os` 0.4.11 发布进索引（C1）；xlings 改用它、推送并通过 CI（C2）；拆分 PR 的说明更新（C3）。

| 段 | 节点 | 任务 | 依赖 | 完成的标志 |
|---|---|---|---|---|
| 一 | M4 | X2b：宿主之门协议族（第 6 节，D40）：客户端 kit（`base/kits/hostdoor`）、入口一侧的动词；`elevation` 与 `tools` 并入；门的递交经通道 | M3 | 身份、所有者、提权、宿主登记只经它（lint）；CI 一次 |
| 一 | M7 | X3d：会话族改为启动程序与单元操作，句柄经通道（D39 的会合）；`confine` 与轻量环境进 `base/kits/subos`，后端表 `kal` 排第一，钩子沙箱与 subos 的组装合一；镜像链接收口（余下的进程族名字） | M4、M6 | `x86_64-openkal` 镜像链接通过；钩子的隔离不弱于今天；CI 一次 |
| 一 | M5 | H2：授予的动词与 opencaps 的 `gpu`；没有 GPU 时照常进入并列为降级项，`--no-degrade` 时拒绝 | M4 | CI 一次 |
| 一 | X5c | 全部产品代码按镜像构建，三个系统通过；镜像线必过，原生线只留 Linux（asan） | M7、X5a、X5b | 闸 G2 |
| 二 | X2c、X2d | `journal`、`guard`、`climodel`、`i18nkit`、`opencaps` 进 `base/`；`Diagnostic` 与码表 | X2a | CI 一次 |
| 二 | X3a–X3c | 作用域与内容表、`xlings.toml`；胶合层三分；接口 A | X2c | CI 一次 |
| 二 | X3g–X3i | 作用域事务、变量进内容表、环境的档位 | X3a、X3c、X3d | CI 一次 |
| 二 | X4a、X4b | 格式表与运行器的登记（记录格式换一次，旧 home 的迁移，上一个发布的客户端实测） | X3 | CI 一次 |
| 二 | X5a、X5b | 入口（找镜像、装载器、签名）；`xshim.oke` 的快路径 | X2b、X4a | CI 一次 |
| 三 | B0–B3 | 导出点一：base 仓库 | X2a–X2d、X3d、T0 | 新仓库的 CI |
| 三 | L0–L5 | 导出点二：luban 仓库、`luban-init`、系统登记 ok 格式、并入 luban-os-ci | X3b、X3c、X3e、X3f、B0 | 新仓库的 CI |
| 三 | K1a–K2b、M8 | 机器的执行上下文与后端（kvm、hvf、whp）；H3：机器的 `gpu` 设备与渲染者，镜像经通道共用 | X3e、L1、K0、M6 | Luban 的机器与一个 ok 程序都画到 GPU 上 |
| 并行 | X1c | 测试按 mtest 的标准布局（§10.4，D43）：`tests/requirements.toml` 改为 ledger 与 waiver；`tests/` 下的自定义目录归入 `unit`、`e2e`、`cts`、`bench` 与各自的数据目录；`Suite` 改为按类型的对象；`tools/ci/tests.py` 里 mtest 已有的部分删去，缺口（U2）提给 mtest；Luban 的 `luban/tests` 同样 | X1、U2（需求文件的迁移用 mtest 0.11.6 的 `gate --group` 与台账的 `hosts`、`tags`；与目录的归位均已完成） | 门禁只由 `mtest gate` 判定；仓库里没有自定义的测试配置文件；CI 一次 |

与主线并行、不阻塞它的：openlifa 的迁移（D41，先 openas，再 openhal 0.5 发布后）；openkal 的候选缺口"一个事件循环
等多个端点"（三个使用者齐了按 7.11 准入）；mcpp-index 的 CI 升到 mcpp 2026.12.12.1 并删去
`tests/versions-not-installing.tsv` 里平台 0.31.0–0.32.4 的行。

```
C1 ── C2 ── C3
M4 ─┬─ M5
    └─ M7 ── X5c（镜像线必过）
X2c ── X3a ── X3c ─┬─ X3g ── X4 ── X5a/X5b
                   └─ (X3d 即 M7)
B0 ── L0 ── K1 ── M8
```

### 10.4 测试按 mtest 的标准布局

luban-os 组织下的全部仓库与项目（xlings、Luban、base 以及之后导出的仓库）的测试，完全按 mtest 的标准布局与推荐方式
（mtest `docs/layout.md`、`docs/config.md`、`lib/docs/writing-tests.md`），不另有自定义的配置文件或包装：

- **目录即类型**：`tests/unit`、`tests/e2e`、`tests/cts`、`tests/bench`；一个类型的数据在 `tests/<kind>/<data>/`
  （fixture、golden、任务）；直接放在 `tests/` 下的文件是单元测试。需要构建之外输入的类型（载荷、服务器、工具链）
  是自己的成员包（`tests/cts/mcpp.toml`）。
- **对象即用例，类型即种类**：`UTest`、`E2E`、`CTS`、`Bench`（不写只说"组"的 `Suite`）；一个项目自己的一类用例是
  它自己的类型（`class Fixture : public CTS`）；用例需要的资源、时限、隔离、标签、条款写在名字之后。
- **需求**：用例以 `clause{"ID"}` 说明它覆盖的条款；要求的条款清单是 `mtest.toml` 的 ledger（一行一个，来自文件或
  命令，`evidence = "clauses"`），尚未落地或推迟的写成 ledger 的 waiver 并带理由，由 `mtest gate` 判定；
  `tests/requirements.toml` 及读它的 `tools/ci/requirement_ids.py` 删去。只在某些系统上成立的，写
  `[ci.coverage] hosts` 的表或用例自己的 `only{...}`；需要真实沙箱的，是用例的标签与能力（`[capabilities]`）。
- **运行与门禁**：`mtest run`、`mtest gate --set`、`mtest ci coverage / plan / report`；`tools/ci/tests.py` 里 mtest
  已有的部分删去，mtest 还没有的（U2 的表）提给 mtest 并在发布后删去替代。
- **其他项目一样**：base 的 kit、Luban 的服务与 xdesk、协议族的一致性套件（CTS）、性能（Bench）都按同一布局。

### 10.3 推进方式

- **一个大阶段一次 CI。** 段内的节点在本地逐个提交并跑针对它的测试；一段结束推送一次，CI 全绿即该段完成。
  某个系统需要中途验证时用临时的草稿 PR，不为每个提交跑全量 CI。
- **等待在后台。** CI、索引发布与 CDN 的延迟由后台任务检测，结束时通知；等待期间做不依赖它的任务（下一节点的
  实现、文档、规范、上游的小修），会话不因等待而空闲。
- **失败先分类再处理。** runner 拿不到（macOS 容量）、被取消、上游镜像抖动只重跑失败的 job；代码的失败先在本地
  复现再修。
- **依赖链上的发布按序，链外的并行。** 例如一族的发布只按"规范 → 实现 → 平台 → 消费者"的顺序；同时可以推进
  不在这条链上的节点。
