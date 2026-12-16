# 版本拓扑与原生入口：xlings 以 ok 镜像发布的收敛方案（补充五）

- 日期：2026-12-14。状态：E1 到 E15 已采纳并已实现（E8、E9 按补充六 D100 实施，N1 到 N3 与两种发布形态见 `2026-12-14-subos-service-and-layering-design.md` §5.10；E13 自有的 ELF 读写模块 okelf，E15 见 C1）；验证项 V40 到 V49 见 §6。
- 范围：xlings 本轮以原生 ok 镜像发布，PR #768 带发布版本号，按发布标准推进（E14）；版本拓扑（XVGraph）与依赖的
  绑定；xpkg 规范与 libxpkg 的配合改动；xim-pkgindex 的文档在 libxpkg 发布之后更新。luban 本轮以配合为主
  （D89 的边界不变）。
- 依据：主方案 `2026-12-11-ecosystem-unified-design.md`（§5.5 登记、§7 格式与运行器、§8.3 分发）、收敛方案
  `2026-12-13-ecosystem-convergence-design.md`（D78 到 D89）、xlings eco/split 的现状（5c88027e）、xpkg 规范
  （libxpkg 0.0.72）。

## 1. 问题

1. **版本切换只看自己。** `xlings use X v` 的计划只处理 X 所在发布组的成员（`switch_plan`），不看谁依赖 X。
   库依赖由 RPATH 绑在具体的 payload 上，不受切换影响；只调用程序的依赖（A 运行时执行 `x`）经 PATH 取到的是
   当前作用域的活动版本，切换之后 A 可能在它不支持的版本上运行，而没有任何提示。删除有反向依赖的检查
   （`removal_check`：链接、只调用、运行器），切换没有。
2. **依赖只能按平台声明。** xpkg 的 `deps` 只在平台表上（§4.8），版本条目不能带依赖。一个包的不同版本依赖
   不同的东西（编译器的新版本要求新的 C 库）时，无法表达，只能拆成不同的包名，或把约束放宽到不正确的程度。
3. **范围没有上界的写法。** §4.8 的约束只有精确、前缀、`>=`、`^`、`~`；"1 到 3"无法写出。客户端的解析器已经
   接受 `<`、`<=` 与空格分隔的合取（`>=1 <4`），规范没有写；`runner` 的写法（`xim:okrun>=0.7.1`）与 deps 的
   （`name@<约束>`）不一致。
4. **依赖关系没有一个整体。** 每个 payload 的 `.xlings-resolution.json` 各自记录它解析到的依赖，散在 store 里；
   要回答"谁依赖 X、要求什么范围"，需要扫描全部已安装包并读每个配方，即 O(N) 次磁盘读。
5. **ok 形态的启动链太长。** 现在的 okb 包是一个目录：`bin/xlings`（`mcpp pack` 写的 sh 启动器，经脚本改写才
   传 `--argv0`）、`lib/<arch>/xlings.oke`、`libexec/xlings/<os>-<arch>/xlings-door`，运行器 okrun 要求在 PATH
   上。每次经 shim 启动都要走"启动器 → okrun → 完整镜像 → 分发 → exec"；Windows 上 shim 必须是 `.exe`（V39）。
6. **没有单文件的发布物。** 用户拿到的应当是一个文件：运行它即得到一个可用的 home。
7. **ELF 的改写依赖外部的 patchelf。** Linux 上第一次安装动态链接的包时，要先从网络取 `xim:patchelf`；每个文件
   一到三次进程启动；patchelf 0.18 在增长解释器或 RPATH 时损坏过索引中的 Go 程序（lazyssh、pet）与 claude 的
   程序，相应的配方只能绕开它。

## 2. 事实

| 项 | 现状 |
|---|---|
| 登记 | `VersionDB`：程序名 → 版本键 → `VData`（payload 身份与 `dir`、`format`、`runner`、`runs`、发布组）。作用域的选择是 `Workspace`（程序名 → 活动版本），home、环境、项目逐层合并 |
| 依赖的记录 | `<payload>/.xlings-resolution.json`：`deps[]`（name、version、spec、install_dir、libdirs） |
| 运行器 | 每个程序的 `runner` 是一个条件；`runner::resolve` 的顺序：精确 → 作用域 `[runners]` → 内置行 → 活动版本 → 满足条件的已装最高版本 → 需要安装。每次启动时解析 |
| 删除的保护 | `removal_check`：链接者、只调用者（没有其他满足约束的版本时）、运行器（没有其他运行器时），`--force` 越过 |
| 约束文法 | 客户端 `semver::parse_range`：精确、前缀、`1.2.*`、`^`、`~`、`>`/`>=`/`<`/`<=` 的空格合取；规范 §4.8 只写了其中一部分 |
| ELF 的改写 | libxpkg 的 `elfpatch.lua` 调用外部 patchelf（`xim:patchelf@0.18.0`，静态链接，1.2 MB）：`--set-interpreter`、`--set-rpath`（`--force-rpath` 写 DT_RPATH）、`--set-soname`、`--add-needed`（只用于 `host_link_interposer`）；读取已在进程内完成（base 的 `luban.elfread`，504 行）。Linux 上的安装在缺少 patchelf 时先装 `xim:patchelf`（`commands_install`、`bundle`、`self install`） |
| okb 包 | `mcpp pack --pkg-format okb`：两种架构的镜像、启动器；`okb_package.sh door` 放入各系统原生的 `xlings-door`。okrun 是静态链接的单文件（1.4 MB） |
| 门 | `apps/door`（`xlings-door`）：镜像做不到的宿主调用（身份、所有者、管理员权限、受限 worker 的启动） |
| 进程内运行镜像 | openkal-image 的 libokrun（`openkal-run` 0.8，Apache-2.0）：`okrun_run_file`、`okrun_run_bytes`、`okrun_run_okb_bytes` 在调用者的进程里装入并进入一个镜像；`carried` 是自带镜像的程序（M3）；`loader` 是镜像启动另一个镜像文件时经过的程序；`okrun_open_library` 装入 `.okso` 库供原生程序调用（openkal-bind）。okrun 程序本身就是 libokrun 加几行 `okrun_main` |
| 预算 | R9：shim p95 ≤ 3 ms，`--version` p95 ≤ 10 ms（主方案） |

## 3. 原则

1. **图是事实，环境是视图。** 依赖关系只在一个地方成立，即 XVGraph；PATH、环境变量、shim 记录都是由它推出的
   派生状态。外界改动这些派生状态时，以图为准检查和修复。
2. **默认覆盖大多数情况，声明覆盖其余。** 什么都不写的配方得到安全的行为；需要不同的语义时显式声明。作用域的
   配置只能在已声明的选择之间选，不能把选择带进命令。
3. **一个机制。** 运行器、程序依赖、库依赖是同一种边的不同种类，用同一种约束文法，由同一个解析函数选版本。
4. **原生只留一层。** 完整的逻辑只有 ok 镜像这一份；原生部分只做操作系统要求原生程序才能做的事（shim、宿主
   之门），每个系统一个程序，同一份源码。
5. **旧客户端不被误导。** 规范的新字段在旧客户端上要么被拒绝并说出需要的版本，要么无害；home 的格式只向前。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| E1 | **XVGraph**：全局的版本拓扑是三维的（包、版本、依赖边）。节点是（包，版本），边从依赖方的（包，版本）指向被依赖的**包**，带版本范围与种类。一个作用域（subos、环境、项目）的当前状态是一个平面：每个包至多一个活动版本，加上这个平面上的绑定 | 边连到具体版本（把范围展开）：边数随版本数成倍增长，范围一变就要重写；每个 subos 存一份图：重复存储，且彼此漂移 | 已采纳 |
| E2 | **边的种类**：`linked`（RPATH 绑定具体的 payload）、`bound`（运行时依赖的默认：依赖方运行在它解析到的版本上）、`follow`（跟随作用域的活动版本，受范围约束）、`runner`（程序格式的运行器，§7 不变）。种类由配方声明，默认 `bound`；作用域可以在 `[bindings]` 里把 `bound` 改为 `follow` 或反之，不能带进命令。绑定是 store GC 的根 | 只做检查不做绑定：`use` 会让依赖方在错误的版本上运行；全部绑定、不留 `follow`：插件、构建封装这类本来就该跟随用户选择的依赖无法表达 | 已采纳 |
| E3 | **一个解析函数**：`runner::resolve` 推广为 `xvm::graph::resolve(edge, plane)`，顺序是：精确版本 → 作用域配置 → 已绑定且仍满足范围的版本 → 活动版本（`follow`）→ 满足范围的已装最高版本 → 需要安装。运行器是 `kind = runner` 的一条边；`runner` 的条件与 deps 用同一种约束文法（§5.3） | 运行器与依赖各用一套规则：两处行为会分叉，测试也要翻倍 | 已采纳 |
| E4 | **`bound` 的执行**：每个有 `bound` 边的依赖方有一个绑定视图（派生状态），里面只有它所绑定的名字；每个名字是一个固定到绑定版本的 shim（E7、E8），被绑定的程序自己的运行器与绑定因此照常生效。依赖方被分发时，绑定视图放在 PATH 的最前面；这一前缀写进依赖方的 shim 记录，分发时不再解析。调用者改动环境（重置 PATH、`env -i`）不影响依赖方：前缀由入口在 exec 之前写入 | 把被绑定版本的整个 bin 目录放到 PATH 前面：会带进依赖方没有声明的其他程序；只靠 PATH 的先后：调用者改了 PATH 就失效，而且无法检查 | 已采纳 |
| E5 | **`use` 的检查**：在当前平面的可达集合（活动版本，加上它们经 `bound` 边可达的版本）上，对这次会移动的每个成员，沿入边走一层（切换 X 不改变依赖方的版本，所以依赖方的依赖方不受影响）。遇到 `bound` 边：这次切换造成新的不一致时提示一次（"x 现在是 4.0；A 仍用 2.1，它要求 `>=1 <4`"），运行时不再提示。遇到 `follow` 边：可选的版本是各入边范围的交集，交集外的版本被拒绝，提示码为 `xvm.use_breaks_dependent`，给出三条出路：交集内的已装版本、`--force`、`xlings subos new <n> --from <当前>` 之后在新环境里切换 | 只告警不拒绝：`follow` 依赖方会静默损坏；拒绝 `bound` 的不一致：用户就无法在不影响已装工具的前提下切换自己用的版本 | 已采纳 |
| E6 | **xpkg：版本条目带 `deps`**：一个条目的 `deps` 按字段（`runtime`、`build`）整体替换平台表的同名字段，不合并；别名跟随 `ref`；`inherits` 照常。依赖项可以写成表：`{ "x@>=1 <4", bind = "follow" }`；字符串项等于 `bind = "bound"`（运行时依赖）。用到条目 `deps` 或表形依赖项的条目，必须写不低于本特性版本的 `min_client`（检查器规则 `deps-min-client`）。`runner` 仍须出现在运行时 deps 里（`runner-dep`） | 合并语义：删除一个依赖要另造语法，读者还得在两处拼出结果；不把守 `min_client`：旧客户端会忽略条目的 deps，或者读不懂表形依赖项，装出错误的闭包 | 已采纳 |
| E7 | **shim 记录**：每个作用域、每个名字一份预先算好的记录（每个名字一个文件，分发只读一个小文件）：目标文件、格式、运行器命令（已展开）、绑定视图前缀、作用域变量、所依据文件的签名（大小、修改时间）。唯一的写者是 `sync_shim_tables`。分发时读记录，直接 exec；签名不符时交给完整的 xlings 解析、执行并写回（主方案 §8.3） | 分发时解析：每次启动都要读 DB、解析运行器与依赖，超出 R9；整张表一个文件：一千个名字时，每次启动都要解析几百 KB 的 JSON | 已采纳 |
| E8 | **原生入口**：`xlings-door` 是每个系统唯一的原生程序，链接 libokrun，有三个角色。按 argv0 分发的 shim：`xlings` 本身也是一个 shim，它的记录指向活动的 xlings 版本；ok 格式的目标在入口的进程里装入并进入（`okrun_run_file`），不再 exec 一个 okrun 程序，条件是入口所带的 libokrun 满足该程序的运行器条件，否则 exec 它绑定的 `xim:okrun` 版本（E3）。`okrun` 角色（以 `okrun` 之名调用时即 `okrun_main`）：作为镜像启动其他镜像文件时的 `loader`。`__door ...` 是宿主之门。`xlings` 的记录缺失时，入口取 store 中最高版本的 `xim:xlings` 进入，由它重写记录。去掉 `xshim.oke`（X5b）；`xim:okrun` 包变为可选，只在程序要求入口所带版本以外的运行器时安装 | 只做分发的小镜像：仍要启动 okrun 与镜像，满足不了 R9；入口 exec okrun 程序：每次多一次 exec 与一次程序装入；让 okrun 兼做分发：通用的运行器里会掺进 xlings 的记录格式 | 已采纳 |
| E9 | **单文件分发**：发布物是一个文件 `xlings`（Windows 上是 `xlings.exe`）：原生入口自带 xlings 的 okb（libokrun 的 `carried`，M3），不经安装即可运行；另带索引快照与 home 的初始布局说明。这些内容以链接段的形式嵌入：每个目标一个汇编单元（`.s`，用 `.incbin`；放在 ELF 的 `.rodata`、Mach-O 的 `__DATA,__const`、COFF 的 `.rdata`），由清单按目标选择，由 `build.mcpp` 在构建时写出；没有预处理器分支。首次运行时，入口直接从自身的段进入 xlings（`okrun_run_okb_bytes`），由它把 okb 作为 `xim:xlings` 的 ok 形态装进 store，写出 home 的布局、登记与 shim 记录；`<home>/bin/xlings` 是 store 里不带内容的入口。单文件此后不再被读取。ELF 的改写在进程内（E13），不需要附带任何工具 | 追加在文件尾（自解压尾部）：Mach-O 的签名不覆盖尾部数据，签名后再追加会让 `codesign` 的严格校验失败；首次运行时下载镜像：离线机器无法安装；把单文件复制进 home：每个 home 多存一份内容；另带 okrun 程序：入口已经带着 libokrun | 已采纳 |
| E10 | **升级**：`xlings self update` 取新版本的包（ok 镜像与入口），装进 store，切换活动版本，重写 `xlings` 的 shim 记录；入口文件的替换是原子的（`atomic_replace_executable`）。旧版本作为包保留到 GC，回退就是 `xlings use xlings <ver>`。旧客户端的 `self update` 所取的归档，名字与目录约定不变，归档里的 `bin/xlings` 是新版本的单文件；它在第一次运行时完成迁移（E12） | 在入口里写死镜像路径：每次升级都要改入口；为 ok 形态另起归档名：旧客户端升级不到 | 已采纳 |
| E11 | **范围**：本轮实现 E1 到 E10；luban 只做配合（根会话已经在 luban 实现；xlings 侧删除根会话的组装放在 okb 发布之后，见 §7）；xim-pkgindex 的文档与检查规则在 libxpkg 发布之后更新 | 同时改 luban 的根会话：会与 okb 发布争用同一条关键路径 | 已采纳 |
| E12 | **home 格式**：shim 记录、XVGraph 的索引、绑定视图、`[bindings]` 都是派生状态或新增的键；旧客户端读到的 home 仍然可用（它忽略新文件，按旧逻辑分发）；`layout` 不上升。新增格式步骤 `version-graph`：首次运行时从现有的登记与 `.xlings-resolution.json` 建出 XVGraph 的索引、绑定视图与 shim 记录，幂等，并留有记录 | 上升 `layout`：旧客户端会被拒绝，回退变得困难 | 已采纳 |
| E13 | **自有的 ELF 读写模块 `luban.okelf`，取代 patchelf**：base 的目录 `libs/okelf`，包与模块 `luban.okelf`（取代 `luban.elfread`，使用方本轮一并迁移），在进程内读写 ELF，并以同一个核心读取 ok 镜像（ok 镜像是带 openkal 笔记的 ELF 共享对象）。写操作按 xlings 与 libxpkg 用到的集合：解释器、RPATH/RUNPATH（设置、追加、删除、收缩、强制为 DT_RPATH）、soname、DT_NEEDED（添加、删除、替换）；读操作是这些字段与 ok 镜像的笔记。ok 镜像只读不改（签名覆盖它的字节，它的名字由运行器解析）。每次写入先写临时文件，重新读取并校验结构与字段之后才原子替换，失败时原文件不变。规模 3,000 行以内。libxpkg 经宿主端口（`HostPorts`）使用它，`elfpatch` 不再查找 patchelf；xpkg 的钩子环境增加 `elf` 接口，配方不必再直接调用 patchelf。xlings 不再自动安装 `xim:patchelf`；它仍是索引里的普通包，声明了它的配方照常可用 | 继续调用外部的 patchelf：一个启动依赖、逐文件的进程，以及已知的损坏；由生态构建 patchelf（openkal-patchelf）：依赖与损坏仍在，只换了来源；把 patchelf 装入进程：GPL-3.0，且上游没有 C 接口 | 已采纳 |
| E14 | **PR #768 带发布版本号，以发布为目标推进**：R1 开始时把版本定为当天的 `YYYY.M.D.1`（`mcpp.toml` 与 `src/core/config.cppm` 一起改；先查 `gh release list`，避免版本已被占用）。达到发布标准（§7 的 R1 门槛）后，由所有者 review 并合入；合入之后的发布、CN 镜像、索引按 AGENTS.md 的流程进行 | 合入之后再定版本：PR 的 CI 验证不到发布物；用 `.0`：`.0` 保留给专门的正式发布，可以由所有者改定 | 已采纳 |
| E15 | **兼容代码集中在 compat 目录**：只为旧版本存在的代码（读旧布局、旧记录、旧配方写法、旧客户端的协议）放在各包的 `compat/` 目录（xlings：`src/core/compact/` 改名为 `src/compat/`，模块 `xlings.compat`；`modules/<m>/src/compat/`；libxpkg 已有的 `xpkg-compat` 归入 `src/compat/`）。每一项在 `vYYYY_M` 命名空间里，带 `COMPAT(<起始版本> → <移除版本或 permanent>)` 标记；调用点只经 `compat::vYYYY_M::` 调用。新增检查 `tools/lint_compat.sh`：`COMPAT(` 标记只出现在 compat 目录内。本轮新增的兼容（`version-graph` 格式步骤、没有边种类的旧登记按 `bound` 读、`runner` 中省略 `@` 的旧写法）一律写在那里；现有的散落兼容代码（`main.cpp`、`shim_identity`、`doctor_detect`、`init`、`xvm/commands`、home 的旧布局读取）本轮迁入。上游移植的适配不属于这里：它在移植仓库的 `port/`（E13） | 就地标注、不集中：移除时要全仓搜索，遗漏会长期留存；按主题分散在各模块的 legacy 文件里：同一版本的兼容散在多处，无法一次删除 | 已采纳 |
| E16 | **映像在 Windows 上的解包**：目的目录以卷名开头（`C:/…`）时，libarchive 的符号链接检查逐段 `lstat`，第一段是 `C:`，映像的 C 库对这个名字应答 `EINVAL`（不是 `ENOENT`），libarchive 视为致命，每个归档因此都解不开。此时由 xlings 沿目的目录向下检查每一层不是链接（`ExtractOptions::LinkWalk`，条件是目的目录有卷名），并关闭 libarchive 的 `SECURE_SYMLINKS`；原生的 Windows 也在其内，因为 libarchive 的 Windows 写入器无视这个标志，经它自己建的链接写出了目的目录之外的文件（`EXTRACT-NO-THROUGH-LINK` 的用例在 Windows 的原生通道上发现了它）；其余情形不变，两种检查对同一归档得到同一棵树、拒绝同一个成员。C 库对系统不能容纳的名字应答 `EINVAL` 是上游的缺陷，登记在 xlings#741 | 解包前改变进程的工作目录再用相对路径：进程内全局状态，与其他线程相争；去掉检查：归档里的链接可以把其后的成员带出目的目录；等待 C 库修正：在此之前 Windows 映像无法安装任何带归档的包 | 已采纳 |

## 5. 设计要点

### 5.1 XVGraph

**模型。**

```
节点  N = (package, version)                              -- 全局，一个 home 一份；版本是第三维
边    E = (from: N, to: package, range, kind, phase)       -- kind ∈ {linked, bound, follow, runner}；phase ∈ {runtime, build}
平面  P(scope) = { package → 活动版本 } ∪ { (from, to) → 绑定的版本 }   -- 一个作用域一份，二维
可达  R(P) = P 的活动版本 ∪ 它们经 bound/linked/runner 边、按 P 的绑定可达的版本（取闭包）
```

- 节点与边属于 home（store 是 home 的），所有作用域共享；平面是作用域的选择与绑定，叠在图上，不复制图。
- 边上保存声明的范围，不展开成版本到版本的边；多个依赖方用到同一个范围时只存一次（按文本去重，内部以编号
  引用）。
- `linked` 边的目标版本在安装时就确定了（RPATH），在图里记为"已绑定、不可重绑"。`bound` 的绑定存在平面里，
  可以按 E3 的规则在范围内重绑（被绑定的版本被删除时，或 `update` 带来范围内更新的版本时），无需重装依赖方，
  重绑时提示。
- 任何平面里的绑定都是 store GC 的根；`removal_check` 把 `bound` 边当作"只调用者"处理（规则不变）。

**存储。** `<home>/data/xvgraph.json`（派生状态，`self doctor --fix` 可以从登记与 `.xlings-resolution.json`
重建）：

```json
{ "schema": 1,
  "ranges": [">=1 <4", "^2", "..."],
  "nodes": { "xim:a@1.2.0": { "edges": [{"to": "xim:x", "range": 0, "kind": "bound", "phase": "runtime"}] } },
  "into":  { "xim:x": [["xim:a@1.2.0", 0, "bound"], ["xim:b@2.0.0", 1, "follow"]] } }
```

`into` 是反向索引，`use X` 的检查只读 `into["X"]`，代价是 O(入度)。平面存在作用域的状态文件里（`bindings` 键）。

**检查。** 对平面 P 与一次切换 Δ（发布组的所有成员）：

```
for m in Δ:                                    -- 每个会移动的成员
  for (dep, r, kind) in into[m.package]:
    if dep ∉ R(P): continue                    -- 不在这个平面上运行的依赖方不受影响
    if kind == follow and m.version ∉ r: 冲突(dep, r)
    if kind == bound and P.binding(dep, m.package) ≠ m.version: 记下不一致（这次切换新造成的才提示）
允许(m.package) = ∩ { r | (dep, r, follow) ∈ into[m.package], dep ∈ R(P) }
```

深度为一的理由：切换 X 不改变任何依赖方的版本，依赖方的依赖方所看到的依赖方没有变。传递的影响只来自发布组
（同组的成员一起移动，各自检查一遍）。范围是约束的合取，交集就是把约束拼在一起，再比较最高下界与最低上界即可
判空。

**环境变量的干扰。** PATH 前缀与 shim 记录都是推出来的结果，可能被调用者的环境改动：调用者重置 PATH、脚本里
`env -i`、用户在 shell 里把别的目录放到前面。对策：
- 依赖方的绑定视图前缀由入口在 exec 之前写入目标的环境，不从调用者的 PATH 解析这些名字；
- `self doctor` 用 XVGraph 检查每个平面：活动版本是否满足所有 `follow` 入边，每个 `bound` 绑定是否仍有 payload，
  绑定视图与 shim 记录是否与图一致；不一致时报告，由 `--fix` 重建派生状态；
- `info <pkg>` 列出它的每条边：种类、范围、绑定到的版本及原因（运行器已经这样列出）。

**性能。** 索引在安装、删除、切换的事务里增量更新（只改动涉及的节点与 `into` 条目）；读取是一个 JSON 文件
（5,000 条登记的 home 预计在 1 MB 以内，由 V40 实测）。分发不读 XVGraph，只读 shim 记录（E7）。

### 5.2 绑定边：接口、语义与默认

| 场景 | 配方写法 | 默认行为 | 可选 |
|---|---|---|---|
| 依赖一个库 | `deps = { runtime = { "zlib" } }`，被依赖的包有 libdirs | `linked`：RPATH 指向解析到的 payload | — |
| 运行时调用一个程序 | `deps = { runtime = { "x@>=1 <4" } }` | `bound`：依赖方运行在它解析到的 x 上；用户 `use x 4` 时只提示 | 作用域 `[bindings] "a.x" = "follow"` |
| 必须跟随用户的选择 | `{ "x@>=1 <4", bind = "follow" }` | `follow`：用活动版本，交集外的切换被拒绝 | 作用域 `[bindings] "a.x" = "bound"` |
| 程序格式的运行器 | `xvm.add('p', { format = 'ok', runner = 'xim:okrun@>=0.8' })` | `runner`：按 E3 选版本 | `[runners]` |
| 构建时依赖 | `deps = { build = { "cmake" } }` | 只在钩子运行时可见，不进平面 | — |

- `[bindings]` 的键是"依赖方包名.被依赖包名"，值只能是 `bound` 或 `follow`；未知的键与非法的值按 XT-23 拒绝。
- 一个程序既被用户直接调用、又被别的包 `bound` 时，两者可以是不同的版本：这是 E2 有意的语义（与 Nix 一致），
  由 `use` 的一次性提示与 `info` 的边列表让用户知情。
- 绑定视图经 PATH 传给依赖方的子进程：A 启动的子进程看到的 `x` 也是 A 的绑定版本。对编辑器、终端复用器这类
  会为用户启动 shell 的程序，这不是想要的结果；这类包应声明 `follow`，或由作用域翻转。V46 抽样确定这类包有
  多少，以及默认是否需要按类别调整。

### 5.3 xpkg 规范与 libxpkg 的改动

规范（`docs/spec/xpkg.md`，在 libxpkg 仓库；xlings 的 `docs/specs/xpkg.md` 是它的副本）：

1. §4.8 约束文法写全：精确、前缀、`1.2.*`、`^`、`~`、`>`/`>=`/`<`/`<=` 以及它们的空格合取（`>=1 <4`），
   与客户端已经实现的一致。名字与约束之间用 `@` 分隔，`runner` 与 deps 是同一种文法（`xim:okrun@>=0.7.1`）。
   已发布的配方中省略 `@` 的写法（`xim:okrun>=0.7.1`）照旧读取，作为兼容（E15），检查器报警告
   `constraint-without-at`。
2. §4.3 条目可以带 `deps` 字段，形状与平台表的 `deps` 相同，按字段（`runtime`、`build`）整体替换平台表的
   同名字段；不能写在按架构的映射里，也不能写在别名上（别名取 `ref` 所指条目的）。
3. §4.8 依赖项可以是字符串，也可以是表 `{ "<name>[@<constraint>]", bind = "bound" | "follow" }`；`bind` 只对
   `runtime` 有意义，写在 `build` 上是检查错误；未写时为 `bound`。
4. §4.9 解析：取依赖时先取条目的 `deps`，没有时取平台表的（含 `inherits`）。
5. 检查器的新规则：`deps-min-client`（条目用到条目 `deps` 或表形依赖项，却没有写不低于本特性版本的
   `min_client`，报错误；平台表上的表形依赖项，要求用到它的每个条目都满足）、`bind-on-build`（错误）、
   `bind-unknown`（错误）。比 `min_client` 这一特性本身还旧的客户端，由索引的客户端下限挡住。
6. 规范的版本：libxpkg 0.0.73（spec 3 不变，新增的字段由 `min_client` 把守）。

libxpkg 的实现：加载器读条目的 `deps` 与表形依赖项，`PlanNode`/`Package` 给出边的种类；检查器加三条规则；
一致性用例覆盖替换语义、别名、合取范围。xlings 依赖 `mcpplibs.xpkg = "0.0.73"`。

### 5.4 shim 记录与原生入口

每个作用域的 shim 目录旁有一个记录目录，每个名字一个文件（派生状态，`sync_shim_tables` 是唯一的写者）：

```json
{ "name": "a", "file": "<home>/data/xpkgs/xim-x-a/1.2.0/bin/a", "format": "native",
  "run": [],
  "path_prefix": ["<home>/data/bound/xim-x-a@1.2.0.<plane>/bin"],
  "env": {"A_HOME": "..."}, "basis": [["<home>/subos/default/.xlings.json", 1834, 1765700000]] }
```

ok 格式的目标，`run` 为 `["@in-process"]`（入口所带的 libokrun 满足运行器条件时）或展开后的运行器命令
（`[".../xim-x-okrun/0.8.0/bin/okrun", "--argv0=a", "--", "${file}"]`）。
入口（argv0 为 `a`）的步骤：定位作用域（项目 > 环境 > home，规则不变）→ 读记录 → 校验 `basis` → 设置环境 →
exec `run` 或 `file`，或者在本进程里进入镜像（`okrun_run_file`，`loader` 为入口的 `okrun` 角色）。记录缺失或过期时，exec 完整的 xlings（`xlings __dispatch a ...`），由它解析、执行并写回。
入口不链接 xlings 的核心模块，只链接 base 的平台层、libokrun 与一个读取记录的模块（`xlings.entry.record`），
体积约 1.5 MB（libokrun 与本系统的 openkal 实现占大部分；okrun 程序是 1.4 MB）。Linux 与 macOS 上 shim 是指向
入口的符号链接；Windows 上是硬链接（V44），不是副本。入口带着的 libokrun 是一个运行器版本：它在图里是
`xim:okrun@<该版本>` 的内置节点，按 E3 参与选择。

两点约束：Windows 的硬链接指向入口文件的那一个版本，入口升级后由 `sync_shim_tables` 重建这些硬链接（`self doctor`
检查它们是否指向活动的入口）；声明了 `[isolation]` 的作用域（XC6），其记录标为受限，入口把这类启动交给完整的
xlings（`__dispatch`），由它经 base 的环境套件启动，入口本身不链接沙箱。

### 5.5 单文件分发与首次运行

构建（每个系统一次）：
1. `mcpp pack` 产出本系统架构的 xlings okb 与不带内容的入口。
2. `apps/door` 的 `build.mcpp` 写出 `carried_<格式>.s`（用 `.incbin` 引入 okb 与附带的内容，导出
   `xlings_carried_begin`、`xlings_carried_end`），清单按目标选择这个单元，链接得到单文件 `xlings`。macOS 在
   链接之后签名，嵌入的段在签名覆盖的范围之内。

运行：单文件以 `carried` 方式从自身的段进入 xlings（`okrun_run_okb_bytes`），不需要先安装。`<home>` 不存在或
没有标记时，xlings 把 okb 装进 `<home>/data/xpkgs`（`xim:xlings` 的 ok 形态，带不含内容的入口），写出 home 的布局、登记与 shim 记录，然后继续执行用户的命令。此后单文件不再被读取；
`self update` 与 `install` 照常按包处理。

### 5.6 兼容与无感升级

- 旧客户端：忽略记录目录、`data/xvgraph.json`、绑定视图与状态文件的 `bindings` 键，按旧逻辑分发，结果与本轮
  之前相同。
- 新客户端读旧 home：格式步骤 `version-graph`（E12）建出索引、绑定视图与记录；没有边种类的旧登记按 `bound`
  处理，它们安装时解析到的依赖就是绑定。
- 旧客户端升级：`self update` 所取的归档名与目录约定不变，归档里的 `bin/xlings` 是新版本的单文件，第一次运行时
  完成迁移（E10）；按"旧系统 + 新二进制"的方式验证（V48）。
- 旧配方（没有条目 `deps`、没有表形依赖项）：语义不变。新配方在旧客户端上由 `min_client` 拒绝，并说出需要的
  版本。
- 原生发布与 okb 发布可以在一个 home 里并存，并互相升级与回退（E10）。

### 5.7 测试

| 需求 | 用例 |
|---|---|
| `GRAPH-INDEX`：索引与登记一致，可以重建 | 单元：增量更新与重建的结果相同；e2e：删掉索引后，`self doctor --fix` 重建 |
| `BIND-DEFAULT`：`bound` 依赖方不受 `use` 影响，提示一次 | e2e：A 依赖 `x@>=1 <4`，`use x 4` 之后 A 仍运行 2.x，提示只出现一次 |
| `BIND-FOLLOW-INTERSECTION`：交集外的切换被拒绝 | e2e：A `follow` `>=1 <4`、B `follow` `>=2 <5`，`use x 4` 被拒绝并给出三条出路；`use x 3` 通过 |
| `BIND-REACH`：经 `bound` 可达的非活动版本也受检查 | e2e：B 绑定 A@1（非活动），A@1 `follow` x，切换 x 时检查到 A@1 |
| `BIND-ENV-ROBUST`：调用者重置 PATH 不改变绑定 | e2e：`env -i PATH=/usr/bin a` 仍用绑定的版本 |
| `BIND-GC-ROOT`：绑定的版本不被 GC 回收 | e2e：GC 之后绑定的 payload 仍在，A 可以运行 |
| `ENTRY-DEPS`：条目 deps 替换平台 deps | libxpkg 一致性用例；xlings e2e：两个版本的依赖不同 |
| `SHIM-RECORD`：分发读记录，过期时回退 | e2e：改动 basis 文件之后结果仍正确；性能：R9 的预算（V41） |
| `SINGLE-FILE-FIRST-RUN`：单文件首次运行得到可用的 home | 三个系统的 okb 线：在空 home 上运行单文件，`xlings install` 一个动态链接的包并运行它，全程没有 patchelf |
| `OKB-UPGRADE`：旧客户端升级到 okb，以及 okb 与原生之间升级与回退 | e2e：用已发布的版本建 home，`self update` 到候选版本，`use xlings <old>` 回退 |

### 5.8 okelf：ELF 的读写

**需求的集合。** libxpkg 的 `elfpatch` 与 xlings 用到的 patchelf 操作：`--set-interpreter`；`--set-rpath`、
`--add-rpath`、`--remove-rpath`、`--shrink-rpath`、`--force-rpath`（写 DT_RPATH 而不是 DT_RUNPATH）；
`--set-soname`；`--add-needed`、`--remove-needed`、`--replace-needed`；以及它们的 `--print-*`。读取已在
`luban.elfread` 中，结果与 patchelf 相同由测试钉住（`print-rpath` 取 RUNPATH，否则 RPATH）。

**模块。** base 的 `libs/okelf` 目录，包与模块 `luban.okelf`（包名即模块的根），只依赖标准库。分区：

| 分区 | 内容 | 行数 |
|---|---|---|
| `luban.okelf:file` | 字节序下的整数读写、按范围的文件读取（不整文件读入） | 90 |
| `luban.okelf:read` | ELF32/ELF64、两种字节序：文件头、程序头、节头、动态段、字符串表；审计用的读取（与 `patchelf --print-*` 相同的字段） | 370 |
| `luban.okelf:ok` | ok 镜像的识别与笔记（SPEC 12.4：要求、签名、放置、触碰） | 60 |
| `luban.okelf:edit` | 操作的接口（一次调用给出一个文件的全部改动）与结果 | 50 |
| `luban.okelf:layout` | 布局：原地改写，或新增一个装载段（下） | 450 |
| `luban.okelf:verify` | 写后的校验：结构不变量与字段 | 90 |
| `luban.okelf`（主接口） | `inspect`、`edit`、`edit_many`；临时文件、校验后原子替换、保留权限位 | 160 |

合计约 1,270 行，任何单个文件远在 2,000 行以内。写入对 ELF32 与 ELF64、小端与大端同样支持（同一段代码按文件的
类别编码，由四种夹具覆盖）；ok 镜像只读。

接口：`Edits`（`interpreter`、`rpath`：`set`/`add`/`remove`/`keep` 加 `force_rpath` 与 `shrink`、`soname`、
`add_needed`、`remove_needed`、`replace_needed`）与 `Way`（`unchanged`、`in_place`、`new_segment`）。一处与
patchelf 不同，且有意如此：`force_rpath` 使结果恰有一个标签 DT_RPATH，不带它则恰有一个 DT_RUNPATH（patchelf 在
文件已有 DT_RUNPATH 时保留它）；`--add-needed` 的条目放在已有条目之前，按给出的顺序。

**布局：先原地，再新段。** 按以下顺序取第一个可行的做法：
1. **原地。** 新解释器不长于原段；动态段需要的每个字符串已在 `.dynstr` 中（在任何位置找到，作为较长字符串
   的尾部也算：链接器共享字符串的尾部）；项目放得进动态段（删除把其后的项前移，DT_RUNPATH 与 DT_RPATH 之间
   只改标签，多余的 DT_NULL 用来添加）。不改变任何段。新字符串不写在旧字符串之上：旧的可能是另一个字符串的尾部。
2. **新的装载段。** 放不下的部分写进文件末尾追加的一个可读写的 PT_LOAD（动态段在装载后被装载器写入：DT_DEBUG，
   以及 glibc 2.35 之前对指针的重定位）：搬过来的程序头表（多出一项给这个新段，紧跟最后一个装载段）、需要增长时的
   `.dynamic`（多留三个 DT_NULL）、重建的 `.dynstr`（旧字符串原样在前，新字符串在后，旧的偏移因此不变）、放不下时的
   `.interp`。三者各自独立：只有放不下的才搬。改写 PT_PHDR、PT_INTERP、PT_DYNAMIC 与 DT_STRTAB、DT_STRSZ，
   节头中的 `.interp`、`.dynstr`、`.dynamic` 指向新位置；`.dynsym` 与版本表中的名字偏移因旧字符串不动而仍然有效。
   位置分两种：由内核启动的程序（有解释器）的新段保持第一个装载段的 `vaddr - offset`（5.18 之前的内核据此推算
   AT_PHDR），并把文件用零补到 .bss 之后；库由装载器逐段映射，新段紧接最后一段，不补。段对齐取 64 KiB，
   不超过第一个装载段 `vaddr - offset` 所容许的对齐。
3. **拒绝。** 文件的 ELF 结构之后还有数据（追加的归档、签名：新段会被当作它们的一部分，或它们被当作新段的）；
   补零超过 64 MiB（.bss 很大的可执行文件）；第一个装载段的地址与偏移不同余于页；没有装载段、没有动态段或字符串表：
   不改文件，说出文件与原因，安装失败于这个包（与 patchelf 失败时相同的路径）。

不移动已有的节与段，不改变代码与数据的地址：这正是 patchelf 损坏 Go 程序的地方（它为腾出空间平移文件内容，
Go 的链接器把段之间的关系写进了自己的元数据）。

**写后校验。** 在替换之前重新读取临时文件。新增的装载段：在文件内、地址与偏移同余、不与其他段重叠、是内存中最后一个；
PT_PHDR、PT_INTERP、PT_DYNAMIC 与程序头表落在某个装载段中，且文件偏移与地址的差一致；DT_STRTAB 指向文件中的字节；
读出的解释器、搜索路径（与它的标签）、soname、needed 与请求一致。原有的段不受判断：真实文件里有重叠或摆放特别的段，
装载器照样装载。任何一条不成立：丢弃临时文件，原文件不变。这延续 `elfpatch` 现有的"断言结果而不是意图"（R4）。

**ok 镜像。** 读取：是否为 ok 镜像、架构、要求的接口、签名是否存在、需要的镜像。改写：拒绝（"an ok image is not
relocated: its names resolve through the runner"）。签名的验证与笔记的写入是 openkal-image（okld）的。

**libxpkg 的适配。** `HostPorts` 增加 `elf` 端口：`read(file)` 与 `edit(file, edits)`，以及批量的
`edit_many`（宿主可以并行）。`elfpatch.lua` 的所有 `_find_tool("patchelf")` 换成这个端口（包括
`host_link_interposer` 的 soname、needed 与 RPATH）；宿主没有提供端口时，`elfpatch` 失败并说出缺什么，不静默
跳过。钩子环境增加模块 `elf`：`elf.read(file)`、`elf.edit(file, { interpreter = ..., rpath = { set = ..., kind =
"rpath", shrink = true }, soname = ..., needed = { add = ..., remove = ..., replace = ... } })` 与 `elf.edit_many`
（xpkg §6.5）。`elfpatch` 对一个文件只写一次（解释器与搜索路径一次写入，不再有两次调用的先后之分），一次调用的各个
文件作为一批交给宿主。一并在 libxpkg 0.0.73 发布（与 E6 同一版本）。

**xlings 的适配。** 实现 `HostPorts.elf`（经 `luban.okelf`）；删去自动安装 patchelf 的三处（`commands_install`、
`bundle`、`self install`）与 `patchelf_reachable`；`closure_check` 与 `elf_same_source` 的 `locate_patchelf`
换成进程内的读取；`docs/specs/bundle.md` 与 xpkg 的副本随之更新。已经装了 `xim:patchelf` 的 home 不动它（用户的
包）。旧客户端照旧自动安装 patchelf，互不影响。

**测试（先覆盖 xlings 用到的场景）。**

| 场景 | 方法 |
|---|---|
| 每个操作的结果字段与 patchelf 相同 | 夹具上分别用 okelf 与 patchelf（只作测试的对照，不是依赖）改写，读出的字段逐项相同 |
| 原地与新段两条路径 | 夹具构造两种情况：值放得下、放不下；断言走了哪条路径 |
| 改写后的程序能运行 | 在 x86_64 与 aarch64 的 CI 上执行改写后的可执行文件，并以 `<loader> --list` 检查共享库 |
| 不同链接器的产物 | GNU ld、lld、Go、Rust、静态 PIE、musl 的夹具；lazyssh、pet、claude 的同类 Go 程序 |
| 失败不破坏原文件 | 注入校验失败，原文件的字节不变 |
| ok 镜像 | 读出笔记与需要的镜像；改写被拒绝 |
| `elfpatch` 端到端 | libxpkg 一致性用例与 xlings 的安装 e2e（含 `host_link_interposer`），全程没有 patchelf |
| 索引语料（V49） | 对一组索引包的全部 ELF 做与安装相同的改写，统计走原地、新段、拒绝的比例，并检查可加载 |

## 6. 验证项

| 编号 | 要回答的问题 | 方法 | 不成立时 |
|---|---|---|---|
| V40 | XVGraph 索引的大小与增量更新的耗时（5,000 条登记、10 个项目） | 在 `HomePerf` 的 home 上实测 | 按包分片存储 |

**V40 的结果。** 图按需由各载荷的解析记录读出，没有持久化的索引：一个装有 342 个载荷的 home，记录共 243 KB，冷缓存下读完用 0.03 s，每次 `use` 与 `self doctor` 付出这个代价。5,000 条登记的规模按线性估计为 0.5 s 以内；超过这个数字时才引入 §5.1 的索引。
| V41 | 入口读记录分发的 p95（三个系统）（结果：家里的 cmake，同一台机器，经 shim 8.35 ms，直接 2.86 ms，一次分发的开销约 5.5 ms）| `SubosPerf` 式的配对测量 | 记录改为二进制格式 |
| V42 | `.incbin` 嵌入在三种目标文件格式上是否可行（mcpp 是否支持 `.s` 单元与按目标选择单元） | 在 apps/door 试做 | 给 mcpp 提 issue；过渡期在构建后用 `objcopy`、`-sectcreate` 或资源编译器加入这一节 |
| V43 | macOS 的签名是否覆盖嵌入的段 | 签名后运行 `codesign --verify --strict` | 嵌入的内容改为一个签名的旁置文件 |
| V44 | Windows 上 shim 以硬链接指向入口：跨卷（作用域与入口不在同一卷）时的处理，以及杀毒软件的误报 | CI 的 Windows 线 | 跨卷时用一个小的转发程序（只 exec 入口） |
| V45 | 入口在进程内进入镜像的开销（V34 余下的部分），对照 exec okrun 程序 | `okprof` 与配对测量 | 进入的快照（openkal-image 的 snapshot） |
| V46 | 绑定视图与依赖方自身对 PATH 的处理如何相互作用：包装脚本会自行改写 PATH（把自己的目录放到前面，或重置为系统路径），可能遮住或丢掉绑定视图；依赖方为用户启动的 shell 会继承绑定视图，用户在里面看到的是依赖方绑定的版本，而不是活动版本 | 在 xim-pkgindex 中抽样有运行时程序依赖的包：读它们的包装脚本，在 e2e 里运行一个会启动 shell 的依赖方 | 前一种：绑定视图的名字改为由入口在 exec 时解析（不依赖 PATH 的顺序）；后一种：这类包默认 `follow`，由检查器提示配方声明 |
| V47 | 单文件的体积（入口、xlings 的 okb、索引快照） | 构建实测 | 索引快照改为首次联网时再取，离线时用单文件中的最小快照 |
| V48 | 旧客户端经 `self update` 到单文件之后无感迁移 | 已发布版本建的 home，加上所有者的 `xlings update`，再换新二进制，分别以 root 与普通用户查询 | 归档里保留原生的完整 xlings，迁移推迟到下一次升级 |
| V49 | okelf 在索引语料上的覆盖：原地、新段、拒绝各占多少；改写后可加载的比例；与 patchelf 的耗时对比 | 对 xim-pkgindex 中 Linux 包的全部 ELF 做与安装相同的改写（x86_64 与 aarch64），以 `<loader> --list` 检查 | 拒绝的比例不为零时，按其原因补布局（例如平移文件内容的第三条路径），并在补上之前保留这些包对 patchelf 的声明 |

**V49 的结果（x86_64，一个装有 363 个载荷的 home）。** 7,796 个 ELF 文件：6,757 个走新段（改写成较长的解释器与搜索路径，无一原地：长值放不下）；拒绝 1,039 个，其中 1,026 个没有动态段（静态可执行文件，patchelf 对它们同样报错），6 个在 ELF 结构之后有数据，4 个是并非程序的固件映像，2 个没有动态字符串表，1 个 .bss 超过 64 MiB。以 `<loader> --list` 检查的 974 个文件，全部达到装载器去找共享库的那一步（没有一个因结构错误而失败）。小于 5 MB 的 1,500 个文件上，patchelf 写成 1,196 个、拒绝 304 个，与 okelf 的划分完全相同；每个文件 okelf 0.60 ms（含复制、校验与替换），patchelf 1.59 ms（含启动进程）。aarch64 的语料在 CI 上取得（`OKELF_CORPUS`）。

## 7. 实施计划与任务依赖

### 任务

| 编号 | 内容 | 仓库 | 依赖 |
|---|---|---|---|
| P1 | xpkg 规范：§4.8 约束文法写全，§4.3 条目 `deps`，§4.8 表形依赖项，§4.9 解析，三条检查规则（E6）；libxpkg 的实现与一致性用例；发布 0.0.73，同步 CN 镜像，进 mcpp-index | libxpkg、mcpp-index | — |
| G1 | XVGraph：模型、索引、增量维护、重建；格式步骤 `version-graph`（写在 `src/compat/`） | xlings | C1 |
| G2 | 绑定边：`bound`/`follow` 的解析（推广 `runner::resolve`）、绑定视图、`[bindings]`、`use` 的检查与提示码、GC 根、`info` 的边列表、`self doctor` 的检查 | xlings | G1、P1 |
| N1 | shim 记录（E7）：`sync_shim_tables` 写记录，包括运行器命令与绑定视图前缀 | xlings | G2 |
| N2 | 原生入口（E8）：链接 libokrun；shim、`okrun`、门三个角色；读取记录的模块、过期时回退、`xlings` 自身的记录；入口的 libokrun 作为内置运行器节点 | xlings | N1 |
| N3 | 单文件（E9）：自带 okb（`carried`）、`.incbin` 单元与按目标选择、首次运行（V42、V43、V47） | xlings（mcpp 有缺口时只提 issue） | N2、K3 |
| R1 | 发布：定版本号（E14）；`release.yml` 产出三个系统的单文件、okb 包与原有归档；`quick_install`、`self update` 支持新形态；`bump_index.py` 写 `xim:xlings` 的 ok 形态；清除 OPENKAL-COEXIST；在分支上运行 `release.yml` 得到草稿发布，用 okrun 在三个系统上跑 ok 镜像的 e2e 与 `OKB-UPGRADE`（V48）。门槛：#768 的 CI 全绿，草稿发布的候选安装冒烟全绿，自我 review 完成 | xlings | N3、XC8 |
| K1 | `luban.okelf`（base `libs/okelf`）：读、ok、操作、布局、校验；测试与语料验证（V49）；使用方从 `luban.elfread` 迁移（base、xlings、luban）——base 与 xlings 已完成，luban 随它的 base 版本更新 | base | — |
| K2 | libxpkg：`HostPorts.elf`、`elfpatch` 换用端口、钩子环境的 `elf` 接口与规范（随 P1 的 0.0.73） | libxpkg | K1（接口） |
| K3 | xlings：实现端口；删去 patchelf 的自动安装与查找；文档 | xlings | K1、K2 |
| C1 | 兼容代码集中（E15）：`src/core/compact/` 改名为 `src/compat/`，现有散落的兼容代码迁入，`tools/lint_compat.sh`；libxpkg 的兼容代码同样归入 `src/compat/`（随 P1） | xlings、libxpkg | — |
| XC8 | Windows okb 线（openkal-llvm-runtime 0.22.x → openkal-platform 0.33.x → 进索引 → xlings 换版本） | openkal、mcpp-index、xlings | — |
| D1 | xim-pkgindex 的文档：配方指南中的约束文法、条目 deps、绑定种类、何时用 `follow`、`elf` 接口；直接调用 patchelf 的配方（约十个）保持不动：它们声明了 patchelf，旧客户端与新客户端都能运行；改用 `elf.edit` 要求这些版本写 `min_client` 不低于 2026.12.14.1，把旧客户端挡在这些版本之外，等索引的客户端下限升到该版本时再改；索引 CI 启用新的检查规则 | xim-pkgindex | P1、K2 |
| L1 | luban 配合：根会话已经在 luban（`luban.service.session`）；xlings 侧删除根会话的组装（XC5 ⑥）放在 R1 之后 | xlings、luban | R1 |
| RV | 综合 review 与汇报（XC9、RP1），交所有者审核合入 | — | 以上全部 |

### 依赖与关键路径

```
C1 ──→ G1 ──┐
P1 ─────────┴→ G2 ──→ N1 ──→ N2 ──→ N3 ──→ R1 ──→ L1 ──→ RV
K1 ──→ K2 ──→ K3 ─────────────────────┘      ↑
       (K2 随 P1 发布)                       │
XC8 ─────────────────────────────────────────┘
P1、K2 ──→ D1
```

关键路径是 P1 → G2 → N1 → N2 → N3 → R1；K1 → K2 → K3 与之并行，K2 与 P1 合为 libxpkg 的同一个版本。C1 → G1、
XC8 并行；D1 在 libxpkg 发布之后独立进行。

### 任务的状态

| 编号 | 状态 | 说明 |
|---|---|---|
| C1 | 完成 | `src/core/compact` 成为 `src/compat`（模块 `xlings.compat*`，命名空间 `xlings::compat::*`）；`tools/lint_compat.sh` 检查标记与目录 |
| P1 | 完成 | libxpkg 0.0.73：条目 `deps`、表形依赖项与 `bind`、五条检查规则、约束文法写全；一致性测试在 `tests/test_deps.cpp` |
| K1 | 完成 | `luban.okelf`（base `libs/okelf`，约 1,270 行）；V49 的结果见 §6 |
| K2 | 完成 | `HostPorts.elf`、钩子模块 `elf`、`elfpatch` 经端口写入 |
| K3 | 完成 | xlings 实现端口；三处自动安装 patchelf 与 `patchelf_reachable` 删除；`closure_check`、`elf_same_source` 在进程内读取 |
| G1 | 完成 | 图由各载荷的 `.xlings-resolution.json`（记录每条边的 `bind`）按需读出（`xlings.core.xvm.graph`）；V40 的测量（342 个载荷 0.03 s）说明不需要持久化的索引，也就没有要迁移的状态：格式步骤 `version-graph` 无物可建（没有边种类的旧记录读作 `bound`），E12 的派生状态只有绑定视图，由派发按需建出 |
| G2 | 完成 | `use` 的检查（E5）、提示码 `xvm.use_breaks_dependent`、`--force`、`info` 的 `(follow)` 标注、版本自带 `deps` 的解析；`self doctor` 的 `FollowOutsideRange`；作用域的 `[bindings]`（XT-30，家、环境、项目依次覆盖配方的种类）；绑定视图（`xlings.core.xvm.bound_view`：一个版本绑定的程序放在它启动时的 PATH 之前，调用者重置 PATH 不改变绑定，有库的依赖是 linked、`follow` 的依赖跟随作用域，二者不在其中）；GC 根（登记的依赖闭包本来就是 store 回收的根，`XVGRAPH-GC-ROOT` 证明绑定的版本在移除其名与清理之后仍在） |
| N1、N2、N3 | 完成（2026-12-15；Linux 本地已验证，其余系统随 CI 核对） | N1：`xlings.entry.record` 记录与 `sync_shim_tables` 写者；依据用内核大小与纳秒修改时间；本机目标直接 exec，ok 目标经入口自身 okrun 角色启动，过期或缺失由完整映像在派发前重写记录；缺失记录时只重建工作区路由过的名字，环境中的既有 shim 保留。N2：`apps/door` 作为 `xlings-door` 链接 libokrun 0.8.0，具备宿主门（`__door`）、okrun 与分发三角色；`xlings` 由入口直接进入 store 映像；okb 包启动器与 Windows 的 `bin/xlings.exe` 使用包内入口；映像的 `machine_etc`、`read_only_mount` 与可执行属性经 base `b7ce0de`、`506db71`、`7c3384b`、`c7b3ece`、`15b0974` 的宿主门修正（含 net=proxy 工作进程网关经通道交付连接）（含钩子影子副本与载荷发布保留可执行属性），libxpkg 0.0.75 在无模式字的卷上按 `chmod` 的形状保留复制文件的可执行属性，并以 `HostPorts.spawn` 把钩子的进程层交给宿主（映像在 Windows 上按装载它的系统选 `cmd` 或 `/bin/sh`），载体镜像带入主机 CA 信任根（补充六 §5.10）。N3：`build_carried.py` 容器与 `apps/door/build.mcpp` 的按目标 `.incbin` 单元，首次运行把 carried 镜像与无内容入口装进 store 并布局 home；单文件只带 xlings。发布保留各平台单文件归档，okb 归档因携带四个系统的入口而无需按平台分别打包（补充六 §5.10）。 |
| R1 | 部分（两种发布形态已实现） | 版本 `2026.12.15.1`；`release.yml` 的四个平台归档改为单文件入口，另有所有系统共用的 `xlings-<版本>-okb.tar.gz`（两种架构的镜像与四个系统的原生入口，不依赖外部 okrun）；`channel`（release、prerelease、draft）仍在草稿发布上验证。未做：`quick_install`、`self update` 与新形态的索引登记（`bump_index.py` 写 ok 形态）随发布与索引流程核对；`OKB-UPGRADE` 待草稿发布 |
| XC8 | 完成（除所标的三个用例） | Windows 上的 ok 包通道（okrun 运行映像，整套 e2e）逐层暴露映像侧的缺口：openkal-llvm-runtime 0.22.1（`\` 在卷名之下是分隔符）与 0.22.2（规范形的根目录写作 `/`）、解包（E16）、shell 与引用随运行所在的系统而非构建（base `luban.platform`）；通道现在通过，仅排除三个用例：`gap:okb-windows-shim`（两个；Windows 上的 shim 是启动器的副本）等原生入口（N2），`gap:okb-windows-cmdline`（一个；映像以参数向量启动程序，到不了 `cmd.exe /s /c "…"` 的单行命令）等 kal 的启动接口接受一整行命令 |
| D1 | 部分 | xim-pkgindex 的配方指南（英文与中文）已写入约束文法、版本自己的 `deps`、`bind`、`elf` 模块与调用 patchelf 的配方的处理（xim-pkgindex#2114）；索引 CI 启用新的检查规则、约十个调用 patchelf 的配方改用 `elf.edit`，都要等索引的客户端下限升到 2026.12.14.1（这些版本要写不低于它的 `min_client`），按本文的决定（§7 D1）在那时进行 |
| L1 | 延后（按本文的顺序） | 删除 xlings 侧根会话的组装（XC5 ⑥）会让 xlings 拒绝系统的 `use`、`exec`、`start`、`stop` 并指向 luban 的 `enter`、`run`、`stop`；luban 的 PR 还没有合入与发布，在它发布之前删除，用户就失去了这些命令。补丁（评审记录里的 `L1-root-session-refusal.patch`）在 luban 发布之后应用，这是 §7 把 L1 排在发布与合入之后的原因 |

## 附录 A：多角度检查

| 角度 | 检查 | 结论 |
|---|---|---|
| 架构 | 依赖关系只在 XVGraph 中成立，PATH、绑定视图、shim 记录都是推出来的；原生部分只有入口一个程序 | 成立（原则 1、4） |
| 稳定性 | 外界改动环境时依赖方不受影响；不一致可以被 doctor 发现并修复；ELF 改写不移动已有内容，写后校验，失败不破坏原文件，以 patchelf 为对照与语料验证把守 | 成立（E4、§5.1、E13），待 V49 |
| 可维护 | 兼容代码集中在 `compat/`、带移除版本，一次删除；ELF 的读写只有一个模块，ELF 与 ok 镜像共用一个核心 | 成立（E15、E13） |
| 简洁 | 运行器与依赖共用一种文法、一个解析函数；`xlings` 本身也是一个 shim；入口内带 libokrun，默认不需要 okrun 程序 | 成立（E3、E8） |
| 用户体验 | 默认不破坏已装的工具；不一致只提示一次；冲突时给出三条可以直接运行的出路；单文件即装即用，离线也能装 | 成立（E5、E9） |
| 兼容 | 旧客户端忽略新的派生文件；旧配方语义不变；新配方由 `min_client` 把守；`layout` 不上升；旧客户端的升级路径不变 | 成立（E6、E10、E12、§5.6） |
| 跨平台 | 入口与嵌入按目标选择单元，没有预处理器分支；三个系统同一份必过名单 | 待 V42 到 V44 |
| 一致性 | 边的种类与范围的文法与 deps、`runner` 相同；提示码按码表检查，每条都带可以运行的出路 | 成立 |
| 无感升级 | 格式步骤只做一次且幂等；okb 与原生之间互相升级与回退；旧客户端经原有归档升级 | 成立，待 V48 |
| 测试覆盖 | 每个决定都有需求与用例（§5.7），性能与可行性有验证项（§6） | 成立 |
| 发布 | PR 带版本号，用草稿发布在三个系统上验证发布物；合入、发布、镜像、索引由所有者确认之后进行 | 成立（E14、R1） |
