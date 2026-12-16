# 命令作用于什么就说什么：作用域、记录、输入与结构化结果（设计，2026-12-10）

> 已被 `2026-12-11-ecosystem-unified-design.md` 取代：本文的每一项在那里由架构回答（那份文档附录 B 是对照）。

- 范围：xlings [#761](https://github.com/openxlings/xlings/issues/761)、[#763](https://github.com/openxlings/xlings/issues/763)、
  [#764](https://github.com/openxlings/xlings/issues/764)、[#765](https://github.com/openxlings/xlings/issues/765)、
  [#766](https://github.com/openxlings/xlings/issues/766)；依赖库 mcpplibs/cmdline [#21](https://github.com/mcpplibs/cmdline/issues/21)。
- 前置材料：#764/#763 的逐步分析（评审记录，不进仓库；本文沿用并给出修法）、PR #762 的审查（评审记录，不进仓库）
  （#761 的修复 PR #762 审查）、`2026-12-06-ecosystem-xlings-luban-openkal-design.md`（§5 xlings 只保留"全局与每个项目各一份的版本视图"；
  §8.3 shim 表记录带环境变量；§14 `subos exec/config` 移给 Luban）。
- 基线：xlings `main` @ `8d436ebe`（2026.12.5.3 之后），协议 `kProtocolVersion = "1.20"`（`src/interface.cppm:76`）；
  cmdline `main` @ `502f174`（0.4.1）；xlings 依赖 cmdline **0.3.0**（`mcpp.toml:201`、`modules/cli/mcpp.toml:22`），mcpp 依赖 0.4.1。

## 0. 结论

六个问题是同一类缺陷：**命令作用在了人没打算的东西上，并且不说。** 落在另一个作用域（#764）、读了不属于本 home 的记录（#765）、
把像选项的词当成数据（cmdline#21）、只给渲染好的文字（#766）。#763 是在这个基础上要的新能力，#761 是平台能力的回退。

| 组 | 问题 | 一句话 | 修法 | 落在哪 |
|---|---|---|---|---|
| 作用域 | #764 | 命名项目 SubOS 的命令到不了 PATH；文档写成 home 里的同名 SubOS | 命名模式进路由表；改文档；作用域与 shell 所在环境不同时说一行 | xlings |
| 记录 | #765 | 另一个 home 写的注册（路径悬空）仍算已安装；项目状态的 `active` 盖过 `.xlings.json` 钉版 | 悬空注册不算已安装；钉版优先（D2）；先用红测试复现 exit 0 | xlings |
| 输入 | cmdline#21 | `-vq`、`-cFILE` 被静默当作位置参数 | cmdline 支持 POSIX 短选项合写（D6），发 0.5.0；xlings 升级到它（D7） | cmdline → xlings（mcpp 随后） |
| 结果 | #766 | `list` 只有渲染好的 `styled_list` | `installed_packages` 数据事件 + `xlings list --json`，协议 1.21 | xlings |
| 新能力 | #763 | 给一个环境记住自己的变量 | 作用域内容里的 `vars`，覆盖宿主导出；不进 `subos config`（D3、D4） | xlings |
| 平台 | #761 | 无权限 Windows 上解包文件符号链接失败 | PR #762 方向对；CI 红全是 busybox.net 外因，重跑后合入（D5） | 外部 PR |

顺序：cmdline 一个 PR 并发布 0.5.0 → xlings 一个 PR（提交作检查点，开发期用 cmdline 的 git rev，合入前换成 0.5.0）；#762 独立推进。

## 1. 不变量

- **S1 说出作用域。** 写作用域的命令（`install`、`remove`、`use`、`self doctor`）在落点不是 shell 所在的 home SubOS 时，默认输出多一行：
  `in project ~/app: its own SubOS 'develop' (.xlings/subos/develop), not the home's 'develop' -- --subos develop for that one`。
  同名时必说；相同时不说。`install_summary` 与 `list` 的记录带 `scope`（§5）。
- **S2 悬空的注册不算已安装。** 登记的版本，载荷不在本 home 的任何 store 里（路径不存在，或在 store 之外），本作用域就不把它当作已安装。
- **S3 "store 里有"和"作用域里有"是两个事实。** `install` 从不只凭前者结束。
- **S4 装进去的就能跑到。** 作用域登记的命令名，必在 PATH 上某个 `bin` 里有 shim，且 shim 分发时读的就是这个作用域。
- **S5 退出码说真话。** 没切换的 `use`、没激活的 `install -u` 非零并带诊断码。
- **S6 像选项的词不会变成数据。** 以单个 `-` 开头、长于两个字符的词，要么按选项解析，要么是 `unknown-option`；永远不静默成为位置参数。
  例外只有 `-` 本身、`--` 之后的词，以及填进 trailing 参数之后的词（cmdline 0.3.0 已有的规则）。

## 2. 作用域现状（代码事实）

| 作用域 | 记录在哪 | 继承 | 命令名怎么上 PATH | 怎么进入 |
|---|---|---|---|---|
| home SubOS `<n>` | `~/.xlings/subos/<n>/.xlings.json` | 无 | 自己的 `subos/<n>/bin` | `subos use` / `subos exec` |
| 项目（匿名，无 `subos` 键） | `<p>/.xlings/.xlings.json` | 叠在当前 home SubOS 上 | `project_contributions()` 放进 PATH 上的 `bin` | 在项目目录里 |
| 项目（命名，`"subos": "<n>"`） | `<p>/.xlings/subos/<n>/.xlings.json` | 不继承（`.agents/plans/project-index-subos.md`） | **无**：`project_contributions()` 只读匿名那份（`src/core/xself/init.cpp:593`） | 在项目目录里 |

- 选作用域：`--subos` / `-g` > 项目 > `XLINGS_ACTIVE_SUBOS` > home 的 `activeSubos`。`subos use` 只设环境变量，在项目目录里盖不过项目。
- 项目里的版本库 = home 的库 + 项目条目按版本叠加（`merge_versions_into_`）。
- 项目里的生效版本是三层合并，最后写的赢：项目状态的 `active` 排在 `.xlings.json` 的 `workspace` 之后（`Config::version_origin`）。
- "作用域有这个版本"= 它的 `installed[]` 里有（`filter_to_subos_installed_`），不看载荷。
- 项目状态里 `versions` 的载荷路径属于写它的 home；项目目录不记录属于哪个 home。

## 3. #764：命名项目 SubOS

报告的现象由两件事叠成（细节见 12-08 分析 §1）：同名的两棵树（`<p>/.xlings/subos/develop` 与 `~/.xlings/subos/develop`），以及命名模式的
命令名不上 PATH。用户照 `docs/04-projects.md:47`（"the home's SubOS, shared with whatever else names it"）操作，得到的却是另一棵树。

1. **命名模式进路由表（S4）。** `project_contributions()` 按模式读：命名模式读 `<p>/.xlings/subos/<n>/.xlings.json` 的 `workspace` 和 `versions`。
   这段读法抽成一个函数，供 `Config` 的项目加载与 `project_contributions()` 共用。shim 分发本来就按 `Config` 读命名模式。
2. **文档与实现一致（D1）。** `docs/04-projects.md`、`docs/zh/04-projects.md`、`docs/specs/xlings-json.md`。
3. **S1 那一行。** 在项目目录里、shell 所在 SubOS 与项目命名 SubOS 同名时，`install`、`use`、`remove` 先说出落点，并给出 `--subos <n>`。
4. **doctor。** 新发现项 `project_commands_unreachable`（命令名不在任何上 PATH 的 `bin` 里），`--fix` 重建路由表。OK 行写出检查的作用域：
   `OK — project ~/app (SubOS develop): workspace, shims, and payloads are all consistent`。

`subos exec <n>` 要移给 Luban（生态设计 §14），本轮不改它的语义。

## 4. #765：项目作用域里的记录

### 4.1 已确认

- **shim 跑的是 2026.10.19.1，而不是钉的 2026.11.22.1**：项目状态的 `active` 是最后一层，盖过了钉版（§2）。是否该如此见 D2。
- **2026.10.19.1 的载荷在另一个 home（`/tmp/eco-room…`）**：这个项目最初在另一个 `XLINGS_HOME` 下安装，状态里存的是那个 home 的绝对路径。
  现在没有任何检查把它认作悬空。

### 4.2 未复现

- 报告：`use mcpp 2026.12.7.2` 退出 0 且无输出；`install mcpp@2026.12.7.2 -u -y` 打印 "is in the store"、退出 0、记录不变。
  按 `main` 读代码，`use` 应在 `src/core/xvm/commands.cpp:401` 报 `xvm.not_in_subos` 并返回 1；作用域没有 config 记录时，`install` 的 `node_has_work` 应为真。
  读代码解释不了这个结果。当时的状态文件已删除（`tmp/eco/mcpp-c1/.xlings/` 只剩 `.shim-view`），本 agent shell 又读不了配方，无法就地复现。
- 所以第一步是红测试：隔离 home A 装 v1，项目在 A 下登记；换成隔离 home B（store 里有 v2），在同一个项目目录里跑报告中的六条命令，断言退出码和输出。
  红在哪里修哪里；没有复现之前，不改 `use`/`install` 的分支。

### 4.3 修法

1. **S2。** 新增一个判定 `registration_present(vdata, home)`：路径展开后存在，且位于本 home 的 `Config::stores()` 之一。`filter_to_subos_installed_`、`list` 的清点、shim 的选择都经过它。
   悬空版本：`list` 标 `degraded: payload missing`；`use` 与 shim 报 `xvm.payload_missing`，给出安装命令；`install` 视为未安装，重新落地并改写这条注册。
   悬空注册是派生状态，`self doctor --fix` 可以删，不碰用户数据。
2. **S3。** "无事可做"的条件改为：请求的每个版本都在本作用域的 `installed[]` 里、载荷存在、config 记录与配方修订一致。"is in the store" 后面接上作用域里发生了什么：
   `xim:mcpp@2026.12.7.2 is in the store; registered in project ~/app`。
3. **S5。** 红测试找到的每条"没切换却退出 0"的路径，都改成非零并带诊断码；`--agent` 下走事件流。
4. **D2** 定下后改 `merged_workspace` 和 `version_origin`，两者的层序从同一个来源取。

## 5. #766：已安装包的记录

`search_packages` 先发 `packages`（记录，协议 §7.6），再发 `styled_list`（渲染）。`list_packages` 照这个做：

```json
{"kind":"data","dataKind":"installed_packages","payload":{
  "scope":{"kind":"subos","name":"default"},
  "packages":[
    {"package":"xim:mcpp","namespace":"xim","name":"mcpp","version":"2026.12.9.1",
     "active":true,"programs":["mcpp"],"subos":["default"],"requested":"mcpp@latest"},
    {"package":"xim:mcpp","namespace":"xim","name":"mcpp","version":"2026.12.4.1",
     "active":false,"programs":["mcpp"],"subos":["default"]}]}}
```

| 字段 | 来源（`cmd_list` 已经算出） |
|---|---|
| `package`、`namespace`、`name`、`version` | 坐标，与 §7.6 同形 |
| `active` | 本行版本是否在为它的某个程序服务（`served_by_this_row`）；没有程序的包不带此字段 |
| `programs` | 配方声明的程序 |
| `subos` | 持有它的 SubOS（不加 `--all` 也给） |
| `degraded` | 原因；没有则不出现（含 S2 的 `payload missing`） |
| `system` | 系统 store 提供（Luban 用户视图） |
| `requested` | 安装时用的别名（`Config::alias_of`），`update` 按它走（协议 1.20） |
| `scope` | `kind`（`subos` / `project`）、`name`，项目再加 `dir`：S1 在机器接口里的形式 |

- `xlings list --json`：stdout 只输出这个 `payload`，诊断走 stderr；可以和 `-a/--all`、过滤词一起用。
- `list_packages` 能力增加 `all` 参数，`outputSchema` 写明 `installed_packages`；握手特性 `installed_packages`，协议升到 **1.21**；
  协议表里 1.20 的"(next)"改成 2026.12.5.3。规范注明 `styled_list` 只用于渲染，不是契约。
- 批量更新不在本轮范围内（issue 也没有要求）。

## 6. #763：作用域的用户变量

- **存哪**：作用域内容文件的新段 `vars`，与包的 `subos_info.envs` 分开。包被移除时只清它自己那段，人写的变量不受影响。
  ```json
  "vars": { "ANDROID_HOME": "${home}/Android/Sdk", "LIBCLANG_PATH": "/usr/lib" }
  ```
- **值**：字面量，可以用现有占位符（`${home}`、`${subosdir}`、`${xlings_home}`），项目里再加 `${projectdir}`。
- **优先级**：`vars` 覆盖宿主已导出的同名变量 > 进程里已有的值 > 包的 `set`（只填空着的名字）；`prepend` 照旧拼在前两层的结果上。
  `docs/specs/xlings-json.md` 里 `envs` 的规则不变，只是前面多了一层。
- **在哪生效**：和包的 `envs` 一样（`subos use` 的激活代码、`subos exec`、`subos_env` 能力）。`subos_env` 的结果给每个变量带上
  `source: "user" | "package"`，Luban 由此拿到同一份。shim 表（生态设计 §8.3）落地时，`vars` 和 `envs` 一起写进 shim 记录。
- **沙箱**：变量不附带挂载。`--sandbox` 下，值是宿主绝对路径且没有挂载时，进入时提示一行，不阻止。`--env-pass` 仍然只负责放行。
- **不做**：按操作系统分别取值。JDK 的 `JAVA_HOME` 仍由 JDK 的配方声明；`vars` 管的是配方不拥有的本机路径。
- 项目范围（D3）、命令入口（D4）。

## 7. cmdline#21：短选项合写

### 7.1 事实

- cmdline 的解析循环只把恰好两个字符的 `-x` 当成短选项（`src/cmdline.cppm:1097`），更长的 `-…` 词落进位置参数分支；
  补全的 `classify()`（`src/complete.cppm:55`）用的也是这条规则。
- xlings 上实测：`xlings list -av` 把 `-av` 当成过滤词，打印 `no packages installed in current subos` 并退出 0。这是一个假结果，与 #765 同属一类。
  同理，`xlings install -gu <pkg>` 会把 `-gu` 当成包名；`xlings subos log work -fn 20` 会把 `-fn` 当成多出的位置参数。
- mcpp 自己写了一个预处理来拆 `-j4`（mcpp `src/cli.cppm:1589`）。这正是应该放进 cmdline 的通用能力（"通用能力进库"）。

### 7.2 cmdline 的设计（按 D6 推荐的 A；实现开始时作为 cmdline 仓库的子设计 `.agents/docs/` 落地）

规则同 POSIX Utility Syntax Guideline 5 与 `getopt()`：

| 输入 | 结果 |
|---|---|
| `-vq` | `-v -q` |
| `-vc FILE`、`-vcFILE` | `-v`，`-c` 的值为 `FILE`：需要值的字符吃掉词的剩余部分；剩余为空时吃下一个词 |
| `-cv`（`c` 需要值） | `-c` 的值为 `v` |
| `-vx`（`x` 未定义） | `unknown-option`：`unknown option: -x (in -vx)` |
| `-version`（`v` 已定义，`e` 未定义） | `unknown-option`；`version` 是长选项时，建议 `--version` |
| `-1`、`-5`（没有定义数字短选项） | `unknown-option`，提示 `--` 之后的词按值处理 |
| `-`、`--` 之后、trailing 参数填上之后 | 不变 |

- 每个字符的查找与现有两字符分支相同：先查本命令，再查全局（`find_option` → `find_global_option`）。`-gu` 里的全局 `-g` 照常生效。
- `classify()` 与解析共用一个拆分函数，补全和解析不再分叉。
- 选项已在别处给过时的重复、`--x=` 的写法都不变。
- 不加开关（`App::short_clusters(bool)`）：没有任何已知使用方需要关掉它，多一个开关就多一个没人测的分支。
- 版本 **0.5.0**：以前被当作位置参数的词，现在要么被解析，要么报错。这是行为变化，按 0.x 惯例升次版本号。
  发布 = `mcpp.toml` 版本 + tag + mcpp-index 条目。
- 测试：上表每一行；`classify()` 与解析结果一致；agent skill 的生成不受影响。

### 7.3 使用方

- **xlings**（D7）：本轮 PR 里从 0.3.0 升到 0.5.0，跨过 0.4.0/0.4.1（compact help、examples、lint、subjects；输出一次写出）。
  先试编，并对比 `--help`、`docs/generated/`、agent 手册的差异，列出差异清单，再决定是否在本轮吸收。
  新增 xlings 测试：`list -av`、`install -gu` 经 `xlings.cli.cmdline` 解析成两个标志（需求 `CLI-SHORT-CLUSTER`）。
- **mcpp**：升到 0.5.0 后删掉 `-j4` 预处理，在 mcpp 仓库里单独开一个 PR，不在 xlings 的关键路径上。
- **上游缺陷登记**：在 xlings#741 增加一条（症状、受影响命令、上游 cmdline#21；当 xlings 用上 cmdline ≥ 0.5.0 时移除）。

## 8. #761：PR #762

- 审查结论见 PR #762 的审查（评审记录，不进仓库）：方向与安全边界都对；开关只在 Windows 安装器里打开；做不到就失败停下。
- CI（run `47815191880`）：Linux、macOS、Windows 的 build-and-test、unit 1–6、aarch64 全绿。红的 `acceptance`（`HookRuntime.AHostMachineLikeRootRunsAHooksDownloadedProgram`）、
  `distro 1/3`、`distro 2/3`、`host-matrix / u-alpine` 都是 `xim:busybox@1.35.0 … download failed: Connection failed`，跑在 AWS 托管机上（日志 `Cloud: AWS`），`report` 随之变红。
  这些是外因，`rerun --failed` 即可。
- Windows CI 绿了，说明审查中最担心的 `weakly_canonical(target) == target` 在项目自己的 Windows 工具链上没出问题。

## 9. 计划与验证

| 仓库 | 检查点 | 内容 | 测试 |
|---|---|---|---|
| cmdline（一个 PR） | M1 | 子设计文档；§7.2 的拆分函数，解析与 `classify()` 共用 | 表中每一行 |
| | M2 | 发布 0.5.0（tag + mcpp-index 条目） | cmdline CI；mcpp-index CI |
| xlings（一个 PR） | C0 | cmdline 换成 git rev（开发期），试编，列出 0.4.x 带来的差异 | 现有全量 |
| | C1 | 红测试：#764 原步骤；#765 双 home 复现 | `PROJECT-NAMED-PATH`、`SCOPE-FOREIGN-RECORD`、`USE-EXIT-TRUTH` |
| | C2 | §3：命名模式进路由表、doctor 发现项、S1 那一行 | C1 转绿；`DOCTOR-SCOPE-REACH` |
| | C3 | §4：S2/S3/S5，D2 的优先级 | `INSTALL-STORE-HIT-REGISTERS`、`PROJECT-PIN-PRECEDENCE` |
| | C4 | §5：记录、`list --json`、协议 1.21 | `LIST-RECORDS`（文本与 JSON 同源） |
| | C5 | §6：`vars`、命令、`subos_env` 的 `source` | `SCOPE-USER-VARS` |
| | C6 | §7.3：换成 cmdline 0.5.0 发布版；短选项合写的 xlings 测试 | `CLI-SHORT-CLUSTER` |
| | C7 | 文档：04 章（中英）、`xlings-json.md`、`interface-ndjson-v1.md`、50 章、agent 手册（`xlings-list`、`xlings-install`、`xlings-config`）、`docs/generated/` | 规格与生成物一致性检查 |
| mcpp（随后，一个 PR） | — | 升到 0.5.0，删掉 `-j4` 预处理 | mcpp 现有 CLI 测试 |

- 输出措辞会变（"is in the store"、doctor 的 OK 行、0.4.x 的帮助）：同步修改 `tests/fresh-install/` 里断言发布文本的套件。
- 真实验证：在干净机器上按 #764 原步骤走一遍；用两个 `XLINGS_HOME` 复现 #765；跑 issue #766 里的 `list --json | jq` 管道；
  `xlings list -av`、`xlings install -gu` 的实际行为。
- 发布：合入后发 `2026.12.10.N`（以 main 当时的状态为准，确认版本号未被占用）。

## 10. 需要你决定的

### D1 命名项目 SubOS（`"subos": "<n>"`）是什么

**为什么要定**：代码和计划说"项目本地、不继承"，用户文档说"home 里的同名 SubOS，共享"。#764 就落在这条缝上，两种说法只能留一种。

- **A（推荐）项目本地，以代码为准。** 名字只是标签，外加"不继承全局 workspace"。做 §3 的四条，文档改成和代码一致。代价小，不需要迁移数据；
  和生态设计"每个项目一份版本视图"一致。名字容易被误会成 home 里那个，这一点由 S1 那一行兜住。
- **B 绑定 home 的 SubOS，以文档为准。** 项目里的安装写进 `~/.xlings/subos/<n>`。代价：两个项目指向同一个名字时，各自的钉版会来回翻转同一个 SubOS 的 `active`；
  已有的 `<p>/.xlings/subos/<n>/` 要迁移或作废；名字不存在时报 `xim.subos_absent` 还是自动创建，需要另外设计。方向也和"环境归 Luban、xlings 只有版本视图"相反。
- **C 去掉名字，改成 `"inherit": false`。** 语义最直白，但要改 `.xlings.json` 的格式：旧客户端会忽略新键，把它当成匿名项目，因此需要"读旧写新"的迁移步骤。

**推荐 A**：这是修缺陷，不是换模型。B 把项目和 home 环境绑在一起，正是生态设计要拆开的东西。

### D2 项目里谁决定生效版本：`.xlings.json` 的钉版，还是项目状态里记录的 `active`

**为什么要定**：现在是记录赢。#765 里 shim 跑的版本既不是钉的那个，也不是宿主的那个，就是这条规则加上悬空注册造成的。
人改了 `.xlings.json` 的版本，只要状态里还留着旧的 `active`，改动就不生效，也没有任何提示。

- **A（推荐）钉版赢。** 目标被钉了，生效的就是钉的版本；没装就报现有的 `xvm.pinned_version_missing`。在钉了版的项目里 `use X v` 被拒绝，提示改 `./.xlings.json` 那一行，或者加 `-g`。
  没钉的目标仍由 `use` 决定。代价：`use` 多了一种拒绝；`merged_workspace` 和 `version_origin` 的层序要一起改；依赖"用 `use` 临时盖过钉版"的用法会被打断（没有找到这样的测试或文档）。
- **B 记录仍然赢，只是不一致时由 shim 和 `use` 各说一行。** 改动小，但"改了配置不生效"这件事还在。

**推荐 A**："能力首先是配置"：仓库里的声明是项目的事实，状态只是对它的记录。

### D3 项目能不能有 `vars`

**为什么要定**：#763 明确要项目级变量。但 `.xlings.json` 进版本库，克隆下来之后，在目录里经 shim 运行的程序都会带上这些变量，`LD_PRELOAD`、`PATH` 一类等于注入。
而且项目没有"进入"这一步，变量只能在 shim 分发时加；包的 `envs` 今天并不经过 shim。

- **A（推荐）本轮只做 home SubOS 的 `vars`；项目的和 shim 表（生态设计 §8.3）一起做。** 届时项目 `vars` 只在 shim 分发时生效，只对在本机 `xlings install` 过的项目（`known_projects`）生效，
  并拒绝 `LD_*`、`DYLD_*`、`PATH`。代价：#763 的项目那一半要晚一些；好处是不会出现"包的 `envs` 不走 shim、人的 `vars` 走 shim"两套规则。
- **B 本轮把项目 `vars` 一起做，在 shim 分发里注入。** 立刻满足 #763，但 shim 要先学会注入环境，`envs` 也要一起改，等于把生态设计 X5 的一部分提前；安全边界同 A。
- **C 项目 `vars` 放在不进版本库的 `<p>/.xlings/` 状态里，由命令写入。** 没有"克隆即注入"的问题，但同样需要 shim 注入，而且团队成员之间无法共享。

**推荐 A**。如果要 #763 一次做完，就选 B，并且把 `envs` 进 shim 一起做。

### D4 变量的命令放在哪

**为什么要定**：新能力要先进命令树设计。`subos config` 管的是策略（网络、挂载、`--env-pass`），按生态设计 §14 还要移给 Luban。

- **A（推荐）`xlings config --var K=V` / `--unset-var K` / `--vars`。** 遵循"配置优先"，不加顶层命令；按作用域规则决定写到哪里，`--subos <n>`、`-g` 可以指定，写完按 S1 说出写到了哪里。
  代价：`config` 在命令表里目前是 `home` 作用域，要改成"按作用域"，spec 和 agent 手册同步修改。
- **B `xlings subos env <name> set|unset|list`。** 放在留在 xlings 的 `subos` 子命令下；但项目没有名字，D3 做项目时还得另找入口。
- **C 照 issue 原文，`subos config --env`。** 和 `--env-pass` 放在一起，用户好找；但这是把内容写进策略文件，而且会跟着 `subos config` 一起搬去 Luban。

**推荐 A**。用 `--var` 而不是 `--env`，以便和 `--env-pass`（放行宿主变量）、`subos exec --env`（只对这一次）区分开。

### D5 #762 怎么合

**为什么要定**：这是外部贡献者的 PR，功能 CI 全绿，红的都是外因；审查里还剩三处可以改进。

- **A（推荐）重跑失败的作业；请作者补一条测试**（开关打开、`AssumedFsCaps{.symlinks = true}` 时不复制，目录链接照旧）；
  另外两处稳健性问题（链接目标只读 `archive_entry_symlink_w`；应复用 `contained_()`）写进 review 评论，不挡合入。缺的这条测试防的是以后有人去掉能力判断、把 #719 修好的目录链接再弄坏，值得这次补上。
  另外两处属于"换个工具链可能会红"，现在 Windows CI 已经是绿的。
- **B 照现状合入**，三处都另开 issue。最快，但测试缺口会留在 main 上。
- **C 三处都改完再合。** 最完整，但外部贡献者的往返时间不可控。

**推荐 A**。

### D6 cmdline 对 `-vq` 这类词：合写还是拒绝

**为什么要定**：cmdline#21 列了两条路，库要选一条；所有用 cmdline 的程序（xlings、mcpp 等）都会跟着变。

- **A（推荐）支持合写（POSIX Guideline 5 / `getopt`），规则见 §7.2。** 这是人和 agent 本来就会打的写法（`tar -xzf`、`ls -la`、`mcpp build -j4`、`xlings install -gu`）；
  mcpp 手写的 `-j4` 预处理可以删掉。代价：解析与补全要改；原来被当成位置参数的 `-1` 之类的词现在会报错，需要写成 `-- -1`（xlings 里没找到这种用法）。
- **B 一个词只能有一个短选项，其余报 `unknown-option`，并建议 `-v -q`。** 改动最小，也满足 S6；但常见写法仍然不能用，mcpp 的预处理还得留着，每个使用方都得各自对付 `-j4`。
- **C 合写做成开关，默认打开。** 符合"通用 + 默认"，但没有任何已知使用方需要关掉它，等于多一条没人测的分支。

**推荐 A**：这是一个库在补通用能力，规则有现成标准可依，消费方今天已经在手写这部分。

### D7 xlings 怎么拿到 cmdline 的修复

**为什么要定**：xlings 还在 0.3.0，修复会出在 0.5.0；中间的 0.4.0/0.4.1 改了帮助的渲染（compact help、examples、lint、subjects），会影响 `--help`、`docs/generated/`、agent 手册，以及断言这些文字的测试。

- **A（推荐）放进本轮 xlings PR：开发期用 cmdline 的 git rev，合入前换成 0.5.0 发布版**（这是之前定的规则）。C0 先试编并列出差异清单，再决定是在本轮吸收 0.4.x 的帮助变化，
  还是在 xlings 侧保持原样输出。代价：本轮 PR 变大，cmdline 要先发版（它在关键路径上）。
- **B xlings 单独开一个 PR 升 cmdline。** 风险隔离，但违背"一个仓库一个 PR"；而且本轮的新命令（`list --json`、`config --var`）都要先在旧解析器上写一遍。
- **C 本轮只在 xlings 里拦截：在 `xlings.cli.cmdline` 里把多字符短选项词拒绝掉。** 能立刻止住 `list -av` 的假结果，但这是一个过渡方案，cmdline 发版后还得删掉。

**推荐 A**：cmdline 0.5.0 是这一轮的前置条件，xlings 的新命令直接写在新解析器上；0.4.x 的差异由 C0 的清单量化，不靠猜。
