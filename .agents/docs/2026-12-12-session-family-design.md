# 会话族改为启动程序、单元与通道（M7 / X3d 的进程族部分）

| 项 | 值 |
|---|---|
| 状态 | 实施中：S1、S2a、S3a、C1、S2b、S2c、S5、S3b、S4、S3c、S6、U-S2 完成（镜像的拒绝由 37 个降到 10 个；会话的连接是通道，没有描述符号码） |
| 上位设计 | `2026-12-11-ecosystem-reference-architecture-design.md` §4.4（D37、D39）、§6.1（D40）、§8（D36）、§10.2（M7）；`2026-12-12-host-door-design.md` |
| 完成的标志 | `x86_64-openkal` 的 xlings 镜像通过 `okld check`（今天拒绝 37 个名字）；钩子的隔离不弱于今天（现有 e2e）；三个系统的 CI 一次 |

## 1. 问题

xlings 的镜像今天链接完整，封装时 `okld check` 拒绝 37 个名字：它们都是 `xlings.platform` 里只在宿主单元定义、镜像
单元没有的进程族原语。按用处分五组：

| 组 | 名字 | 调用方（xlings 镜像内） | 今天的做法 |
|---|---|---|---|
| 钩子的工作进程 | `worker::Process`、`exchange`、`send`、`receive`、`OutputCapture`、`prepare_log`、`read_log` 等 12 个 | `src/core/xim/lua_boundary.cpp` | 复制自身或启动工作进程，自定义的帧经管道往返 |
| 启动与结束 | `fork_process`、`exec_program`、`new_session`、`redirect_stdio`、`close_fds`、`open_null`、`open_for_append`、`wait_process`、`reset_signals`、`send_signal`、`send_signal_group`、`sig::*` | `modules/subos/src/session/session.cpp`、`views/root/root_check.cpp`、`src/core/subos/run.cpp`、`root_upgrade.cpp` | POSIX 的 fork 加 exec，按信号结束进程组 |
| 会话的连接 | `unix_connect`、`send_message`、`receive_message`、`poll_fds` | `session/session.cpp`、`session/broker.cpp`、`sandbox/network.cpp` | 本地 socket 加描述符（`SCM_RIGHTS`），poll 多个描述符 |
| 终端 | `make_terminal_raw`、`restore_terminal`、`is_terminal` | `session/session.cpp`、`session/broker.cpp` | termios |
| 其余 | `user_ids`、`open_for_read`、`last_error`、`error_text` | init、doctor、sandbox、clipboard、session | 系统调用与 errno |

## 2. 替换

每组换成 openkal 0.26.3 与 mcpplibs.os 0.4.11 已有的东西，不新增原语：

- **启动与结束 → `os::process` 与单元**：`spawn_options` 的 `own_unit`、`foreground`、`no_terminal`、
  `bound_lifetime`、`input_channel`，`kill`、`terminate`、`end_unit`、`wait`；"自己的会话"是没有控制终端的启动；
  请求结束是对单元的操作，不再路由信号（D36）；程序自己的结束经 `interrupt::token()`。
  启动没有"复制之后、执行之前"的一步，也不给程序写描述符号码（SF7）：今天在这一步建网络命名空间、让 pasta
  接上的（net=nat），改为一个启动的程序（`xlings __netns`）建并持有用户与网络命名空间、在里面启动沙箱后端；
  沙箱里的程序在通道上说"到了"，宿主一侧接上 pasta 后说"走"。bwrap 自己建的用户命名空间 pasta 进不去（切换
  命名空间时 EPERM，本机与 CI 上都实测到），所以 nat 时 bwrap 不带 `--unshare-net`，在持有者的命名空间里运行。
- **会话的连接 → 通道**：监督者以 `channel::listener::listen(run_dir, "broker")` 等待加入者，加入者
  `endpoint::connect`；终端的三个流与沙箱后端要继承的描述符作为句柄放在消息里（D39）。多个端点今天一个端点一个
  线程（事件循环是 openkal 的候选缺口，三个使用者齐了再准入）。
- **钩子的工作进程 → 受限启动加通道**：工作进程不只是一个进程——它在沙箱里启动（bwrap、带 pasta 与网关的网络
  命名空间、seccomp 的追踪通道），今天把描述符号码写在它的命令行上。改为：
  - 本机构建：`confine` 的 kit（X3d）照今天组装沙箱，以 `spawn_options::input_channel` 启动工作进程，工作进程在沙箱
    里以 `endpoint::from_input()` 取得通道（bwrap 原样传下标准输入）；请求与回答一条消息一个；描述符号码的约定删去。
  - 镜像：宿主之门的动词 `confine_start`（意图：读写的目录、网络、追踪、作业）由门的原生进程组装同一个沙箱、启动
    工作进程，回答里带工作进程那条通道的一端（通道的消息可以携带通道）；镜像此后直接与工作进程交换，门做监督者
    （网络的中继、追踪的审计在门里跑）。宿主之门的回答因此要能带句柄（`Answer` 加 `channels`、`streams`）。
  - 输出的捕获用进程的输出流，日志照旧写文件。
- **终端 → `mcpplibs.os` 的 `terminal::raw_mode`**（openkal 的 `kal_terminal_set_mode`，每个目标都有，镜像也有）：
  原始模式与恢复是终端的模式，不需要宿主之门的动词。缺一个位置：中继另一个终端的输出（会话把命令自己终端上的字节
  原样转来）要求本终端不改写写出的内容——今天的 `cfmakeraw` 关掉了输出处理（OPOST）；openkal 的模式只有
  行编辑、回显、控制键、输入改写与控制序列五个位置，没有"写出的内容不被改写"。全屏程序以单独的 `\n` 表示下移
  一行，留着输出处理它就变成回车加换行，画面错乱。补法照 openkal 的条款 8：一个可拒绝的位置
  （`KAL_TERM_PASS_OUTPUT`，各实现回答或拒绝），`mcpplibs.os` 的 `raw_options` 加 `pass_output`。这九处
  （broker 一处、session 三处、Luban 的 vm 四处与 cli 一处）都改为 `raw_mode`（S5：openkal 0.26.4、`mcpplibs.os`
  0.4.12）；中继的八处要 `pass_output`，Luban 的 cli 不中继，不要它。附着的会话在开始前以 `kept_mode` 记下调用者
  终端的模式，会话无论怎样结束都放回原样；`make_terminal_raw`、`terminal_state`、`restore_terminal` 删去。
- **其余**：`user_ids` 改为宿主之门的 `identity`；`open_*`、`last_error`、`error_text` 改为 `mcpplibs.os` 的文件与错误。

宿主一侧必须由原生程序做的（bwrap、seccomp、命名空间、按描述符号码传给外部工具的参数）在镜像里由宿主之门的
进程承担（D40）：门做监督者，加入者经按名字到达的通道连接它。

## 2a. 监督者的结构（S3b、S4）

今天的监督者是一个单线程的循环，在一组描述符上等：加入者的套接字、session-init 的控制套接字、经 broker 进来的
调用者、追踪的监听者、信号的描述符（SIGCHLD 与转来的 SIGTERM、SIGHUP）、代理的中继。换成单元与通道以后没有
"在一组描述符上等"这件事：

- **一个端点一个线程，事件进一条队列**：每个通道（加入者、session-init、每个 broker 的调用者）由自己的线程接收，
  把消息作为事件放进监督者的队列；监督者的线程按序处理，状态只有它改。沙箱结束是单元的等待在自己的线程里完成后
  放进来的事件；请求结束（D36）经停止字，也是一个事件。不再有 signalfd。
- **会合**：加入者与 broker 的调用者经 `channel::listener::listen(run_dir, name)` 到达；broker 的名字在沙箱里绑到
  `/run/xlings/`。消息是 JSON，终端的三个流与要交出的句柄在消息里。
- **兼容（无感升级）**：一个会话的监督者可以比它里面的 xlings 旧（`self update` 之后，会话仍在跑）。新的通道用新的
  名字；客户端先连新名字，没有人在听时说旧的协议（本地套接字），标 `COMPAT: 2027.4`；镜像里没有旧的监督者，
  这条只在本机构建里。
- **本程序的三个流作为句柄**：broker 的调用者与加入者把自己的标准输入、输出、错误放进消息。openkal 的
  `kal_stdin` 等就是句柄，发送不改变它的归属；`mcpplibs.os` 的 `channel::stream` 却拥有它包着的句柄、析构时关闭，
  没有借用的形态——缺 `channel::stream::standard(which)`（不关闭的视图）。与 S5 的输出位置合成一次上游的发布：
  openkal 0.26.4（`KAL_TERM_PASS_OUTPUT`，可拒绝）、`mcpplibs.os` 0.4.12（`raw_options::pass_output`、标准流的视图），
  走 openkal 发布的同一条路（实现、镜像的绑定、平台组、索引）。
- **伪终端**：加入的命令与 broker 的命令在一个新开的伪终端上运行、中继到调用者的终端，这要 openhal 的终端设备
  （H1）；在它之前这一处保留今天的做法，是镜像里剩下的名字之一，由 H1 收口。
- **session-init 的输入是通道**：C1 把通道放在被启动程序的输入上，调用者的输入因此不再是 session-init 的
  标准输入，而是"走"里带来的一个流；主命令与不在终端上的加入命令以收到的流为输入启动。终端的原始模式不在
  session-init 里设：附着的监督者就是调用者，它在开始前以 `kept_mode` 记下终端，主命令在终端上时进入
  `raw_mode`（`pass_output`），结束时放回。session-init 只问收到的流是不是终端、取它的窗口大小（伪终端的一步，
  随 H1）。
- **上游的第二步（U-S2，`mcpplibs.os` 0.4.13）**：`spawn_options` 的 `in_stream`、`out_stream`、`err_stream`——
  以手里的流（经通道收到的调用者的终端或管道）为被启动程序的三个流，归属不变；`process::wait` 分片等待、片间
  放开，另一线程的 `terminate`、`kill` 不再等它要求的那个结束（今天的 `wait` 持锁等待，结束的请求要等程序自己
  结束——与"等待在自己的线程、请求来自队列"相冲突）。openkal 不变。

- **落实（S3b、S4）**：监督者（`supervisor.cpp`）经 C1 启动沙箱，"走"里带调用者的输入与代理的桥；它在运行目录
  听名字 `session`（加入者）与 `broker`（broker 的调用者，bwrap 把它绑到 `/run/xlings/broker`），每个端点一个线程、
  沙箱的结束、brokered 命令的结束、审计的监听与代理的中继各一个线程，事件进一条队列（`xlings.subos.session.wire`
  的 `Queue`）。session-init（`init.cpp`）经 `arrive()` 取得通道与带来的流，主命令与不在终端上的加入命令以
  收到的流启动、各在自己的单元里（0.4.13），在终端上的命令仍是伪终端加复制（H1 收口）；终端注入的过滤器由它
  自己装（`platform::seccomp::install`），bwrap 不再拿 `--seccomp <fd>`；net=nat 由持有者 `xlings __netns`（只有一个线程时
  `unshare`，再启动后端）建命名空间，pasta 经 kit 从它的第一个子进程接上（与钩子的工作进程同一条路）。加入者的结束请求是一条消息（`end`），session-init 对单元做 `terminate`；
  监督者与 session-init 对信号是"接住再放下"，不再 `SIG_IGN`——被忽略的信号在每个启动的程序里仍被忽略。
- **兼容（COMPAT: 2027.4）**：客户端在新名字上没人听时说旧的协议——`session.cpp` 的 `compat`（`exec.sock` 的
  加入、停止、发现）与 `broker.cpp` 的 `forward_compat`（`broker.sock`：旧的监督者，及机器的代理）。机器的
  guest 代理仍在 `/run/xlings/broker.sock` 上说旧协议；COMPAT 到期之前它要改为通道（Luban 的 vm，CI 暂停中）。
- **脱离终端的监督者（S3c）**：`host` 不再两次复制，而是启动 `xlings __session-supervise`——没有控制终端
  （`no_terminal`），输出是实例的 `session.log`，输入处是一条通道；启动它的命令在通道上交出 Launch 与 Info
  （`session::to_json(Launch)`，策略按 `policy::to_handed` 原样交出，`legacy` 也不经过面向文件的校验），以及根视图
  的状态（`root_view::View::state()`），等它说一次是否起来（15 秒）。监督者用 `root_view::adopt` 接管视图，在自己
  那里做出 `refresh_root`、`finalize_root`——函数不跨程序，数据跨。没有在原处重走编译：编译里的询问与提权（挂载
  home 镜像、装后端）仍在有终端的命令里发生，不在没有人回答的监督者里。
- **留下的**：代理的中继与审计监听的线程仍用 `poll_fds`、`receive_message`（网络中继的本机单元，随 S6 拆出），
  镜像的拒绝因此还剩这几处；会话里的 `fork_process` 只剩伪终端的两处（H1）。

## 3. 决定

| 编号 | 决定 | 状态 |
|---|---|---|
| SF1 | 会话族不复制自身：监督者与成员都是启动的程序，归属是单元 | 采纳 |
| SF2 | 加入者经按名字到达的通道连接监督者，句柄在消息里；本地 socket 与 `SCM_RIGHTS` 删去 | 采纳 |
| SF3 | 结束是单元的操作，不路由信号；`sig::*`、`send_signal*`、`reset_signals` 删去 | 采纳 |
| SF4 | 终端的模式是 `mcpplibs.os` 的 `raw_mode`（openkal 的终端模式）；中继要的"写出不改写"是 openkal 的一个新的可拒绝位置，先补上游 | 采纳 |
| SF6 | 钩子的工作进程在镜像里由宿主之门的 `confine_start` 启动并监督，回答带回工作进程的通道；本机构建由 `confine` 的 kit 在进程内做同一件事 | 采纳 |
| SF7 | 启动不带"执行之前"的一步，也不给任何程序写描述符号码：net=nat 的命名空间由一个启动的程序（`xlings __netns`）建并持有，后端在它里面运行（bwrap 自己建的用户命名空间 pasta 进不去）；沙箱里的程序先在输入的通道上说"到了"并等着，宿主一侧从后端进程的子进程（`/proc/<pid>/task/<pid>/children`）找到命名空间里的进程、接上 pasta，再说"走"；终端注入的 seccomp 过滤由沙箱里的程序自己装（与追踪一样），不经 bwrap 的 `--seccomp` | 采纳；net=nat 一项于 2027-01-01 修订（SF7a） |
| SF7a | net=nat 的网络由守住环境的一方建：openkal 给程序自己的网络（其规范第 7.28 条），bwrap 用 `--unshare-net`；没有另外的持有者，`xlings __netns` 删除。pasta 进不去的原因是它取了程序所在的用户命名空间，而网络属于外面那一个：宿主一侧以 `NS_GET_USERNS` 问出拥有它的用户命名空间，以 `--userns` 交给 pasta。原做法在限制用户命名空间的系统（Ubuntu 的 AppArmor）上被拒绝，因为一次性安装只给 bwrap 与 openkal 的启动程序许可。命令本身不要求网络，由启动它的一方要求，因此镜像与原生入口可以是两个版本 | 采纳 |
| SF8 | 进沙箱的启动只有一处：confine kit 的 `start`——`os::process` 启动后端（`input_channel`、自己的单元），意图进，单元与通道出；本机在进程内调用、镜像经门的 `confine_start`。钩子的工作进程与会话的监督者都是它的使用者 | 采纳 |
| SF5 | Luban 的同类调用（`luban/os/vm`、`luban/host`）随 Luban 自己的镜像线迁移，用同一组替换 | 采纳 |

## 4. 计划与任务依赖

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| S1 | 其余：`user_ids`、`open_*`、`last_error`、`error_text` | M4 | 这些名字不在镜像的拒绝里 |
| S2a | 宿主之门的回答带句柄（`Answer` 的 `channels`、`streams`；编码不变，句柄随消息） | M4 | 协议的用例：一条回答带回一个通道，经它往返 |
| C1 | confine kit 的 `start`（X3d 的第一步，SF7、SF8；`base/kits/confine`，模块 `luban.confine`，只用 `mcpplibs.os`，不引入 `xlings.*`）：后端的命令（xlings 的提供者照旧编出）、环境、nat 时 pasta 的参数，到一个单元与输入上的通道；SF7 的握手（到了、接网、走）在 kit 里；进沙箱的程序要的其余句柄（代理网关的桥）作为第一条消息里的句柄，追踪的监听者作为回答里的句柄（D39），网关由沙箱里的程序自己启动（今天 session-init 的做法） | S2a | kit 的单测：一个受限的程序经通道往返、单元结束时它结束；e2e：nat 下沙箱里有网关可达 |
| S2b | 本机：工作进程经 C1 启动，通道在它的输入上，沙箱里 `from_input()`；描述符号码的约定（`@XLINGS_WORKER_*@`）删去 | S2a、C1 | 钩子的 e2e 与单测通过（隔离不弱于今天） |
| S2c | 镜像：门的 `confine_start` 动词调用 C1，门监督（网络的中继、追踪的审计）；12 个 `worker::` 名字消失 | S2b | 镜像的拒绝里没有 `worker::` |
| S3a | 不进沙箱的启动与结束：`stream::run` 一份实现（三个目标的单元删去）、root_check 的运行、旧版守护进程的结束与 init 的交接经宿主之门（`end_program`、`restart_user_space`） | — | 流与根检查的单测、门的用例通过 |
| S3b | 会话的启动与结束（监督者一侧）：监督者经 C1 启动沙箱，控制的套接字与代理的桥作为"走"里的句柄（不再经环境变量写号码），终端注入的 seccomp 由 session-init 自己装（SF7），结束与等待是单元的操作；脱离终端的监督者是一个启动的程序（`__session-supervise`，没有控制终端、不绑在调用者上），不再两次复制。session-init 在沙箱里为加入的命令开伪终端并启动它们，要 openhal 的终端设备（H1），随 S4 | S3a、C1 | 会话与根的 e2e 通过，net=nat 的 e2e 通过 |
| S4 | 会话的连接改为通道（broker、session、network），照 §2a：端点的线程与一条队列，会合经 `listener`，旧的监督者经 `COMPAT` | S3b、U-S（`mcpplibs.os` 0.4.12 的标准流视图）、U-S2（0.4.13 的给定流与可中断的等待） | 加入、交接终端、网络命名空间的 e2e 通过 |
| S5 | 终端的模式：openkal 加 `KAL_TERM_PASS_OUTPUT`（规范与 linux、macos、windows、musl 的实现），`mcpplibs.os` 的 `raw_options::pass_output`；xlings 与 Luban 的九处改为 `raw_mode`，`make_terminal_raw`、`terminal_state`、`restore_terminal` 删去 | U-S（openkal 0.26.4、`mcpplibs.os` 0.4.12） | 会话里的原始模式与恢复在三个系统上通过；全屏程序在会话里画面正确 |
| U-S | 上游的一次发布：openkal 0.26.4（`KAL_TERM_PASS_OUTPUT`：规范、linux、macos、windows、musl、镜像的绑定），`mcpplibs.os` 0.4.12（`raw_options::pass_output`、`channel::stream::standard`），平台组 0.32.6，索引 | — | 各仓库的 CI；xlings 照新版本构建 |
| U-S2 | `mcpplibs.os` 0.4.13：`spawn_options` 的给定流（`in_stream`、`out_stream`、`err_stream`），`wait` 分片等待（§2a）；发布、镜像、索引 | U-S | os 的 CI（`process_given_streams`、`process_ended_while_waited`）；xlings 照新版本构建 |
| S3c | 脱离终端的监督者是一个启动的程序（`__session-supervise`，没有控制终端、不绑在调用者上），Launch 与根视图的状态经通道交给它，它在自己那里做出根视图的函数（函数不跨程序），两次复制删去 | S4 | `subos start`/`stop` 的 e2e 通过；Launch 原样往返的单元测试（SES-DETACHED-PROGRAM）；监督者不再复制 |
| S6 | 镜像的封装通过，镜像线改为必过的前一步（X5c） | S1–S5 | `okld check` 通过；CI 一次。完成：`x86_64-openkal` 的镜像链接、打包（`mcpp pack --pkg-format okb`，其中 `okld check` 无拒绝）并经平台的运行器回答 `--version`；CI 的镜像作业不再允许失败 |
