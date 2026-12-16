# xlings 的发布、安装与升级：bundle、okb 与单配方钩子（补充八）

- 日期：2026-12-16。状态：D131 到 D142 已定并已实现；四系统 CI 已通过（提交 `a600e59d`）；预发布 `v2026.12.16.1` 的发布流程与打包验证见 PR #768 说明；验证项 V78 到 V87 见 §6；实施计划与任务依赖在 §7。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充八**。修订补充五
  `2026-12-14-version-graph-and-native-entry-design.md` 的 E9、E10、R1 与补充六
  `2026-12-14-subos-service-and-layering-design.md` §5.10 的发布物形态：发布由"平台单文件归档 + 跨平台
  okb 归档"改为"bundle（安装脚本与冷启动）+ 原始 `.okb`（所有升级与包管理安装，含旧客户端经配方解出宿主门运行）+
  平台单文件归档（仅旧安装脚本副本的过渡兼容）"。不改 xpkg 格式，不改 libxpkg，不改 mcpp；其余章节不变。
- 范围：xlings 的发布产物与构建装配、`quick_install` 安装脚本、`xlings install xlings` 与 `xlings self update`、
  xim-pkgindex 的 `xlings.lua` 单配方双分支（旧客户端解出宿主门并登记 payload 根，新客户端 `format = "ok"`）、
  `tools/bump_index.py` 的 okb-only 条目写入、镜像与校验 sidecar、候选与升级验证。不含 mcpp 与 openkal-image 的
  格式改动（`okb` 已由 openkal-platform 的 `mcpp pack` 提供者产生；mcpp 只提 issue，不改代码）。
- 依据：xlings `eco/split` 在 `b926cfaf` 的代码与 `.github/workflows/release.yml`、
  `tools/ci/{okb_package,build_carried,build_single_file}.py`、`tools/other/quick_install.{sh,ps1}`、
  `tools/{bump_index.py,mirror_res.sh}`、草稿发布 `v2026.12.15.1` 的十个产物、
  `tests/fixtures/xim-pkgindex/pkgs/x/xlings.lua`、真实索引的 `mcppls.lua`/`mcpp-ide.lua`/`gitany.lua`、
  `docs/specs/xpkg.md`、`docs/specs/index-version-contract.md`、上一个已发布版本 `v2026.12.5.3`
  （libxpkg 0.0.69）与新版本（libxpkg 0.0.75）；实现后的本地验证见 §6。

## 1. 问题

1. **名字与内容不一致。** 当前草稿发布的 `xlings-<ver>-okb.tar.gz` 是展开的跨平台整合目录：两架构 ok 镜像、
   四个系统的原生入口、launcher 与 `mcpp-package.json`；它不是 openkal-image 的 `.okb` 格式，却占着 `-okb`
   的名字。真正的 `.okb` 由 `mcpp pack --target openkal --pkg-format okb` 产生，现在只停在中间 artifact，
   没有作为发布资产。
2. **安装脚本与升级走的是旧归档。** `quick_install.sh` 与 `quick_install.ps1` 按平台下载
   `xlings-<ver>-<os>-<arch>.tar.gz`/`.zip`；`xlings self update` 经索引配方下载同样的平台单文件归档。
   新用户从安装脚本进入的仍是按平台构造的单文件，之后的自升级也继续取平台归档，没有走新的 ok 形态。
3. **旧客户端如何读 okb-only 的索引条目。** 上一个发布的客户端（`v2026.12.5.3`，libxpkg 0.0.69）没有
   `xvm.add` 的 `file`/`format` 登记能力，也没有程序格式表；它有 `xvm.add` 的 `bindir` 登记，`use` 会把活动 payload
   根的 `xlings[.exe]` 复制为 `<home>/bin/xlings[.exe]`。它的 `xlings` 命令按 argv0 直接进入 CLI，在 shim 分发之前
   短路，因此在 `xlings` 目标上写 `alias` 不会改变 `xlings --version` 运行的二进制，活动 payload 必须带一个原生
   `xlings[.exe]`。新宿主门（`xlings-door`，链接 libokrun 0.8.0）正好满足：它按活动登记读 `xlings.okb` 或镜像并进入。
   因此发布把四个宿主门作为额外成员追加进 `.okb`（加载器只读镜像）；配方在旧客户端上把本机宿主门解出到 payload
   根并登记 payload 根，旧客户端 `use` 即把 home 入口换成新门；新客户端仍以 `format = "ok"` 由入口的 libokrun 进入。
   不需要外部 `okrun` 包，也不需要通用 xpkg 字段。
4. **bundle 缺首次安装所需的 home 种子与引导。** 现在的整合包只有镜像、入口和 launcher；平台单文件归档里的
   `.xlings.json`、`config/themes/`、`data/xim-pkgindex/` 不在其中。`xlings self install` 也还不认识
   "从 bundle 安装"：它按目录整体复制，会把 launcher、`lib/` 与 `libexec/` 一起带进 home。
5. **okb 无法携带原生入口。** `.okb` 由 `mcpp pack` 写出时只含各架构的镜像成员与 `okb.json`；宿主门、launcher 与
   home 种子是原生或多文件的部分。升级只换内容时入口保持不变；需要新入口协议的版本必须有明确的入口更新与拒绝路径。
   旧客户端没有 `format = "ok"`，因此发布在 `.okb` 末尾追加四个宿主门作为额外 zip 成员：镜像成员的偏移与 64 KiB
   对齐保持不变，`okrun` 与新的镜像加载器忽略额外成员，旧客户端配方用 `fs.extract` 取出本机门。
6. **旧客户端自升级后的入口与 home 形态。** 旧客户端 `use` 把 payload 根的宿主门复制为 home 入口，下一次
   `xlings` 就运行新门与新版本镜像，版本与入口同时更新。home 其余布局与旧 shim 表仍是旧客户端的形态；新镜像的格式
   步骤与一次 bundle 的 `self install` 可以把 home 补到新架构，用户包与 subos 保留。这是升级后状态，不是失败。
7. **索引写入、镜像与 sidecar 需要同步扩展。** `mirror_res.sh` 只列四个平台归档，`bump_index.py` 只从四个
   sidecar 生成基线条目；配方还有 `res_versioned`/`ci.update` 的版本机器人路径。新增 `.okb` 与 bundle 后，
   任何一处遗漏都会让"发布成功但用户升不上去"。
8. **曾考虑过的通用多格式字段与 alias 方案都不取。** 在 xpkg 条目新增通用多格式载荷字段与 `pkginfo.format()` 除
   xlings 自举外没有第二个真实采用者；旧客户端在 `xlings` 上写 `alias` 不生效（CLI 在 shim 分发前短路），
   而外部 `okrun` 依赖对自带 libokrun 的宿主门是多余的。旧客户端已有的 `bindir`、`use` 与 `fs.extract` 足以把同一份
   `.okb` 作为原生门与内容运行，因此不需要通用字段、不需要阶段切换、不需要外部 okrun 依赖、也不需要 xlings 的
   过渡资源兼容。

## 2. 事实

| 项 | 现状（`eco/split`，2026-12-16） |
|---|---|
| 草稿发布 `v2026.12.15.1` | 历史草稿：四个平台单文件归档、`xlings-<ver>-okb.tar.gz` 与五个 `.sha256`，共十个资产；本补充替换该形态 |
| 平台单文件归档 | `xlings-<ver>-<平台>-<架构>.tar.gz`（Windows `.zip`）；`bin/xlings(.exe)` 是 `xlings-door` 的携带形态（`XLINGS_CARRIED1`：本架构镜像、初始 home 种子、无内容入口）；首次运行在冷 home 完成引导（N3）；过渡期内继续构建与发布，索引不再引用 |
| 真 `.okb`（`mcpp pack` 产出） | `mcpp pack --target x86_64-openkal --target aarch64-openkal --pkg-format okb` 产出：openkal-image 的通用镜像包（`okb.json` + `<arch>/xlings.oke` 成员）；只含镜像，不含入口、launcher、资源与 home 种子；`okrun` 可直接加载，xlings 入口的 libokrun 也能加载 |
| 发布的 `.okb` | `bundle_package.sh` 在原始 `.okb` 复制件末尾追加四个宿主门成员 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`（Python `zipfile` 追加，不改既有成员数据，镜像偏移与对齐不变）；加载器按成员名读取 `okb.json` 与镜像，忽略额外成员；旧客户端配方解出本机门 |
| 入口与格式 | `xlings-door`（`apps/door`，链接 libokrun 0.8.0）三角色：shim 分发、okrun、宿主门；新架构入口二进制含标记字符串 `XLINGS_DOOR_LOADER_V1`，带隐藏命令 `__entry-loader <home> <argv0> <image>`（在进程内用 libokrun 装载镜像或 okb）；xpkg §3.7 的 `ok` 格式是"openkal 镜像或 okb"；`xvm.add(name, { file, format, runner })` 自 libxpkg 0.0.70；`format = "ok"` 的 shim 记录是 `run = ["@loader"]`，入口用它自带的 libokrun 在进程内进入；不写 `runner` 时 `ok` 的默认运行器是内置的 `xim:okrun`，入口的 0.8.0 满足（`entry_okrun_meets`；`doctor` 同样以入口 libokrun 判断，不要求安装 okrun 包） |
| 旧客户端（`v2026.12.5.3`，libxpkg 0.0.69） | 有 `xvm.add(name, { bindir, alias })`；`use` 激活版本时把活动 payload 根或 `bin/` 的 `xlings[.exe]` 复制到 `<home>/bin/xlings[.exe]`；`xlings` 命令按 argv0 在 shim 分发前直接进入 CLI；没有 `xvm.add` 的 `file`/`format`，没有程序格式表；条目只认识基线字段，`spec = "1"` 兼容层可用；未知模块 `import` 返回 callable table stub（`elf.read` 的 `type` 为 table）；有 `xim.libxpkg.fs` 的 `extract`/`copy`/`chmod`；平台 `deps` 能装运行时依赖但本方案不使用 |
| 新客户端（libxpkg 0.0.75） | `xvm.add` 支持 `file`/`format`/`runner`；`format = "ok"` 经入口 `@loader` 进入；`spec = "1"` 兼容层仍可用；`elf` 模块（0.0.73 起）的 `elf.read` 为 function，可作旧/新客户端能力探测；非归档下载（`.okb` 不是 `is_archive_` 认的扩展名）在 `install()` 时 `install_file()` 指向下载文件、`install_dir()` 已创建且为空；`format = "ok"` 且 `file` 非空时登记的 `runnable` 为真，不再要求 payload 根有原生可执行文件 |
| 现有 okb 配方先例 | `mcppls`（spec 2）：`xvm.add("mcppls", { bindir = runner_dir, alias = 'okrun "' .. okb .. '"' })`，由 payload 自带的 runner 启动 okb；`mcpp-ide`：universal bundle 带 okrun 与 launcher（Windows 用 `.exe`/`.cmd`）；`gitany`：`bindir` 的 launcher 由入口运行 okb。`xlings` 的 argv0 是 CLI 身份，不能靠 alias 改变，因此走宿主门路径 |
| 安装脚本 | `quick_install.sh`（Linux/macOS）与 `.ps1`（Windows）优先下载 `xlings-<ver>-bundle.tar.gz`；仅在 bundle 资产 HTTP 404 时回退到平台单文件归档（供固定的历史版本/CI 自举与旧版本）；校验 `.sha256`；新建临时目录（名含 `xlings-install`），POSIX 用 `tar -xzf`、Windows 用系统 `tar.exe -xzf`（旧归档 `.zip` 仍用 `Expand-Archive`），在解压根运行 `bin/xlings(.exe) self install`；支持 `XLINGS_BASE_URL` 直连本地源 |
| 自升级 | `xlings self update` 依次运行 `xlings update`、`xlings install xlings@latest -y --use`、`xlings use xlings latest`；升级步骤设 `XLINGS_INDEX_PIN=newest`，不按路由退回旧快照；失败保留旧活动版本 |
| 本地验证（Linux，2026-12-16，隔离 home） | 见 §6：旧客户端 `2026.12.5.3` 经 okb-only 条目与配方旧分支解出宿主门并自升级到新版本成功；新架构 bundle 引导、bundle 与 carried 首次运行等价、旧 native home 迁移、ok/ native 回退、入口探测、配方双分支、bump_index、quick_install bundle 与回退、raw `.okb` 由新门加载均通过 |
| 索引版本契约 | `index-compat.json` 的 `requires.xlings.min`/`max` 按快照声明最低/最高客户端；客户端选最新满足的快照，旧客户端被路由到它能用的最新快照；pointer 带 `history` 与 `client_latest`；`xlings self update` 为了能升级自己不按路由，直接读最新快照的 `xlings.lua`；声明 floor 前 `history` 需已含旧兼容快照 |
| 索引写入与镜像 | `tools/bump_index.py` 读 `xlings-<ver>.okb.sha256`，为每个平台块写 okb-only 条目（显式 GLOBAL/CN URL 模板、按架构同一摘要）与 `latest`，仅要求 `.okb` sidecar；`tools/mirror_res.sh` 的 xlings 资产列表含 bundle、原始 `.okb`、过渡期四个平台归档与各自 sidecar（共 12 项）；`AGENTS.md` 规定 xlings 的版本只由发布写入，索引机器人不自动更新 |
| 发布作业 | `build-okb-images`（Linux，一次构建两架构镜像，`mcpp pack --pkg-format okb` 产出原始 `.okb` 与展开目录）→ 平台作业（各自构建单文件归档与宿主门）→ `package-bundle`（汇总展开目录、四个门与 home 种子成 bundle，并把门追加进原始 `.okb`）→ `prepare-candidates`（sidecar）→ 平台 candidate、`candidate-bundle`、`candidate-okb`、`candidate-old-upgrade`、`create-release` |
| 打包职责 | `mcpp pack` 支持 `--target` 多腿、`--mode`、`--systems`、`--pkg-format`（含 `tar,zip,dir,single-file,polyglot` 与提供者格式 `okb`）、`--merge`；`build.mcpp` 是目标局部的构建程序（`apps/door/build.mcpp` 用 `.incbin` 写携带段）；平台树的 `bin/xlings` launcher 与 `bin/xlings.exe` 由 mcpp 生成，xlings 发布脚本只对 launcher 加选 `libexec/xlings/<os>-<arch>/xlings-door`；bundle 装配与 `.okb` 追加门在 `tools/ci/bundle_package.sh`，home 种子在 `tools/ci/bundle_seed.sh` |
| 平台 | linux x86_64、linux aarch64、macosx aarch64（资产名用 `macosx-arm64`）、windows x86_64；bundle 与 `.okb` 内的门目录用规范名 `<os>-<arch>`：`linux-x86_64`、`linux-aarch64`、`macos-aarch64`、`windows-x86_64` |

## 3. 原则

1. **两种主产物，两种职责。** bundle 是冷启动与安装脚本的唯一来源，带全部原生入口、镜像与 home 种子；
   原始 `.okb` 是所有版本升级与包管理安装的载荷，镜像与清单由 `mcpp pack` 产出，发布追加四个宿主门成员供旧客户端
   解出原生入口（加载器忽略）。平台单文件归档只作旧安装脚本副本的过渡兼容，不再参与索引与自升级。
2. **新用户从第一步起就是新架构。** 安装脚本只取 bundle，bundle 的首次安装得到无内容入口与 ok 形态的
   `xim:xlings`；此后 `self update` 与 `install xlings` 只取 `.okb`，不再取平台归档，也不再重装入口。
3. **一个索引条目，一个配方，两类客户端各自登记。** 新版本条目从一开始就是 okb-only；`xlings.lua` 的钩子按
   下载与 payload 形态、以及客户端已有的能力探测分支：新客户端以 `format = "ok"` 走入口内置 libokrun；旧客户端
   把 `.okb` 的本机宿主门解出到 payload 根并登记 payload 根，旧客户端 `use` 把 home 入口换成该门。旧客户端不需要
   平台归档或外部 okrun，新客户端不需要兼容字段。
4. **用户不感知。** 安装/升级的命令、参数、输出与确认不因客户端新旧而变；资源选择与运行方式都在包管理内部。
5. **一个 home 状态，一个引导。** bundle 的首次安装与平台单文件首次运行得到同一种 home：store 中的 ok 形态
   `xim:xlings`、store 中的无内容入口、`<home>/bin/xlings` 无内容入口、home 种子、shim 记录与登记；两条路径共用
   同一个引导函数。旧客户端经配方旧分支升级得到新门入口与新版本镜像，home 其余布局由新镜像的格式步骤与一次
   bundle `self install` 补齐（用户数据保留）。
6. **内容与原生分离，旧客户端经 .okb 的额外成员过渡。** `.okb` 的镜像与 `okb.json` 由 `mcpp pack` 产出；发布只在
   zip 末尾追加宿主门成员，不改镜像数据与对齐。新架构入口的原子替换只发生在 bundle 引导与配方旧分支；内容升级前用
   已安装的新架构入口探测候选 `.okb`，不静默切换到一个跑不起来的组合。
7. **不为一次迁移扩大 xpkg。** 不新增 xpkg 字段、不新增配方 API、不发布 libxpkg 新版本；旧客户端已有的
   `bindir`、`use` 与 `fs.extract` 足以把 `.okb` 的本机门跑起来。
8. **内容先算校验，索引后写。** 每个发布产物都有 `.sha256`；索引只引用镜像完成后可下载的资产，`bump_index.py`
   先读齐所需摘要再写；CN 镜像的每个资产以 GET 与 sha256 核对。
9. **打包由合适的层做。** `.okb` 由 `mcpp pack` 的 openkal-platform 提供者产出；`build.mcpp` 只做目标局部的
   生成与嵌入；bundle 与宿主门追加的跨平台汇总留在发布作业的薄装配里；不改 mcpp。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| D131 | **发布物与命名。** ① `xlings-<ver>-bundle.tar.gz`：跨平台的冷启动/安装脚本包，含两架构 `lib/<arch>/xlings.oke`、四个系统的 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`、`bin/xlings` launcher、`bin/xlings.exe`、home 种子与 `mcpp-package.json`；当前 `xlings-<ver>-okb.tar.gz` 改名为它。② `xlings-<ver>.okb`：`mcpp pack` 产出的原始 openkal okb（`okb.json` + 两架构镜像），发布在末尾追加四个宿主门成员 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`（镜像偏移与对齐不变，加载器忽略额外成员）；用于所有升级与包管理安装（旧客户端配方解出宿主门并登记 payload 根，新客户端经 `format = "ok"`）。③ 平台单文件归档 `xlings-<ver>-<平台>-<架构>.tar.gz`（Windows `.zip`）：仅保留给旧 `quick_install` 脚本副本的过渡兼容与历史回退，**索引新版本条目不再指向它**；旧安装脚本副本退役后停止发布。三类产物各有 `.sha256` sidecar；不再使用 `-okb.tar.gz` 指代整合包 | 继续用 `-okb.tar.gz` 指整合包：与 `.okb` 混淆，用户与工具都以为能用 okrun 加载它；只发 bundle 与平台归档：自升级继续取平台归档，新架构没有内容载荷入口；立即停发平台归档：已缓存旧安装脚本的用户无法安装新版；把宿主门留在 `.okb` 外：旧客户端没有可替换 home 入口的原生文件 | 已定（2026-12-16），已实现 |
| D132 | **安装脚本只消费 bundle，不按平台选归档；过渡期对缺失的 bundle 回退旧归档。** `quick_install.sh` 与 `quick_install.ps1` 优先取 `xlings-<ver>-bundle.tar.gz`；平台与架构检测只用于确认支持（linux x86_64/aarch64、macosx arm64、windows x86_64）与选择宿主入口。下载、校验 `.sha256`、解压后，POSIX 运行 bundle 的 `bin/xlings`（launcher 按宿主选门），Windows 运行 `bin/xlings.exe`（门），在 bundle 根目录执行 `self install`。Windows 用系统自带的 `tar.exe -xzf` 解 `.tar.gz`（旧归档 `.zip` 用 `Expand-Archive`）；`XLINGS_BASE_URL` 直连本地源与 GitHub/GitCode 延迟探测保留；临时目录名仍含 `xlings-install`，供 `self install` 识别为临时解压。仅当 bundle 资产返回 HTTP 404（固定的历史版本或 CI 自举的旧发布）时按旧平台归档名再试；其他下载错误不回退。旧 `quick_install` 副本仍按平台归档名取旧资产，D131 的平台归档在过渡期继续发布 | 为每个平台各发一份 bundle：镜像与门重复，失去"一份归档全平台可用"；Windows 另发一份 `.zip` bundle：同一树两份容器，下载与镜像翻倍；脚本改为取 `.okb`：冷启动没有外部入口、okrun 或 home 种子，无法在空机器上安装；完全不回退旧归档：固定历史版本与 CI 自举失效 | 已定（2026-12-16），已实现 |
| D133 | **bundle 契约与统一的首次安装引导。** bundle 根同时是 home 种子的根：`.xlings.json`、`config/themes/`、`data/xim-pkgindex/`（以及需要时的 `data/xim-index-repos/` 空标记）与 `bin/`、`lib/`、`libexec/`、`mcpp-package.json` 同处一层，因而现有 bootstrap 根识别（`.xlings.json` + `bin/xlings`）成立。公共 home 种子由 `tools/ci/bundle_seed.sh` 从与平台单文件归档同源的模板生成一次；`self install` 识别出 bundle（存在 `mcpp-package.json` 与 `libexec/xlings/` 或 `lib/<arch>/xlings.oke`）时先校验宿主门与镜像，再走专用引导 `bootstrap_ok_home`，与 N3 carried 首次运行共用同一个函数：按宿主取 `libexec/xlings/<os>-<arch>/xlings-door[.exe]` 与 `lib/<arch>/xlings.oke`，把镜像放到 `<home>/data/xpkgs/xim-x-xlings/<ver>/lib/<arch>/xlings.oke`，把无内容入口原子地放到 `<home>/bin/xlings(.exe)` 与 payload 的 `bin/`，写入 home 种子、登记 `xim:xlings` 的 ok 形态、重建 shim 记录与 shim 表；已有旧 native 登记或新架构 home 时把活动 `xim:xlings` 登记迁移为本版本的 ok 形态，用户已装的包与 subos 保留；已有 home 时保留 `data/`、`subos/` 与 `.xlings.json` 的用户字段（沿用现有 `self install` 的选择性保留与确认规则）。首次布局查询运行时向索引查询时用临时空子索引标记保持本机快照，引导后移除。安装完成后 home 不再引用 bundle 路径，临时解压目录可删除 | 把 bundle 目录整树复制进 home：`lib/`、`libexec/` 与 launcher 混入 home，且会产生与 store ok 形态不一致的第二套布局；bundle 不带 home 种子：冷启动首次 `self install` 后没有内置索引快照与主题，离线与镜像环境行为与单文件不一致；为 bundle 另写一套引导：与 carried 的 home 状态分叉；各作业各自生成一份种子：主题与索引快照版本可能漂移 | 已定（2026-12-16），已实现 |
| D134 | **真 `.okb` 的发布与消费。** 发布资产 `xlings-<ver>.okb` 由 `mcpp pack --target x86_64-openkal --target aarch64-openkal --pkg-format okb` 产出；发布在副本末尾追加四个宿主门成员（`libexec/xlings/<os>-<arch>/xlings-door[.exe]`，Python `zipfile` 追加，既有成员数据与 64 KiB 对齐不变），附 `.sha256` 原样发布。`okb.json` 与两架构镜像之外只多这四个成员，`okrun` 与入口的 libokrun 忽略它们。新客户端安装时把 `.okb` 放为 payload 的 `xlings.okb`，配方以 `xvm.add("xlings", { file = "xlings.okb", format = "ok" })` 登记：不写 `runner`，由内置默认运行器 `xim:okrun` 检查入口自带 libokrun 0.8.0（`entry_okrun_meets`；doctor 同判，不要求安装 okrun 包）。旧客户端安装同一 `.okb`：配方把本机宿主门解出到 payload 根的 `xlings[.exe]`，以 `bindir` 登记 payload 根；宿主门自带 libokrun 0.8.0，按活动登记读 `xlings.okb`。`xlings install xlings@<ver>` 与 `self update` 走同一条配方路径 | 按平台或架构分别打包 `.okb`：两架构本就在一个 okb 里，重复资产与摘要；继续把 `-okb.tar.gz` 当 okb 发布：`okrun` 与 libokrun 不能按 ok 格式加载它；为旧客户端另发一份平台归档：索引与自升级仍走旧形态，与"okb-only"目标矛盾；为旧客户端另发外部 okrun 依赖或把宿主门单独成资产：多一次安装与失败面，而 `.okb` 额外成员已可携带 | 已定（2026-12-16），已实现 |
| D135 | **新老客户端的自升级与安装统一走 okb 条目。** 索引新版本条目从第一天起只指向 `.okb`（D137）；`xlings self update` 编排不变（`update` → `install xlings@latest -y --use` → `use xlings latest`）。新客户端经 `format = "ok"` 分支登记；旧客户端经 D136 旧分支解出宿主门、登记 payload 根，`--use` 激活版本后旧客户端把 payload 根的 `xlings[.exe]` 复制为 home 入口，下一次 `xlings` 调用运行新门并进入新版本镜像（本地已验证）。旧版本 payload 保留到回收，回退仍是 `xlings use xlings <旧版>`；跨 `native`/`ok` 记录由入口分发。`xlings install xlings@<版本>` 走同一路径 | 旧客户端先经平台归档再靠单文件迁移：索引条目必须保留双形态与阶段切换；给 `xim:xlings` 写绕过配方与安装管线的特例：两套安装逻辑，用户可感知差异；在 `.okb` 安装时额外下载入口：升级路径多一次网络与原子替换，超出内容载荷职责 | 已定（2026-12-16），已实现 |
| D136 | **一个配方，钩子只写一次：按载荷与客户端能力分支。** `xlings.lua` 保持 `spec = "1"`、已有导入与基线字段；不声明外部 `okrun` 运行时依赖。`install()` 若下载文件是 `.okb` 则复制为 payload 根的 `xlings.okb`；旧客户端（能力探测为假）再调用 `install_old_entry(okb)`：用 `xim.libxpkg.fs.extract` 解出 `.okb` 到临时目录，按平台/架构取 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`，复制为 payload 根的 `xlings[.exe]` 并 `fs.chmod("+x")`，删除临时目录；否则执行原有平台归档移动路径。`config()` 若 payload 有 `xlings.okb`：新客户端 `xvm.add("xlings", { file = "xlings.okb", format = "ok" })`；旧客户端 `xvm.add("xlings", { bindir = pkginfo.install_dir() })`（payload 根带宿主门；旧客户端的 `use` 把该 `xlings[.exe]` 复制为 `<home>/bin/xlings[.exe]`；门按活动登记读 `xlings.okb`）。能力探测用 `import("xim.libxpkg.elf").read` 的 `type`：旧客户端 0.0.69 为 stub（table），新客户端 0.0.75 为 function。没有 `xlings.okb` 时执行原 `bindir` 登记与 `__install_home_config()`。不新增 xpkg 字段/API，不发布 libxpkg 新版本；关闭版本机器人的自动追加 | 在旧客户端上用 `deps` + `alias`：旧客户端 `xlings` CLI 在 shim 分发前按名字短路，alias 不改变 `xlings --version`，且外部 `okrun` 包对自带 libokrun 的宿主门多余；新增通用 xpkg 多格式字段与 `pkginfo.format()`：除 xlings 自举外没有第二个真实采用者，留下永久规范面与 libxpkg 发布依赖；阶段 A/B + xlings `src/compat/` 过渡资源路径：多一套状态与摘要信任差异；把 `xlings.lua` 切成 `spec = "3"`：旧客户端读不了；在配方里解析客户端版本号：没有直接 API 且脆弱，能力探测更稳 | 已定（2026-12-16），已实现 |
| D137 | **索引条目从一开始就是 okb-only；`bump_index.py` 只写 `.okb` 资源。** 每个平台块的新版本条目使用现有 xpkg 的显式镜像 URL 模板与按架构 `sha256`（同一 `.okb` 摘要）：`url = { GLOBAL = "https://github.com/xlings-res/xlings/releases/download/${version}/${name}-${version}.okb", CN = "https://gitcode.com/xlings-res/xlings/releases/download/${version}/${name}-${version}.okb" }`；`XLINGS_RES` 的展开规则按平台与架构拼平台归档文件名，不指向统一 `.okb`，因此用现有显式 URL 模板（自定义资源服务器对 `xim:xlings` 的该条目不生效）。`bump_index.py` 只要求 `xlings-<ver>.okb` 的 sidecar，写 okb-only 条目与 `latest`；平台归档与 bundle 的 sidecar 由发布/镜像/安装候选核对，索引不引用它们。版本机器人对 `xim:xlings` 关闭，`bump_index.py` 是唯一写者。旧客户端读取 okb 条目并由 D136 配方旧分支安装，所以本条目不写 `min_client`；将来退役旧客户端时再用 `min_client` 与索引 floor（D140） | 保留阶段 A 基线平台条目：旧客户端已经可以装 okb，多一个条目形态与阶段切换；继续用 `XLINGS_RES` 指向 `.okb`：路径按平台归档规则不成立；在 xpkg 里新增统一资产文件名/多格式字段：D136 已否决；让索引写入依赖 bundle sidecar：索引不引用 bundle，多一个无关阻塞条件；在发布第一天写 `min_client` 或索引 floor：会把仍可升级的旧客户端挡在外面 | 已定（2026-12-16），已实现 |
| D138 | **过渡期的旧安装脚本与平台归档。** 新版本索引不再引用平台单文件归档；发布作业在过渡期仍构建并发布平台单文件归档与其 sidecar，仅让已缓存旧 `quick_install` 副本在请求 `xlings-<ver>-<平台>-<架构>.tar.gz`/`.zip` 时还能安装；新 `quick_install` 只取 bundle，仅 bundle 404 时回退旧归档。历史已发布版本在资源服务器上的平台归档保留供 `xlings use <旧版>` 等回退。旧安装脚本副本退役后，平台归档从发布与镜像中移除；这是独立的发布动作，不改配方钩子 | 立即停发平台归档：旧安装脚本副本请求资产 404，用户必须重新取脚本；让新索引仍引用平台归档：旧形态继续作为升级路径；删除历史平台归档：旧版本回退与重装断供 | 已定（2026-12-16），已实现 |
| D139 | **入口生命周期、升级探测与已知边界。** 新架构 home 的入口是无内容宿主门（带 `XLINGS_DOOR_LOADER_V1` 标记），在 native/ok 版本切换时保持原位，按 shim 记录或活动登记分发；内容升级不替换入口。切换活动版本前用已安装入口在临时 home 装载候选 `.okb`/镜像并核对版本（隐藏命令 `__entry-loader`，不写真实 home）；失败保持旧版本并给出 `quick_install` 重装命令；没有该标记的旧入口不探测。旧客户端经配方旧分支自升级时，从 `.okb` 解出的宿主门在 `--use` 时被旧客户端复制为 home 入口，所以下一次 `xlings` 运行的是新门与新镜像；home 其余布局与旧 shim 记录仍由新镜像的格式步骤/一次 bundle `self install` 补齐，用户包与 subos 保留。回退 `use xlings <旧版>` 跨 `native`/`ok` 记录由入口按记录分发，入口对既有 ok 载荷保持向后兼容 | 要求旧客户端安装入口再由外部流程替换：多一个步骤与失败面，而 payload 根核已经是旧客户端 `use` 的入口来源；不探测直接切换新架构活动版本：新镜像需要新入口协议时旧版本已被切走；声称旧客户端升级后 home 布局与 shim 记录已是新架构的：与实际不符，会在诊断与回退时误导 | 已定（2026-12-16），已实现 |
| D140 | **两类用户的路径、过渡窗口与索引版本限制。** 新用户：`quick_install` → bundle → `self install` 得到新架构 home（新门、ok 形态登记、shim 记录、home 种子），之后 `self update`/`install xlings` 取 `.okb`，经 `format = "ok"` 登记。老用户：旧客户端 `self update` 取最新索引快照 → okb-only 条目 → 配方旧分支复制 `.okb` 并解出宿主门到 payload 根、登记 `bindir` → `--use` 激活并把宿主门复制为 home 入口 → 下一次 `xlings` 就是新门运行新版本镜像，不需要外部 okrun 或重装；后续升级由新客户端逻辑走同一份配方的 ok 分支。要补齐旧 home 的布局与 shim 记录，执行一次 bundle 的 `quick_install`（用户数据保留）。过渡窗口结束、决定不再支持旧客户端时：新索引快照写 `min_client`/在 `index-compat.json` 声明 `requires.xlings.min`（先确认 pointer `history` 含旧兼容快照），旧客户端普通命令被路由到旧快照；`client_latest` 指向新版本；旧客户端 `self update` 不按路由，读到 okb-only 条目时由 `spec`/能力探测或配方守卫给出可运行的 `quick_install` 重装出路。配方钩子本身不需要为阶段切换再改 | 第一天就 `min_client`/索引 floor：把仍可升级的旧客户端挡在外面；不设退役计划：旧客户端分支与条目永远保留；要求老用户先重装才能用新版本：宿主门与 payload 根登记已能无重装运行新版本 | 已定（2026-12-16）；新/旧升级路径已实现，floor 退役流程待启用 |
| D141 | **验证与候选按形态划分。** 发布工作流保留平台归档 candidate（过渡兼容资产）；新增 `candidate-bundle`：四个系统上直接运行 `quick_install` 脚本（`XLINGS_BASE_URL` 指向本地提供 bundle 的 HTTP 服务）在冷 home 得到可用的 home、`--version` 与 `self doctor`，删除临时 bundle 后 home 仍可运行；新增 `candidate-okb`：各系统上用本发布入口加载 `.okb` 并验证 `okb.json`、两架构镜像与读取 `--version`/`self doctor`；新增 `candidate-old-upgrade`：各系统上用上一发布 `v2026.12.5.3` 经 okb-only 本地索引与配方旧分支自升级并核对 home 入口等于 `.okb` 中的宿主门。e2e 与本地验证覆盖旧客户端经 okb-only 条目旧分支自升级（`OLD-UPGRADE`，`v2026.12.5.3` 实测）、新用户 bundle 安装后经 `.okb` 自升级与回退（`BUNDLE-OKB-UPGRADE`）、单配方两分支（`RECIPE-PAYLOAD-BRANCH`）、旧/新客户端能力探测（`CLIENT-CAPABILITY`）、索引 okb-only 写入（`INDEX-WRITE`）、bundle 引导与迁移（`BUNDLE-BOOTSTRAP`）、入口探测（`ENTRY-FLOOR`）、跨形态回退（`ROLLBACK-FORMATS`）；镜像与 sidecar 的缺失/重复写入校验各有独立用例；index floor 退役路径（`INDEX-FLOOR`）留待启用 floor 时验证 | 只测整合包能启动：不发现 `quick_install` 资产名、Windows 解压与 `self install` 引导的契约错误；只测新客户端：不发现旧客户端食谱旧分支与宿主门提取问题；把升级测试放在单元层：真实入口、记录与 store 路径不经过，回归只在发布后出现 | 已定（2026-12-16），已实现（`candidate-okb` 追加成员检查随 CI 核对） |
| D142 | **打包与构建的职责边界。** `.okb` 由 `mcpp pack --target x86_64-openkal --target aarch64-openkal --pkg-format okb` 产出，发布作业复制并在末尾追加宿主门成员（`tools/ci/bundle_package.sh` 的 Python zip 追加），不另写打包器；bundle 由展开的平台树、四个平台作业各自构建的宿主门、一份公共 home 种子与发布脚本装配，容器 tar 由脚本写出；平台单文件归档继续用 `apps/door/build.mcpp` 生成目标携带段（`.incbin`）与 `build_single_file.py` 装配。`build.mcpp` 不参与 bundle/okb 的跨平台汇总或布局；本轮不新增 xlings 自定义 pack-format 提供者；mcpp 的缺口只提 issue 不改代码 | 用 `build.mcpp` 生成 bundle 或处理其他系统构建的产物：它是按目标运行的局部构建程序，拿不到其他系统的门，且把发布编排混进构建；由 xlings 自己实现 okb 容器：重复 openkal-platform 已有的格式与签名；把 bundle 布局做成新的 mcpp 平台格式：需要 mcpp 侧改动，超出当前发布需要 | 已定（2026-12-16），已实现 |

## 5. 设计要点

### 5.1 产物与布局

| 产物 | 内容 | 产生 | 使用 |
|---|---|---|---|
| `xlings-<ver>.okb` | `okb.json` + `x86_64/xlings.oke` + `aarch64/xlings.oke` + 四个宿主门成员 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`（追加，镜像数据与对齐不变）；无 launcher、无 home 种子 | `build-okb-images` 的一次 `mcpp pack`；`package-bundle` 追加宿主门 | 所有 `xlings install xlings`、`self update`（新客户端 `format="ok"`；旧客户端配方解出宿主门并登记 payload 根）；已有入口/okrun 的环境 |
| `xlings-<ver>-bundle.tar.gz` | 冷启动与安装脚本用：见下方树 | `package-bundle` 拼装 | `quick_install.sh/.ps1`、冷安装、`self update` 失败时的重装出路、旧用户升级原生入口与 home 种子 |
| `xlings-<ver>-<平台>-<架构>.tar.gz`/`.zip` | 平台单文件 `bin/xlings(.exe)`（携带本架构镜像、home 种子与无内容入口）、`.xlings.json`、`config/themes/`、`data/xim-pkgindex/` | 各平台作业 | **仅**过渡期旧 `quick_install` 脚本副本的资产兼容与历史回退；索引不引用 |

bundle 根布局（目录名 `xlings-<ver>-bundle`）：

```
xlings-<ver>-bundle/
  .xlings.json                       # home 种子：GLOBAL 默认值，self install 合并版本与设置
  config/themes/*.json               # xlings 拥有的主题
  data/xim-pkgindex/                 # 内置索引快照
  data/xim-index-repos/xim-indexrepos.json  # 空标记：从解压根运行 self install 时让索引查询留在快照上
  bin/xlings                         # POSIX launcher：按宿主选 libexec/xlings/<os>-<arch>/xlings-door
  bin/xlings.exe                     # Windows 门（入口）
  lib/x86_64/xlings.oke
  lib/aarch64/xlings.oke
  libexec/xlings/<os>-<arch>/xlings-door[.exe]   # 四个系统：linux-x86_64、linux-aarch64、macos-aarch64、windows-x86_64
  mcpp-package.json
```

发布的 `.okb` 成员（zip 顺序；前两项来自 `mcpp pack`，后四项由发布追加）：

```
okb.json
x86_64/xlings.oke
aarch64/xlings.oke
libexec/xlings/linux-x86_64/xlings-door
libexec/xlings/linux-aarch64/xlings-door
libexec/xlings/macos-aarch64/xlings-door
libexec/xlings/windows-x86_64/xlings-door.exe
```

- `.xlings.json`、`config/`、`data/` 与 `bin/` 同处 bundle 根，使 `is_bootstrap_home_root` 与 `detect_source_dir`
  的现有判断直接成立：`self install` 在解压根目录启动时识别 bundle，不把 `lib/`、`libexec/` 当成 home 内容复制。
  解压根同时会被进程当作自包含 home（`bin/xlings` 与 `.xlings.json`），因此种子里的空 `data/xim-index-repos/` 标记
  使首次布局的索引查询留在内置快照上；目标 home 的该标记在引导结束时移除，路由表在目标 home 上按引导结果写入。
- POSIX launcher 不直接是入口：它只做系统/架构选择并把调用交给对应门；门读取 `lib/<arch>/xlings.oke` 进入
  xlings（store 中已有活动 ok 版本时由入口按记录分发）。Windows 的 `bin/xlings.exe` 本身是门。
- bundle 不依赖外部 `okrun`；门链接的 libokrun 与镜像来自同一发布。`.okb` 中的宿主门成员供旧客户端配方解出
  payload 根的原生入口；`okrun` 与镜像加载器按成员名读取所需成员，不读这些额外成员。

### 5.2 发布构建与作业

1. `build-okb-images`（Linux）：一次 `mcpp pack --target x86_64-openkal --target aarch64-openkal --pkg-format okb`
   得到 **原始 `.okb`** 与展开的平台树，上传 `xlings-okb-images`。
2. 平台作业（linux x86_64、linux aarch64、macosx arm64、windows x86_64）：过渡兼容期内沿用单文件归档构建
   （携带本架构镜像、home 模板与无内容入口）；另构建本平台的 `xlings-door` 并上传
   `xlings-door-<系统>` 为 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`。
3. `package-bundle`（Linux 汇总作业，原 `package-okb`）：取 `xlings-okb-images` 与四个门，运行
   `tools/ci/bundle_package.sh <ver> <images> <doors> <out>`：复制展开树为 `xlings-<ver>-bundle`，把四个门放入
   `libexec/xlings/<os>-<arch>/`，校验 POSIX launcher 的选门逻辑，把 Windows 门复制为 `bin/xlings.exe`，运行
   `tools/ci/bundle_seed.sh` 放入公共 home 种子（`.xlings.json`、主题、索引快照；由与平台单文件模板相同的来源生成
   一次），打包 `xlings-<ver>-bundle.tar.gz`；复制原始 `.okb` 为 `xlings-<ver>.okb` 并用 Python `zipfile` 追加四个宿主门
   成员；上传 `xlings-assets`。
4. `prepare-candidates`：去掉中间产物 `xlings-okb-images`（其中的归档不发布），用 `tools/gen_release_sidecars.sh`
   为平台归档（过渡期）、bundle、`.okb` 生成 sidecar（当前共 12 个资产：6 个产物与 6 个 sidecar）；不把展开树计入
   发布资产。
5. 候选作业：平台单文件 candidate（过渡兼容资产）保留；`candidate-bundle` 在四个平台运行 `quick_install` 脚本
   （本地直连源）安装 bundle 并验证冷 home、`--version`、`self doctor`、删除临时解压后可用、home 无 `libexec`、
   store 有镜像、主题与索引快照在（`tests/e2e/candidate-install/bundle-smoke.{sh,ps1}`）；`candidate-okb` 在每个系统上
   检查 sidecar、`.okb` 含 `okb.json` 与两架构镜像，用 bundle 中本发布入口（`libexec/xlings/<os>-<arch>/xlings-door`）
   以 `--argv0=xlings -- <okb> --version` 加载并运行 `--version`/`self doctor`（`okb-smoke.sh`）；
   `candidate-old-upgrade` 在四个系统上下载上一发布 `v2026.12.5.3`，从 okb-only 本地索引经配方旧分支
   自升级到本发布并核对 home 入口等于 `.okb` 中的宿主门（`old-upgrade-smoke.sh`）。
6. `create-release`：过渡兼容期把平台归档、bundle、`.okb` 与六个 sidecar 挂到 release；平台归档退役后只挂
   bundle、`.okb` 与 sidecar。draft/prerelease/release 由 `channel` 控制；草稿发布在最终头上按 `channel=draft`
   验证后再合入。
7. 合入后的发布步骤：`mirror-latest.sh xlings` 把当前发布形态的资产推到 GitHub `xlings-res/xlings` 与 GitCode；
   GET 与 sha256 核对；`bump_index.py` 只写 okb-only 条目（D137）；索引 PR；索引 CI 重编索引 artifact；
   `tools/verify-release.sh <ver>` 核对 12 个资产、摘要、索引三个平台的 `latest` 与 okb-only 条目及 CN 镜像。

### 5.3 安装脚本与 bundle 引导

**安装脚本。**

- 资产名：优先 `xlings-<ver>-bundle.tar.gz`。版本发现、GitHub/GitCode 延迟探测、`XLINGS_VERSION`、`XLINGS_BASE_URL`
  直连、`.sha256` 校验都保留；平台与架构检测只判断支持并选出本机入口。
- 过渡回退：仅当 bundle 资产返回 HTTP 404（历史发布或 CI 自举固定版本）时按旧平台归档名
  `xlings-<ver>-<os>-<arch>.tar.gz`/`.zip` 下载；其他网络/校验错误不回退。GitHub/GitCode API 路径按资产是否存在选择
  同一发布标签下的 bundle 或旧归档；`XLINGS_BASE_URL` 路径按 bundle 再到旧归档名逐次尝试，404 继续、其他错误停止。
- POSIX：下载、校验、`tar -xzf` 到临时目录（名字含 `xlings-install`）、在解压根运行 `./bin/xlings self install`
  （launcher 选本机门）。macOS 仍去除 quarantine。
- Windows：下载、校验、`$env:SystemRoot\System32\tar.exe -xzf` 展开，在解压根运行 `bin\xlings.exe self install`；
  仅旧归档 `.zip` 用 `Expand-Archive`。
- 临时解压目录按现有 `is_under_temp_dir` 规则（`xlings-install` 名称）被 `self install` 识别，默认安装到
  `~/.xlings`；显式 `XLINGS_HOME` 的规则与拒绝不一致检查不变。

**bundle 引导（`bootstrap_ok_home`）。**

`self install` 在 `detect_source_dir()` 之后识别源目录是 bundle（存在 `mcpp-package.json` 与 `libexec/xlings/`
或 `lib/<arch>/xlings.oke`），先校验 `mcpp-package.json` 版本对应的宿主门与镜像；缺失则点名
`xlings-<ver>-bundle` 与缺失的相对路径，在任何写入前退出并说明没有改动。校验通过后走与 N3 carried 首次运行相同的
引导步骤：

- 宿主入口：按 `model::host_format()` 的 os/arch 选择 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`。
- 宿主镜像：`lib/<arch>/xlings.oke`。
- home 种子：`.xlings.json`（已有 home 时保留其用户字段，只合并种子中缺失的键并更新 `version`）、`config/`
  中 xlings 拥有的文件（不含 `config/shell`，配置 shell 由 profile 写入负责）、`data/xim-pkgindex/` 快照（已有 home
  保留其 `data/` 与 `subos/`）。
- store：把镜像放到 `<home>/data/xpkgs/xim-x-xlings/<ver>/lib/<arch>/xlings.oke`，无内容入口放到 payload
  `bin/` 与 `<home>/bin/xlings(.exe)`（原子替换）；登记 `xim:xlings <ver>` 的 ok 形态（`file = "lib/${arch}/xlings.oke"`、
  `format = "ok"`、`runnable = true`）为记录的活动 subos 的活动版本，已有旧 native 登记或同版本旧拼写时迁移并保留
  其他版本、用户包与 subos；重建 shim 记录与 shim 表；写 home 布局（其中主题同步写入 xlings 拥有的示例主题，
  索引运行时查询期间用空的子索引标记保持本机快照，结束移除）。已有安装的覆盖确认、版本方向规则沿用现有 `self install`。
- 完成后的 home 与"平台单文件首次运行"得到的 home 相同：入口自己不再携带镜像或种子，删除 bundle 临时目录
  后仍可运行。`bin/xlings` 的 launcher 不被复制进 home 的 `bin/`。bundle 分支在 `self install` 中跳过整树复制、
  镜像配置沿用既有选择、写 shell profile、验证入口 `-h` 可用。

### 5.4 `.okb`、`install xlings` 与 `self update`

**安装载荷。** 下载的是 `xlings-<ver>.okb`。配方把它放在 payload 根的 `xlings.okb`：
- 新客户端 `xvm.add("xlings", { file = "xlings.okb", format = "ok" })`（不写 `runner`，由入口内置 libokrun 0.8.0
  满足默认 `xim:okrun`；不安装外部 `okrun` 包）。`format = "ok"` 且 `file` 非空时登记的 `runnable` 为真。
- 旧客户端 `xvm.add("xlings", { bindir = pkginfo.install_dir() })`：payload 根带从 `.okb` 解出的宿主门
  `xlings[.exe]`；旧客户端 `use` 激活版本时把它复制为 `<home>/bin/xlings[.exe]`，所以下一次 `xlings` 由新门运行；
  门按活动登记读取 `<payload>/xlings.okb` 并进入新版本镜像。

新客户端 store 与 shim 记录 `format = "ok"`、`run = ["@loader"]`，入口在进程内进入 okb；旧客户端沿用旧 DB 的
`bindir` 记录，下一次自升级由新客户端逻辑继续走 `format = "ok"`。门在 `xlings` 角色下先读作用域的活动 shim 记录
（`format = "ok"` 的 `@loader` 或 native 回退目标），缺失、过期或标记 fallback 时回退到 home `.xlings.json` 与活动
subos 的 `.xlings.json` 中的活动 `xlings` 登记（解析 `format = "ok"` 的 `file`，再试 payload 根的 `xlings.okb`、
`lib/<arch>/xlings.oke`），最后回退到 store 中最高镜像；这使旧客户端登记的新版本与无 shim 记录的旧 home 都能运行。

**`self update`。**

```
xlings self update
  ├─ xlings update                         # 取最新索引快照（XLINGS_INDEX_PIN=newest）
  ├─ xlings install xlings@latest -y --use # okb-only 条目 → .okb → 配方 ok 分支（新 format=ok／旧解出宿主门并登记 payload 根）→ 激活
  └─ xlings use xlings latest              # 记录 latest ref，幂等
```

- 旧客户端：不安装额外运行时依赖；下载 `.okb` 后配方复制为 `xlings.okb`、解出宿主门到 payload 根并登记 payload 根；
  `--use` 与最后的 `use xlings latest` 把宿主门复制为 home 入口。下一次调用 `xlings` 时它就是新门，按活动登记运行新版本
  镜像；本地验证 `v2026.12.5.3`（libxpkg 0.0.69）已走通（见 §6）。旧 home 的布局与旧 shim 记录由新镜像的格式步骤
  与一次 bundle `self install` 补齐，用户数据保留。
- 新客户端：下载并校验 `.okb`，`format = "ok"` 分支登记；入口文件保持不变（入口带 `XLINGS_DOOR_LOADER_V1` 时，
  `use` 与安装后的入口替换都跳过对它的重写），活动切换是状态与记录的原子更新；下次调用入口即进入新镜像。
- 切换前探测（新架构 home）：在计划激活的 `xlings` 为 ok 形态时，用当前 home 的入口在临时 home 执行
  `<entry> __entry-loader <tmpHome> xlings <image> --version` 检查入口协议、libokrun 与版本子串；探测在临时目录进行，
  不写真实 home，结束后删除；失败不切换活动版本并返回 `quick_install` 重装命令。旧入口（无标记）不探测。
- 索引条目是 okb-only（D137），配方钩子同一份（D136）；旧客户端运行时入口已是新门，新客户端使用新入口；两者都
  不要求安装 `okrun` 包。
- 成功的 okb 升级由镜像的格式步骤 `shipped-themes` 幂等同步 xlings 拥有的主题（主题字节编译进镜像，okb 载荷没有
  `config/` 树），旧客户端运行新镜像时同样生效。
- 失败的 `install` 让 `self update` 以非零退出并保留旧活动版本；重装出路仍是 `quick_install`（现在的 bundle）。

**回退。** `xlings use xlings <旧版>` 只切换活动版本与记录：旧 payload 是 ok 形态时记录为 ok（新架构 `@loader`），
旧版本条目是平台归档时记录为 native（payload 的 `bin/xlings`）；入口带标记时保持原位，按作用域 shim 记录分发
native 目标或加载 ok 载荷；旧客户端入口按旧 DB 的 `bindir` 自替换。GC 以活动版本与绑定为根，旧版本保留到回收。

### 5.5 一个配方，钩子只写一次

`xlings.lua` 保持 `spec = "1"`、已有导入与基线字段；钩子只在本次改一次，之后不再因客户端新旧或阶段变化而改：

```lua
import("xim.libxpkg.fs")
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.system")
import("xim.libxpkg.xvm")

local function is_okb(file)
    return file ~= nil and file:sub(-4) == ".okb"
end

-- 新 libxpkg 才有、旧客户端（libxpkg 0.0.69）上没有的模块/函数，按 xpkg §6.4 探测
local function supports_ok_format()
    local ok, elf = pcall(import, "xim.libxpkg.elf")
    return ok and type(elf) == "table" and type(elf.read) == "function"
end

-- 旧客户端入口必须是原生 xlings[.exe]：从 okb 末尾的宿主门成员解出到 payload 根
local function install_old_entry(okb)
    local platform = pkginfo.platform()
    local osname = ({ linux = "linux", macosx = "macos", windows = "windows" })[platform]
    local arch = pkginfo.arch()
    local work = path.join(pkginfo.install_dir(), ".okb-unpack")
    os.tryrm(work)
    fs.extract(okb, work)
    local doorname = platform == "windows" and "xlings-door.exe" or "xlings-door"
    local door = path.join(work, "libexec", "xlings", osname .. "-" .. arch, doorname)
    local launcher = path.join(pkginfo.install_dir(), platform == "windows" and "xlings.exe" or "xlings")
    fs.copy(door, launcher, { replace = true })
    fs.chmod(launcher, "+x")
    os.tryrm(work)
end

function install()
    if is_okb(pkginfo.install_file()) then
        -- 非归档：install_dir() 已建且为空，install_file() 指向 .okb 文件
        local okb = path.join(pkginfo.install_dir(), "xlings.okb")
        os.cp(pkginfo.install_file(), okb, { force = true })
        if not supports_ok_format() then install_old_entry(okb) end
        return true
    end
    -- 旧版本条目的平台归档（回退/旧版本安装）
    local xlingsdir = pkginfo.install_file()
        :replace(".zip", "")
        :replace(".tar.gz", "")
    os.tryrm(pkginfo.install_dir())
    os.mv(xlingsdir, pkginfo.install_dir())
    return true
end

function config()
    local okb = path.join(pkginfo.install_dir(), "xlings.okb")
    if os.isfile(okb) then
        if supports_ok_format() then
            xvm.add("xlings", { file = "xlings.okb", format = "ok" })
        else
            -- payload 根带宿主门 xlings[.exe]；旧客户端 use 把它复制为 home 入口
            xvm.add("xlings", { bindir = pkginfo.install_dir() })
        end
    else
        xvm.add("xlings", { bindir = path.join(pkginfo.install_dir(), "bin") })
        __install_home_config()
    end
    return true
end
```

- **旧客户端。** libxpkg 0.0.69 提供 `fs.extract`、`fs.copy`、`fs.chmod`；`install()` 解出本机宿主门放到 payload 根
  并保留 `xlings.okb`，`config()` 以 payload 根为 `bindir`。旧客户端 `use` 激活时把 payload 根的 `xlings[.exe]`
  复制为 home 入口；下一次 `xlings` 由带 libokrun 0.8.0 的新门运行，门按活动登记读 `xlings.okb`。不安装外部
  `okrun` 依赖，也无需 Windows 上经 `cmd.exe` 的 alias 引号处理。
- **新客户端。** `supports_ok_format()` 为真，直接以 `file`/`format = "ok"` 注册，入口进程内进入 okb，不需要
  外部 runner，也不安装 `okrun` 包。
- **能力探测。** 本地用 `v2026.12.5.3`（libxpkg 0.0.69）实测：`pcall(import, "xim.libxpkg.elf")` 返回的 stub
  为 table，`elf.read` 的 `type` 为 `table`，探测为假；新 libxpkg 0.0.75 的 `elf.read` 为 `function`，探测为真。
  不在 Lua 里解析客户端版本号；版本门槛由索引层控制（D140）。
- **主题与 home 种子。** `__install_home_config()` 只在平台归档分支继续（旧客户端与旧版本安装从 payload 的
  `config/themes` 复制主题）；okb 分支没有目录树，由新架构镜像的首页主题资源（编译进镜像的 `mono.json`/
  `high-contrast.json`，`ensure_home_layout` 与格式步骤 `shipped-themes` 幂等同步，只覆盖 xlings 拥有的文件）
  保持主题一致。旧客户端经新门运行新镜像时同样生效。
- **为什么不新增 xpkg 字段、不用 alias/okrun。** 曾考虑通用多格式载荷字段与 `pkginfo.format()`：除 xlings 自举外
  没有第二个真实采用者，会留下永久规范面与 libxpkg 发布依赖；旧客户端在 `xlings` 目标上的 `alias` 不生效（CLI 在
  shim 分发前短路），而 `bindir` + payload 根宿主门是旧客户端 `use` 已有的真实机制，宿主门自带 libokrun 也无需
  外部 `okrun` 包，因此同一份配方按能力与载荷分支就足够。
- **版本机器人。** `xlings.lua` 关闭 `res_versioned`/`ci.update` 的自动版本追加（或索引机器人对 `xim:xlings`
  免除），`bump_index.py` 是唯一写者。

### 5.6 索引条目、写入与镜像

**条目形状。** 新版本条目从一开始就是 okb-only（现有 xpkg 的显式镜像 URL 模板与按架构摘要，不新增字段）：

```lua
["<ver>"] = {
    url = {
        GLOBAL = "https://github.com/xlings-res/xlings/releases/download/${version}/${name}-${version}.okb",
        CN = "https://gitcode.com/xlings-res/xlings/releases/download/${version}/${name}-${version}.okb",
    },
    sha256 = {
        <arch> = "<okb digest>",
    },
}
```

- 不写 `min_client`：旧客户端仍可经配方旧分支安装这个版本；`min_client` 与索引 floor 只在退役旧客户端
  支持时启用（D140）。
- `url` 的 `${name}`/`${version}` 由 xpkg 现有模板展开；GLOBAL/CN 两处是 `xlings-res/xlings` 的镜像地址（标签
  `<ver>`，文件名 `xlings-<ver>.okb`），与平台归档镜像相同的发布位置。`XLINGS_RES` 的固定展开规则按平台与架构
  拼文件名，无法指向统一 `.okb`，因此使用显式 URL 表；自定义资源服务器对 `xim:xlings` 的该条目不生效，这是不
  新增 xpkg 能力的代价。
- `bump_index.py` 只读 `xlings-<ver>.okb` 的 sidecar，写上述条目与 `latest`（每个平台与架构记录同一摘要，旧版本不
  移动 `latest`）；任何 sidecar 缺失则不写。平台归档与 bundle 的 sidecar 由发布/镜像/安装候选核对，索引不引用它们。
- `res_versioned`/`ci.update` 的版本机器人对 `xim:xlings` 关闭，`bump_index.py` 是唯一写者。
- 旧版本条目保持原样（平台归档摘要）；新客户端回退到旧版本时仍能按旧条目下载历史平台归档并走归档分支。

**镜像与发布。** 过渡兼容期 `mirror_res.sh` 的 xlings 资产列表含平台归档、bundle、`.okb` 及各自 sidecar（12 项）；
平台归档退役后移除平台归档项。每个资产与 sidecar 以 GET 与 sha256 核对后再运行 `bump_index.py`；镜像未完成
不写索引。历史已发布版本的平台归档不删除。

### 5.7 升级时序

**新用户（安装脚本）。**

```
quick_install.sh/.ps1
  └─ 取 xlings-<ver>-bundle.tar.gz（跨平台一份）+ sidecar → 验证 → 展开
       └─ bundle 根运行宿主门 self install
            ├─ 校验宿主门与镜像（缺失则点名且不写 home）
            ├─ 无内容门 → <home>/bin/xlings(.exe) 与 payload/bin/
            ├─ 本架构镜像 → store 的 xim:xlings ok payload
            ├─ home 种子（.xlings.json、config/themes、data/xim-pkgindex）
            └─ 登记、shim 记录、布局；删除临时 bundle 后仍可用
以后：self update / install xlings@… → 索引 okb-only 条目 → 配方 ok 分支（format="ok"）
```

新用户从第一步起没有平台单文件归档，也不依赖 bundle 作为运行时路径。

**老用户（旧客户端）。**

```
旧客户端 xlings self update
  ├─ xlings update：取最新索引快照
  ├─ 索引条目是 okb-only（旧客户端可读）
  ├─ xlings install xlings@latest -y --use
  │    ├─ 下载 xlings-<ver>.okb → 配方 install() 复制为 xlings.okb，
  │    │   旧分支解出宿主门为 payload 根的 xlings[.exe]（无外部 okrun 依赖）
  │    └─ 配方 config()：能力探测为旧客户端 → xvm.add("xlings", { bindir = payload 根 })
  │    └─ --use 把 payload 根的 xlings[.exe] 复制为 <home>/bin/xlings[.exe]
  └─ xlings use xlings latest（此时已是新门运行新镜像，记录 latest ref）
下一次执行 xlings
  └─ 新门读活动登记 → 加载 payload 的 xlings.okb → 新版本镜像
以后：新客户端逻辑走同一份配方的 ok 分支；旧 home 布局与新 shim 表由格式步骤/一次 bundle self install 补齐
```

**退役旧客户端（可选、过渡窗口结束时）。** 不再需要旧分支路径时，新索引快照声明 `requires.xlings.min`（先
确认 pointer `history` 含旧兼容快照）并在条目写 `min_client`；旧客户端普通命令被路由到旧快照；`client_latest`
指向新版本；旧客户端 `self update` 不按路由，读到 okb-only 条目时由配方/索引守卫给出可运行的 `quick_install`
重装出路。配方钩子本身不需要再改。

**回退。** 新 home 与旧 home 都可用 `xlings use xlings <旧版>`；跨 `native`/`ok`（及旧 `bindir`）记录的切换由
新门按记录分发或旧客户端 `use` 自替换；GC 保留旧版本。

### 5.8 失败、拒绝与边界

| 情形 | 行为 |
|---|---|
| 旧客户端安装新版本 | 配方复制 `.okb` 为 `xlings.okb`，解出宿主门到 payload 根并登记 payload 根；旧 `use` 替换 home 入口；不需要平台归档或外部 okrun |
| 旧客户端读取旧版本/回退条目 | 旧条目仍是平台归档，配方归档分支登记 `bindir` 与原主题复制；与改动前一致 |
| 新客户端安装新版本 | `format = "ok"` 登记，入口 `@loader` 进入；入口自带 libokrun，不安装 okrun 包 |
| 新客户端安装旧版本 | 旧条目平台归档 → 归档分支登记 native；入口带标记时保持门并按记录分发旧版本 |
| `.okb` 缺本机宿主门成员 | 旧客户端配方解出失败，安装计划失败，不激活新 xlings；当前活动版本不变 |
| `.okb` sidecar 缺失 | `bump_index.py` 不写索引，索引不指向未镜像/缺失的资产 |
| bundle 缺宿主门或镜像 | `self install` 在写 home 前报错，点名缺失路径与产物名，`nothingChanged` |
| 候选 `.okb` 需要更高入口协议（新架构） | 切换前用已安装入口在临时 home 探测失败：旧版本保持活动，输出 `quick_install` 重装命令；旧入口不探测 |
| 旧入口（无 loader 标记） | `use` 与安装路径沿用替换入口逻辑；不执行 `__entry-loader` 探测 |
| 旧客户端经 `self update` 升级后 | 新门与新版本镜像运行；旧 home 的布局/旧 shim 记录由新镜像格式步骤或 bundle `self install` 补齐，用户数据保留 |
| 冷启动时 bundle 临时目录被删 | home 已完成引导，入口与 payload 不引用 bundle 路径 |
| `self update` 下载或校验失败 | 非零退出，当前活动版本不变；重试或重装出路 |
| 旧客户端退役后的 `self update` | 新快照的 `min_client`/索引 floor 与配方守卫给出可运行的 `quick_install` bundle 重装命令，不切换 |

### 5.9 多平台与镜像

- **资产复用。** `.okb` 与 bundle 都只有一份，覆盖 linux x86_64/aarch64、macosx arm64、windows x86_64；索引各
  平台块写同一 `.okb` 摘要（xpkg 按平台校验，不做跨块去重）。`.okb` 追加的四个宿主门覆盖同样四个系统。
- **原生部分。** `xlings-door` 由各平台作业构建（Linux 静态 musl x86_64/aarch64，macOS arm64，Windows x86_64），
  汇总进 bundle 的 `libexec/xlings/<os>-<arch>/` 并追加进 `.okb`；过渡兼容的平台单文件归档各自携带本机门。两种
  产物的门来自同一提交。
- **旧客户端跨平台。** 旧客户端配方按 `pkginfo.platform()`/`pkginfo.arch()` 从 `.okb` 取本机门：Linux 与 macOS 为
  `xlings`，Windows 为 `xlings.exe`；平台名映射 linux/macos/windows，架构用 `x86_64`/`aarch64`。旧客户端 `use`
  的入口替换在四系统上一致，不依赖 shell 命令别名或 `cmd.exe` 引号；由 Linux 本地实测与四系统候选核对。
- **镜像。** 过渡兼容期平台归档、`.okb`、bundle 全部经 `mirror_res.sh` 推到 GitHub `xlings-res/xlings` 与
  GitCode；平台归档退役后只镜像 bundle 与 `.okb`。每个资产与 sidecar 以 GET 与摘要核对后再写索引。
- **索引 artifact。** 索引重新构建后，旧客户端读 okb-only 条目并由配方旧分支安装；新客户端读同一只读条目
  并以 `format = "ok"` 登记；旧版本条目保持原样，不重写历史。

### 5.10 测试与 requirements

| 需求 | 用例 |
|---|---|
| `RELEASE-ARTIFACTS`：一次发布含 bundle、`.okb`、过渡期平台归档与各自 sidecar；命名不含 `-okb.tar.gz`；平台归档退役后只余 bundle 与 `.okb` | 发布 workflow 的 `package-bundle`/`prepare-candidates`/`create-release`、`tools/verify-release.sh` 与草稿发布检查 |
| `OKB-RAW`：`.okb` 含 `okb.json`、两架构镜像与四个宿主门成员，本发布入口/`okrun` 可直接加载镜像成员并回答 `--version` | `candidate-okb` 四个系统、`okb-smoke.sh`、V78 |
| `QUICK-INSTALL-BUNDLE`：新 `quick_install` 脚本按统一资产名取 bundle，冷 home 安装成功，删除 bundle 后 home 可用；bundle 404 时回退旧归档 | 四个系统的 `candidate-bundle`（本地直连源）、`test_quick_install.{sh,ps1}`、V79 |
| `BUNDLE-BOOTSTRAP`：bundle 首次 `self install` 得到与单文件首次运行相同的 home（入口、ok payload、种子、记录），已有旧 native home 的登记迁移为 ok，损坏 bundle 不写 home，从包根无 `XLINGS_HOME` 安装到目标 home 且不抓子索引 | e2e `test_release_forms` 对照两个 home 的结构、迁移、坏 bundle 无改动与包根默认 home 安装；`bundle-smoke` 四系统 |
| `OLD-UPGRADE`：旧客户端经 okb-only 索引条目、配方旧分支解出宿主门并登记 payload 根升级；下一次 `xlings` 进入新版本 | `candidate-old-upgrade` 四个系统（`old-upgrade-smoke.sh`，Linux 本地已验证）+ 已装用户包保留的本地验证（§6），V80 |
| `BUNDLE-OKB-UPGRADE`：新用户 bundle 安装后经 `.okb` 自升级，`use xlings <旧版>` 回退可用 | e2e 候选版本链（bundle v1 → okb v2 → 回退），V81 |
| `RECIPE-PAYLOAD-BRANCH`：同一份 `xlings.lua` 的归档分支与 ok 分支正确安装与登记（`bindir`、旧分支宿主门解出并登记 payload 根、新分支 `xlings.okb`/`format="ok"`、不装 okrun） | 索引 fixture、配方执行测试 `test_release_recipe`、旧客户端实测，V82 |
| `CLIENT-CAPABILITY`：能力探测在旧 libxpkg 0.0.69 上为假且安全，在新 libxpkg 0.0.75 上为真；不解析客户端版本号 | 旧客户端本地/CI 实测、`test_release_recipe` 的探测与登记，V82 |
| `INDEX-WRITE`：`bump_index.py` 只要求 `.okb` sidecar，写 okb-only 条目（URL 模板、按架构同摘要）与 `latest`；缺一不写，重复幂等 | `test_bump_index.py` 与索引静态测试 `test_xlings.py`，V83 |
| `INDEX-FLOOR`：退役旧客户端时的 `min_client`/索引 floor 流程可用；history 先于 floor；旧客户端收到 `quick_install` 出路 | 留待启用 floor 时实施与测试（D140），V86 |
| `MIRROR-COMPLETE`：当前发布形态的 bundle、`.okb`、平台归档（过渡期）及 sidecar 在 GitHub 与 GitCode 可下载且摘要一致 | `mirror_res.sh` + `tools/verify-release.sh` GET 核对，V84 |
| `ROLLBACK-FORMATS`：同 home 内 native/ok 记录之间切换与回退，入口保持门并按记录分发 | e2e `test_release_forms`，V81/V85 |
| `ENTRY-FLOOR`：新架构候选 `.okb` 需要更高入口协议时，切换前探测失败并给出 bundle 重装命令；探测不写真实 home；旧入口不探测 | 单元 `test_entry_probe`、`probe_ok_image`，V86 |

## 6. 验证项

| 编号 | 要回答的问题 | 方法 | 不成立时 |
|---|---|---|---|
| V78 | 真正的 `.okb` 是否可在各系统由本发布入口直接加载 | 草稿发布的 `.okb`（含追加的宿主门成员）在四个系统上用本发布 `xlings-door --argv0=xlings -- <okb>` 加载，回答 `--version` 与 `self doctor`；`okb-smoke.sh` 检查 sidecar、`okb.json`、两架构镜像与宿主门成员 | 入口加载 okb 有缺口：登记上游缺陷；升级路径暂回退平台归档并修入口 |
| V79 | `quick_install` 取 bundle 后冷 home 是否可用，Windows `tar.exe` 是否可用，bundle 404 是否回退旧归档 | 四个系统用 `XLINGS_BASE_URL` 本地直连运行安装脚本，核对 sidecar、入口、doctor、删除临时目录后可用；`test_quick_install.{sh,ps1}` 检查 bundle 与过渡回退 | Windows 无可用 tar 时同时发布 bundle `.zip` 或以 PowerShell 的 zip 解压实现替代（作为独立决定） |
| V80 | 上一个已发布客户端（`v2026.12.5.3`/`12.5.2`，libxpkg 0.0.69）能否经 okb-only 条目、配方旧分支解出宿主门升级并运行新版本 | 用旧版本建 home（含已装包与 subos），索引条目为 okb-only；旧客户端 `self update`（含最后的 `xlings use xlings latest` 由新门接手的路径）；执行 `xlings --version`、已装包命令与 `self doctor --fix`；再执行 `self update` 到下一候选 `.okb`；四个系统分别跑（Linux 本地已实测，见下） | 旧客户端分支失败：修正配方或宿主门提取，保留平台归档并补验证；迁移后新版本不可用：查分支、门与登记 |
| V81 | 新用户 bundle 安装后经 `.okb` 自升级与回退是否成立 | 冷 home 跑 `quick_install` 安装候选 v1 bundle，本地索引放候选 v2 条目，`self update` 到 v2，`use xlings <v1>` 回退并运行；`test_release_forms` 覆盖 ok v1/v2 与 native v3 的记录切换与入口保持 | 记录或入口分发不成立时修正记录格式与回退路径 |
| V82 | 一份配方两分支与能力探测在旧/新客户端上是否一致 | 旧客户端 `v2026.12.5.3` 与新客户端分别安装同一份 `xlings.lua` 的 `.okb`：旧走复制 `xlings.okb` + 解出宿主门 + 登记 payload 根，新走 `format="ok"`；能力探测旧为假新为真；归档分支与改动前一致；`test_release_recipe`、`tests/x/test_xlings.py` | 修正分支判定或能力探测；不得依赖新 xpkg API 或外部 okrun |
| V83 | `bump_index.py` 与索引检查器是否阻止半份/错误条目 | 工具单测：只要求 `.okb` sidecar、缺一不写、重复运行、旧版本不移动 latest、各平台架构同摘要；索引静态测试要求 okb URL 模板与同摘要 | 修正写入器与检查规则后再发布索引 |
| V84 | 镜像与 CN 回退是否完整 | `mirror_res.sh xlings` 后 GET 下载当前发布形态资产与 sidecar 比对；`verify-release.sh` 核对 12 个资产、sidecar、索引最新 okb 条目；CN 客户端经 CN `.okb` 地址与回退 GLOBAL 各取一次 | 缺镜像时先补镜像，不写索引 |
| V85 | 跨形态回退与 GC 是否保留旧版本 | 在 V80/V81 的 home 中 `use xlings` 往返 native/ok/旧 `bindir` 版本，检查记录与 payload 仍在；`test_release_forms` 的 `ROLLBACK-FORMATS` | 修正活动切换与记录写者 |
| V86 | 退役旧客户端时的索引限制与出路是否正确 | 在 pointer history 含旧兼容快照的前提下声明 `requires.xlings.min` 并在条目写 `min_client`；旧客户端普通 `update` 路由到旧快照；旧客户端 `self update` 得到可运行的 `quick_install` 出路且活动版本不变；新客户端读新条目 | 修正配方守卫/索引 floor 发布顺序（先 history 后 floor）；本期未启用 floor，留待退役时验证 |
| V87 | 既有包与索引在改动配方与发布形态后是否无回归 | xlings 全量 unit/e2e 与索引语料中的旧条目安装；旧客户端 `v2026.12.5.3` 安装旧版本条目与 `self update` 到候选；旧 home 已装包在升级后仍可运行 | 恢复配方归档分支原逻辑，只让 okb 分支走新路径 |

**本地验证（Linux，2026-12-16，隔离 home，未触碰真实 home）。**

1. **bundle、okb 与安装脚本。** `bundle_package.sh` 从展开的 ok 包、四个宿主门与公共 home 种子装配
   `xlings-2026.12.16.1-bundle.tar.gz` 与 `xlings-2026.12.16.1.okb`；`.okb` 成员为 `okb.json`、
   `x86_64/xlings.oke` 与四个 `libexec/xlings/<os>-<arch>/xlings-door[.exe]`，镜像成员数据不变。用本发布门
   `xlings-door --argv0=xlings -- xlings-2026.12.16.1.okb --version` 输出 `xlings 2026.12.16.1`，`self doctor`
   在该 home 上为 `OK`。`bundle-smoke.sh` 以本地 HTTP 源跑 `quick_install.sh`：校验 sidecar、解压、`self install`
   冷 home、`--version`、`self doctor`、home 中无 `libexec`、store 有镜像、主题与索引快照齐备，输出
   `candidate-bundle: ok`。
2. **旧客户端 `v2026.12.5.3`（libxpkg 0.0.69）自升级。** 隔离旧 home 与 okb-only 本地索引（配方取自本分支
   `xim-pkgindex/pkgs/x/xlings.lua`，最新条目为显式本地 URL、`latest = 2026.12.16.1`），`.okb` 为带四个宿主门成员的
   发布文件。旧客户端 `xlings self update` 只安装 `xim:xlings@2026.12.16.1` 一个包（无 `okrun` 依赖）；配方旧分支把
   `.okb` 复制为 payload 根的 `xlings.okb` 并解出宿主门为 payload 根的 `xlings`；旧客户端 `use` 把 `<home>/bin/xlings`
   替换为该门（sha256 与发布门一致）；下一次 `xlings --version` 输出 `xlings 2026.12.16.1`；`xlings self doctor --fix`
   处理旧 home 的派生文件后 `self doctor` 为 `OK`。早先候选 `2026.12.15.1` 的本地手工核对还验证了已装用户包
   `hello@1.0.1` 仍可运行与第二次 `self update` 为最新；`2026.12.16.1` 的四系统旧客户端候选见 `candidate-old-upgrade`。
3. **能力探测。** 旧客户端 `pcall(import, "xim.libxpkg.elf")` 返回 stub：`type(elf) == "table"` 且
   `type(elf.read) == "table"`，`supports_ok_format()` 为假；新 libxpkg 0.0.75 的 `elf.read` 为 `function`，探测为真。
   配方静态测试 `tests/x/test_xlings.py -m static` 通过（6 例），覆盖 okb URL 模板、同摘要、无 `res_versioned`、
   旧分支门提取与无 okrun 依赖。
4. **单元与 e2e。** `test_entry_probe`（ENTRY-FLOOR 4 例）、`test_release_recipe`（RECIPE-PAYLOAD-BRANCH/
   CLIENT-CAPABILITY）、`test_release_forms`（BUNDLE-BOOTSTRAP/ROLLBACK-FORMATS）、脚本测试
   `test_bump_index.py`、`test_quick_install.sh`、`test_selector_contrast.py`、`test_release_candidate_gate.py`
   `old-upgrade-smoke.sh`（Linux 本地用发布 `.okb` 与 fixture 配方运行通过）、
   `bundle-smoke.sh`（无 `XLINGS_HOME`，安装到 `$HOME/.xlings`，断言不触发子索引抓取）与全部
   `tools/lint_*.sh` 在本地通过；Windows PowerShell 脚本用 `pwsh` 解析检查通过。
5. **跨平台与发布流程核对。** 四系统 CI 与预发布 `v2026.12.16.1` 的 `candidate-bundle`、`candidate-okb`、
   `candidate-old-upgrade` 覆盖 Windows/macOS 上的 `quick_install.ps1`、旧客户端 `self update` 与真实双架构 `.okb`；
   预发布结果与脚本一键安装核对记录见 PR #768。镜像 GET/sha256 与索引 PR 合入后的验收在发布步骤执行；V86 的
   floor 退役流程本期不启用。

## 7. 实施计划与任务依赖

### 任务

| 编号 | 内容 | 仓库 | 依赖 | 状态 |
|---|---|---|---|---|
| F1 | `xlings.lua` 与 fixture：一份 `spec = "1"` 配方加 okb/归档分支、旧客户端解出宿主门并登记 payload 根、新客户端 `format="ok"`、能力探测、不依赖外部 okrun、关闭自动版本追加；索引指南与检查 | xim-pkgindex、xlings | — | 完成（静态测试通过；索引 PR #2137 待合入） |
| F2 | xlings 引导与探测：bundle 引导与 carried 合并、home 种子与镜像主题同步、旧 native 登记迁移、切换前入口装载探测、入口保持与记录分发、旧客户端登记的活动载荷解析；回退跨形态；文档 | xlings | F1 | 完成（本地测试通过） |
| F3 | 发布工作流与工具：`bundle_package.sh` 装配 bundle 并向原始 `.okb` 追加四门、`bundle_seed.sh` 公共 home 种子、sidecar、`candidate-bundle`/`candidate-okb`/`candidate-old-upgrade`/草案矩阵；平台归档保留为过渡兼容资产及退役说明；`verify-release.sh` | xlings | F2 | 完成（本地装配与 smoke 脚本验证；四系统 CI 通过；预发布流程核对见 PR） |
| F4 | 安装脚本：`quick_install.sh/.ps1` 优先取 bundle、仅在 bundle 404 时回退旧归档、Windows `tar.exe`、本地直连测试与文档 | xlings | F2 | 完成（POSIX 本地测试通过；Windows 由 CI 与候选作业运行） |
| F5 | 索引写入、镜像与文档：`bump_index.py` 写 okb-only 条目并只要求 `.okb` sidecar；`mirror_res.sh` 资产列表；`docs/92-release.md` 与中文镜像、`docs/14-openkal-programs.md` 与中文镜像；退役 floor 流程说明 | xlings、xim-pkgindex | F3、F1 | 完成（floor 退役步骤留待启用） |
| F6 | 测试：单元与 e2e（`RECIPE-PAYLOAD-BRANCH`、`CLIENT-CAPABILITY`、`BUNDLE-BOOTSTRAP`、`OLD-UPGRADE`、`BUNDLE-OKB-UPGRADE`、`INDEX-WRITE`、`ENTRY-FLOOR`、`ROLLBACK-FORMATS`），脚本测试、旧客户端四系统候选与预发布验证 | xlings | F3、F4、F5 | 完成（本地单元/e2e/旧客户端/脚本通过；四系统 CI 通过；`INDEX-FLOOR` 待退役启用；预发布核对见 PR） |
| RV | 综合自检、预发布核对、PR 说明与所有者 review | — | 以上全部 | 进行中（自检与预发布核对完成，待所有者 review） |

### 依赖与关键路径

```
F1 ──→ F2 ──→ F3 ──→ F5 ──→ F6 ──→ RV
        ├──→ F4 ───────────↗
```

关键路径是 F1 → F2 → F3 → F5 → F6。配方钩子一次确定后，旧客户端解出宿主门并登记 payload 根的路径、新客户端
`format = "ok"` 路径与索引 okb-only 条目同时生效；平台归档仅作为旧安装脚本副本的过渡资产与退役开关，不影响配方与
索引形状。不改 libxpkg、不改 xpkg 规范、不改 mcpp。

## 附录 A：多角度检查

| 角度 | 检查 | 结论 |
|---|---|---|
| 架构 | 产物按职责分离：bundle 负责冷启动与原生入口，`.okb` 负责所有升级内容并在末尾携带旧客户端过渡所需的宿主门成员；旧客户端用已有 `bindir` + payload 根宿主门，新客户端用 `format = "ok"`；没有为迁移新增 xpkg 字段或 xlings 过渡兼容 | 成立（D131、D134、D136、D137、D142） |
| 稳定性 | 依赖失败不切换活动版本；引导失败在写 home 前停止；新架构入口兼容性切换前探测；旧客户端分支只做复制/解包/登记且宿主门自带运行器；索引 floor 先确认 history | 成立（D133、D135、D139、D140、§5.8） |
| 可维护 | 一份配方只改一次，按载荷与能力分支；不安装外部 okrun；没有阶段 A/B、没有 `src/compat/` 过渡路径；平台归档退役是独立发布动作，不改钩子 | 成立（D136、D138、D140） |
| 简洁 | 一份跨平台 bundle、一份跨平台 `.okb`；索引从一开始 okb-only；不新增 xpkg 字段与 libxpkg 发布 | 成立（D131、D132、D135–D137） |
| 用户体验 | 新用户安装一条命令得到新架构；旧用户 `self update` 后直接运行新版本与已装包（本地已验证旧客户端链路）；命令输出不变；回退保持可用 | 成立（D132、D135、D136、D140） |
| 兼容 | 旧客户端方案只用 libxpkg 0.0.69 已有 API（`bindir`、`use`、`fs.extract`）与既有 okb 配方先例；旧版本条目与平台归档保留；`min_client`/索引 floor 只在退役时使用 | 成立（D136、D137、D140），待四系统候选核对旧客户端 |
| 跨平台 | 两架构镜像一次构建；四个系统原生门在 bundle 与 `.okb` 额外成员；同一 `.okb` 与索引摘要跨平台；旧客户端在四系统提取对应宿主门（Windows 为 `xlings-door.exe`），不依赖 shell alias | 成立（D131、D132、D136、§5.9），V78/V79/V80 随 CI 核对 |
| 一致性 | 一个"产物—角色"表贯穿发布、安装、升级、索引与镜像；配方按载荷形态与客户端能力分支；索引 writer 唯一；门在 native/ok 切换时按记录分发 | 成立（D131、D136、D137、D139、§5.6） |
| 无感升级 | 新用户从 bundle 进入新架构；旧用户由旧客户端经 okb-only 条目与配方旧分支升级版本，同时 home 入口更新为新门并运行新版本；首次运行/后续升级走同一份配方；完整 home 布局由格式步骤/bundle 补齐 | 成立（D135、D136、D140、§5.7），待 V80 全平台核对 |
| 边界透明 | 旧客户端升级后版本与入口门是新的，home 其余布局与新架构 shim 记录仍由格式步骤/bundle `self install` 补齐；文档与诊断写清状态，不误导回退逻辑 | 成立（D139、D140、§5.8） |
| 测试覆盖 | 每个决定都有需求与用例；Linux 本地验证旧客户端无 okrun 自升级、bundle 引导、入口探测、配方双分支、回退与脚本；四系统候选覆盖 bundle/okb/平台过渡资产，PowerShell 脚本待 Windows 运行 | 成立（D141、§5.10、§6） |
| 记录与历史 | 升级/引导失败给出诊断与出路；索引写入与镜像校验有明确失败条件；发布资产不藏中间产物 | 成立（§5.2、§5.8） |
| 安全与完整性 | 每个产物有 sidecar；索引固定 `.okb` 摘要；旧新客户端都走包管理器下载与校验；不引入外部运行器依赖 | 成立（D131、D134、D137） |
| 发布 | PR 带版本号，草稿发布在四个系统验证各资产后再合入；镜像、索引、CN 核对与退役顺序是固定步骤 | 成立（§5.2、§5.6、D141） |
