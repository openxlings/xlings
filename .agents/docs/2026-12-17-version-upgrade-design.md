# xlings 的版本升级：旧架构到新架构、升级引擎与规范、新版本提示与升级体验（补充九）

- 日期：2026-12-17。状态：D143 到 D162 已定（2026-12-17），实施中；验证项 V88 到 V110 见 §6；
  引入与修订的规范见 §7；实施计划与任务依赖在 §8。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充九**。修订补充八
  `2026-12-16-release-install-and-upgrade-design.md` 的 §5.4、§5.7、D139、D140（入口的版本解析、入口不随版本替换、
  旧 home 的补齐方式），以及会话设计 `2026-12-12-session-family-design.md` 中"镜像里没有旧的监督者"这条前提
  （§2a 兼容段与 §3 兼容段）。修订规范 `docs/specs/upgrade-and-compatibility.md`，新增规范 `docs/specs/self-update.md`。
- 范围：
  - 旧架构客户端（2026.12.5.x 及更早）升级到新架构；
  - 新架构以后每一次升级共用的升级引擎与升级规范；
  - 入口（宿主门）的解析与升级；
  - 旧会话；
  - 新版本提示与版本公告；
  - `xlings self update` 的流程与终端布局；
  - 多平台的稳定性；
  - CI 与发布工作流的结构（§5.14）。

  不改 xpkg 格式与 libxpkg，不改 mcpp；base 的会话部分以 base 的 PR 进入。
- 依据：
  - xlings `main`（9f33bfb3）与 base `15b0974c` 的代码；
  - xim-pkgindex `main` 的 `pkgs/x/xlings.lua`（三个平台块的 `latest` 都指向 `2026.12.17.1`）；
  - issue #773 的复现：在隔离 home 中，旧客户端 `2026.12.5.2`（libxpkg 0.0.69）经 okb-only 条目自升级到 `2026.12.17.1`。
- 前提：新架构版本 `2026.12.17.1` 已发布，但还没有用户安装。因此本设计**不为 2026.12.17.1 自身的任何形状写兼容**
  （它的入口协议、记录、会话字段都可以直接改）；需要接上的旧形状只来自旧架构客户端。

## 1. 问题

1. **旧客户端升级后，非 default SubOS 不能用。** 在非 default SubOS 里，每个工具 shim 和 `xlings` 都以
   `no xlings image found` 退出 127。沙箱以只读方式绑定宿主 home，所以运行中的沙箱也受影响。default 正常，
   而现有升级测试只覆盖 default。
2. **旧会话不可见、停不掉，还会被覆盖。** 升级前由旧客户端启动的会话，新客户端在 `subos ps` 里看不到，
   `subos stop` 停不掉；对同一个 SubOS 再次 `subos use` 会起第二个会话并覆盖 `session.json`，旧监督者退出时
   又会把新会话的文件删掉。
3. **升级没有统一的引擎和规范。**
   - 升级只重建当前作用域的派生状态；
   - 改写用户状态的步骤没有备份；
   - 没有"支持从哪些版本直接升级"的约定；
   - 入口在新架构里从不替换，所以入口里的缺陷修复送不到已安装的 home。
4. **新版本提示的节奏与发布节奏不匹配。** 发布接近每天一版（`YYYY.M.D.N`），"每个新版本每天提示一次"
   实际上就是每天都提示；没有渠道告诉用户"你这个版本有已知缺陷"。
5. **`self update` 的体验。** 它由三个子进程拼成，没有下载进度；home 的补齐推迟到下一条命令才做；
   中断之后的状态没有说明。

## 2. 事实

### 2.1 入口的版本解析（`apps/door/src/main.cpp`）

- `run_xlings_image`（:436–491）的回退链：
  1. 作用域的 `xlings` 记录；
  2. `find_active_xlings_payload_image`（:265）：只读**活动 SubOS**（`active_subos_of`，优先取
     `XLINGS_ACTIVE_SUBOS`，:234）的 `workspace.xlings`（:286）；
  3. `find_xlings_image`（:328）：只认 `<store>/<ver>/lib/<arch>/xlings.oke` 与几个 home/入口旁的 `lib/` 路径，
     **不认 `<store>/<ver>/xlings.okb`**；
  4. 都找不到就以 127 退出。
- `find_xlings_image` 用 `std::greater<>` 比较 `fs::path` 对版本目录降序排序（:337），这是字典序：
  `2026.12.5.2` 排在 `2026.12.17.1` 前面。
- 回退链只认 ok、okb、oke 三种形态，不认 native 目标；而记录路径（:445–451）是认 native 的。
- 旧客户端的配方分支（`xlings.lua` `install_old_entry`）在 payload 根只放 `xlings.okb` 和宿主门 `xlings`，
  并以 `bindir` 登记 payload 根。旧客户端只在 `default` 写 `workspace.xlings`。
- 新客户端的 `format="ok"` 载荷也只有 `xlings.okb`。bundle 引导的版本另外有 `lib/<arch>/xlings.oke`。

### 2.2 派生状态与升级（libxlings）

- `compute_desired`（`core/xvm/shim_table.cpp`:31）只为作用域 workspace 里的程序产出记录，所以没有
  `workspace.xlings` 的作用域没有 `xlings` 记录。
- `sync_shim_tables`（`core/xself/init.cpp`:1163）只重建当前作用域。
- 升级入口 `on_first_command`（`core/xself/upgrade.cpp`:170–240）只跑五个格式步骤
  （home-layout、shipped-themes、boot-stage0、runtime-declaration、record-identity），再加一次当前作用域的 sync。
  其中两步改写用户状态，都没有备份。
- `use`/`install` 作用于活动作用域的工作区（`core/xvm/commands.cpp`:552，`effective_workspace`）。在非 default
  作用域执行 `self update`，会把 `xlings` 登记写进那个作用域。
- `self update`（`core/xself/update.cpp`）依次运行三个子进程：`xlings --ui-mode cli update`、
  `install xlings@latest -y --use`、`use xlings latest`。子进程不显示进度条；home 的补齐留给新版本的下一条命令。
- `self migrate` 是 0.x 时代把 `data/{bin,lib,xvm}` 搬到 `subos/default/` 的一次性搬移（`core/xself/migrate.cpp`）。

### 2.3 会话

- base `subos/src/session/session.cpp` 的 `compat::answers/join/stop` 在 `os::is_openkal` 下被编译掉。
  因此镜像客户端对旧监督者：`find()` 返回空，`stop()` 直接返回 false，连"经宿主门结束沙箱"这一兜底都走不到。
  broker 的 `forward_compat` 也一样。
- 新监督者退出时无条件删除 `session.json`（`supervisor.cpp`:796）。旧监督者还会删除 `exec.sock` 和 `broker.sock`，
  这部分已发布出去，改不了。
- 会话的隔离摘要 `spec_digest_` 在 libxlings（`core/subos/sandbox.cpp`:426–441），算法是
  `std::hash<std::string>`。libstdc++ 与 libc++ 的实现不同，所以它不是稳定的格式。
- 镜像经宿主门的 `__session-host` 运行监督者（`supervisor.cpp`:843 `host_via_door`）。"镜像借门做原生的事"
  这个模式已经存在。

### 2.4 新版本提示

- 同步索引时，如果指针的 `client_latest` 新于本客户端，就调用 `update_notice::offer`（`core/xim/indexfetch.cpp`:769）。
- 命令结束时，在终端上、非 agent 模式下，按"每个版本每天一次"打印
  `xlings X is available (this is Y): xlings self update`（`src/cli_render.cpp`:572）；
  `xlings config --update-notice false` 可以关闭。
- `update` 命令另外发出 `update_available` 事件（`core/xim/commands.cpp`:1274）。
- 本客户端被路由到较旧的快照时，同步会打印 warn，并给出升级命令。

### 2.5 入口与平台

- 新架构的入口是带 `XLINGS_DOOR_LOADER_V1` 标记的无内容门。按补充八 D139，带标记的入口在版本切换时不被重写。
- 切换前用已安装的入口在临时 home 里探测候选镜像（`__entry-loader`）。
- Windows 的 `atomic_replace_executable` 先把旧文件改名为 `.xlings.old` 再放入新文件，可以替换正在运行的 exe。
- `.okb` 带四个系统的宿主门成员 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`。

## 3. 原则

1. **新架构为主。** 先回答"新架构本来该怎样"，再看旧客户端留下的东西用哪种方式接上。
   能用新架构规则覆盖的，不写兼容；能一次迁移的，不长期读旧形状；兼容只留首次启动绕不过去的最小部分。
2. **数据分三类，各有处置（§5.1）。** 可复现的派生数据重建、不备份；环境状态在改写前自动备份；
   用户数据升级从不写入。
3. **包管理器属于 home。** 入口只有一个，`xlings` 的版本选择也只有一份。SubOS 里放的是它自己的内容；
   rootfs 系统例外，它自带的 xlings 是它的内容。
4. **事实驱动，绝不猜测。** 入口按登记选版本；登记了但载荷不可用，就点名并给出修复命令，绝不悄悄运行另一个版本。
   提示只依据已经同步到的索引事实，不为提示单独访问网络。
5. **入口只前进。** 新入口总能加载旧镜像；版本切换时入口只升不降。入口里的修复随版本到达每个 home。
6. **升级是一次事务，阶段可见。** 切换之前任何失败都不改变现状；切换之后的失败成为待办，每一项附修复命令；
   中断后由下一条命令幂等地接着做完。
7. **默认输出只有结论和下一步。** 每个阶段一行，进度原位刷新；`-v` 加子步骤；细节进 `logs/`；
   机器读取的是事件，不是文字。
8. **不打扰。** 提示放在命令最后一行，有节流，只在终端上出现；agent、JSON、非终端只收事件。
   不在后台自动替换客户端。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| D143 | **`xlings` 的选择属于 home。** 选择只有一份，存放在 default SubOS 的工作区（旧客户端读写的位置，回退到旧客户端仍然读得到）。`self update`、`install xlings`、`use xlings` 无论活动作用域、项目还是 `--subos`，都作用于这份 home 选择。作用域自己的 `xlings` 登记优先：rootfs 系统的 generation 自带 xlings，那是它的内容。overlay SubOS 与项目没有自己的登记时跟随 home。在已有自己 `xlings` 登记的作用域（rootfs 系统）里，这三条命令作用于该作用域；`xlings` 从不写进项目或 SubOS 的声明（`xlings.toml`）。迁移时**不向**每个 SubOS 写 `workspace.xlings` | 每个 SubOS 各存一份：每次 `self update` 要改写 n 份，`self update` 在哪个作用域执行就只升级哪个，版本会漂移；包管理器变成每个 SubOS 的内容，与"一个入口"矛盾 | 已定（2026-12-17） |
| D144 | **入口只按登记解析，有登记就不猜。** 解析放进 `apps/entry` 的模块 `xlings.entry.resolve`（可单元测试，门只调用它），结果是类型化的 `{ok 镜像 \| native 目标 \| 错误}`。顺序：① 作用域记录 → ② home（default）记录 → ③ 作用域登记 → ④ home 登记。`format="ok"` 用 `file`，`format="native"` 就 exec 过去；native 目标若带入口标记（是一个门），不 exec，改用它所在载荷的镜像。⑤ 有登记但载荷不可用：报错，点名登记与载荷，给出 `xlings self doctor --fix` 与重装命令。⑥ 只有完全没有登记时（冷 home、bundle 根）才扫描 store，按版本号降序，每个版本先找 `lib/<arch>/xlings.oke` 再找 `xlings.okb` | 只给现有回退链加 default 一层：E2（登记的载荷坏了就静默运行 store 里另一个版本）仍在；继续以"store 里最高的镜像"兜底：违反"读不了绝不当成空"，版本错位用户看不见 | 已定（2026-12-17） |
| D145 | **派生状态覆盖所有实例。** `write_shim_records` 在作用域没有自己的登记时，按 home 选择写出 `xlings` 记录。升级的派生重建（规范 §2 第 2 步）与 `self doctor --fix` 对**每个 overlay SubOS** 重建记录：只写记录，不重新呈现 rootfs 的 generation；Windows 上同时重新链接每个实例的 shim（shim 是入口的硬链接） | 只修入口、不补记录：每次 shim 调用都要加载整个镜像；沙箱里 home 只读，没法现场补；做成一次性格式步骤：派生状态本就该"重做而非迁移"，以后的升级同样需要 | 已定（2026-12-17） |
| D146 | **升级引擎：步骤声明写入，执行前自动备份，失败时回滚该步。** `xlings.home.format::Step` 增加 `writes`，声明该步会改写的环境状态文件。`run()` 在第一个需要执行、且声明了写入的步骤之前，把这些文件连同清单（路径、sha256、大小）复制到 `<home>/state/upgrade-backups/<from>-to-<to>-<time>/`；每一步执行前另取它声明的文件的快照，失败时用这份快照把它们恢复原状（每一步要么全做、要么不做；用升级前的备份恢复，会连同前面已成功的步骤一起撤销）；保留最近 3 份或 30 天；写入 `logs/upgrade.ndjson`。只有 `self doctor` 在健康问题或降级时点名备份；从备份恢复会丢掉升级之后的改动，所以要用户确认。用户数据与派生数据不在其中 | 每次升级把整个 home 打包：GB 级，含用户数据，隐私与空间都不可接受；不备份：已有两步改写用户状态而无法回退；做成 home 级的"状态 generation"（每次写入都提交一代）：范围大，要另做设计，声明与锁覆盖面扩大后可能不需要 | 已定（2026-12-17） |
| D147 | **旧客户端形状：最小兼容加一次迁移。** C1：入口认得旧客户端配方分支写下的登记（非 ok 格式的 `bindir` 登记，payload 根有 `xlings.okb` 与宿主门），加载 payload 根的 `xlings.okb`。代码放在 `apps/entry/src/compat/v2026_12`，`tools/lint_compat.sh` 的目录表加上 `apps/*/src/compat`，标记 `COMPAT(2026.12.5 -> drop in 2027.6)`。M1：格式步骤 `self-registration` 把这种登记改写为 `format="ok"`、`file="xlings.okb"`，**保留 `path`**（旧客户端读 `path` 仍可运行）。default 工作区没有 `xlings` 选择时（旧客户端在别的活动 SubOS 里执行过 `self update`），C1 读 home 的 `activeSubos` 所指工作区的选择，M1 把它收拢到 default。迁移之后，每个 home 只在首次启动时经过一次 C1；C1 删除后，没有迁移的旧 home 得到点名的错误与 `quick_install` 重装命令 | 只做兼容读取、不迁移：旧形状要一直读下去；只迁移、不兼容读取：入口在镜像起来之前就需要它，否则新版本根本启动不了；让配方的旧分支也放一份 `lib/<arch>/xlings.oke`：载荷体积翻倍，新客户端以后的 `format="ok"` 载荷仍然只有 okb，问题没有解决 | 已定（2026-12-17） |
| D148 | **旧会话：看得见、停得掉、不能加入；会话状态自描述。** ① base：`compat::answers` 与 `compat::stop` 在镜像里经 `luban.subos.door::program()` 调用门的 plumbing `__session-compat`，与 `__session-host` 同一种模式，随 base 的 `COMPAT 2027.4` 一起删除。② base：`find()` 遇到"pid 活着、两种协议都不应答"时返回带 `unresponsive` 的结果；`stop()` 对它经宿主门结束沙箱与监督者；"活着"同时核对进程身份：`session.json` 新增 `supervisor_start`（进程启动时刻），旧会话没有这个字段时，核对 `/proc/<pid>/stat` 的启动时刻不晚于会话的 `started`；身份不符就当作已结束，绝不对它发信号。起新会话前，确认活着的就拒绝；监督者只删除 `id` 等于自己的 `session.json`。③ `session.json` 增加 `protocol` 与 `xlings` 两个字段。④ `spec_digest_` 改为 `sha256:<hex>`（`luban.sha`）。⑤ 旧会话在 `subos ps` 里标为 `legacy`；对它执行 `subos use` 时拒绝，给出 `xlings subos stop <name>`。SubOS 本身不受影响：内容、策略和 SubOS 的 home 都在磁盘上，停掉后下一次 `use` 就由新客户端起会话 | 加入旧会话：旧摘要在镜像里算不出来，跳过比较又会让调用者拿到和请求不同的隔离；在 openkal 里启用原生 compat：需要镜像平台提供 unix socket 与 `SCM_RIGHTS`，是跨仓库的新能力；沙箱内转发到旧 broker：为一次重启维护一条跨进程的 fd 转发，收益太低 | 已定（2026-12-17） |
| D149 | **`self update` 由一个进程分阶段完成，最后由新版本收尾。** 阶段：检查 → 下载 → 校验 → 探测 → 切换 → 收尾（`__upgrade-finish`，由新版本经入口运行，执行升级引擎：格式步骤、全实例派生重建、备份）→ 结论。前五个阶段在当前进程内完成，使用同一个渲染器显示进度；收尾是唯一的子进程，开始前父进程释放状态锁。其他到达新版本的途径（旧客户端的 `self update`、`install xlings@<v>`、`use xlings <v>`、bundle 重装）由第一条命令按原有懒路径收尾。在会话内（home 只读）拒绝 `self update`，并说明原因 | 保留三个子进程：没有进度，输出拼接不齐；只走懒收尾：`self update` 报告成功时，home 其实还没补齐，问题要到下一条命令才暴露 | 已定（2026-12-17） |
| D150 | **入口只前进：版本切换时从 okb 成员替换入口。** 切换到一个 ok 形态的版本时，如果该版本 `.okb` 里本机的 `xlings-door` 与已安装入口的内容不同、且版本不低于已安装入口，就先把它解出到暂存区，用它探测候选镜像，再经入口的唯一写者（`xlings.core.entry_binary`）原子地替换 `<home>/bin/xlings` 与 payload 的 `bin/`（Windows 用改名让位，随后重新链接各实例的 shim）。入口的版本取自门里嵌入的构建标记 `XLINGS_DOOR_BUILD=<version>`，按扫描入口标记的同一方法读取，不运行它（运行无内容门得到的是镜像的版本）。入口属于系统包时不替换。回退到较旧的版本时不降级入口（新入口能加载旧镜像）。替换失败不撤销切换，记为待办，`self doctor --fix` 会再试一次。入口协议标记升为 `XLINGS_DOOR_LOADER_V2` 时，探测仍然先于切换 | 维持"带标记的入口从不替换"：入口里的任何修复（包括本设计的解析链）都送不到已安装的 home，只能靠 `quick_install` 重装；每次切换都无条件替换：回退时会把入口降级 | 已定（2026-12-17） |
| D151 | **新版本提示：只用已同步的事实，按时间节流。** ① `xlings update`（用户明确要求刷新）：每次都在结论里加一行 xlings 的状态，不节流。② 其他命令在本次运行中**已经同步过索引**（install、search 等超过 TTL 时）：在最后一行提示，**每 7 天最多一次**，并显示落后了几个版本。③ 只在终端上出现；agent、`--json`、非终端、CI 只发 `update_available` 事件。④ 不为检查而单独访问网络，没有后台任务。⑤ `--update-notice false` 关闭②，①是对命令本身的回答，照常显示。⑥ 提示与一次性提示的记忆从 home `.xlings.json` 移到 `<home>/state/notices.json`：home 配置在每条 shim 记录的 basis 里，记一次提示就会让所有记录过期。旧键不再读取（最多多提示一次），不需要兼容 | 维持"每个版本每天一次"：发布接近每天一版，等于每天都提示；只在 `xlings update` 时说：不常运行 `update` 的用户永远看不到；新增一个检查进程或在启动时联网：违反离线与隐私的约定，还让每条命令变慢 | 已定（2026-12-17） |
| D152 | **版本公告：指针新增 `client_advisories`。** 每项 `{id, versions, level, summary, fixed_in}`。客户端版本落在 `versions` 范围内时，不论 `--update-notice` 怎么设，同一条公告最多每天提示一次，直到升级到 `fixed_in` 或更高；`level` 取 `warn` 或 `critical`。本 PR 只实现客户端的读取与显示；写入由索引的发布工具另行实现（xim-pkgindex 的 `merge_index_pointer.py`/`publish_index.py`）。旧客户端忽略未知字段 | 用 `requires.xlings.min` 表达"有缺陷"：那是索引兼容的下限，会把客户端路由到旧快照，语义不对；不设公告：已知缺陷只能靠用户自己发现 | 已定（2026-12-17） |
| D153 | **不在后台自动替换客户端。** home 的升级（格式步骤）是自动的；客户端版本的切换只在 `self update`、`install xlings` 或 `use xlings` 时发生。保留扩展点：以后如有需要，可以加一项 `updatePolicy`（`notify`/`auto`），本设计不实现 | 默认自动更新：破坏可复现性与 CI 的确定性，可能在会话运行中切换版本，而且无法询问用户 | 已定（2026-12-17） |
| D154 | **`xlings self update --check`。** 只同步索引指针，说明有没有新版本、下载大小、落后几个版本、公告，然后退出 0；不下载载荷，不改动 home。`--json` 输出同样的字段 | 让用户自己读 `xlings update` 的输出：信息不完整，也没有大小与公告 | 已定（2026-12-17） |
| D155 | **`self migrate` 成为升级引擎的显式入口。** 它立即对本 home 执行格式步骤与全实例派生重建，`--dry-run` 只列出将要执行的步骤与要写的文件。0.x 的数据树搬移改为一个格式步骤，放在 `libxlings/src/compat/v0_4`，标记 `COMPAT(0.4 -> drop in 2027.6)` | 新增一个顶层或 self 子命令：命令树要讨论，与现有的 `self migrate` 重复；删除 `self migrate`：失去显式触发升级的手段 | 已定（2026-12-17） |
| D156 | **升级规范。** 每个发布都遵守 §5.12：支持的直接升级起点（两个条件的交集：过去 6 个月内的发布，且不低于 xim-pkgindex 当前可用的最小客户端版本，即最新快照 `index-compat.json` 的 `requires.xlings.min`）；每次持久状态的变化要交付的东西（格式步骤、`writes`、ledger 条目、旧 home 测试、规范表格的一行）；进程间协议的兼容下限；回退的保证；兼容代码的退役 | 不立规范：每次升级都靠个人记忆，本次的问题就是这样漏掉的；只按时间取窗口：索引下限以下的客户端读不了最新快照，承诺做不到；只按索引下限：下限长期不动时，窗口会无限延长，门禁与兼容代码都跟着膨胀；窗口取 12 个月：门禁要测更老的起点，兼容代码要多留半年 | 已定（2026-12-17） |
| D157 | **交付：一个 xlings PR，commit 即检查点；base 的改动是它的前置 PR；索引写公告的工具另提 PR。** commit 记录进度，不要求单个 commit 可构建；PR 以 squash 合入，只要求 PR 的最终状态能构建、通过 lint 与 CI | 拆成多个 xlings PR：同一条升级路径被分在几次发布里，中间版本仍有问题；要求每个 commit 都可构建：squash 之后不留下这些 commit，等待逐个构建只拖慢进度 | 已定（2026-12-17） |
| D158 | **索引不回退，随修复版更新。** 索引 `latest` 现指向 `2026.12.17.1`，不改回；本设计的修复版通过包含 §6 新场景的 `candidate-old-upgrade` 之后，由 `bump_index.py` 写入新版本与 `latest` | 先把 `latest` 改回 `2026.12.5.3`：多一次索引发布与 CDN 等待；`2026.12.17.1` 还没有用户，收益不抵成本 | 已定（2026-12-17） |
| D159 | **发布物收敛为一份跨平台归档加 okb。** 发布只产出 `xlings-<ver>-bundle.tar.gz`（四个系统的门、两个架构的镜像、home 种子）、`xlings-<ver>.okb`、各自的 `.sha256` 与 `SHA256SUMS`。平台单文件归档不再构建、不再发布（修订补充八 D131 ③、D138）；`quick_install` 对缺少 bundle 的历史版本仍回退到它们已发布的平台归档；AUR 的 PKGBUILD 从 bundle 安装（门为 `/usr/bin/xlings`，镜像为 `/usr/lib/xlings/<arch>/xlings.oke`） | 继续发布平台归档：每个系统多一套构建、一组候选与一份镜像上传，而索引与升级都不引用它们；只发 okb：冷启动没有原生入口 | 已定（2026-12-17） |
| D160 | **发布工作流六段。** 版本 → 镜像（一次）→ 门（四个系统的矩阵，共用工具链动作）→ 装配（bundle、okb、校验文件）→ 候选（四个系统的矩阵，每格依次运行 bundle、okb、旧客户端升级三个冒烟）→ 发布（`draft`、`prerelease`、`release`）；索引与镜像只在 `release` 渠道运行。工具链的准备（引导 xlings、缓存、mcpp）是一个跨系统的组合动作 `.github/actions/toolchain`，不再在四个作业里各写一遍 | 保留四个平台作业与三组候选矩阵：1300 余行，四份几乎相同的引导步骤各自漂移 | 已定（2026-12-17） |
| D161 | **CI 用发布的形态测发布。** Linux CI 的 `release` 作业改为 `bundle`：用本轮的镜像与 Linux 两个架构的门（aarch64 交叉构建）装配一份 Linux bundle，运行 bundle 与旧客户端升级的冒烟（含 V88–V90）；主机矩阵与 AUR 作业消费这份 bundle。主机矩阵对已发布版本下载其 bundle，没有 bundle 的历史版本下载平台归档 | 继续在 CI 构建平台单文件：CI 测的形态与发布的形态不同，发布的问题到发布时才暴露 | 已定（2026-12-17） |
| D162 | **发布流程的验证。** 修复版在合入前，由草稿 PR 的分支派发 `release.yml` 的 `draft` 渠道，得到一份草稿发布，四个系统的候选在其中运行；再以 `prerelease` 渠道发布一次，用公开资产验证 `quick_install`（`XLINGS_VERSION` 固定为该版本）与旧客户端升级。合入之后以 `release` 渠道发布正式版本，随后镜像与写索引 | 合入后直接发布：发布工作流本身的改动没有在真实资产上验证过 | 已定（2026-12-17） |

## 5. 设计要点

### 5.1 数据分类与升级的边界

| 类 | 内容 | 能否复现 | 升级时的处置 |
|---|---|---|---|
| R 派生数据 | 载荷 `data/xpkgs/*`；索引快照与索引仓库；shim、shim 记录、`.shim-view`；放置的文件；`abi.gen/<n>`；内容 generation（`content/<N>.json`）；`run/`；缓存与下载；`logs/`；入口；shell profile | 能：按记录或声明、索引、配方重建 | 重建，**不备份**。升级不删载荷，删除只由 `self clean` 按根判断（载荷"可复现"是有条件的：`--from` 本地装的包、索引已下架的版本复现不了，所以安全靠"不删"，不靠备份）。shell profile 被替换前已自动保存到 `logs/profile-upgrades/`（现有机制） |
| E 环境状态 | home `.xlings.json`；`data/versions.json`；`subos/<n>/.xlings.json`；`subos/<n>/xlings.toml`、`xlings.lock`；`config/subos/<n>/instance.json`；策略文件；`state/admin-steps.json`；`.xlings-home`；`home.json` | 不能：它就是"这个环境是什么"的事实本身 | 改写前自动临时备份（D146），KB 级 |
| U 用户数据 | SubOS 的 home、rootfs 系统的 `/etc`、`/home`、`/root`、`/var`；项目目录；用户自己的主题 | 不能 | 升级从不写入（`subos::userdata::delete_subos` 与 `lint_subos_remove_all.sh`）；要备份就显式做（`luban export`、`subos cp`） |

**E 类会随新架构收缩。** 权威正在移向 `xlings.toml` 加 `xlings.lock`。旧客户端建的 home 没有声明
（规范：不替它补写），所以过渡期内 `.xlings.json` 仍是权威。声明覆盖的部分越多，升级需要备份的就越少。

**现有的历史机制与升级备份的关系**：

| 机制 | 记录什么 | 怎么产生 | 能否回退 | 为什么不能代替升级备份 |
|---|---|---|---|---|
| 内容 generation、root 的 generations | 实例的内容表 | 每次变更自动产生 | 能 | 只覆盖 rootfs 与指定了 presenter 的实例；内容表是派生出来的，不含登记与设置 |
| `profile list/commit/rollback` | 包到版本的映射 | 只有显式 commit | 能 | 只有选择 |
| `xlings.toml` 加 `xlings.lock` | 声明与解析结果 | 每次 install | 用户放进 git 就是历史 | 旧 home 没有 |
| 操作日志 `logs/ops/` | 每个操作；声明变更的前后值与摘要 | 自动，保留 14 天 | 不能 | 只做审计 |
| `logs/profile-upgrades/`、`.xlings.json.corrupt-<time>` | 被替换的文件 | 自动 | 手工 | 它们是本设计备份机制的先例 |

### 5.2 `xlings` 的选择属于 home（D143）

- **存放位置**：default SubOS 工作区里的 `xlings` 项。
- **写入**：`self update`、`install xlings`、`use xlings` 在 xvm 里对目标 `xlings` 特殊处理，写入 home 选择，
  与活动作用域无关。在项目里执行也一样（项目没有声明 `xlings` 时）。
- **读取**：入口与 libxlings 的"当前 xlings 版本"都按 §5.3 的顺序读取。`self update` 判断"是否落在索引构建上"
  （`update_landed_on_index_build`）时读 home 选择，不读 `effective_workspace`。
- **rootfs 系统**：它的 generation 带自己的 xlings，作用域登记优先，所以不受 home 选择影响；在这样的作用域里，`use xlings` 与 `install xlings` 作用于它自己。
- **项目**：`install xlings` 在项目里不写 `xlings.toml`/`xlings.lock`，作用于 home；入口不读项目的声明，项目不能固定 xlings 的版本（不在本设计范围内）。
- **行为变化**：以前在非 default 作用域 `use xlings <v>` 只改那个作用域，现在改的是 home。这条写进规范与
  `xlings-use` 的 agent 文档。

### 5.3 入口的版本解析（D144、D147）

```
xlings.entry.resolve(home, scope) -> Ok{image} | Native{program} | Error{what, fix}
  1. scope 的 xlings 记录          (新鲜、非 fallback)
  2. home(default) 的 xlings 记录  (新鲜、非 fallback)
  3. scope 的 xlings 登记          format=ok: file；format=native: program
  4. home 的 xlings 登记           同上
     └─ COMPAT v2026_12：非 ok 的 bindir 登记、payload 根有 xlings.okb → 该 okb；
        default 没有选择时，读 activeSubos 所指工作区的选择
  5. 3 或 4 命中但载荷不可用 → Error（点名登记与载荷；fix: xlings self doctor --fix / 重装命令）
  6. 完全没有登记 → store 扫描（版本号降序；lib/<arch>/xlings.oke，再 xlings.okb）→ 入口旁 lib/ → 无则 Error
```

- 版本比较用 `version_order`（日期版本与 0.x 版本都按数字逐段比较）。
- native 目标带入口标记（它是一个门）时不 exec（避免门调门），改用它所在载荷的 `xlings.okb` 或 `lib/<arch>/xlings.oke`；都没有，就按"载荷不可用"报错。
- 门的 `dispatch_program` 与 `run_xlings_image` 都调用这个模块；`main.cpp` 里手写的 JSON 解析删除。

### 5.4 派生状态覆盖所有实例（D145）

- `write_shim_records`：作用域没有自己的 `xlings` 登记时，按 home 选择写出 `xlings` 记录；basis 加上
  default 的 `.xlings.json`，home 的选择变了，记录随之过期。
- `rebuild_routes_all()`：逐个 overlay SubOS 写记录；遇到 rootfs 实例只写它的记录，不重新呈现。
  升级引擎的派生阶段、`self doctor --fix` 与 D149 的收尾都调用它。
- Windows：shim 是入口的硬链接，入口替换之后，`rebuild_routes_all()` 重新链接每个实例的 shim（现有 relink 逻辑扩到所有实例）。
- 记录的 basis 含 home `.xlings.json`：凡是在重建之后改写它的写入，都会让记录立刻过期。升级引擎因此先写升级记录、再重建；提示的记忆移出 home 配置（D151 ⑥）。
- 单个实例失败（状态文件读不了）只把那个实例记为待办，不影响其他实例。

### 5.5 升级引擎（D146、D147、D155）

```
upgrade(home, from, to):                      under the state lock; not in a session
  steps   = format_steps()                    needed() 只读
  due     = [s for s in steps if s.needed(home)]
  if any(s.writes for s in due): backup(due.writes)   → state/upgrade-backups/<from>-to-<to>-<time>/
  for s in due:
      snap = snapshot(s.writes)               这一步之前的状态
      r = s.apply(home)
      if r fails: restore(snap); pending += (s, why, fix)
  detect()                                    与 self doctor 同一检测器，得到待办
  record upgrade{from,to,at,pending,backup}   home config + logs/upgrade.ndjson（先写记录）
  rebuild_routes_all()                        派生：每个实例的记录（basis 在此之后不再变化）
```

- **步骤**：现有五步加 `self-registration`（M1），共六步；0.x 搬移改为格式步骤（D155），放在 compat 里。
- **`writes`**：每个步骤声明它会改写的文件模式（如 `.xlings.json`、`subos/*/.xlings.json`）；备份按这些模式展开。
- **保留**：最近 3 份或 30 天，取两者中保留更多的一方；清理发生在下一次成功升级时。
- **项目**：项目状态文件在项目第一次写入时被带上来（`record-identity`），走同一个机制，备份放在 home 的备份目录下（以项目路径的摘要分目录），不往用户仓库里写文件。
- **何时运行**：
  - `self update` 的收尾（D149）；
  - 懒路径：新版本的第一条命令（现有 `on_first_command`）；
  - `self migrate`（D155）。

  三处走同一个函数，结果也写到同样的地方。
- **不运行的场合**：会话内、另一个 xlings 持锁时、`interface` 与 `self` 命令自身（沿用规范 §2）。

### 5.6 旧会话（D148）

| 状态 | 判定 | `ps` | `stop` | `use`、`exec` |
|---|---|---|---|---|
| 当前协议 | 新名字有应答，`protocol` 与本客户端相同 | 正常 | 经通道 | 加入（摘要一致时） |
| 旧协议（legacy） | 新名字无应答，经门的 `__session-compat answers` 有应答 | `legacy` | 经门 `__session-compat stop`，再兜底 | 拒绝：`'<n>' 在运行旧版本起的会话 · xlings subos stop <n>` |
| 不应答 | pid 活着，两种协议都不应答 | `unresponsive` | 经宿主门结束沙箱与监督者 | 拒绝，提示同上 |
| 已结束 | pid 不在 | 不列出，清理文件 | —— | 起新会话 |

- "pid 活着"一律连同身份一起判定（D148）：启动时刻对不上的 pid 是被重用的，会话按已结束处理，`stop` 不对它发信号。读取 `/proc/<pid>/stat`，不读 `cmdline`（处于 D 状态的进程会让 `cmdline` 的读取挂起）。
- 升级引擎的检测阶段发现 legacy 会话时，把"重启它"记为待办（这件事只有用户能决定），不自动停止。
- 旧会话在被停掉之前还能用：里面的工具 shim 经新入口运行；需要宿主代办的变更会被拒绝，提示重启。
- 门的 `__session-compat` 是 plumbing（`__` 开头，不进帮助与补全），代码在门的 compat 目录，与 base 的 COMPAT 同期删除。
- 2026.12.17.1 起的会话没有用户，不做兼容：`protocol`/`xlings` 字段与 `sha256:` 摘要直接生效；
  摘要不是 `sha256:` 前缀的，一律视为"另一种隔离"。

### 5.7 `self update` 的流程（D149、D150、D154）

```
检查   同步索引指针（XLINGS_INDEX_PIN=newest）→ 目标版本、大小、公告；--check 到此为止
下载   .okb → store 暂存目录（标记 incomplete）；进度原位刷新；镜像失败时给出另一个镜像的命令
校验   sidecar sha256；本机门成员存在
探测   解出本机 xlings-door 到暂存区；用它在临时 home 加载候选镜像核对 --version（不写真实 home）
切换   原子写入 home 选择与登记 → 写 xlings 记录 → 入口前进（D150）
收尾   释放锁 → <home>/bin/xlings __upgrade-finish → 新版本执行升级引擎（§5.5）
结论   一行版本变化 + 待办（若有）
```

**中断与失败**：

| 停在哪里 | 现状 | 下一次 |
|---|---|---|
| 检查、下载、校验、探测 | 没有任何改变；暂存目录标记 incomplete | 下次 `self update` 重新下载；`self clean` 回收暂存目录 |
| 切换中 | 登记写入是原子的：要么旧版本，要么新版本 | —— |
| 切换后、入口替换失败 | 新版本在用旧入口运行（入口向后兼容） | 记为待办，`self doctor --fix` 再替换 |
| 收尾中 | 已切换，升级引擎没跑完 | 新版本的第一条命令执行懒路径（幂等），补完 |

**拒绝的场合**：
- 会话内：home 只读，提示"在会话外执行"；
- 入口属于系统包：维持现状，给出系统包管理器的命令或 `--user`；
- 另一个 xlings 持锁：等待 2 秒，然后说明。

### 5.8 新版本提示与版本公告（D151、D152）

| 场合 | 条件 | 频率 | 位置 | 形式 |
|---|---|---|---|---|
| `xlings update` | 指针 `client_latest` 新于本客户端 | 每次 | 结论里的一行 | `↑ xlings  <new> available (this is <cur>, N releases behind) · xlings self update` |
| 其他已同步索引的命令 | 同上 | 每 7 天最多一次（`updateNoticeSaid` 记日期） | 命令输出的最后一行，与总结之间空一行 | 同上 |
| 公告 | 本客户端版本落在 `client_advisories[].versions` 内 | 同一条公告每天最多一次，直到升级到 `fixed_in` 或更高；不受 `--update-notice` 控制 | 最后一行，warn 样式 | `! xlings <cur>: <summary> · fixed in <v> · xlings self update` |
| 被路由到旧快照 | 低于索引下限 | 每次同步（现有行为） | 同步的 warn | 不变 |
| agent、`--json`、非终端、CI | —— | —— | —— | `update_available {version, current, behind, advisories}` 事件 |

- **"落后几个版本"**：数索引里 `xim:xlings` 条目中新于本客户端的版本，不用另行请求。
- **节流状态**：放在 `<home>/state/notices.json`（`update: <date>`、`advisory: {<id>: <date>}`，一次性提示的记忆也移到这里），
  不再写 home 配置。home 配置里旧的 `updateNoticeSaid`、`hintsSeen` 不再读取，原样保留。
- **`--update-notice`**：仍是布尔值，只控制第二行的场合。

### 5.9 终端布局

标签列宽 8，与现有的 `index   …`、`xlings  …` 对齐。图标取 `xlings.ui.glyph` 的现有表，下面的字符只是示意。

**正常升级（终端，进行中）**：

```
$ xlings self update
✓ index    2026.12.17 → 2026.12.18 · 14 packages changed
↓ xlings   2026.12.18.1  ━━━━━━━━━━━━╸━━━━━━━  11.2/18.6 MB · 3.4 MB/s · 2s
```

**结束后**：

```
$ xlings self update
✓ index    2026.12.17 → 2026.12.18 · 14 packages changed
✓ xlings   2026.12.17.1 → 2026.12.18.1 · verified · entry updated
✓ home     brought forward · 4 SubOSes · backup kept
```

**`-v`（加子步骤）**：

```
✓ xlings   2026.12.17.1 → 2026.12.18.1
    downloaded  18.6 MB from github.com (GLOBAL)
    verified    sha256 3f9c…e21a
    probed      xlings-door linux-x86_64 → 2026.12.18.1
    switched    home selection, records of default
    entry       ~/.xlings/bin/xlings replaced
✓ home     brought forward
    step        self-registration: the home's xlings registration names its okb
    routes      default, dev, ml, web
    backup      ~/.xlings/state/upgrade-backups/2026.12.17.1-to-2026.12.18.1-…/
```

**已是最新**：

```
✓ index    up to date (checked 3m ago)
✓ xlings   2026.12.18.1 is the latest
```

**有待办**：

```
✓ xlings   2026.12.17.1 → 2026.12.18.1
! home     brought forward · 1 item needs you
  · 'dev' runs a session started by 2026.12.5.2 → xlings subos stop dev
```

**失败（切换之前）**：

```
✓ index    2026.12.17 → 2026.12.18
✗ xlings   download failed: connection reset by github.com
  nothing changed · still 2026.12.17.1
  → xlings config --mirror CN && xlings self update
  → reinstall over this home (keeps everything): curl -fsSL …/quick_install.sh | bash
  details: xlings self log
```

**`--check`**：

```
$ xlings self update --check
↑ xlings   2026.12.18.1 available (this is 2026.12.17.1, 3 releases behind) · 18.6 MB
! advisory 2026.12.17.1: non-default SubOS shims fail after an upgrade from 2026.12.5 · fixed in 2026.12.18.1
  → xlings self update
```

**安装之后的提示**：

```
$ xlings install cmake
✓ cmake    3.31.2 installed · active

↑ xlings 2026.12.18.1 available (this is 2026.12.17.1, 3 releases behind) · xlings self update
```

**机器接口（NDJSON）**：`upgrade_phase {phase, state, version, bytes, total}`、
`update_available {version, current, behind, advisories}`、`upgrade_result {from, to, pending, backup}`。

### 5.10 多平台的稳定性

| 方面 | Linux x86_64/aarch64 | macOS arm64 | Windows x86_64 | `<arch>-openkal` |
|---|---|---|---|---|
| 切换的原子性 | 登记原子写入（改名） | 同左 | 同左（`MoveFileEx`） | 同左 |
| 入口替换 | 改名替换 | 改名替换；门在构建时已 ad-hoc 签名，从 okb 解出时字节不变，签名保留 | 改名让位到 `.xlings.old`，下次启动清理；杀毒软件占用时退避重试 3 次，仍失败就记为待办 | 系统镜像自带 xlings，不经 `self update` |
| shim | 符号链接或记录 | 同左 | 硬链接：入口替换后重新链接所有实例的 shim，现有的陈旧 shim 检查保留 | —— |
| 会话 | 有（D148） | 有（D148） | 无 | 没有旧监督者；代理不存在时按不应答处理 |
| 下载 | GLOBAL/CN 镜像、sidecar 校验 | 同左 | 同左 | —— |
| 空间 | 下载前检查剩余空间不少于 okb 大小的 3 倍，不足则点名 | 同左 | 同左 | —— |
| 探测 | 用新门在临时 home 加载 | 同左 | 同左 | —— |

发布侧（补充八 D137、D141 加本设计）：
- 资产镜像到 CN，用 GET 核验之后，才写索引；
- `candidate-old-upgrade` 在四个系统上覆盖 §6 的新场景之后，才写 `latest`；
- 主机矩阵的 `oldhome` 场景加入非 default SubOS 与项目。

### 5.11 归类总表

| 编号 | 内容 | 类别 | 落点 | 寿命 |
|---|---|---|---|---|
| N1 | `xlings` 的选择属于 home | 新架构 | xvm、xself、规范 | 永久 |
| N2 | 入口只按登记解析；有登记但不可用即报错；store 扫描只用于没有登记的情况 | 新架构 | `xlings.entry.resolve` | 永久 |
| N3 | 每个作用域都有 `xlings` 记录 | 新架构（派生） | `shim_table.cpp` | 永久 |
| N4 | 全实例派生重建 | 新架构（派生） | 升级引擎、doctor | 永久 |
| N5 | native 目标是正式的回退形态 | 新架构 | resolve | 永久 |
| N6 | 会话状态自描述，摘要用 sha256 | 新架构 | base、libxlings | 永久 |
| N7 | 不应答会话可见、可停，不被覆盖；只删自己的文件 | 新架构 | base | 永久 |
| N8 | 入口只前进 | 新架构 | xself、xvm | 永久 |
| N9 | 升级引擎：`writes`、备份、失败回滚 | 新架构 | `xlings.home.format` | 永久 |
| N10 | 提示节流与公告 | 新架构 | notice、indexfetch | 永久 |
| C1 | 入口认得旧客户端配方分支的登记 | 兼容 | `apps/entry/src/compat/v2026_12` | 2027.6 |
| C2 | 镜像经门发现和停止 2026.12 之前的监督者 | 兼容 | base compat，门的 compat | 2027.4 |
| C3 | 配方旧分支 | 兼容（索引） | `xlings.lua` | 索引以 `min_client` 退役 |
| C4 | 0.x 数据树搬移 | 兼容 | `libxlings/src/compat/v0_4` | 2027.6 |
| M1 | 旧客户端的登记改写为 ok 形态（保留 `path`） | 迁移（格式步骤） | `format_steps()` | 步骤随 C1 一起退役 |
| M2 | 旧 `.shim-view` 没有记录 | 迁移（派生） | N4 | —— |
| M3 | 旧会话 | 交给用户 | 待办与 `ps` 标记 | —— |
| M4 | 非 default 作用域缺 `workspace.xlings` | 不迁移（由 N1 覆盖） | —— | —— |
| B1 | 升级前自动临时备份 | 备份 | N9 | 永久 |

刻意不做：加入旧会话、沙箱内转发到旧 broker、读旧的 `.shim-view`、为 2026.12.17.1 的任何形状写兼容。

### 5.12 升级规范（以后每个版本）

1. **支持的起点**：直接升级的起点集合是两个条件的交集：
   - 过去 6 个月内发布的版本；
   - 不低于 xim-pkgindex 当前可用的最小客户端版本，即最新快照 `index-compat.json` 的 `requires.xlings.min`。
     低于它的客户端会被路由到旧快照，读不到最新的 `xlings.lua` 与条目形态。

   集合里的版本都能一次 `self update` 直接升级到当前版本。起点集合写进规范，写成具体的版本号，每次发布时
   按两个条件重算。以 2026-12-17 为例：6 个月内最早的发布是 `0.4.52`（2026-06-22），索引下限是 `2026.12.5.1`，
   交集是 `2026.12.5.1` 到 `2026.12.17.1` 的四个发布。

   集合以外的客户端不承诺直接升级。它们的 `self update` 若失败，必须表现为"什么都没改变、仍是原版本"，并给出
   `quick_install` 重装命令；`quick_install` 覆盖安装保留 home，由 bundle 引导把旧登记迁移为新形态。

   发布门禁测这些起点：
   - 上一版；
   - 集合内最早的一版；
   - 集合内最近的正式版（`.0`），如果有；
   - 集合外取一个：`quick_install` 覆盖它的 home。

   **索引下限与窗口联动。** 提高 `requires.xlings.min` 会缩小起点集合，所以提高下限时，要按本条重新确认门禁的
   起点（index-version-contract §3 增加这一条）。

   **兼容代码的删除条件。** 一段兼容代码所服务的版本全部离开起点集合，并且满足规范已有的"至少保留 6 个月"，
   就可以删除。C1 服务 `2026.12.5.x`：这些版本在 2027.6 离开 6 个月窗口，那时也满足最短保留期，所以 2027.6 删除；即使索引下限提前越过它们，也不提前删除。
2. **持久状态每一次变化都要交付**：
   - 一个格式步骤（`needed` 只读、`apply` 幂等、`writes` 声明）；
   - 规范 `upgrade-and-compatibility.md` 表格的一行；
   - 一个 ledger 条目及其旧 home 测试（从第 1 条的门禁起点出发）；
   - 改变旧客户端读法的，提升布局整数或写 `min_client`。
3. **派生状态**不写迁移，在派生阶段对所有实例重建；它的格式变化只需让重建能识别旧记录为过期。
4. **入口**：
   - 入口能加载起点集合内所有版本的镜像；
   - 入口协议标记只增不减；
   - 新镜像需要新入口时，由 D150 先探测、再替换。
5. **进程间协议**（会话、broker、门的 plumbing）：
   - 新客户端至少能"看见并停止"上一个协议版本的进程；
   - 加入的兼容可选；
   - 协议写进 `session.json` 的 `protocol`。
6. **回退**：
   - 上一个 xlings 版本是 GC 的根，保留到下一次成功升级；
   - `use xlings <prev>` 可用，入口不降级；
   - 降级提示沿用现有行为；
   - 备份保留期内，`self doctor` 能点名备份。
7. **兼容代码**：
   - 必须有 `COMPAT(<since> -> drop in <ver>)` 标记，放在 `compat/` 目录、按版本命名的命名空间里；
   - 退役日期不早于发布后 6 个月；
   - 与索引的 `min_client` 退役对齐。
8. **提示**：版本有已知缺陷时，发布工具写 `client_advisories`；不再靠撤回发布来表达。

### 5.13 回退

- **到上一版**：`xlings use xlings <prev>`。
  - 新架构版本切换登记与记录；
  - 回退到旧原生版本时，按 native 目标 exec（N5）。

  入口保持最新。
- **到旧架构客户端**：旧客户端读 default 工作区的 `xlings` 与 `path`（M1 保留了它），布局整数没有提升。
  它不认识的字段原样保留。
- **备份**：只有用户在 `self doctor` 的点名下确认，才会恢复；恢复会丢掉升级之后的改动。

### 5.14 CI 与发布

**发布工作流（`release.yml`，D159、D160）**：

```
version      读 config.cppm 或输入
images       ubuntu：mcpp pack → 两架构的 xlings.oke（一次）
doors        矩阵 linux-x86_64 / linux-aarch64 / macos-arm64 / windows-x86_64：
             .github/actions/toolchain → okb_package.sh door
assemble     bundle_package.sh → bundle.tar.gz、.okb、.sha256、SHA256SUMS
candidates   矩阵（四个系统）：bundle-smoke → okb-smoke → old-upgrade-smoke
release      draft | prerelease | release
index、mirror 仅 release 渠道
```

- 版本只在 `version` 作业读一次，其余作业经 `needs` 取得。
- 候选的三个冒烟在同一格里依次运行，每个系统一个作业：原来四个平台归档候选加三组矩阵共 16 个作业，合为 4 个。
- 旧客户端升级的冒烟（`old-upgrade-smoke.sh`）覆盖 V88–V90：两个 SubOS、改动 default 之后、回退到旧版本。

**CI（D161）**：
- Linux 的 `bundle` 作业取代 `release`：本轮镜像加 Linux 两个架构的门，装配 Linux bundle，运行 bundle 与旧客户端升级的冒烟。
- 主机矩阵与 AUR 作业消费这份 bundle；`tests/e2e/host-matrix/run.sh` 解开归档后运行其根目录的 `bin/xlings self install`，对 bundle 与平台归档同样成立。
- macOS、Windows、aarch64 工作流的结构不变。

**发布的验证（D162）**：草稿 PR 加 `draft` 渠道 → 四个系统的候选 → `prerelease` 渠道与公开资产的安装、升级 →
合入 → `release` → 镜像 → `bump_index.py`。


## 6. 验证项

| 编号 | 验证 | 形式 |
|---|---|---|
| V88 | 旧客户端（2026.12.5.3）建两个 SubOS、各装一个工具，`self update` 到候选版本后：两个作用域的工具 shim 与 `xlings --version` 都是候选版本 | e2e `old-upgrade-smoke.sh`，四个系统 |
| V89 | 接着改动 default（install），使记录过期：非 default 作用域仍然正常 | 同上 |
| V90 | 接着 `use xlings 2026.12.5.3`：两个作用域运行的都是旧原生版本；入口没有降级 | 同上 |
| V91 | 解析链：作用域记录、home 记录、登记、旧客户端形状、native 目标、有登记但不可用（报错）、没有登记（扫描，按版本号排序） | `xlings.entry.resolve` 单元测试 |
| V92 | 在非 default 作用域执行 `self update`、`use xlings`，结果写入 home 选择；rootfs 实例的自有登记优先 | 单元测试加 e2e |
| V93 | 升级之后，每个 overlay SubOS 都有新鲜的 `xlings` 记录 | e2e |
| V94 | 格式步骤失败时恢复它声明的文件；备份目录与清单存在；保留轮转 | 单元测试 |
| V95 | M1 之后，旧客户端（直接运行旧载荷的 `bin/xlings`）能读 home 并切换版本 | e2e |
| V96 | 旧客户端起一个会话，升级之后：`ps` 显示 legacy；`stop` 能结束；`use` 被拒并给出提示；不会出现第二个监督者 | Linux、macOS 的 e2e（有 bwrap 的作业） |
| V97 | 不应答的监督者（pid 活着，不应答）：`ps` 显示 `unresponsive`，`stop` 能结束，`use` 不覆盖 | base 单元测试 |
| V98 | 监督者只删除 `id` 等于自己的 `session.json` | base 单元测试 |
| V99 | `spec_digest_` 的固定输入得到固定输出，`sha256:` 前缀 | 单元测试（金标准） |
| V100 | `self update` 在下载、校验、探测各阶段被中断或失败：home 没有任何改变；在收尾阶段中断，下一条命令补完 | e2e。不在产品代码里加注入点：下载失败用本地 HTTP 源返回错误，校验失败用错误的 sidecar，探测失败用损坏的 okb，中断用读到 `upgrade_phase` 事件后结束进程 |
| V101 | 入口前进：切换到新版本时入口被替换；回退时不降级；Windows 上替换正在运行的入口 | e2e，四个系统 |
| V102 | `--check` 不下载、不改动 home；`--json` 字段齐全 | e2e |
| V103 | 提示：`update` 每次都说；其他命令 7 天一次；公告每天一次，不受 `--update-notice` 影响；非终端与 agent 只有事件 | 单元测试加 e2e |
| V104 | 终端布局：上面各状态的输出与标签对齐；`-v` 的子步骤；非终端没有进度刷新 | e2e 的文字断言（fresh 套件同步更新） |
| V105 | `self migrate --dry-run` 列出步骤与要写的文件；`self migrate` 与懒路径的结果相同 | e2e |
| V106 | 会话内执行 `self update` 被拒绝并说明原因 | e2e |
| V107 | pid 被重用（活着但启动时刻晚于会话）：会话按已结束处理，`stop` 不向它发信号，`use` 起新会话 | base 单元测试 |
| V108 | Windows：入口替换后，所有实例的 shim 运行的都是新入口 | Windows e2e |
| V109 | 提示与一次性提示不改写 home `.xlings.json`；提示之后各实例的记录仍然新鲜 | 单元测试 |
| V110 | 起点集合外的客户端（低于索引下限）：`self update` 失败时什么都没改变，并给出 `quick_install`；`quick_install` 覆盖它的 home 后，home 可用，用户的包与 SubOS 保留 | e2e（发布门禁） |

Ledger 条目（`tests/ledgers/requirements.txt`）：`UPGRADE-ALL-INSTANCES`、`UPGRADE-BACKUP`、`UPGRADE-STEP-ROLLBACK`、
`ENTRY-RESOLVE`、`ENTRY-FORWARD`、`SELF-HOME-SELECTION`、`SESSION-LEGACY`、`SESSION-UNRESPONSIVE`、
`SELF-UPDATE-PHASES`、`SELF-UPDATE-CHECK`、`UPDATE-NOTICE-CADENCE`、`CLIENT-ADVISORY`、`SELF-MIGRATE`、
`SESSION-PID-IDENTITY`、`NOTICE-STATE-OUTSIDE-BASIS`。

## 7. 规范与约定

- **修订** `docs/specs/upgrade-and-compatibility.md`：
  - §1 增加数据三分类；
  - §2 改为升级引擎（备份、失败回滚、全实例派生、三个触发点）；
  - §3 表格增加"旧客户端自升级的登记（2026.12）"与"2026.12 之前的会话"两行；
  - 增加 §5.12 的升级规范。
- **新增** `docs/specs/self-update.md`：阶段、中断与失败、入口前进、提示与公告、`--check`、机器接口。
- **修订**补充八 §5.4、§5.7、D139、D140，以及会话设计"镜像里没有旧的监督者"一句：改为引用本补充。
- **修订** `docs/specs/index-version-contract.md`：指针新增 `client_advisories`（`versions` 用 xpkg 约束的范围语法）。
- **修订** `docs/specs/index-version-contract.md` §3：提高 `requires.xlings.min` 时，按升级规范的起点集合重新确认发布门禁的起点。
- **修订** `docs/specs/interface-ndjson-v1.md`：新增事件 `upgrade_phase`、`upgrade_result`，`update_available` 增加
  `behind`、`advisories`。都在 1.x 内只增不改。
- **命令树**（`libxlings/src/cli/spec.cpp`）：
  - `self update --check`；
  - `self migrate --dry-run`，说明改为"bring this home to this client's format now"；
  - plumbing `__upgrade-finish`、`__session-compat`。

  同步更新 `docs/xlings-skills/xlings-self/SKILL.md`、`xlings-update/SKILL.md`、`xlings-use/SKILL.md`、
  `docs/generated/`，以及 `docs/zh/` 的镜像。
- **lint**：`tools/lint_compat.sh` 的目录表加上 `apps/*/src/compat`。

## 8. 实施计划与任务依赖

**交付**：
- 一个 xlings PR，以 squash 合入。commit 是进度的检查点，不要求逐个可构建；只要求 PR 的最终状态能构建，
  通过 `tools/lint_*.sh`、它涉及的测试与三系统 CI。CI 按阶段推送，不为每个 commit 单独等待；
- base 的会话改动是它的前置 PR，合入 base 的 main 后更新 rev；
- 索引写 `client_advisories` 的工具另提 xim-pkgindex 的 PR，不阻塞本 PR。

**base 前置 PR**（P0）：
- `find()` 的 `unresponsive` 与 `stop()` 的兜底；
- 起新会话前的存活检查；
- 只删除自己 `id` 的 `session.json`；
- `session.json` 的 `protocol` 与 `xlings` 字段；
- `compat::answers/stop` 在镜像里经 `door::program()` 调用 `__session-compat`；
- base 的单元测试（V97、V98）。

**xlings PR 的 commit 顺序**（"验证"一栏是该 commit 的内容对应的验证项，由 PR 的 CI 统一运行）：

| # | commit | 内容 | 验证 | 依赖 |
|---|---|---|---|---|
| 1 | `docs(design): version upgrade (supplement nine)` | 本文档 | —— | —— |
| 2 | `fix(entry): resolve the xlings image from registrations` | `xlings.entry.resolve`、C1、按版本号排序、native 目标、门改为调用它、`lint_compat.sh` 的目录 | V91 | 1 |
| 3 | `feat(self): the xlings selection is the home's` | N1：xvm 对 `xlings` 的特殊处理、`self update` 的判定 | V92 | 2 |
| 4 | `feat(shim): an xlings record in every scope; rebuild every instance` | N3、N4，doctor `--fix` | V93 | 3 |
| 5 | `feat(home): format steps declare writes; backup and step rollback` | N9、B1、M1 `self-registration`、`self migrate` 改为引擎入口、C4 | V94、V95、V105 | 4 |
| 6 | `feat(entry): the entry moves forward with the version` | D150：从 okb 解出门、探测顺序、原子替换、Windows 退避重试 | V101、V108 | 2、4 |
| 7 | `feat(subos): sessions of an older xlings are seen and stopped` | 更新 base rev；门的 `__session-compat`；`sha256:` 摘要；`ps`/`use`/`stop` 的 legacy 与 unresponsive；升级待办 | V96、V99 | P0、4 |
| 8 | `feat(self): self update in phases, finished by the new version` | D149、D154：阶段与渲染、`__upgrade-finish`、中断恢复、会话内拒绝、空间检查 | V100、V102、V104、V106 | 5、6 |
| 9 | `feat(notice): update notice cadence and client advisories` | D151、D152：节流、`update` 的状态行、公告读取、事件 | V103 | 8 |
| 10 | `test(upgrade): old clients, every SubOS, sessions, rollback` | `old-upgrade-smoke.sh` 扩展、候选门禁场景、fresh 套件的文字、ledger 条目 | V88–V90、V96 | 2–9 |
| 11 | `ci(release): one cross-platform archive; six stages` | D159–D161：`release.yml` 六段、`.github/actions/toolchain`、Linux CI 的 `bundle` 作业、主机矩阵与 AUR 改用 bundle、`linux_release.sh` 等单文件装配退出发布 | 草稿发布（D162） | 10 |
| 12 | `docs(specs): upgrade engine, self update, advisories` | §7 的规范、agent 文档、`docs/generated`、`docs/zh`、补充八与会话设计的修订 | `test_libxlings_docs`、lint | 11 |
| 13 | `release: <version>` | `mcpp.toml`、`libxlings/mcpp.toml`、`config.cppm` 的版本 | 草稿与预发布（D162） | 12 |

**关键路径**：1 → 2 → 3 → 4 → 5 → 8 → 9 → 10 → 11 → 12 → 13。6 在 4 之后可以与 5 并行；P0 与 2–6 并行，7 在 P0 合入之后进行。

**阶段与 CI**：
- 阶段一（commit 2–9）：本地构建与相关单元、e2e 测试；推送草稿 PR，跑一次三系统 CI。
- 阶段二（commit 10–12）：测试、CI 与发布工作流、规范；推送，跑 CI。
- 阶段三（commit 13）：版本号；在 PR 分支派发 `release.yml` 的 `draft`，再派发 `prerelease`（D162），验证资产与安装、升级。
- 阶段四：自审，修正，PR 转为可合入。

**发布**（PR 合入之后）：
1. 修复版通过包含 V88–V90、V96 的候选之后，镜像资产，用 `bump_index.py` 写入新版本与 `latest`（D158）；
2. `2026.12.17.1` 没有用户，不需要为它写公告；`client_advisories` 的写入工具在以后有已知缺陷的版本时启用。

## 附录 A：多角度检查

| # | 角度 | 发现 | 处理 |
|---|---|---|---|
| A1 | 修复的送达 | 解析链的修复在入口里，而新架构的升级从不替换入口，所以修复到不了已安装的 home | D150 入口只前进，作为本设计的必需项；2026.12.17.1 没有用户，本次没有存量需要补救 |
| A2 | 提示频率 | 发布接近每天一版，"每版本一次"就是每天一次 | D151 改为按时间节流（7 天），显示落后几个版本 |
| A3 | 收尾与锁 | 父进程持锁时启动新版本收尾，会造成死锁 | D149：收尾前释放锁；收尾按"另一个 xlings 持锁就交给下一条命令"处理 |
| A4 | 回退到旧客户端 | M1 改写登记可能让旧客户端读不懂 | 保留 `path`，与 `record-identity` 的做法一致；V95 |
| A5 | 备份的隐私与空间 | 备份含路径与设置 | 只留在 home 里，KB 级；`self log --bundle` 不带它；不包括用户数据 |
| A6 | 会话内 | 会话内 home 只读，`self update` 与升级引擎都写不了 | 会话内拒绝 `self update`；升级引擎在会话内不运行（规范 §2） |
| A7 | 公告的覆盖面 | 2026.12.17.1 与旧客户端读不懂 `client_advisories` | 只对以后的版本生效；`2026.12.17.1` 没有用户，暴露窗口由修复版写入索引关闭（D158） |
| A8 | 旧门加新镜像 | 门里没有 `__session-compat` 时，镜像经代理会失败 | 按不应答处理（N7），仍能看见和停止 |
| A9 | 行为变化 | 在非 default 作用域 `use xlings` 的语义变了 | 写进规范与 `xlings-use` 文档；rootfs 自有登记优先；V92 |
| A10 | Windows 正在运行的入口 | `self update` 本身就运行在入口进程里 | 改名让位可以替换正在运行的 exe；杀毒软件占用时退避重试，失败就记为待办 |
| A11 | `--check` 的网络 | 需要读指针 | 只同步指针，不下载载荷；离线时说明读不到，退出 0，不报错 |
| A12 | PR 的规模 | 一个 PR 包含 11 个 commit | commit 只是进度检查点，squash 合入，只要求最终状态通过；base 前置；索引工具另提；CI 按阶段推送 |
| A13 | 0.x 搬移进入引擎 | 旧的 `self migrate` 行为要保留 | 改为 compat 格式步骤，`needed` 判定与原来一致 |
| A14 | 新客户端以后的形态 | `format="ok"` 载荷只有 okb，而以前的回退依赖 `lib/<arch>/xlings.oke` | 解析链认 okb（D144）；store 扫描只用于没有登记的情况 |
| A15 | 文字断言 | 输出措辞改变会让 main 上的 fresh 套件失败 | commit 10 同步更新 `tests/fresh-install` 与 e2e 的断言 |
| A16 | 旧 home 的选择不在 default | 旧客户端如果在别的活动 SubOS 里执行过 `self update`，`xlings` 的选择只在那个工作区，home 选择为空，解析链走到"没有登记" | C1 加上 `activeSubos` 回退，M1 把选择收拢到 default（D147） |
| A17 | 步骤回滚的范围 | 用升级前的备份恢复失败的一步，会连同前面已成功、写同一文件的步骤一起撤销 | 每一步执行前另取快照，回滚只用这份快照（D146） |
| A18 | 记录被写入即过期 | 提示的记忆与升级记录写入 home `.xlings.json`，而它在每条记录的 basis 里：每提示一次，所有 shim 都退回加载镜像 | 提示状态移到 `state/notices.json`；升级引擎先写记录、再重建（D151 ⑥、§5.4）；V109 |
| A19 | pid 重用 | "pid 活着就拒绝"与"兜底结束沙箱"在 pid 被重用时会误判，甚至向无关进程发信号 | 启动时刻核对身份，旧会话用 `/proc/<pid>/stat`；身份不符就当已结束，绝不发信号（D148）；V107 |
| A20 | Windows 的 shim 是硬链接 | 入口替换后，各实例的 shim 仍指向旧入口的文件对象 | 替换之后重新链接所有实例的 shim（D145、D150）；V108 |
| A21 | 入口版本的读法 | 运行无内容门得到的是镜像的版本，不是门自己的版本，无法用来判断"只前进" | 门嵌入构建标记 `XLINGS_DOOR_BUILD`，按扫描入口标记的方法读取，不运行（D150） |
| A22 | 门调门 | native 目标若是另一个门（bundle 版本 payload 的 `bin/xlings`），exec 它会再次解析 | 带入口标记的 native 目标改用它载荷里的镜像（D144） |
| A23 | 项目声明 | 在项目里 `install xlings` 会把 xlings 写进项目的 `xlings.toml` | `xlings` 从不写进声明，作用于 home（D143、§5.2） |
| A24 | 测试注入点 | 在产品代码里加失败注入点，会在发布版里留下测试专用的入口 | 用外部手段制造失败：本地 HTTP 源、错误的 sidecar、损坏的 okb、按事件结束进程（V100） |
| A25 | 入口的写者 | 入口替换若另写一套，就会与 `xlings.core.entry_binary` 的"唯一写者"规则冲突 | D150 经由 `entry_binary` 替换 |
| A26 | 系统包部署 | 入口属于系统包时，替换它就越权了 | D150：系统包的入口不替换，沿用 `self update` 现有的拒绝逻辑 |
| A27 | 起点集合与索引下限 | 只按时间取窗口会包含索引下限以下的客户端（今天的 6 个月窗口含 `0.4.52` 起的版本），而它们读不到最新快照，承诺做不到 | 起点取"6 个月"与"索引下限"的交集；集合外的客户端只承诺失败时什么都不改变，并给出 `quick_install`；V110 |
