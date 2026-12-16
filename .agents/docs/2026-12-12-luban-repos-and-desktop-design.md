# 补充方案：Luban OS 的仓库划分与平台无关的桌面

- 日期：2026-12-12。状态：**已定**（D45 到 D51 采纳，2026-12-13）。
- 补充的主方案：`2026-12-11-ecosystem-unified-design.md`（§12、§13.1、§13.5、§20、§25）；参考架构
  `2026-12-11-ecosystem-reference-architecture-design.md`（D41、D42、D44）；桌面第二部分
  `2026-10-13-luban-os-desktop-part2-design.md`（xdesk 家族与独立复用）。
- 范围：`luban-os` 组织下的代码仓库怎样划分、每个包归谁；openhal 的规范与实现放在哪；xdesk 怎样做到与平台无关、
  合成器怎样可替换。不含：桌面界面本身的改进（以后用一个 UI 框架实现，本方案只留出它的边界）。
- 结论先行：
  1. `luban-os` 下四个代码仓库：`base`（平台）、`luban`（OS 核心）、`xdesk`（桌面）、`hal`（openhal 的实现）；
     openhal 的规范在 `openlifa/openhal`。xlings、luban、xdesk 之间没有构建依赖，只在运行时经规范与索引里的包相遇。
  2. Luban OS 没有桌面也完整可用；桌面是一个系统按会话选择的包。
  3. 桌面的两条边界：**下边是 openhal**（显示、输入、GPU、剪贴板、音频都是设备），**上边是 opensal**（每个应用窗口
     是一个 opensal surface，加上窗口的元数据）。xdesk 的合成器只合成 surface；Wayland 是窗口来源的一个适配器。
     有了某个平台的 openhal 实现，xdesk 就能在那个平台上运行。

## 1. 现状（2026-12-12，`eco/split`）

### 1.1 包与规模

| 部分 | 包（源码行数） |
|---|---|
| 规范 | opensal（975）、openbus（772）、openwx（1,113）、openhal（453）、openas（237）；base 里另有 opensubos、opencaps |
| kit | opensal-wlr（1,834）、telemetry（715）、cursor（649）、imkit（979）、tray（1,497）、openhal-host（567）、openhal-emu（514） |
| 服务 | xbus（3,836） |
| OS | os/service（4,317）、os/vm（4,861）、os/cli（2,758）、os/window（1,513）、os/system（322）、os/compat（138）；host/luban-os（7,687） |
| 桌面 | xdesk-base（3,376）、xdesk-layout（2,993）、xdesk-compositor（12,397）、xdesk-app（587） |

### 1.2 谁用谁

| 包 | 使用者 |
|---|---|
| opensal | os/window、os/vm、os/cli、host/luban-os、kits/opensal-wlr、kits/openhal-emu、xdesk-compositor、xdesk-app |
| openbus、xbus | os/cli、os/vm、host/luban-os、xdesk-compositor、xdesk-app |
| telemetry | xbus、os/vm、xdesk-compositor、xdesk-app |
| openhal | os/service、os/cli、os/vm、host/luban-os、kits/openhal-host、kits/openhal-emu |
| openwx | 只有 xdesk-layout |
| openas | 只有 os/cli |
| cursor、imkit、tray、opensal-wlr、openhal-emu、openhal-host | 只有 OS 一侧 |

反向的两条：`host/luban-os` 导入 `xdesk.term`（终端屏幕，10 处）；`kits/opensal-wlr` 导入 `xdesk.os`。其余方向都是
桌面依赖系统的规范与服务，或系统依赖自己的 kit。

### 1.3 已经具备的抽象

- xdesk 的合成器是 opensal 的消费端：`xdesk` 在标准输入输出上说 opensal.wire，提供画面的是 Luban 的窗口或机器的
  显示，xdesk 不知道是哪一个。
- 总线是可选的：连不上 xbus 时 xdesk 记一行，照常运行。
- 外层的可替换已经成立：经 opensal-wlr，任何 wlroots 系合成器都能作为一个系统的桌面会话。
- `xdesk-base` 的 `xdesk.os` 已有 Linux、macOS、Windows、POSIX 的实现单元；`xdesk.layout`、`xdesk.apps`、
  `xdesk.term` 只需要 C++ 与操作系统。只绑定 Linux 的是 `xdesk-compositor`（wlroots、wayland-server）。
- openhal 0.3 §6 已经把桌面需要的硬件写成设备："display 是桌面画在上面的设备——物理显示器、显示桌面的窗口、
  只在内存里的虚拟显示、另一台机器的显示，桌面不在乎是哪一种"；输入（§6.6）、剪贴板（§6.7）、GPU（§11）、
  音频（§5）同样。`openhal-host` 在三个平台上能列出这些设备，还不能提供它们。

### 1.4 共改

2026-10-12 以来碰到 `luban/`、`base/`、`src/`、`modules/` 的 135 个提交里：10 个碰 xdesk，没有一个只碰 xdesk；
19 个碰 base，3 个只碰 base。其中有一部分是本轮的全仓库机械改动（改名、导入、去掉预处理器），真正针对桌面的改动
多同时改规范与 `os`（主方案 §2.3：12 个里 6 个）。共改说明规范还在变，不说明桌面与系统是一个东西。

## 2. 原则

1. **按角色划分，按使用者归属**（D42 的延续）：一个包放在它扮演的角色所在的仓库；被两个及以上的仓库使用的，放在
   它们共同依赖的那一层。
2. **规范与实现分开**（D41）：协议族的规范归 `openlifa`，实现归使用它的产品或独立的实现仓库；规范从不依赖实现。
3. **桌面与平台无关是检查出来的**：核心在三个平台的 CI 上构建并运行测试；与平台有关的代码只在适配器与提供者里。
4. **构建依赖是一棵树，运行时经规范相遇**：产品之间（xlings、luban、xdesk）没有构建依赖。
5. **不留过渡方案**：本轮把边界做成最终的形状；能力缺口（共享缓冲区、宿主原生窗口）作为后续的 checkpoint，不为它们
   留临时的结构。

## 3. 仓库与依赖归属

### 3.1 仓库

| 仓库 | 角色 | 内容 | 构建依赖 |
|---|---|---|---|
| `openlifa/openhal` | 规范 | openhal 的 `SPEC.md`、只导出类型的模块、一致性套件、`LICENSE-SPEC` | 标准库；openkal 的传输原语（版本范围，D32） |
| `luban-os/base` | 平台 | 规范 opensubos、opencaps、opensal、openbus；kit hostdoor、hostdoor-host、confine、guard、climodel、journal、i18n、diag、telemetry、term；服务 xbus | openkal、mcpp-index 的库 |
| `luban-os/hal` | openhal 的实现 | 提供者：`host`（列出本机的设备；提供虚拟 display 与剪贴板）、`window`（一个窗口作为 display 与 input，SDL3，三个平台）、`emu`（机器的模拟设备）、以后的 `drm`（物理显示，Linux） | openhal、base |
| `luban-os/luban` | OS 核心 | `os/`（stage-0、service、vm、cli、window、compat）、`host/`（luban、luban-os 应用）、只有 OS 用的规范与 kit（openas 在迁往 openlifa 之前、opensal-wlr、cursor、imkit、tray）、测试、工具、`docs/luban`、`luban:` 子索引 | base、hal；运行与测试时一个已发布的 xlings |
| `luban-os/xdesk` | 桌面 | 规范 openwx（在迁往 openlifa 之前）；包 xdesk-base、xdesk-layout、xdesk-wm、xdesk-core、xdesk-shell、xdesk-wayland、xdesk（会话）；测试、文档、发布 | base、hal |
| `openxlings/xlings` | 包管理 | 不变 | base |

```
 openkal、mcpp-index 的库          openlifa：openhal（以后：opensal、openbus、opencaps、openwx、openas）
              └──────────────┬──────────────┘
                       luban-os/base
              ┌──────────────┼──────────────┐
      openxlings/xlings   luban-os/hal       │
                        ┌─────┴─────┐        │
                  luban-os/luban  luban-os/xdesk
运行时：luban 用已发布的 xlings；一个系统的桌面会话是索引里的 luban:xdesk（或任何 wlroots 系合成器）
```

### 3.2 归属规则

- **base**：被 xlings、luban、xdesk、hal 中两个及以上使用，且不知道"包"、"机器"与"桌面的策略"。主方案 R1 的准入
  规则（"两边都链接"）推广为"两个及以上"；被移出的使用者减到一个时，包随它离开 base。
- **协议族的规范**：最终在 `openlifa`（D41）。openhal 本轮迁出；opensal、openbus、opencaps 在迁出之前放在 base；
  openwx 在迁出之前随它唯一的实现放在 xdesk；openas 已在 openlifa 发布，本仓库的 0.1 随 luban 的迁移改依赖组织的
  版本。
- **实现**：openhal 的实现集中在 `luban-os/hal`，因为它们由 luban（service、vm、cli、host）与 xdesk 两方使用，
  且按平台各有实现，独立成仓库让每个平台的提供者有自己的 CI 与发布。
- **只有一方使用的**留在那一方：opensal-wlr、cursor、imkit、tray 在 luban；xdesk 的包在 xdesk。

### 3.3 命名

按 D44：`luban-os` 下各仓库的模块以 `luban.` 开头——`luban.term`、`luban.telemetry`、`luban.xbus`，
`luban.hal.host`、`luban.hal.window`、`luban.hal.emu`，`luban.xdesk.*`。规范的模块保留规范自己的名字（`openhal`、
`opensal`、`openbus`）。这取代桌面第二部分 §2.0 的"名字不带 luban"：组织的前缀说的是归属，不是对 Luban OS 的依赖；
xdesk 在别的系统上运行时不需要 Luban 的任何部分。openhal §6.7 里写死的产品接口名 `luban.clipboard@1` 改为规范自己的 `openhal.clipboard@0.6`，
不留别名：使用它的只有 Luban OS 与 xdesk，随同一列车改（§6）。

### 3.4 检查

`tools/lint_layer_deps.sh` 的规则按仓库写，拆出后随各仓库走：

| 包 | 可以导入 | 不可以导入 |
|---|---|---|
| base | 标准库、mcpp-index 的库、openlifa 的规范、base 自己 | 其余一切 |
| hal | base、openhal、平台的 C 库（只在绑定模块里） | `luban.os*`、`luban.xdesk*`、`xlings.*` |
| luban | base、hal、luban 自己 | `luban.xdesk.*`、xlings 的领域（经 `Port`，现有规则） |
| xdesk | base、hal、xdesk 自己；只有 xdesk-wayland 可以导入 wlroots 与 wayland | `luban.os*`、`xlings.*`；核心包（base、layout、wm、core、shell）不导入任何适配器与平台的 C 库 |

另加一条：一个包被两个及以上的仓库依赖时必须在 base（或 hal、openlifa）里。

## 4. 桌面的架构

### 4.1 分层

```
              xdesk（会话：一份配置；选择窗口来源与显示）
                  │
   xdesk-shell：界面（面板、启动器、设置、覆盖层）——以后换成 UI 框架
                  │
   xdesk-core：openwx 的平面与工作区（xdesk-layout）、焦点与键位、设置、应用的发现与启动、总线
                  │
   合成：把若干个窗口 surface 合成到 display 上（与平台无关）
          │                                        │
   窗口来源（xdesk-wm）                          设备（openhal，经 hal 的提供者）
   窗口 = 一个 opensal surface + Toplevel           display、input、clipboard、gpu、audio
     · Wayland 适配器（xdesk-wayland，Linux）
     · 远程：Luban 的环境或机器、任何发布窗口的 openbus 节点
     · 宿主原生窗口的适配器（可选，每个平台一个）
     · 以后：用 UI 框架写的原生应用
```

规范不绑定任何合成器：opensal、openwx、openhal 只说 surface、平面与设备；绑定只在实现包里（Wayland 来源、
opensal-wlr 这一类适配器）。xdesk 是这些规范的一个实现，别的合成器按接口接入（外层经 opensal-wlr，内层作为窗口来源）。

**现状与目标。** 现在的 `xdesk-compositor` 还是一个 wlroots 程序：界面的元素（壁纸、面板、标签、小地图、导览）由
xdesk 自己画进缓冲区，叠放、合成、损伤与输出的渲染由 wlroots 的场景图完成（`wlr_scene`，17 个文件），输出后端与
输入也经 wlroots。J6b 到 J6d 把合成与输出收回 xdesk（openhal display），wlroots 收为窗口来源 `xdesk-wayland`；在这
之前，"不用 wlroots"等于替换合成器，之后只是替换一个来源（是否自己实现 Wayland 的服务端，J6d 之后按会话实际用到的
协议评估）。

### 4.2 下边：openhal

桌面画到 openhal 的 display 上、从 openhal 的 input 收输入，剪贴板、GPU、音频同样经 openhal。提供者在 hal：

| display 的种类（openhal §6.1） | 提供者 | 平台 |
|---|---|---|
| window | `luban.hal.window`（SDL3；即现在 `os/window` 里的宿主一侧，抽出后 Luban 的窗口与 xdesk 共用） | Linux、macOS、Windows |
| physical | `luban.hal.drm`（DRM/KMS、libinput、libseat）；macOS、Windows 上是一个全屏窗口 | 后续 checkpoint |
| virtual | 内存里的画面，`luban.hal.host` 提供 | 全部（无头测试） |
| remote | 另一台机器的显示，经 openbus | 全部 |

同一台机器上，提供者链接进 xdesk 的进程（opensal 的 S/L 边界），画面不经拷贝；跨进程、跨机器时经 openbus 的
display 端点（openhal §6.2）。桌面的代码对两者一样。

### 4.3 上边：窗口是 opensal surface

- 一个应用窗口是一个 opensal surface（给它像素、它还回事件），加上窗口的元数据。元数据是 opensal 的新可选接口
  `Toplevel`（opensal 0.8）：标题、应用 id、父窗口、角色（普通、对话框、弹出）、尺寸约束、关闭与激活的请求。
  显示器与窗口说同一个规范。
- xdesk-wm 定义窗口来源的接口：列出窗口、窗口的出现与消失、元数据的变化、放置与尺寸、焦点、关闭；能力按集合查询
  （同 opensal 2.3），不靠试探。
- xdesk 的合成器只做一件事：按 openwx 的平面与 shell 的指示，把窗口 surface 合成到 display 上。它与平台无关
  （pixman 或经 openhal 的 GPU）。
- **合成器的可替换**在两层：外层，整个桌面会话可以换成任何 wlroots 系合成器（opensal-wlr，现状）；内层，xdesk
  里的窗口来源可以替换，合成与界面不变。

### 4.4 窗口来源

| 来源 | 做法 | 平台 | 本轮 |
|---|---|---|---|
| Wayland | `xdesk-wayland`：用 wlroots 作 Wayland 服务端，每个顶层窗口成为一个 surface。与 xdesk 同进程时，wlroots 的缓冲区直接交给合成（不拷贝，性能与现在相同） | Linux | 是（由现在的合成器改成） |
| 远程 | 适配器跑在应用所在的 Linux 系统里（Luban 的环境或机器），窗口经 openbus 送到任何平台上的 xdesk | 全部 | 否（需要共享缓冲区，§5.2） |
| 宿主原生窗口 | macOS（辅助功能、屏幕捕获）、Windows（Win32、图形捕获）。两种模式由适配器声明：放置（宿主合成，xdesk 只摆放窗口；openwx 的缩放与全览按宿主允许的程度降级并说出来）、合成（捕获窗口内容画进平面） | macOS、Windows | 否 |
| UI 框架的原生应用 | 在 xdesk 进程里或经 opensal 提供 surface | 全部 | 否 |

宿主原生窗口属于宿主的窗口系统，不是设备，openhal 不覆盖它们；只有在 xdesk 要管理宿主自己的应用时才需要这类
适配器。

### 4.5 平台

| 平台 | 本轮 | 之后 |
|---|---|---|
| Luban（Linux 根） | Wayland 来源；display 由 Luban 的窗口或机器提供（现状不变） | — |
| Linux，作为另一个桌面里的窗口 | Wayland 来源 + `luban.hal.window` | — |
| Linux，裸机会话 | — | `luban.hal.drm` + `xdesk-session`（由登录管理器启动） |
| macOS、Windows | 核心（base、layout、wm、core、shell）构建并运行测试，窗口来源用测试用的假来源；`luban.hal.window` 可运行 | 宿主原生窗口的适配器；远程来源 |

### 4.6 界面的边界

`xdesk-shell` 是以后换 UI 框架的地方：面板、启动器、设置、覆盖层与它们的绘制（现在的 `xdesk.draw` 与
`shell/`）。`xdesk-core`、`xdesk-layout`、`xdesk-wm`、合成与各来源不依赖它。本轮只切出边界，不改界面与交互：
现有的交互端到端用例（`XdeskInteraction.*`、`LubanOs.Xdesk*`）不变，加上拆分前后同一组场景的画面逐字节
相同（`XDESK-FRAMES-EQ`，经 openhal display 的 `capture`），是这一步的验收。

### 4.7 系统调用从哪里来

桌面与系统里与平台有关的代码分三处，各有归宿：

| 需要什么 | 从哪里来 | 允许系统头文件吗 |
|---|---|---|
| 程序的能力：进程、文件、连接、channel、映射、终端、环境 | openkal 与 `mcpplibs.os` | 否 |
| 设备：显示、输入、GPU、音频、机器的设备 | openhal，实现在 `luban-os/hal` 的提供者 | 只在提供者的按目标单元 |
| 宿主要回答的：身份、所有者、提权、沙箱的后端 | 宿主之门，实现在 `hostdoor-host` | 只在提供者的按目标单元 |
| 一个 C 库（wlroots、FreeType、HarfBuzz、libpng、SDL3） | 它的绑定模块 | 只在绑定模块 |

openkal 是程序的可移植内核接口，不收 ioctl 一级的东西；设备一级的在 openhal 之下。

**`luban.sysio` 的去向。** J1 把桌面与 opensal-wlr 共用的系统层原样移进 base（`luban.sysio`，因为它有两个使用者）。
逐项对照之后，它的大部分已经是 `mcpplibs.os` 的：进程（启动、等待、结束）、环境、管道、读写、在一个目录的名字上
监听与连接（`kal_net_listen_at` 是流式的本地套接字，Wayland 的 `$XDG_RUNTIME_DIR/wayland-0` 正是这个形状）、打开
文件与设备。缺的几处放进 openkal 的通信模型里看。

**通信的模型。** openkal 不定义总线与调用（那是 openbus），它给的是传输，传输由四个彼此独立的性质描述：

| 性质 | 取值 |
|---|---|
| 边界 | 消息（收到的是整条）；流（字节，边界由协议自己定） |
| handle | 不带；带（流、目录、文件、channel，以及下面的共享内存） |
| 格式 | openkal 自己的（两端都是 openkal 的程序，实现可以加头、按自己的方式转交 handle）；对端的（一个外部协议，字节原样，handle 按宿主的约定） |
| 到达 | 一对（交给启动的程序）；目录里的一个名字；地址与端口 |

已有的落在这张表上：`channel` 是"消息、带 handle、openkal 的格式"，在三个平台都有（Linux、macOS 用描述符传递，
Windows 用命名管道加 `DuplicateHandle`，这正是 Windows 上的"模拟"）；`openkal.net` 是"流、不带 handle、对端的格式"
（TCP，或目录里一个名字上的本地套接字）；`openkal.datagram` 是"消息、不带、对端的"。性能的部分不靠传输本身：大块的
数据放在共享内存里，传的只是它的 handle 与一条短消息（opensal 的 region、xbus 的"区域就地"已经这样做）；同时等几个
来源按 openkal 的设计用任务与限时（它的 §6.3 与 §11 的第 4 项），不是缺口。在这之上，通用的机制加自己的协议是
openbus（命名、调用、主题、带额度的流、就地的区域），领域的协议（opensal.wire、openhal、openwx）走 channel 或总线。

缺的是表里的两格与一个出口：

| 缺口 | 为什么现有的不够 | 补在哪里 |
|---|---|---|
| "流、带 handle、对端的格式" | channel 是 openkal 的格式（Linux 上 `SOCK_SEQPACKET`，每条消息前有 handle 的个数与种类），连不上一个流式的外部协议。我们自己说的外部协议里要它的：Wayland（opensal-wlr 在静态的 guest 里、xdesk-app 自己说 Wayland），以及以后不经 C 库直接说的 D-Bus（例如 logind 的 `TakeDevice` 经 D-Bus 交来一个设备的描述符，没有 root 的 DRM 会话要它）。经 C 库（libwayland、libpipewire、libdbus）说的不需要它，那是绑定模块里 C 库自己的事 | openkal 0.27 收敛的第一步（D62）：net 的连接与 channel 收成一套传输 `openkal.conn`（`kal_conn_*`；datagram 无连接，仍是自己的接口），形状（消息与否、带不带 handle）是打开时的标识，"流、带 handle、对端的格式"是 `KAL_CONN_HANDLES` 这一种形状。Linux、macOS 是宿主的描述符传递；Windows 不提供这一种组合：那里没有一个外部协议在流上按这种约定传 handle，模拟出来的格式没有对端会说；两端都是 openkal 的程序时，带 handle 的消息组合在 Windows 上照样有（U8） |
| 共享内存作为一种 handle | `openkal.map` 只映射文件。用运行目录里的文件组合出来可以，但要一个可写的目录、在 Windows 上不是页文件支持的内存 | openkal 0.27（D62）：不加函数，`kal_fs_open` 加标识 `ANONYMOUS`：一个没有名字的文件（Linux `memfd`，macOS `shm_open` 后删去名字，Windows 删除即关闭的临时文件），截断、映射用已有的操作；作为文件由传输携带（U8） |
| 一个 C 库自己的事件循环要一个描述符（wlroots 的 `wl_event_loop_add_fd`） | 合成器把六个来源挂在 wlroots 的循环上：control 的监听者与连接、displays 的监听者与连接、`Server::post` 的唤醒管道、剪贴板的传输管道 | 不由下层补（D63）：control 与 displays 是 xdesk 自己的协议，改为 `mcpplibs.os` 的任务，解出的请求经 `Server::post` 交给合成器；唤醒管道与剪贴板管道是说 Wayland 的一部分（libwayland 的循环只能由描述符唤醒，`wlr_data_source_send` 把管道交给客户端），留在 Wayland 的绑定模块里。openkal 与 `mcpplibs.os` 都不交出原生值 |

音频不需要第一格：openhal 的音频提供者在 Linux 上经 libpipewire 或 ALSA（绑定模块），在 macOS、Windows 经它们自己的
接口；只有不经 libpipewire、自己说 PipeWire 的协议时才用到它。xdesk-app 与 opensal-wlr 的几处 `poll` 改成每个来源
一个任务、一个队列（M7 的会话监督者的做法），只等一个来源时用限时读；合成器里同样，自己的协议由任务读，
经 `Server::post` 进入 wlroots 的循环，原生的描述符只在 Wayland 的绑定模块里（D63）。

这些补上之后 `luban.sysio` 删除，xdesk 与 opensal-wlr 直接用 `mcpplibs.os`（J1b）；base 不留一层自己的系统调用。
自己的协议（opensal.wire 的 displays、xdesk 的 control、xbus）只传字节，不等这几处，改用 `ipc` 或 channel 即可。

## 5. 规范的变化

### 5.1 本轮

| 规范 | 变化 | 版本 |
|---|---|---|
| openhal | 迁到 `openlifa/openhal`（移走不是复制，D41）；§6.7 的接口名改为规范自己的 `openhal.clipboard`；同一个版本按补充二 §8 改结构（模型、设备类、资源接口、机器剖面、授予、一致性与生成） | 0.6（取代 0.5 的编码与名字，不留别名，补充二 §9） |
| opensal | 可选接口 `Toplevel`（§4.3）；一致性用例 | 0.8（只加可选接口，已有的实现不受影响） |
| openwx | 不变，随 xdesk | 0.2 |

### 5.2 后续

- **共享缓冲区**：openhal §11.4 与 opensal 都还没定下双方映射的内存怎样共享（Linux 上是 dmabuf；HAL 视角里是总线的
  共享内存）。远程窗口与物理显示之前必须定下；同进程的路径不受影响。
- openhal 第二部分（机器的规格与执行环境）与第一、三部分（设备）的使用者不同，是否分成两个规范，在它迁到 openlifa
  之后、第二部分稳定时再定。

## 6. 兼容与无感升级

- 已发布的系统与索引：`luban:xdesk`、`xim:xdesk` 的包名、会话文件（`xdesk-classic.desktop`、
  `xdesk-canvas.desktop`）、配置路径不变；拆仓库只改构建与发布的来源。
- 设备与总线上的接口（openhal 的编码、`luban.clipboard@1`）：使用它们的只有 Luban OS 自己的部分（宿主的窗口、机器
  里的 guest、xdesk），它们随同一列车一起改，所以不留兼容的编码与别名；一个已发布的 guest 与新的宿主不互通，升级到
  同一列车的版本即可。
- 模块改名（D44）只在源码里，不进任何落盘的格式。
- 用户的 xdesk 设置与键位文件不动；改名的只有代码里的模块。

## 7. 测试与 CI

| 仓库 | CI |
|---|---|
| base | Linux、macOS、Windows：单元与一致性；`openkal` 镜像目标构建 |
| hal | 三个平台：提供者的一致性（openhal 的套件）；`window` 提供者的无头运行（隐藏窗口） |
| xdesk | 三个平台：核心的单元测试（假窗口来源）；Linux：Wayland 来源的端到端，经 `luban.hal.window`（隐藏窗口）与虚拟 display；现有的交互用例与 `XDESK-FRAMES-EQ` |
| luban | 现有的 Linux、macOS、Windows 线与 luban-fresh；桌面场景用 xdesk 的发布制品或 git 提交 |

需求台账随仓库走（D43）：新增的需求 `XDESK-CORE-PORTABLE`（核心在三个平台构建并通过）、`XDESK-NESTED`（在一个窗口
display 上运行并显示一个 Wayland 应用）、`HAL-WINDOW-DISPLAY`（窗口提供者满足 openhal §6 的 display 与 input）、
`OPENSAL-TOPLEVEL`（`Toplevel` 的一致性）、`LAYER-REPO-RULES`（§3.4 的检查）、`XDESK-FRAMES-EQ`（拆分前后固定场景的
画面逐字节相同；拆分完成后它成为画面的回归基线）。

## 8. 决定

| 编号 | 决定 | 排除的做法 | 状态 |
|---|---|---|---|
| D45 | `luban-os` 下四个代码仓库：base、luban、xdesk、hal；修订主方案 §13.1 的"两个新代码仓库"与 D42 的仓库部分 | xdesk 留在 luban；openhal 的实现留在 luban | 采纳 |
| D46 | 归属规则（§3.2）：两个及以上的使用者进 base；协议族的规范最终在 openlifa，迁出前 opensal、openbus 在 base，openwx 在 xdesk | 以规范单独成一个仓库；把只有一方用的放进 base | 采纳 |
| D47 | openhal 的规范迁到 `openlifa/openhal`（本轮）；实现集中在 `luban-os/hal` | 规范与实现同仓；实现分散在 luban 与 xdesk | 采纳 |
| D48 | 桌面的两条边界：下边 openhal，上边窗口是 opensal surface 加 `Toplevel`；合成器只合成 surface，Wayland 是窗口来源的适配器 | 只在 xdesk 内部抽一个窗口接口而 Wayland 仍是核心；每个平台一个合成器 | 采纳 |
| D49 | 窗口显示提供者 `luban.hal.window` 与嵌套运行在本轮 | 放到以后 | 采纳 |
| D50 | 宿主原生窗口的适配器支持放置与合成两种模式，由适配器声明，缺省放置 | 只做一种 | 采纳 |
| D51 | 实现仓库名 `luban-os/hal`，模块 `luban.hal.*` | `openhal-impl`、`openhal-providers` | 采纳 |
| D52 | 程序的系统调用只经 openkal 与 `mcpplibs.os`；openkal 的通信是四个性质描述的传输（§4.7），缺的两格由 openkal 0.27 的收敛给出（D62）；`luban.sysio` 在 J1b 删除 | 系统层留在 base 的一个 kit 里；Wayland 的两处改链接 libwayland（静态的 guest 多带一个 C 库，D-Bus、PipeWire 各自再解决一次） | 采纳 |
| D62 | openkal 先收敛再扩展：通用的动词，差别用种类与标识表达，只合并语义相同的（openkal §3.4），删去被替换的名字、不留兼容。第一步（0.27）：handle 的释放 `kal_close`、接口级属性 `kal_props`、一套传输 `openkal.conn`（`kal_conn_*`）、取流 `kal_stream_of`、匿名文件的标识；第二步：期限与完成队列（等待的模型）。每个不兼容的版本带子设计、迁移说明与机器可读的迁移表 | 每次需要一项能力就追加一个接口或一组操作（`openkal.convey`、`kal_map_shared` 的草稿即此） | 采纳 |
| D63 | 下层不为一个 C 库的事件循环交出原生值：xdesk 自己的协议（control、displays）由 `mcpplibs.os` 的任务读，经 `Server::post` 进入合成器的循环；只有说 Wayland 本身需要的描述符（循环的唤醒、剪贴板的传输管道）留在 Wayland 的绑定模块。wlroots 适配 xdesk，不是反过来 | openkal 加 `kal_native_of`、`mcpplibs.os` 加 `native_handle()`（为一种用法永久扩大规范，15 个实现随之）；`mcpplibs.os` 按各实现的编码解出描述符（拿不到实现的代号表，失效的句柄会解成别的描述符，违反 openkal 条款 7.2）；绑定模块保留自己的套接字与读写（control、displays 各写两份） | 采纳 |
| D64 | 程序的环境是它启动时的参数：openkal 记下启动时的那份，`mcpplibs.os` 读它，不说明环境的启动把它传下去。进程内的配置一律经参数（`wlr::Region` 是例子）；`set_env_variable` 只改 xlings 启动的程序与进程内的 C 库收到的环境，由 `xlings.platform` 持有；用 `xlings.platform` 的程序里每一次启动都说明环境（经 platform、`with_live_environment` 或 `clear_env`，lint `lint_started_env`）；kit 不改环境，替调用者启动的程序以参数接环境（`hostdoor::start`） | `mcpplibs.os` 提供可写的环境（与 openkal 和 os 自己"启动参数不变"的定义相反）；库从进程环境读配置 | 采纳 |
| D65 | `modules/` 只放 xlings 自己的：`home`、`runtime`、`i18n`（xlings 的词）、`ui`。其余是过渡：`platform` 由 `mcpplibs.os` 与宿主之门取代（X2a、X2b），`libs` 由 mcpp-index 的库取代，`subos`、`confine` 进 base 的 kit 与 `luban/env`（X3d），`carrier` 与 `image`（磁盘与光盘镜像的写出）随机器归 Luban（X3e）：X3b 之后 xlings 不再写磁盘镜像，它只有一个使用者，不进 base | `image` 先进 base 再进 Luban（移动两次）；`modules/` 作为两者共用的层 | 采纳 |
| D66 | 等待的模型（openkal 0.27 设计 §6）作为 openkal 0.27.1 的可选接口 `openkal.event` 给出：一个完成队列，对连接、监听者、流与进程的等待都适用；条款 8 允许补丁版本增加可选接口，0.27.0 先按现状发布。`mcpplibs.os` 在它之上给出一个等待多个来源的循环，`opensal-wlr` 与合成器的"每个来源一个读线程"改用它 | 交出原生值（D63 已排除）；推迟到 0.28；把 0.27.0 的发布拖到它完成 | 采纳 |

## 9. 风险与待核对

| 编号 | 风险 | 处理 |
|---|---|---|
| Q1 | 合成器（12,397 行）改成"合成 surface + Wayland 来源"，改动最大 | 只拆不改：先把输出换成 openhal display，再把 wlroots 收进来源；每一步交互用例不变、`XDESK-FRAMES-EQ` 通过 |
| Q2 | Wayland 来源与合成之间若经 opensal 的值传递，每帧多一次拷贝 | 同进程走 S/L 边界，传缓冲区的引用；在 CI 的基准用例里量一次帧的时间，与拆分前比较 |
| Q3 | 四个仓库加 openlifa，跨仓库的改动变多 | 拆出前后都按 git 加提交交叉验证（主方案 §13.5）；规范稳定后改依赖发布版本 |
| Q4 | openlifa 的迁移需要组织的权限与章程流程 | openhal 按 openas 已走过的形状迁；迁出前 luban 与 hal 依赖本仓库里的那一份，迁出是一次依赖行的改变 |
| Q5 | 宿主原生窗口在 macOS、Windows 上要系统权限 | 不在本轮；适配器的设计单独成文 |
| Q6 | base 收下 opensal、openbus、xbus 等之后变大，xlings 会不会因此多依赖 | base 里每个包是独立的 mcpp 包，xlings 只拉取它声明的那些；准入规则（两个及以上的使用者）防止 base 变成杂物间 |
| V30 | 待核对：`luban.hal.window` 在 macOS、Windows 的 CI 上能否以隐藏窗口运行 | 本轮的 hal CI 回答 |
| V31 | 待核对：wlroots 0.20 的缓冲区能否不经拷贝交给与平台无关的合成（pixman 与 GLES 两种渲染器） | J6a 回答 |

## 10. 多角度检查

| 角度 | 问题 | 回答 |
|---|---|---|
| 架构 | 依赖是不是一棵树 | 是：base 下面是 openlifa 与 mcpp 生态；hal 在 base 上；luban、xdesk 在 hal 上；xlings 在 base 上；产品之间没有构建依赖 |
| 架构 | 平台无关落在哪里 | 下边 openhal、上边 opensal；与平台有关的只在 hal 的提供者与 xdesk 的来源适配器里，由 §3.4 检查 |
| 稳定性 | 拆分会不会改变行为 | 只拆不改；交互用例、拆分前后画面逐字节相同、Luban 的全部测试作为验收 |
| 优雅简洁 | 有没有多出的层或进程 | 显示器与窗口用同一个规范；同进程不经线协议；提供者只有 hal 一处 |
| 用户体验 | 用户看到什么变化 | 本轮没有：会话、配置、键位不变；新增的是在另一个桌面里以窗口运行 xdesk |
| 兼容性 | 已发布的部分 | 包名、会话、配置不变；设备接口只有 Luban OS 自己在用，随同一列车改，不留别名 |
| 跨平台 | 是检查出来的吗 | 核心在三个平台的 CI 上构建并测试；hal 的窗口提供者在三个平台运行 |
| 一致性 | 与主方案、D41、D42、D44 是否一致 | D45 修订主方案 §13.1 的仓库数，理由是 §1.2 的依赖与 §1.3 的抽象；规范归 openlifa 同 D41；命名同 D44 |
| 无感升级 | 用户需要做什么 | 不需要；索引里的包与路径不变 |


## 11. 实施计划与任务依赖

编号 J，避开主方案已用的 L（luban 的导出）与 K（机器）。本方案的任务挂在主方案的两个导出点上（§26.3）：导出点一
（B0）之前 base 收下它新增的包；导出点二（L0）与 luban 一起导出 xdesk 与 hal。

### 11.1 两条安排

- **导出只等边界，不等重构。** 一个仓库能导出，要的是边界清楚：没有反向依赖（J1），共用的在 base（J2），它自己的
  内容齐了（J3、J4）。xdesk 内部的结构（J6）不是导出的条件；合成器的重构在 xdesk 自己的拆分分支上进行。合成器的
  重构是本方案最大的风险（Q1），让它挡在导出点二之前，就是让它挡在主方案的关键路径上。这与主方案 D18 一致：导出
  发生在重排的中途，导出之后的改动是新仓库分支上的 commit。
- **跨仓库的移动在导出之前做。** J4 把 Luban 窗口里 SDL3 的一侧移到 hal：导出之前它是一棵树里的一个 commit；导出
  之后是两个仓库的分支各一个 commit，还要带历史追加（主方案 §26.3）。所以 J4 在导出点二之前，J6 在之后。

### 11.2 任务表

| 任务 | 内容 | 依赖 | 在哪条分支 | 验收 |
|---|---|---|---|---|
| J0 | 本方案；主方案追加"补充一"，§13.1 注明修订 | — | xlings | 已定（2026-12-13） |
| J1 | 断开反向依赖：`xdesk.term`、`xdesk.os` 各有两个使用者，原样移进 base（`luban.term`、`luban.sysio`）；`lint_layer_deps` 加"luban 不导入 `xdesk.*`"（xdesk 的测试除外）；头文件的两个 lint 覆盖 base | J0 | xlings（`base/`、`luban/` 目录） | 完成（`22febceb`）：构建与 Luban 的全部单元测试不变；lint 通过 |
| U8 | openkal 0.27 第一步收敛（D62）：子设计、迁移说明 `docs/migration/0.27.md` 与迁移表 `docs/migration/0.27.toml`；规范、头文件、模块、一致性用例；openkal-linux、-macos、-windows、-emscripten 与 dos 的实现，openkal-musl、openkal-image、openkal-platform 随之；发布与索引 | D52 | `mcpplibs/openkal` 与各实现、使用方 | 一致性套件在每个实现上通过；`check-surface` 按迁移表确认旧名字不再出现 |
| U9 | `mcpplibs.os` 改用 0.27：传输、匿名文件与映射、整份环境；带句柄的连接带文件，也带管道的一端（Wayland 的数据传输，0.27 第 7.22 条）（不加 `native_handle()`，D63） | U8 | `mcpplibs/os` | 发布并进两个索引；xlings 的全量测试不变 |
| J1b | xdesk 与 opensal-wlr 改用 `mcpplibs.os`；`poll` 改为每个来源一个任务或限时读（openkal 0.27.1 之后改为一个 `os::event::queue`：桥在自己的循环线程上跑它，合成器用一个读者线程跑它，见 openkal 的 event 设计 V8）；自己的协议改用 `ipc`，合成器里经 `Server::post` 进入循环；Wayland 需要的两个管道留在 Wayland 的绑定模块；删除 `luban.sysio`（D63） | U9 | xlings（导出点一之后则在 base 与 luban 的分支） | 完成：交互用例（`XdeskInteraction.*`、`LubanOs.Xdesk*`）与 opensal-wlr 的用例不变；opensal-wlr 的 Wayland 连接是带句柄的 `ipc` 连接，窗口的流是 `mcpplibs.os` 的流（调用方放在标准输入输出）；base 里带系统头文件的只有宿主之门的提供者 |
| J2 | 归位：opensal、openbus（规范）、xbus（服务）、telemetry 进 `base/`，模块按 D44 命名，旧模块名不留；openwx 随 xdesk；§3.4 的表写进 `lint_layer_deps`（`LAYER-REPO-RULES`） | J1 | xlings | 完成：`luban.telemetry`、`luban.xbus.*`；`lint_layer_deps` 查 base 只依赖规范与自己、两个仓库共用的在 base；全部 lint 与 Luban 的单元测试通过 |
| J3 | openhal 的规范迁到 `openlifa/openhal` 0.6：`SPEC.md`、类型模块、一致性套件；`openhal.clipboard@0.6`（不留别名）；本仓库删除副本，改按 git 加提交依赖它 | J0；组织的权限（Q4） | `openlifa/openhal`（新）、xlings | 一致性套件在组织的仓库通过；本仓库没有 openhal 的副本 |
| J4 | hal 成形（导出前的位置 `luban/hal/`）：`openhal-host`、`openhal-emu` 移入，改名 `luban.hal.host`、`luban.hal.emu`；从 `os/window` 抽出 `luban.hal.window`（SDL3 的一侧：窗口作为 display 与 input）；`luban.hal.host` 提供虚拟 display；Luban 的窗口改用 `luban.hal.window` | J2；J3 不是前提（迁出之前用本仓库的那一份，迁出是一次依赖行的改变） | xlings | `HAL-WINDOW-DISPLAY`；Luban 窗口的现有用例不变；V30 在三个平台有结论 |
| J5 | opensal 0.8：可选接口 `Toplevel` 与一致性用例 | J2；导出点一之后是 base 分支上的 commit | base | `OPENSAL-TOPLEVEL` |
| J8 | 导出 xdesk 与 hal：与 L0 同一个 checkpoint，`tools/split/export.sh` 带历史导出到 `luban-os/xdesk`、`luban-os/hal` 的拆分分支；各自的清单、lint 与 CI（三个平台构建并跑现有的测试）；luban 改按 git 加分支依赖 hal，桌面场景取 xdesk 分支的产物；xlings 分支删除这两部分（随 X6b） | J1 到 J4；导出点二的条件（X3b、X3c、X3e、X3f）；T0 | xdesk、hal（新）、luban、xlings | 两个新仓库的 CI 通过；luban 分支全量通过 |
| J6a | 合成器重构前的两件事：V31 的实测（wlroots 0.20 的缓冲区能否不经拷贝交给与平台无关的合成，pixman 与 GLES 各一次）；`XDESK-FRAMES-EQ` 记下拆分前固定场景的画面 | J8 | xdesk | V31 有结论；为否时回到本方案 §4.4 与 Q2 重新评估同进程的前提，再开始 J6b |
| J6b | 输出改为 openhal display：经 `luban.hal.window`（嵌套）与 `luban.hal.host` 的虚拟 display；wlroots 的输出后端退出合成的路径 | J6a、J4 | xdesk | 交互用例不变；`XDESK-FRAMES-EQ` |
| J6c | 切出 `xdesk-wm`、`xdesk-core`、`xdesk-shell`：核心包不导入任何适配器与平台的 C 库（§3.4 的 lint） | J6b | xdesk | 同上；核心包在三个平台构建并通过单元测试（假窗口来源），`XDESK-CORE-PORTABLE` |
| J6d | 现在的 wlroots 部分收成窗口来源 `xdesk-wayland`：每个 Wayland 窗口是一个 opensal surface 加 `Toplevel`，同进程传缓冲区的引用 | J6c、J5 | xdesk | 交互用例不变；`XDESK-FRAMES-EQ`；帧时间的基准与拆分前比较（Q2） |
| J6e | 嵌套运行：xdesk 在另一个桌面里以一个窗口运行并显示一个 Wayland 应用 | J6d | xdesk | `XDESK-NESTED` |
| J7 | CI 的终态：xdesk 核心三个平台的线；hal 的 `window` 提供者三个平台无头运行；luban 的桌面场景改用 xdesk 分支的产物；三个仓库各自的 `LAYER-REPO-RULES` | J6e | xdesk、hal、luban | 全部通过；主方案闸 G2 的条件之一 |
| 后续 | 共享缓冲区（§5.2）→ 远程来源；`luban.hal.drm` 与 `xdesk-session`；宿主原生窗口的适配器（D50）；UI 框架替换 `xdesk-shell` | J7 | 各自的设计 | — |

### 11.3 依赖与关键路径

```mermaid
flowchart LR
  J0 --> J1 --> J2 --> EP1{{导出点一 B0}}
  J0 --> J3
  J2 --> J4
  EP1 --> J5
  J1 & J2 & J3 & J4 --> J8
  EP2{{导出点二的条件 X3b X3c X3e X3f}} --> J8
  J8 --> J6a --> J6b --> J6c --> J6d --> J6e --> J7 --> G2{主方案 G2}
  J4 --> J6b
  J5 --> J6d
```

- **挂在主方案关键路径上的只有 J1、J2**：它们在导出点一之前，与 X2c、X2d、X3d 同时进行，工作量是移动与改名。
- **J3、J4、J5 不在关键路径上**：它们在导出点一与导出点二之间，与主方案的波次 2（X3a 到 X3f）同时进行；J3 需要
  组织的权限，迟了也只推迟一次依赖行的改变，不挡 J4。
- **导出点二之后，桌面的线（J6a 到 J7）与主方案的三条线（X3g 到 X3i、X4、X5）以及机器的线同时进行，在 G2 汇合。**
  它很可能是这几条里最长的一条（合成器 12,397 行）；J6a 的结论出来时估计它的长度，长于 X5 的那条时它成为关键路径，
  在那个 checkpoint 写进主方案 §26.6。
