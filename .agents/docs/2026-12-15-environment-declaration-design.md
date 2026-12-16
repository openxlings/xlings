# 环境的声明：`xlings.toml` 的第二版、锁、`install` 写声明、标识与多环境（补充七）

- 日期：2026-12-15。状态：D126 已定（两个阶段都在 #768 里本地实现并推送）；D113 到 D125、D127 到 D130 待 review；验证项 V64 到 V77 见 §6；实施计划与任务依赖在 §7。
- 术语：SubOS 是 xlings 里环境与隔离的唯一概念；本文的「环境」指一个 SubOS（项目的或 home 的），实现与文档一律写 SubOS，诊断码为 `scope.not_in_subos`。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充七**。修订该方案的 S2（`xlings.toml`）与 §5.8（`[isolation]`），修订 `docs/specs/xlings-toml.md`
  的 XT-1 到 XT-30，细化补充六 `2026-12-14-subos-service-and-layering-design.md` 的 D94（拥有者文件）与 §5.14（libxlings 的公开面）；opensubos 规范里
  `xlings.toml` 一节随之改写。其余章节不变。
- 范围：`xlings.toml` 的表与键、依赖的约束与平台写法、`xlings.lock`、`install` 与 `remove` 对声明的写入及其输出、边界声明并入策略、
  项目环境对宿主程序的解析、进入环境与 shell 标识、多个环境的组合（第二阶段）、新行为的输出版面与配色、诊断、记录与历史，以及 agent 的 sheet。不含求解器、任务运行、语言包、构建矩阵的参数覆盖，不含 Luban 系统清单的内部格式。
- 依据：xlings eco/split 在 d18b17b2 的代码（`libxlings/src/core/view/{declaration,isolation,scope}.cpp`、`libxlings/src/cli/spec.cpp`、
  `libxlings/src/core/xself/profile_resources.cppm`）；`docs/specs/xlings-toml.md`、`docs/specs/xpkg.md` 的约束一节、`docs/specs/interface-ndjson-v1.md`；
  base 的 `luban.subos` 策略（`Policy`）；luban eco/split 的 `docs/01-quick-start.md` 与提示符测试；`docs/specs/{diagnostics,operation-journal,themes}.md`、
  `tests/e2e/tui_output_contract_test.sh`、`docs/xlings-skills/` 的各张 sheet。

## 1. 问题

1. **键的归属要读规范才知道。** `base`、`project` 是文件顶层的裸键，`[workspace]`、`[vars]` 等是表，设置（`mirror`、`lang`、`theme`）又是裸键；一个键属于环境、项目还是个人，没有形式上的标识。
2. **一个文件名，三种角色。** 项目文件、home 的全局层与 home 环境的文件共用名字与大部分键，靠"别层的键被拒绝"（XT-3）区分；个人设置（`lang`）能写进随仓库分发的项目文件。
3. **命令不写声明。** `install gcc` 只改状态（`.xlings.json`），声明要人再写一遍；"装了什么"在声明与状态两处各有一份，用户与 agent 自己对齐。
4. **声明的值只能是一个版本。** `[workspace]` 的值是精确版本；`">=16"` 被当作字面串接受而不报错（实测）。xpkg 里同一套约束语法已经用于 `deps` 与 `runner`，声明没有用它。
5. **没有锁。** 声明只钉顶层；传递依赖、索引快照与归档校验和不在项目里，另一台机器装出的闭包可能不同。
6. **改了声明而不生效，只有 `[vars]` 有提示。** `[isolation]` 的改动在下一次 `install` 之前静默不生效（XT-21，`shim.cpp` 只对 `[envs]` 说明）。
7. **`install` 不说它装到哪里。** `-g` 的"全局"让用户与 agent 以为装进了所有地方；`install -g` 与 `remove` 曾作用于不同的环境，并且没有任何提示（`subos_scope_authority_test.sh` 的来历）。
8. **边界有两套词。** 声明里是 `[isolation]`（`network`、`write`、`read`），实例里是策略（`net`、`mounts`、`grants`、`grants_allowed`、`no_degrade`、`extends`）；"这个环境要用 GPU"需要的需求与授权又分在两处。
9. **shell 标识互相矛盾。** xlings 的 profile 给概览环境加 `[xsubos:<名>]`、给沙箱加 `<xsubos:<名>>`；luban 的 `[luban]` 是共用内核的系统、`<luban>` 是整机。`<>` 与 `[]` 在两边含义相反；luban 的文档说 xlings 的视图标成 `(名)`，而 profile 与它的测试（`subos_shell_level_test.sh` S10、S11）是 `[xsubos:web]`。
10. **项目默认叠在 shell 的环境上。** 不写 `base` 时项目继承 shell 的环境（XT-9）；一个未声明的程序来自哪里，项目的声明看不出来，项目的内容不自足。
11. **一个项目只有一个环境，环境之间不能组合。** 没有表达变体（开发、测试、CI）的方式，也没有把一个环境作为另一个环境的依赖的方式。
12. **新行为没有对应的输出与提示。** 命令将开始写用户的 `xlings.toml` 与锁；现有的输出不说写了哪个文件，警告与错误没有统一到"一个可照做的下一步"，日志与历史也没有这类记录。
13. **词不统一。** 环境变量在声明里叫 `[vars]`，`config` 一套是 `--var`、`--vars`，`subos use` 与 `subos exec` 是 `--env`、`--env-pass`，配方里的字段是 `envs`（XT-16）；"environment"又指整个 SubOS。
14. **agent 的入口没有环境与 `xlings.toml` 的介绍。** 根 sheet 是 92 行（上限 100），没有 `xlings.toml` 与项目环境的说明和场景；`docs/04-projects.md` 描述的是将被替换的写法。

## 2. 事实

| 项 | 现状（eco/split，2026-12-15） |
|---|---|
| `xlings.toml` | 尚未发布：v2026.12.5.3（最近的发布）的树里没有它，当前清单与代码的版本是 2026.12.14.1，该版本也没有发布，首个版本改为 2026.12.15.1；所以键与表可以改而无需兼容层 |
| 现行的表与键 | `base`、`project`、`[workspace]`、`[vars]`、`[runners]`、`[isolation]`、`[bindings]`，以及设置（`mirror`、`lang`、`ui_mode`、`theme`、`[tui]`、`[[index_repos]]`、`[resource_servers]`、`[default_index]`）；条款 XT-1 到 XT-30 |
| 命令对文件 | 命令不写 `xlings.toml`（规范第 28 行），唯一例外是 XT-27：第一个写作用域的命令从旧的 `.xlings.json` 生成它。`install` 写的是状态 `.xlings.json` 与每个载荷的安装记录 `.xlings-resolution.json` |
| 选择与声明 | 声明钉住的目标，`use` 失败为 `xvm.pinned_by_declaration`，并给出两条路（改声明再 `install`；或 `-g`）（XT-7）；声明的版本未装为 `xvm.pinned_version_missing`（XT-15） |
| 版本值 | `[workspace]` 的值是一个版本或按平台（`linux`、`macosx`、`windows`、`default`）的表（XT-14）；约束语法在 xpkg 规范：精确（至少三段）、前缀范围（`15`、`1.2.*`）、`^`、`~`、比较符、空格连接的多个比较符；`deps`、`runner`、`install` 的版本共用它 |
| 边界 | `[isolation]` 一写入即选择 `sandbox` 层，约束环境启动的**每个**程序，经 shim 的派发与进入的 shell 都一样（XT-20）；声明由 `install` 取入状态文件（`view/isolation.cpp` 的 `take`），没有后端能强制时程序不启动（XT-22） |
| 策略 | base 的 `Policy`：`preset`（`dev`、`private`、`locked`）、`net`、`proxy`、`fetch`、`observe`、`mounts`、`grants`（现在授予的）、`grants_allowed`（单次可授予的）、`no_degrade`、`extends`；命令行 `--mount HOST[:INSIDE][:ro|rw]`、`--allow`、`--no-degrade` |
| 配方 | 配方的 URL 带 `sha256`，可按架构给出（`docs/specs/xpkg.md`）；索引快照有编号（如 `xim@artifact:9ba5231d`） |
| 机器接口 | `installed_packages` 的记录已带 `scope`（`{kind:"subos",name}` 或 `{kind:"project",dir,base}`）与 `declared` |
| 平台 | 命令行没有按另一个平台解析的选项（`--platform` 不存在） |
| 标识 | profile（`profile_resources.cppm`，版本 14）：`XLINGS_ACTIVE_SUBOS` 与 `PS1` 在时加 `[xsubos:<名>]`，`XLINGS_SUBOS_MODE=sandbox` 时用 `<…>`；luban（`root_etc::prompt`）：`[luban]`、`<luban>`、后缀 `:temp`、`:home` |
| 项目的旧布局 | `.xlings.json` 的 `subos` 键使项目的状态在 `.xlings/subos/<n>/`（XT-26） |
| `xlings subos use` | 命令树的帮助写的是"进入一个 SubOS"，参数是名字；接受项目目录没有核对 |
| mcpp | `mcpp.toml` 的 `[xlings]` 与 `[xlings.workspace]` 由 mcpp 读，经接口交给 xlings；xlings 不读 `mcpp.toml` |
| 变量的词 | `config --var`、`--vars`、`--prepend-var`、`--unset-var` 未发布（v2026.12.5.3 的命令树里没有）；`subos use`、`subos exec` 已有 `--env <K=V>` 与 `--env-pass`；XT-16 写"a package's `envs`" |
| 输出契约 | `tests/e2e/tui_output_contract_test.sh`：S1 没有行超过终端宽度，S2 包名不截断，S3 管道没有 NUL、CR、ANSI，S4 `NO_COLOR` 有效，S5 字形不只靠颜色并说下一步，S6 字形出自 `glyph.cppm` 一张表；颜色按九个角色槽取（`accent`、`alt`、`success`、`warn`、`error`、`text`、`muted`、`border`、`surface`） |
| 诊断 | 一个问题一个标记（`[error]`、`[warn]`），证据与出路是续行；字段 `level`、`code`、`summary`、`source`、`facts`、`actions`、`nothingChanged`；出路按原样可运行；每个码是 `diag_codes.cpp` 的一行，由 `test_diag_actions` 逐个触发；严重程度与退出码可以不同（Diagnostics §4） |
| 记录 | 一次操作一个文件：`<home>/logs/ops/<日期>/<trace>.ndjson`，`op` 行带 `argv`，`diagnostic` 行带每个显示过的诊断；`xlings self log` 读它；不写环境变量的值，只写名字 |
| agent sheet | `docs/xlings-skills/<命令>/SKILL.md`，每张不超过 100 行（由 `mcpplibs.cmdline` 的检查与台账保证），`xlings <命令> --agent-skill-doc` 输出它；根 sheet 92 行，末节是贡献的链接 |

## 3. 原则

1. **声明是意图，锁是解析，状态是结果。** 三份文件三个所有者：人写声明；命令写锁；命令写状态。
2. **一个文件一个环境，一个命令作用于一个环境。** 文件的含义不随选择器变化；命令写哪个文件由作用域决定，不由文件里的选择器决定。
3. **命令写声明，只写用户说的。** 用户给出的包与约束写进去；传递依赖不写；不替用户推导"兼容"的范围。
4. **输出点名它作用的环境，名字来自做事的那个作用域值。** 不再算第二遍，不用"全局"一词。
5. **词汇复用，不新造。** 边界用策略的词，约束用 xpkg 的语法，挂载用 `--mount` 的写法，层次用 SubOS 模型的四级。
6. **未知的表停下命令。** 词表封闭，开放口只有一个（`[extensions]`）；带版本的拒绝是版本的闸门（XT-23）。
7. **默认可复现，宽松要点名。** 项目环境解析程序时，来自环境之外的结果被标注，且可以关闭。
8. **默认输出是结论与下一步。** 一两行；步骤归 `-v`，细节归日志；一个命令改了用户的文件，就说是哪个文件；不说用户已经知道的事（没有项目时不写"没有项目"）。
9. **每个警告与错误是一条带来源、事实与可运行出路的诊断。** 给人看与给 agent 看是同一条记录的两种渲染；agent 的文本稳定，标签是固定的词。
10. **每次写用户的文件都留记录。** 写了什么、写在哪、之前是什么，进操作日志；日志不写变量的值。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| D113 | **一个文件描述一个环境；没有全局键，每个顶层键是一张表。** 表的词表封闭：`[subos]`、`[dependencies]`、`[envs]`、`[policy]`、`[runners]`、`[bindings]`、`[[index]]`、`[xlings]`（只在 home 的文件）、`[extensions.<所有者>]`；未知的表停下命令（XT-23） | 保留 `base`、`project` 等裸键：归属靠规范；`xsubos`、`xdeps` 作表名：不比 `subos` 短，`dependencies` 是读者与 agent 最先写的词，写错一个未知表就停下命令 | 待 review |
| D114 | **`[subos]` 是环境的身份**：`name`、`version`、`description`、`authors`、`license`，以及 `kind`（`view`，默认；`rootfs`）与 `from`（`rootfs` 的底，一个）。文件没有它时名字取目录名；`subos pack` 以 `name` 与 `version` 为发布的默认（`--as` 仍可指定）。`project = false` 退役：只列依赖而不成为项目根的文件，写成 home 的环境文件 | 把 `from` 写进 `[dependencies]`：底是唯一的、有结构的，与依赖不同类；保留 `project = false`：一个裸键，且与"文件描述环境"矛盾 | 待 review |
| D115 | **`[dependencies]` 取代 `[workspace]`。** 键是包：默认索引的包写裸名（`gcc`），其他索引的写带引号的 `"ns:name"`；值有三种：约束字符串、按平台的表（`linux`、`macosx`、`windows`、`default`，每个值是约束）、`{ path = "<文件>" }`（环境，第二阶段）。三种互斥。没有 `[target.*]`，没有 `[dependencies.<平台>]`，没有 `ns.name` 的写法 | `[target.<平台>.*]`：xlings 没有 target 的语义；`ns.name`：与带点的包名（`llama.cpp`）无法区分；`[dependencies.<平台>]`：同一个依赖散在多处 | 待 review |
| D116 | **声明的值是约束，用 xpkg 的那一套语法。** `"16.1.0"` 精确，`"16"` 前缀范围，`"^16.1"`、`"~16.1"`、`">=16 <17"`；解析器只有一个（`install` 的版本、`runner`、`deps` 已在用）。字面的 `">=16"` 不再被当作版本串 | 另写一套范围语法：两份语法；只允许精确版本：范围只能写在发布的环境里，普通项目无法表达"16 的任何版本" | 待 review |
| D117 | **`xlings.lock` 记录解析。** 与声明同目录，每个目录一份，项目与 home 环境相同。每行（包、平台）记：`id`、精确版本、`platform`、索引快照编号、配方给出的 `sha256`、`dependency_of`（直接声明的省略）。按声明满足锁则按锁装；声明变了只重解受影响的条目；`update <包>` 在约束内前移并重写；`install --locked` 在锁不满足声明、缺当前平台、校验和不符时拒绝。锁按平台各记各的：另一个平台首次安装时追加自己的行，不改别的行（§5.3） | 锁放在状态目录 `.xlings/`：不进版本库，换机器就没有；一份锁含所有平台的解析：没有按另一个平台解析的命令，要先做它；把闭包写进 `xlings.toml`：声明被依赖填满 | 待 review |
| D118 | **`install` 与 `remove` 写声明。** 项目里 `install <包>[@约束]` 写到项目的 `xlings.toml` 的 `[dependencies]`；`-g` 写到 home 里 shell 所在环境的 `xlings.toml`；不在任何项目里时与现在一样作用于 shell 所在的环境并写它的声明；`--subos <名>` 写那个环境的。只写用户给出的包；没给版本写解析出的精确版本，给了约束就写约束原文。`remove` 删这一行。`--no-declare` 只装不写声明（今天的行为）。`use` 对声明钉住的目标仍然失败（XT-7），改版本的路径变成 `xlings install <包>@<版本>`。写入器保留文件里其他内容的字节。libxlings 的 `install::apply` 不写声明；写声明是另一个操作，由二进制组合（§5.4） | 不带版本时写推导的兼容范围：索引里的版本不都是 semver（有日历版本），推导出的"兼容"没有依据；`use` 改写声明：两个命令都能改同一处，XT-7 的"选择不压过声明"失去意义；`install` 内部写声明：库的"一个操作做一件事"被破坏，mcpp 经 libxlings 装进它的环境时会改它不拥有的文件 | 待 review |
| D119 | **输出点名环境，只在它告诉用户一件他没有输入的事时。** 项目里、`-g`、`--subos`、`--system` 的结论行带作用域的句式（`in project app`、`in home environment dev, not in this project`）；声明单占一行（`declared in xlings.toml`）；没有项目、没有选项时不写作用域（目标只可能是 shell 的环境，提示符已标出），也没有"没有项目"之类的说明。输出里不出现"global"；`-g` 的说明改为"装到 shell 所在的 home 环境，不装到本项目"。agent 的文本与机器接口恒带作用域、声明与锁的字段（`scope`、`declared`、`lock`，沿用 `installed_packages` 的形状）；`list`、`info`、`remove`、`use` 用同一个函数渲染作用域（§5.5） | 总是写作用域：在没有项目的目录里装包也多出一句已知的话；只在 `-g` 时加说明：不带 `-g` 的人在项目里同样不知道落在哪里；在渲染里重新推算环境：重现"两个权威" | 待 review |
| D120 | **`[policy]` 并入 `[isolation]` 与授权。** 键与实例策略同名：`extends`（预设，同时给出 `grants_allowed` 的上限）、`grants`（每次进入请求的授权，必须在上限内）、`net`、`proxy`、`mounts`（`--mount` 的写法）、`no_degrade`，以及 base 策略的其余字段按 base 的名字。写入 `[policy]` 即选择 `sandbox` 层，约束环境启动的每个程序（XT-20 保持）；沙箱本身不降级，授权缺失时降级并说明，除非 `no_degrade`；"需求"与"授权"是同一个 `grants`。命令行 `--allow` 只作单次追加，不写进文件 | 保留 `[isolation]` 与另设 `[host]`：同一件事三个词；`grants` 不受 `grants_allowed` 约束：声明能越过预设的上限 | 待 review |
| D121 | **项目环境的解析：声明的程序只来自环境，其余是"环境之外"，被标注、可关闭。** 解析顺序：环境声明的包（及其依赖的环境）；否则 shell 的环境、home 的默认环境、内置默认，每个命中带来源 `ambient` 与层名（XT-6 已记录来源）。进入的环境、声明了 `[policy]` 的环境、`XLINGS_CLOSED=1` 下，后一步关闭：未声明的程序报 `scope.not_in_subos`，facts 里写它在环境之外的哪里能找到，actions 是 `xlings install <包>` 与 `-g`。派发路径不写日志，来源由 `info` 与 `list` 按需回答（§5.7） | 默认全封闭：每个 home 里装的程序都是 shim，用户自己的编辑器、git 在每个项目目录里都失效；每次命中写日志：派发是热路径；保留 `base` 键：归属回到裸键，且默认仍然叠加 | 待 review |
| D122 | **一套标识语法，括号形状表示隔离层次。** `(名)` 概览（宿主的视图，不隔离）、`[名]` 沙箱或 root（自己的文件系统视图，共用宿主内核）、`<名>` 整机（自己的内核）；后缀 `:temp`、`:home` 表示状态保留得比全部少（沿用 luban）。只回答"我在哪、隔离到什么程度"，授权什么由 `xlings subos info` 回答。xlings 的 profile 由 `[xsubos:名]`、`<xsubos:名>` 改为 `(名)`、`[名]`；luban 不变（它的文档已是这一套）。在项目里 `xlings subos use` 不带名字进入项目环境，名字取 `[subos].name`（§5.8） | 保留 `xsubos:` 前缀：与 luban 的括号含义相反；为在项目目录里的每个提示符都显示环境：每次提示符要起一个进程 | 待 review |
| D123 | **多个环境：并列文件，一个文件一个环境，第二阶段。** 默认环境是 `xlings.toml`；其他环境是同目录的 `xlings.<名>.toml`，用 `{ path = "xlings.toml" }` 引用基础环境，方向是变体依赖基础，基础不认识变体；状态在 `.xlings/subos/<名>/`（沿用旧布局，XT-26）；一个目录一份 `xlings.lock`，每行带 `environment`；项目里的名字先于 home 的，同名时 `subos list` 标出，进入 home 的那个在项目目录之外进行。不做文件内的多环境，也不做目录里自动合并的 `xlings.d/`。第一阶段只保留命名：遇到 `xlings.<名>.toml` 与 `path` 依赖时报"尚未支持"并说明替代做法（§5.9） | 文件内多表：`install` 写哪张表成为每条命令的参数，编辑的局部性没了；自动合并的目录：隐式，agent 无法确定性地读；子目录放 `xlings.toml`：按"最近优先"遮住根项目（XT-1） | 待 review |
| D124 | **环境作依赖的合并规则（第二阶段）。** 依赖环境贡献它的 `[dependencies]`、`[envs]`、`[runners]`、`[bindings]` 与 `[[index]]`；不贡献 `[subos]`、`[policy]`、`[xlings]`：边界是使用方的决定。同名的包，各处的约束必须同时成立，取满足它们的最高版本；没有这样的版本是 `env.dependency_conflict`，指出每个来源的文件与行。依赖方解析时，依赖环境锁里已有的行是起点：只要依赖方自己的约束不排除它，就沿用同一个版本，所以一个目录里的几个环境对共有的包不会各取各的版本。同名的变量，使用方自己的压过依赖的，两个依赖之间冲突则报错。`ns:name@版本` 引用已发布的环境（`type = "subos"` 的 xpkg）与 `path` 是同一个机制的两种来源 | 后写者覆盖：来源顺序成了隐含的优先级；依赖环境的策略继承：被引用的环境能放宽使用方的边界 | 待 review |
| D125 | **其余的表，以及 `env`/`envs` 一个词。** 环境变量处处叫 env：表是 `[envs]`（一张许多条目的表，与 `[dependencies]`、`[runners]` 同为复数；与配方的 `envs` 同一个词，XT-16 本来就是这样说的），命令行是 `config --env NAME=VALUE`、`--envs`（列出）、`--prepend-env`、`--unset-env`，与 `subos use`、`subos exec` 已有的 `--env` 一致；"environment"仍指整个 SubOS。`--var` 一族未发布，直接改名，没有兼容读取；误写成 `[env]`、`[vars]` 的文件被拒绝并指出最近的合法表名。`[bindings]` 用嵌套写法 `[bindings."<包>"]` 加 `<依赖> = "follow"`，不再用要加引号的点号键（`"editor.git"`），因为包名可以带点；`[runners]` 不变；`[[index]]` 是环境的配方来源（索引快照写进锁）；`[xlings]` 只在 home 的 `xlings.toml`，项目文件里出现即拒绝并指出该写在哪；`[extensions.<所有者>]` 对 xlings 不透明 | 保留 `[vars]` 与 `--var`：同一个概念四个词；表名用单数 `[env]`：与同类的表不一致，也与配方的字段不同；把扩展的表直接放在顶层：拼错的表名无法与所有者的表区分，词表就不再封闭 | 待 review |
| D126 | **阶段与兼容：两个阶段都在 #768 本地实现并推送，随 2026.12.15.1 发布。** `xlings.toml` 与 `--var` 一族未发布，没有兼容层；`.xlings.json` 的映射改为生成新的表名（`workspace` → `[dependencies]`；`projectScope: false` 不转换并点名；`subos` 的状态目录迁移不变）。第一阶段（D113 到 D122、D125、D127 到 D130）先做，第二阶段（D123、D124）接着做；每个阶段末一次 CI，最后在最终的头上跑 `release.yml` 的 draft（§7） | 先发布现行写法再改：每个改名都要兼容读取，用户的文件要多迁移一次；第二阶段拆到以后：环境作依赖是发布的环境与 `path` 的同一个机制，拆开则 `path` 键先保留再实现 | 已定（2026-12-15） |
| D127 | **输出的版面、配色与 TUI。** 默认两行以内：结论行（成功字形、包与作用域），其后至多一行"改了哪个文件"；`-v` 加步骤，细节进操作日志。颜色按已有的九个角色取，不新增：成功字形与结论 `success`、环境的名字 `accent`、包的坐标 `text`、文件路径与次要的说明 `muted`；`[warn]`、`[error]` 沿用 Diagnostics。字形取自一张表，没有颜色（`NO_COLOR`、管道）时同一句话照常成立。路径只用 `~` 或相对形式缩短，不用省略号；包名不截断。TUI 仍内联、不全屏，结论块在进度收起之后输出，与 cli 模式逐字相同；声明写入是命令的目的，不再提问，没有新增的交互部件（§5.12） | 每次都打印声明与锁的完整内容：默认输出变长，用户读不到结论；为新行为新增颜色角色：九个角色是闭集；TUI 里弹确认：写声明是用户已经要求的 | 待 review |
| D128 | **诊断：每个新行为的失败与警告是一条完整的诊断。** 新增与修改的码、级别、事实、出路列在 §5.13；原则是：原因在用户的文件里时 `source` 写文件与行；事实的标签是固定的词；出路按原样可运行、没有占位符；候选只给最近的两个并说省略了几个；拒绝在写任何东西之前发生并带 `nothingChanged`；表名或键写错时给出最近的合法名；agent 的文本与 JSON 是同一条记录；退出码按已有的约定（1 失败、2 用法、13 策略拒绝）（§5.13） | 沿用字符串错误：没有出路、没有来源，agent 只能重读文件；每个码一套自己的版式：一个标记、续行的约定被打破 | 待 review |
| D129 | **记录与历史：写用户的文件是一次被记录的操作。** 操作日志增三种行：`declaration`（文件、作用域、`add`/`set`/`remove`、键、前后的值、前后的校验和）、`lock`（文件、增删改的行数、原因）、`resolution`（包、约束、解析到的版本、索引快照、候选数）；不写变量的值，只写名字；`xlings self log` 的列表标出写过声明的操作，`self log <trace>` 逐行显示；`list` 的 `declared` 与 `info` 的 `from` 回答"为什么是这个版本"，`info` 的来源增加 `ambient`；`subos info` 回答有效环境、层次、是否进入。命令的历史就是操作日志里的 `argv`，不另建一份（§5.14） | 另建一份命令历史：同一件事两份记录；每次派发写日志：派发是热路径；写前备份用户的文件：版本库已经是备份，记录里有前后的值足以还原一行 | 待 review |
| D130 | **agent 的面：sheet 与文档。** 根 sheet 增"环境与 `xlings.toml`"一节（它是什么、八成的写法、谁写什么、几个场景、进入与锁的命令），文档地址（含完整的 GitHub 链接）放在最后；`install`、`remove`、`use`、`update`、`config`、`info`、`list`、`subos`、`self` 的 sheet 写入各自新增的行为、选项、拒绝与相关命令；每张不超过 100 行，`--agent-skill-doc` 的检查保证每个新选项都写进它的 sheet；`docs/`（en、zh）的 04、10、11、50 章与 `docs/specs/xlings-toml.md`、新的 `docs/specs/xlings-lock.md` 同步改写（§5.15） | 只在 `install` 的 sheet 里写：agent 先读根 sheet，不知道有这回事；把介绍放在文档里让 agent 去读：sheet 是 agent 的入口，文档是它的出处 | 待 review |

## 5. 设计要点

### 5.1 文件

```toml
# xlings.toml —— 一个环境
[subos]
name = "app-dev"
version = "0.3.0"
description = "the tools of app"

[dependencies]
gcc   = "16.1.0"                                   # 精确
cmake = "^4"                                       # 范围
node  = { linux = "24.21.0", default = "22.11.0" } # 按平台
"myteam:cpp-tools" = "1.2"                         # 另一个索引的包

[envs]
ANDROID_HOME = "${home}/Android/Sdk"
PATH = { prepend = "${projectdir}/tools" }

[policy]
extends = "private"
grants  = ["gpu"]
```

八成的项目只有 `[dependencies]`。每张表的用途与出现的位置：

| 表 | 用途 | 出现在 |
|---|---|---|
| `[subos]` | 身份；`rootfs` 的底 | 项目、home 环境 |
| `[dependencies]` | 环境里有什么 | 项目、home 环境 |
| `[envs]` | 环境给程序的变量 | 项目（home 环境的变量由 `config --env` 设置） |
| `[policy]` | 环境的边界 | 项目、home 环境 |
| `[runners]`、`[bindings]` | 解析规则（程序格式的 runner、依赖边的 `bound`/`follow`） | 项目、home 环境、home |
| `[[index]]` | 配方的来源 | 项目、home |
| `[xlings]` | 个人设置（`mirror`、`lang`、`ui_mode`、`theme`、`tui`、`resource_servers`、`default_index`） | 只在 home 的文件 |
| `[extensions.<所有者>]` | 所有者的键，xlings 保留不解释；`luban` 的系统设置在 `[extensions.luban]` | 项目、home 环境、home |

读取器只接受它所在的文件会用到的表：写在别的文件的表被拒绝，并指出该写在哪（规范 XT-31）。

`rootfs` 的环境：

```toml
[subos]
kind = "rootfs"
from = "luban:core@2026.10.18.1"

[dependencies]
"xim:htop" = "3.5.3"

[extensions.luban]
settings = { desktop = "lxqt" }
```

### 5.2 `[dependencies]`

| 写法 | 含义 |
|---|---|
| `gcc = "<约束>"` | 默认索引的包 `xim:gcc` |
| `"ns:name" = "<约束>"` | 其他索引的包；`:` 不是裸键的字符，所以要引号 |
| `node = { linux = "…", macosx = "…", windows = "…", default = "…" }` | 每个平台一个约束；没有当前平台的键也没有 `default` 时，该平台上不声明这个包 |
| `name = { path = "<文件>" }` | 一个环境（第二阶段，D123、D124） |

- 表的键集互斥：平台的键与 `path` 同时出现是文件读不出来（XT-24），点名那一行。
- 约束只有一个解析器（`libxlings::parse_package_ref` 与 `xim` 的约束），`xlings.toml` 的值、`install` 的 `@` 之后、`runner`、配方的 `deps` 同源。
- 其他索引的包在工作区里以程序名为键、版本带索引名（`"fixture:swept" = "1.0.0"` 读作程序 `swept`、版本 `fixture:1.0.0`，与注册的版本键同形）；`xlings install` 无参数时按同一对应还原成 `fixture:swept@1.0.0`。
- 约束是索引按名字存的版本（`lts`、`latest`）时，它不单独选择任何版本：生效的是安装激活的那个；`update` 沿着该名字随索引移动，并保留它。
- XT-15 对锁里的版本成立：锁里的版本没有装，是 `xvm.pinned_version_missing`，路径是 `xlings install`；约束没有任何已知版本满足，是 `xvm.constraint_unsatisfied`，facts 写约束与索引里最近的版本。

### 5.3 `xlings.lock`

```toml
# 由 xlings 写入；提交它，不要手改。
version = 1

[[package]]
id = "xim:gcc"
version = "16.1.0"
platform = "linux-x86_64"
index = "xim@artifact:9ba5231d"
sha256 = "…"

[[package]]
id = "xim:glibc"
version = "2.44.3"
platform = "linux-x86_64"
index = "xim@artifact:9ba5231d"
sha256 = "…"
dependency_of = ["xim:gcc"]
```

行按 `id`、`platform` 排序，格式固定，一次改动只改相关的行。锁的内容不是新数据：每个载荷的安装记录、索引快照编号、配方的 `sha256` 已经存在，锁是按环境的汇总。

| 命令 | 锁 |
|---|---|
| `install`（无参数） | 锁满足声明就按锁装；声明变了只重解受影响的条目，其余不动 |
| `install <包>[@约束]` | 解析、安装、写声明、写锁 |
| `remove <包>` | 删声明的一行，锁里不再被需要的条目一并删去 |
| `update <包>` | 在声明的约束内前移，重写锁 |
| `install --locked` | 锁不满足声明（`scope.lock_stale`）、没有当前平台的行、或校验和与配方不符（`scope.lock_unreproducible`）时拒绝，不写任何东西 |

- **按锁安装的取法。** 先用锁记录的快照里的配方；本机没有该快照又取不到时，用当前索引的配方，但条件是它的校验和与锁相同，否则是 `scope.lock_unreproducible`，点名那个包。可复现的判据是校验和相同，不是快照编号相同。
- **一个平台一批行。** 另一个平台首次安装时追加自己的行，不改已有的行。`--locked` 在缺当前平台的行时拒绝并指出在该平台上运行 `xlings install`。从一台机器为所有平台写锁需要按平台解析的命令，不在本设计里（V65 记录这件事的可行性）。
- **进版本库的是 `xlings.toml` 与 `xlings.lock`；`.xlings/` 不进。** 文档与 sheet 写明。

### 5.4 `install` 与 `remove` 写声明

| 调用 | 作用的环境 | 声明与锁 |
|---|---|---|
| 项目目录里 `install gcc` | 项目 | 项目的 `xlings.toml` 加 `gcc = "16.1.0"`（解析出的精确版本）；锁加相应的行 |
| 项目目录里 `install gcc@^16` | 项目 | 加 `gcc = "^16"` |
| `install -g gcc` | home 里 shell 所在的环境 | 该环境的 `xlings.toml`（不存在则创建，只含 `[dependencies]`） |
| `install --subos dev gcc` | home 的环境 `dev` | `dev` 的 `xlings.toml` |
| 不在项目里 `install gcc` | shell 所在的环境（与现在相同） | 同 `-g` |
| `install --no-declare gcc` | 同上各行 | 不写声明与锁，只装并作选择（今天的行为） |
| `remove gcc` | 同 `install` 的各行 | 删声明的一行与不再需要的锁行 |

- **只写用户给出的包。** 传递依赖进锁，不进声明。
- **写入器保留文件的其余字节**：注释、顺序、引号、空行；只改 `[dependencies]` 里的一项。XT-27 的"从 `.xlings.json` 生成"用同一个写入器。
- **已有的 home 环境不回填**：它们已装的包不是声明；`list` 的 `declared` 标记继续区分"装了"与"声明了"。
- **`use` 与声明。** 声明钉住的目标，`use` 仍失败（XT-7）；它的第一条出路由"改声明再 `install`"变成 `xlings install <包>@<版本>`，一条命令。
- **库的边界。** `install::apply` 不写声明。声明的写入是另一个操作（名字 `declaration`，保留，不在 `api_level` 1），由二进制在 `install::apply` 之后调用；mcpp 经 libxlings 往自己的环境装包时，不会改它不拥有的文件。
- **agent 与 CI。** 写文件是副作用，结果里的 `declared` 明示；`--agent` 不因写声明而提问；CI 用 `--locked`。
- **未决（O1）：创建一个项目。** 一个空的 `xlings.toml` 使目录成为项目（XT-1）。是否需要命令来创建它（不新增顶层命令；候选是 `xlings subos new` 的一个形式）不在本设计里决定。
- 新增的选项是 `--locked` 与 `--no-declare`；新增的变量是 `XLINGS_CLOSED`。每一个按命令树的规则更新规格、`xlings-install` 的 sheet（不超过 100 行）、`docs/generated/` 与测试。

### 5.5 输出

默认输出是结论与下一步（Diagnostics §1、§4 不变）；一个命令改了用户的文件，就说是哪个文件。作用域的句式只在它告诉用户一件他没有输入的事时出现：

| 调用 | 默认输出 |
|---|---|
| 项目里 `install gcc` | `✓ gcc@16.1.0 installed in project app`，续行 `declared in xlings.toml` |
| 项目里 `install -g gcc` | `✓ gcc@16.1.0 installed in home environment dev, not in this project`，续行 `declared in subos/dev/xlings.toml` |
| 项目里 `install --subos work gcc` | `✓ gcc@16.1.0 installed in home environment work`，续行 `declared in subos/work/xlings.toml` |
| 没有项目，`install gcc` | `✓ gcc@16.1.0 installed`，续行 `declared in subos/default/xlings.toml` |
| `install --system gcc` | `✓ gcc@16.1.0 installed in the system layer` |
| `install --no-declare gcc` | `✓ gcc@16.1.0 installed in project app (not declared)` |
| 已经装了 | `gcc@16.1.0 is already installed in project app`；这次才声明的话续行 `declared in xlings.toml` |
| 项目里 `install`（无参数） | `✓ project app: 3 packages, 2 installed now`，续行 `from xlings.lock` |
| `remove gcc` | `✓ gcc@16.1.0 removed from project app`，续行 `removed from xlings.toml` |
| `update gcc` | `✓ gcc 16.1.0 → 16.2.0 in project app`，续行 `declared "^16" · locked in xlings.lock` |

- **没有项目又没有选项时不写作用域**：目标只可能是 shell 的环境，提示符已经标出；没有"没有项目"之类的说明。
- 作用域的种类与名字来自做事的那个作用域值；`list`、`info`、`remove`、`use` 调同一个函数渲染这一句。
- **锁的行默认不写**：锁是派生的，用户在版本库里看到它的改动；`-v` 加一行 `locked in xlings.lock +4`；锁第一次被创建时说一次（`scope.lock_created`，Note）。
- **agent 的文本与机器接口恒带作用域。** 文本里在结论行之后，每个字段一行：`scope: project app`、`declared: xlings.toml  gcc = "16.1.0"`、`locked: xlings.lock  +4`。结果的 `scope`（形状同 `installed_packages` 的）、`declared`（`{file, key, value}` 或 null）、`lock`（`{file, added, removed}` 或 null）是 interface-ndjson-v1 的次版本增补，不改已有的字段。
- `-g` 的说明是"装到 shell 所在的 home 环境，不装到本项目"。

### 5.6 `[policy]`

| `[policy]` 的键 | 含义 | base 的字段 |
|---|---|---|
| `extends` | 预设（`dev`、`private`、`locked`）或策略包 | `preset`、`extends` |
| `grants` | 每次进入请求的授权，必须在预设的 `grants_allowed` 内 | `grants` |
| `net` | `host`、`nat`、`none`、`proxy` | `net` |
| `proxy` | `net = "proxy"` 的端点 | `proxy` |
| `mounts` | `["HOST[:INSIDE][:ro\|rw]", …]`，与 `--mount` 同写法 | `mounts` |
| `no_degrade` | 任何请求缺失就拒绝进入 | `no_degrade` |

base 的策略的其余字段（`fetch`、`observe`、`identity` 等）是实例策略的字段，轻量环境的 kit 不执行它们，所以不是 `[policy]` 的键：写了就是未知的键（XT-31），不接受而又不执行。

从 `[isolation]` 的迁移：`network = true` 是 `net = "host"`，`false` 是 `net = "none"`；`write = [p]` 是 `mounts` 里的 `"p:rw"`，`read = [p]` 是 `"p:ro"`；"`write` 默认是声明文件所在目录"保留。沙箱编译出的内容是一份 golden（`tests/fixtures/intent-eq`），迁移前后相同。

- **生效。** `[policy]` 的改动经 `install`（任何形式，包括无参数的）取入状态（XT-21 保持）；改了而没有 `install`，派发在第一次使用时说明一次（`scope.declaration_pending`），现有的这条提示只覆盖变量（`[envs]`），现在也覆盖 `[policy]`。
- **不降级的与降级的。** 沙箱本身不降级：没有后端能强制就不启动（`env.isolation_unavailable`，XT-22）；`grants` 里宿主没有的项（例如没有 GPU）降级并说明，`no_degrade` 下拒绝。沙箱各维度按预设的 `needs`：`locked` 下 `fs`、`pid`、`net`、`identity`、`terminal` 必须成立，否则拒绝；`locked` 的 `grants_allowed` 是空的，所以 `grants = ["gpu"]` 与 `extends = "locked"` 同时出现是错误，信息指出两处来源。
- **平台。** `grants = ["gpu"]` 的授权在 Linux 的 bwrap 后端有效（现有的 `--gpu` 同样如此）；macOS 与 Windows 上它是需求，被检查并记录，不是边界。

### 5.7 项目环境对宿主程序的解析

用户 home 里的每个程序都是 `$XLINGS_HOME/bin` 里的 shim，按工作目录派发。因此"项目不继承"若是严格的，用户自己的编辑器与 git 在每个项目目录里都会失效。设计取两步：

1. 环境声明的包，及其依赖的环境：只来自环境。项目声明的 `gcc` 压过 shell 环境里的 `gcc`，无论版本。
2. 环境没有声明的名字：沿 shell 的环境、home 的默认环境、内置默认查找；命中带来源 `ambient` 与层名，`info <程序>` 与 `list` 显示。

第二步在这三种情况下关闭：进入的环境（它的 PATH 只有环境自己的）、声明了 `[policy]` 的环境（沙箱看到的只有环境的视图）、`XLINGS_CLOSED=1`（CI）。关闭后未声明的程序是 `scope.not_in_subos`：facts 说明它在环境之外的哪个层，actions 是 `xlings install {package}` 与 `xlings install -g {package}`。

派发路径不写日志，来源按需由 `info` 回答：每次命中写一行是热路径上的写盘。

### 5.8 进入环境与标识

| 层 | 命令 | 持久 |
|---|---|---|
| 目录 | 在项目目录里，shim 往上取最近的 `xlings.toml` | 随目录 |
| 进入 | `xlings subos use [名]` | 这个 shell |
| 默认 | `xlings subos use --global <名>`（持久化） | home |
| 版本 | `xlings use <包> <版本>` | 这个环境 |

- 在项目里 `xlings subos use` 不带名字，进入项目环境；带名字进入 home 的环境（第二阶段起，带名字先找项目的命名环境，再找 home 的）。`subos use` 能否在项目里不带名字进入，机制没有核对（V69）。
- 进入新增的是一个 shell、`XLINGS_ACTIVE_SUBOS` 与标识；边界（`[policy]`）无论经派发还是进入都约束同一批程序。
- 嵌套进入是替换：`XLINGS_ACTIVE_SUBOS` 只有一个值，`exit` 回到外层，外层的标识自然恢复。
- 目录里的项目环境没有标识：每个提示符起一个进程查工作目录太贵；要标识就进入。

| 标识 | 层次 | 来源 |
|---|---|---|
| `(web)` | 概览：宿主的视图，不隔离 | xlings |
| `[web]` | 沙箱：自己的文件系统视图，共用宿主内核 | xlings（原 `<xsubos:web>`） |
| `[luban]` | root：一个共用内核的系统 | luban |
| `<luban>` | 整机：自己的内核 | luban |
| `[luban:temp]`、`[luban:home]` | 状态保留得比全部少 | luban |

- 括号形状是信息，`NO_COLOR` 下同样成立；颜色只作强调。
- profile 升到版本 15；对旧形式 `[xsubos:名]`、`<xsubos:名>` 的幂等判断保留，重复 source 不叠加标识。
- `xlings subos info` 增一行：有效环境与它的文件、层次、是否进入、`ambient` 是开还是关。

### 5.9 多个环境（第二阶段）

```toml
# xlings.ci.toml —— 变体依赖基础环境
[subos]
name = "app-ci"

[dependencies]
app    = { path = "xlings.toml" }
pytest = "8"
```

- 默认环境是 `xlings.toml`；变体是同目录的 `xlings.<名>.toml`，靠命名发现，`xlings subos list` 列出；主文件不登记变体，不会有环。
- 变体不放在子目录：子目录里的 `xlings.toml` 会按"最近优先"（XT-1）遮住根项目。
- 状态：默认在 `.xlings/`，变体在 `.xlings/subos/<名>/`；载荷只在 home 的存储里存一份，多一个环境只多一个小目录。
- 锁：一个目录一份 `xlings.lock`，`[[package]]` 带 `environment`（默认环境省略），每个环境的行是它的完整闭包。
- 合并规则（D124）：各处约束必须同时成立；没有满足的版本是 `env.dependency_conflict`，点名每个来源。依赖环境不贡献策略。变体解析时沿用基础环境锁里的版本，除非变体自己的约束排除它。
- 这些是不加新概念的组合：一个路径依赖是已发布环境依赖（`"ns:name" = "1.2.0"`，`type = "subos"` 的 xpkg）的本地形式。
- 不做文件内的多环境：选择器会使每条命令多一个"哪张表"的参数；让几个环境共用一次求解的做法在这里不成立：版本是精确钉住的，没有求解。出现多个只差一两行的变体的真实项目，再回头看这件事。
- 构建矩阵（同一项目对 gcc 13、14、15）不在本设计里：任务里生成一个 `xlings.<名>.toml` 即可，没有参数覆盖。

### 5.10 兼容与升级

- `xlings.toml` 未发布，第一阶段没有对旧写法的读取。`.xlings.json` 的映射（XT-25 到 XT-29）改为生成新的表名；`projectScope: false` 不转换，点名（XT-28）。
- 旧客户端读不懂的表停下命令并说出读它的版本（XT-23），这就是版本的闸门；`xlings.lock` 旧客户端不读。
- home 的格式不变，`layout` 不升；`xlings.toml` 在 home 环境里仍可选，已有环境不回填。
- 机器接口只增字段（`scope`、`declared`、`lock`）；libxlings 的公开面不变（`declaration` 是保留名）。
- profile 的版本升到 15；已 source 旧 profile 的 shell 在下一次启动前保持旧标识；fresh-install 的断言随发布文本一起更新。

### 5.11 与 mcpp、Luban 的关系

- mcpp 读 `mcpp.toml` 的 `[xlings]` 与 `[xlings.workspace]`，经接口交给 xlings；xlings 不读 `mcpp.toml`，所以这里的改名不影响它。`[xlings.X]` 与 `xlings.toml` 的 `[X]` 对应是自然的约定，`[xlings.workspace]` 与 `[dependencies]` 的名字对齐是 mcpp 一侧的事，提 issue，不改 mcpp。
- `kind = "rootfs"` 与 `from` 是拥有者文件里同名键的声明形式；luban 的系统设置在 `[extensions.luban]`，它的内部格式由 luban 的规范决定。
- `subos pack` 从 `xlings.toml` 生成发布清单：`[subos]` 给身份，`[dependencies]` 给内容。

### 5.12 输出的版面、配色与 TUI

- **层次。** 结论行；至多一行续行说改了哪个文件；下一步（有的话）。`-v` 加解析、下载、锁的变化；外部工具的输出与细节在 `<home>/logs/ops/`。
- **颜色按角色，不新增角色。**

| 元素 | 角色 |
|---|---|
| 成功的字形与结论 | `success` |
| 环境的名字（`app`、`dev`） | `accent` |
| 包的坐标（`gcc@16.1.0`） | `text` |
| 文件路径、`declared in`、`+4`、`not declared`、`not in this project` | `muted` |
| `[warn]`、`[error]`、`[note]` 的标记与续行的标签 | 沿用 Diagnostics §1 |

- **字形与无颜色。** 字形取自 `glyph.cppm` 的一张表，不新增；`NO_COLOR` 或管道时没有颜色，字形有 ASCII 的替代，句子不变（S3、S4、S6）。
- **宽度。** 没有行超过终端宽度（S1）；路径只用 `~` 或相对形式缩短，不加省略号；包名不截断（S2）；续行缩进两格。
- **TUI。** 仍是内联、不全屏：进度与表格照旧，结论块在进度收起之后输出，与 cli 模式逐字相同，所以回滚缓冲与日志一致。写声明是用户已经提出的命令的目的，不弹确认；选择器只用于有歧义的目标（`xim.ambiguous_target`），不变。
- **语言。** 每一句新话经 `xlings.i18n`，有 en 与 zh；测试用 `--lang en`。
- **契约。** S1 到 S6 对新增的行同样成立；新增 S7（写了文件的命令在默认输出里点名它）与 S8（任何输出里没有"global"）。

### 5.13 诊断

| 码 | 级别 | 何时 | facts | actions | 退出码 |
|---|---|---|---|---|---|
| `scope.declaration_unreadable`（已有，扩充） | Error | 文件不是 TOML，或有不认识的表或键，或平台的键与 `path` 同时出现 | `source` 为文件与行；`did you mean`（词表里最近的名字，编辑距离不超过 2）；`read by`（认识这个键的 xlings 版本） | `xlings self doctor` | 1 |
| `scope.declaration_not_writable`（新） | Error，`nothingChanged` | 命令要写声明而文件只读，或它的写法写入器无法保持原样 | `file`、`reason`、`add this line`（要加的那一行原文） | `xlings install --no-declare {package}` | 1 |
| `scope.declaration_pending`（已有，扩充） | Warn | `[dependencies]`、`[envs]`、`[policy]` 改了而没有 `install` | `changed`（哪几张表）、`last install` | `xlings install` | 0 |
| `xvm.pinned_by_declaration`（已有，改出路） | Error，`nothingChanged` | `use` 要选一个声明没有钉住的版本 | `declared`（文件与行与值）、`asked` | `xlings install {package}@{version}`（改声明并安装）、`xlings use {package} {version} -g`（只在 shell 所在的 home 环境里切换） | 1 |
| `xvm.pinned_version_missing`（已有） | Error 或 Warn | 锁里或声明里的版本没有装 | `locked`、`installed elsewhere` | `xlings install` | 1 |
| `xvm.constraint_unsatisfied`（新） | Error，`nothingChanged` | 没有任何已知版本满足约束 | `declared`（文件与行）、`constraint`、`newest`（最近两个）、`index`（快照） | `xlings update`、`xlings install {package}@{version}` | 1 |
| `scope.lock_stale`（新） | Error，`nothingChanged` | `--locked` 下锁不满足声明，或缺当前平台的行 | `lock`、`reason`（`declaration changed: gcc`、`no rows for macosx-arm64`） | `xlings install` | 1 |
| `scope.lock_unreproducible`（新） | Error，`nothingChanged` | 配方现在给的校验和与锁里的不同 | `package`、`locked sha256`、`index sha256`、`locked snapshot`、`current snapshot` | `xlings update {package}` | 1 |
| `scope.lock_created`（新） | Note | 锁第一次被创建 | `file` | 无（提示：与 `xlings.toml` 一起提交） | 0 |
| `scope.not_in_subos`（新） | Error，`nothingChanged` | 关闭环境之外的解析时，程序没有声明 | `declared`（环境的文件）、`found elsewhere`（层与版本） | `xlings install {package}`、`xlings install -g {package}` | 1 |
| `env.grant_not_allowed`（新） | Error，`nothingChanged` | `grants` 超出预设的 `grants_allowed` | `grant`、`preset`（来源的文件与行）、`allowed` | `xlings subos info` | 13 |
| `env.isolation_unavailable`（已有） | Error | 声明了 `[policy]` 而本机没有后端能强制 | 沿用 | 沿用 | 1 |
| `env.dependency_conflict`（新，第二阶段） | Error，`nothingChanged` | 各处约束没有同时满足的版本 | `package`，每个来源一行：文件、行、约束 | `xlings info {package}` | 1 |
| `scope.base_not_overlay` | 退役 | `base` 不再存在 | — | — | — |

- **一个标记，续行是证据与出路**（Diagnostics §1）。人看到的与 agent 看到的是同一条记录；agent 的第一行写出码：

```
[error] xvm.constraint_unsatisfied: no version of gcc satisfies "^17"
          declared         xlings.toml:4  gcc = "^17"
          newest           16.2.0, 16.1.0  (2 more not shown)
          index            xim@artifact:9ba5231d
          refresh index    xlings update
          take the newest  xlings install gcc@16.2.0
```

- **出路按原样可运行**，没有 `<package>` 之类的占位符；标签说它到达的地方（Diagnostics §2.3）。
- **候选**经 `diag::candidates()`：按版本降序、只给最近的两个、说省略了几个。
- **严重程度与退出码可以不同**：`scope.declaration_pending` 是 Warn 而程序仍然运行；`scope.lock_stale` 是 Error，因为 `--locked` 的意思就是不重新解析。
- **每个新码**有一行码表、一个触发它的场景与它的每条出路的运行（`test_diag_actions`）；码表里没有行的码与没有人发出的行都使 `test_diag` 失败。

### 5.14 记录与历史

| 日志行 | 何时写 | 字段 |
|---|---|---|
| `declaration` | 命令写一个 `xlings.toml` | `file`、`scope`、`change`（`add`、`set`、`remove`）、`key`、`before`、`after`、`sha256_before`、`sha256_after` |
| `lock` | 命令写一个 `xlings.lock` | `file`、`added`、`removed`、`changed`、`reason` |
| `resolution` | 一次安装解析（不是按锁装）时，每个请求一行 | `package`、`constraint`、`version`、`index`、`candidates` |

- 日志是派生数据：写不进去不使命令失败；不写变量的值，`[envs]` 的改动只记名字；路径取展示的形式。
- `xlings self log` 的列表标出写过声明的操作；`xlings self log <trace>` 逐行显示这些行；`--bundle` 带上它们，路径按原有的方式匿名。
- 命令的历史就是日志里 `op` 行的 `argv`；不再另建一份。
- 回答"为什么是这个版本"：`list` 的 `declared`、`info` 的 `from`（声明的文件与键、锁、`ambient` 与层名）；回答"我在哪"：`subos info`。
- 恢复：写前不备份文件（版本库是备份）；`declaration` 行的 `before` 足以还原那一行。

### 5.15 agent 的面：sheet 与文档

根 sheet 的行数预算（上限 100）：

| 节 | 行数 |
|---|---|
| 头部与概述 | 14 |
| 概念 | 8 |
| **环境与 `xlings.toml`（新）** | 24 |
| 场景 | 11 |
| agent 模式与退出码 | 18 |
| 出了问题 | 14 |
| **文档（最后一节）** | 10 |

"环境与 `xlings.toml`"一节写：环境是什么、一个 `xlings.toml` 描述一个、八成的写法（只有 `[dependencies]`）、其他表与"未知的表会停下命令并说最近的合法名"、`install` 写声明与锁并要一起提交、`-g` 与 `--no-declare`、`--locked`、进入与标识，以及一张场景表：

| 任务 | 做法 |
|---|---|
| 钉住项目的工具 | 写 `[dependencies]`，`xlings install`，提交两个文件 |
| 在另一台机器复现 | `xlings install --locked` |
| 限制不可信的代码 | `[policy] extends = "private"`（Linux） |
| 共用一套工具链 | `xlings subos pack`，用 `"ns:name" = "1.2"` 依赖它 |
| 进入项目环境 | 在项目里 `xlings subos use` |

最后一节"文档"列出完整的地址（`https://github.com/openxlings/xlings/blob/main/docs/…`）：`04-projects.md`、`specs/xlings-toml.md`、`specs/xlings-lock.md`、`10-subos.md`、`11-sandbox-and-policy.md`、`50-agents-and-machine-interface.md`、`generated/diagnostic-codes.md`、`specs/xpkg.md`，以及仓库本身。

其他 sheet：`xlings-install`（声明、锁、`--locked`、`--no-declare`、`-g` 的意思、输出的字段、新的拒绝）、`xlings-remove`（删声明）、`xlings-use`（`xvm.pinned_by_declaration` 的出路）、`xlings-update`（在约束内前移）、`xlings-config`（`--env` 一族）、`xlings-info` 与 `xlings-list`（来源与 `declared`）、`xlings-subos`（项目环境、进入、标识）、`xlings-self`（`self log` 的新行）。每张不超过 100 行；`mcpplibs.cmdline` 的检查保证每个新选项都写进它的 sheet。

## 6. 验证项

| 编号 | 要回答的问题 | 方法 | 不成立时 |
|---|---|---|---|
| V64 | 写入器对手写的文件保持其余字节：注释、顺序、引号、空行；加、改、删一项后文件的 diff 只有那一行 | 一组手写的文件（含注释、平台表、多行数组）经 `install`、`remove` 后与期望文本逐字比较 | 换成保留格式的编辑实现；不退回整文件重写 |
| V65 | 锁可复现：在新的 home 上按同一个锁与同一个索引快照装，得到相同的载荷集（逐个校验和）；旧快照不可得时按校验和判断；另一个平台追加自己的行而不改已有的行；按另一个平台解析在索引数据里是否可行 | 隔离 home 的两次安装；人为让索引前移；两个平台的 CI 先后写同一个锁 | 缺口写进文档；"为所有平台写锁"保留为后续 |
| V66 | 约束的解析与 `runner`、`deps` 同源：表驱动用例覆盖精确、前缀、`^`、`~`、比较、空格连接、非法 | 同一组输入对三个入口的结果相同 | 三个入口合并到一个函数 |
| V67 | 五类作用域的输出：项目、`-g`、`--subos`、不在项目、系统层；句式与 `list`、`info` 一致；机器接口的 `scope` 与它一致 | e2e 与单元；文本与 JSON 各一份 | 句式由一个函数渲染，不在调用处拼 |
| V68 | 标识：三个层次、两种颜色模式、`NO_COLOR`、重复 source 的幂等、旧形式；bash、zsh、fish 与 PowerShell 的覆盖情况 | `subos_shell_level_test.sh` 的改写；各 shell 的提示符断言 | 没有提示符钩子的 shell 写入文档，不显示标识 |
| V69 | `xlings subos use` 在项目里不带名字进入项目环境：`PATH`、`XLINGS_ACTIVE_SUBOS`、策略、退出后的恢复 | 隔离 home 里的 e2e | 进入只限 home 的环境，项目的写成"目录里的环境" |
| V70 | `ambient` 的标注与关闭：未声明的程序在默认、进入、`[policy]`、`XLINGS_CLOSED=1` 四种下的结果；`scope.not_in_subos` 的 facts 与 actions | e2e | 关闭的条件收窄到明确的两种 |
| V71 | 并入 `[policy]` 后沙箱的 golden 不变；`[policy]` 的改动在未 `install` 时的说明；`grants` 超出预设上限的拒绝信息指出两处来源 | `tests/fixtures/intent-eq`、`test_env_isolation` 的迁移 | 以 golden 为准修迁移 |
| V72 | 一个目录里的变体与基础环境对共有的包取同一个版本；两个约束互斥时 `env.dependency_conflict` 点名每个来源 | 先装基础环境，让索引前移，再装变体；互斥约束的夹具 | 变体的锁逐行与基础环境的锁比对，不符则拒绝写入 |
| V73 | 新增的行满足输出契约：宽度、包名不截断、管道无 ANSI、`NO_COLOR`、字形出自一张表；写了文件的命令点名文件；输出里没有"global" | 扩充 `tui_output_contract_test.sh`（S7、S8）；cli 与 tui 两个模式的结论块逐字比较 | 以契约为准修渲染 |
| V74 | 表中每个新码与改过的码被触发，每条出路按原样运行，facts 的标签是固定的词；表名写错时给出最近的合法名 | `test_diag_actions`、`test_diag`；写错的表名与键各一例 | 缺的出路补上，不放宽检查 |
| V75 | 日志里有 `declaration`、`lock`、`resolution` 行；`[envs]` 的值不出现在日志里；`self log` 的列表与明细显示它们 | 隔离 home 里的 e2e，对日志逐字段断言；一个带值的 `config --env` | 日志行改为只记名字 |
| V76 | 每张 sheet 不超过 100 行；根 sheet 含"环境与 `xlings.toml`"一节，最后一节是完整的文档地址；每个新选项在它的 sheet 里 | `agent_skills::check`；对根 sheet 的结构断言 | 压缩其他节，不放宽上限 |
| V77 | 变量的词统一：命令树、sheet、文档、诊断文字里没有 `--var` 一族与 `[vars]`；`[env]`、`[vars]` 被拒绝并给出 `[envs]` | 对命令树与文档的扫描；一例写错的文件 | 按扫描的结果补改 |

## 7. 实施计划与任务依赖

### 任务

| 编号 | 内容 | 依赖 |
|---|---|---|
| VB1 | 版本号改为 2026.12.15.1：`mcpp.toml`、`libxlings/mcpp.toml`、`libxlings/src/core/config.cppm` 三处同步，文档里"首个版本"的写法随之，`test_version_consistency` 通过。配方检查的下限 `2026.12.14.1`（libxpkg 0.0.73 的常量）不动：它是下限，新版本满足它 | — |
| DC0 | 规范先行：改写 `docs/specs/xlings-toml.md`（en、zh）、新增 `docs/specs/xlings-lock.md`、`diagnostics.md` 的新码、`interface-ndjson-v1.md` 的字段、`operation-journal.md` 的新行、opensubos 规范的 `xlings.toml` 一节；术语表（env 与 environment）；台账先于代码 | VB1 |
| DC1 | 读取：新表与键、词表封闭、`[xlings]` 只在 home 文件、平台表与 `path` 互斥、`[bindings]` 的嵌套写法；写错的表名与键给出最近的合法名；`.xlings.json` 的映射改为新表名 | DC0 |
| DC2 | `env` 一个词：`[envs]`；`config --env`、`--envs`、`--prepend-env`、`--unset-env`；`view/vars` 改名；诊断与 i18n 的文字；台账 `SCOPE-VARS` 一族改名；命令树、sheet、文档的扫描（V77） | DC1 |
| DC3 | `[policy]` 并入 `[isolation]` 与授权：`isolation.cpp` 改从 `[policy]` 编译；`test_env_isolation` 迁移；`env.grant_not_allowed`；`scope.declaration_pending` 覆盖 `[policy]`；golden 不变（V71） | DC1 |
| DC4 | 约束的值与 `xlings.lock`：唯一的约束解析器；锁的读写；`install` 无参数、`update <包>`、`--locked`；`scope.lock_stale`、`scope.lock_unreproducible`、`scope.lock_created`、`xvm.constraint_unsatisfied`（V65、V66） | DC1 |
| DC5 | 写声明：保留格式的写入器；`install`、`remove` 的写入规则；`--no-declare`；XT-27 改用同一个写入器；`use` 的出路改为 `install <包>@<版本>`；`scope.declaration_not_writable`（V64） | DC4 |
| DC6 | 输出：作用域句式的一个渲染函数；默认输出的各行（§5.5）；结果的 `scope`、`declared`、`lock`；agent 文本的字段；`-g` 的说明；`list`、`info`、`remove`、`use` 同用；保留名 `declaration`（V67、V73） | DC5 |
| DC7 | 诊断的系统化：§5.13 每个码的行、事实、出路、zh 与 en 文字；`test_diag_actions` 逐个触发；golden 的人与 agent 两份文本（V74） | DC3、DC4、DC5、DC6 |
| DC8 | 记录与历史：`declaration`、`lock`、`resolution` 行；`self log` 的列表与明细；`list`、`info` 的来源；`subos info` 的有效环境一行（V75） | DC5 |
| DC9 | 标识：profile 版本 15；`(名)`、`[名]`；旧形式的幂等；fish 与 PowerShell 按核对的结果；`subos_shell_level_test.sh` 与 fresh-install 的断言（V68） | — |
| DC10 | 解析：`ambient` 来源与层名；`XLINGS_CLOSED`；沙箱与进入的关闭；`scope.not_in_subos`（V70） | DC1、DC8 |
| DC11 | 进入项目环境：`subos use` 不带名字（V69）；`subos info` 的新行 | DC9、DC10 |
| DC12 | agent 的面与文档：根 sheet 的新节与文档地址、其余 sheet、`docs/`（en、zh）的 02、04、05、09、10、11、50 章、`docs/generated/`、台账（V76） | DC2 到 DC11 |
| DE1 | 环境作依赖：`path` 与已发布的环境；合并规则；变体沿用基础环境的锁行；`subos pack` 从 `xlings.toml` 生成（V72） | DC5 |
| DE2 | 并列文件的命名环境：`xlings.<名>.toml`、`.xlings/subos/<名>/`、`subos list`、`subos use <名>`、锁的 `environment` | DE1 |
| DE3 | 第二阶段的诊断（`env.dependency_conflict`）、日志行、sheet 与文档 | DE1、DE2 |
| RV | 综合 review：自检、两个阶段的台账与用例数、`release.yml` 的 `channel=draft` 在最终的头上、PR 说明、总报告 | 以上全部 |

### 依赖与关键路径

```
VB1 ─► DC0 ─► DC1 ─┬─► DC2
                   ├─► DC3
                   └─► DC4 ─► DC5 ─┬─► DC6
                                   ├─► DC8 ─► DC10
                                   └─► DE1 ─► DE2 ─► DE3
DC3、DC4、DC5、DC6 ─► DC7        DC9、DC10 ─► DC11
DC2、DC7、DC8、DC11 ─► DC12 ─► RV        DE3 ─► RV
```

关键路径是 VB1 → DC0 → DC1 → DC4 → DC5 → DC6 → DC7 → DC12 → RV。DC9 与其他任务无依赖，可在任一阶段做；DE 系列在第二阶段，依赖 DC5，与 DC7 到 DC12 可并行，只在 DC12 汇合。

### 检查点与合入

- 每个检查点一次 CI，在阶段末推送；阶段内只在本地跑受影响的单元与 e2e 子集和 `tools/lint_*.sh`（单元全集约需 25 GB，只跑点名的用例）：
  - 阶段 A：VB1、DC0 到 DC3（规范、读取、`[envs]`、`[policy]`）；
  - 阶段 B：DC4 到 DC6（约束与锁、写声明、输出）；
  - 阶段 C：DC7 到 DC9（诊断、记录、标识）；
  - 阶段 D：DC10 到 DC12（解析、进入、sheet 与文档）；
  - 阶段 E：DE1 到 DE3（第二阶段）。
- 最后在最终的头上跑 `release.yml` 的 `channel=draft`，核对候选与包的可用性，再更新 PR 说明并交所有者审核合入。
- 每个任务完成时，下表更新；开始实施前所有任务为"未开始"。

### 任务的状态

| 编号 | 状态 | 说明 |
|---|---|---|
| VB1 | 完成 | 三处清单与代码、`docs/specs/libxlings.md` 与两份补充六以前的设计文档里的发布版本已改；`test_version_consistency` 通过；配方检查的下限不动 |
| DC0 | 完成 | `docs/specs/xlings-toml.md` 与 opensubos 的声明一章已改写（阶段 A）；`xlings-lock.md`、`diagnostics.md`（码表 `docs/generated/diagnostic-codes.md`）、`interface-ndjson-v1.md`、`operation-journal.md` 随各自的任务完成 |
| DC1、DC2、DC3 | 完成（阶段 A） | 读取器、`env` 一个词、`[policy]` 并入；base 的 kit 增 `net`、`mounts`、`preset`、`grants`、`no_degrade`（base PR #4）；`env.grant_not_allowed`；`scope.base_not_overlay` 退役 |
| DC4、DC5、DC6 | 完成（阶段 B） | 约束与 `xlings.lock`；保留格式的写入器；`install`、`remove` 写声明与 `--no-declare`、`--locked`；`update <包>` 在约束内移动；作用域句式与 `declared`、`lock` 字段。与设计的差异：`doctor` 修复的子进程安装带 `--no-declare`（修复不改意图）；二进制 `install` 之外的库 `install::apply` 不写声明（XL-8）；`inspect_binding_state` 的 INV-1 按约束解析声明的值 |
| DC7 | 完成（阶段 C） | §5.13 的码都有码表行、触发它们的场景与每条出路的运行（`test_diag_actions`）；`scope.declaration_pending` 沿用 `[envs]`、`[policy]` 的判断，`[dependencies]` 的改动由 `xvm.pinned_version_missing` 说出（版本没有装）。`not_in_environment` 随 DC10 |
| DC8 | 完成（阶段 C） | `declaration`、`lock`、`resolution` 三行（路径取展示的形式；`resolution` 不带 `candidates`，约束不满足时由 `xvm.constraint_unsatisfied` 给候选）；`self log` 的列表标出写过声明的操作、`--json` 带 `declared`，`self log <trace>` 逐行显示；`list` 的 `declared`、`info` 的 `from` 对约束值同样成立（有效工作区把约束解析为已安装的版本）；`subos info` 在项目里增一行 `environment` |
| DC9 | 完成（阶段 C） | profile 升到版本 15：`(名)` 是看得到宿主文件的环境，`[名]` 是沙箱，标签 `xsubos:` 取消；旧形式仍算已标识；bash、fish、PowerShell 同改；`subos_shell_level_test.sh` 加沙箱与旧形式的断言。`[luban]`、`<luban>` 由 luban 提供，不在本仓库 |
| DC10 | 完成（阶段 D） | `info` 的 `from` 对环境之外给出的程序标 `(ambient)`；`XLINGS_CLOSED=1`、声明了 `[policy]`、进入的项目环境关闭回退，未声明而 home 有的程序是 `scope.not_in_subos`（facts 写 home 里的版本，两条出路 `xlings install <包>`、`xlings install -g <包>`），码表行与出路由 `test_diag_actions` 运行 |
| DC11 | 完成（阶段 D） | 在项目里 `subos use` 不带名字进入项目环境：PATH 以项目的 `bin` 为先、`XLINGS_CLOSED=1`、`XLINGS_ENTERED` 与 `XLINGS_ENTERED_DIR` 给 profile 标识与 `XLINGS_BIN`（该机制已核对，V69）；`subos info` 在项目里一行 `environment`，空项目也成立；`subos new --project [目录]` 写出 `xlings.toml`（O1 的答案：不新增顶层命令，已是项目的目录拒绝） |
| DC12 | 完成（阶段 D） | 根 sheet 增"环境与 `xlings.toml`"一节（100 行）与最后的文档地址；install、remove、update、info、list、self、subos use、subos new 的 sheet；`docs/04-projects.md`、`10-subos.md`（en、zh）；`docs/generated/` 重新生成；台账 `PROFILE-PROMPT-MARK`。与设计的差异：命令里 `install` 的参数是 `xlings subos new --project`，不是另起命令 |
| DE1 | 完成（阶段 E，本地路径形式） | `[dependencies]` 里的 `name = { path = "<同目录文件>" }` 读成 `Declaration.bases`；`compose` 把它所建立其上的文件按写的顺序读入并合并：`[dependencies]`、`[envs]`、`[runners]`、`[bindings]`、`[[index]]` 被贡献，`[subos]`、`[policy]`、`[extensions]` 不被（D124）；同一个包的约束合成同时成立的比较符（精确版本满足其余则取它；按平台，`default` 对没有自己一行的平台生效），无解是 `env.dependency_conflict`，点名每个文件与行；环、缺失的文件、越出同目录的路径被拒绝。**隐式默认与显式指定**（回答 6）：不写基础的变体隐式建立在 `xlings.toml` 上，写了 `path` 就是显式的、取代默认，`[subos] standalone = true` 不建立在任何东西上（新键，XT-42）。与设计的差异：已发布的环境（`"ns:name" = "1.2.0"` 的 `type = "subos"` 包）作依赖仍是普通包的安装，没有按同一规则合并；`subos pack` 沿用现有的从 home SubOS 生成，没有改为从 `xlings.toml` 生成 |
| DE2 | 完成（阶段 E） | `xlings.<名>.toml` 靠命名发现（`subos list` 列出，不在主文件登记）；`--subos <名>` 在项目里先于 home 的同名 SubOS，`subos use <名>` 进入（`XLINGS_PROJECT_SUBOS`），`subos new <名> --project` 写出变体文件，`subos info [名]` 说出它建立在哪些文件上，`subos remove <名>` 拒绝（文件是项目的）。与设计的差异：**状态共用**——变体与默认共用项目的 `.xlings/`（存储与记录），不另设 `.xlings/subos/<名>/`，因为 GC 的根、取得的 `[envs]` 与 `[policy]` 的记录都按项目的状态文件读，分开会让一个变体独占的载荷被当作无人使用；每个 SubOS 运行的是它声明的，没有声明的程序按 XT-34；**锁各自一份**——`xlings.<名>.lock`，而不是一份带 `environment` 列的 `xlings.lock`：一个文件一个 SubOS，提交时的差异也只在自己的文件里，变体的锁从它所建立其上者的锁里的行出发 |
| DE3 | 完成（阶段 E） | `env.dependency_conflict` 有码表行、场景与出路的运行（`test_diag_actions`）；`remove` 一个只由它所建立其上的文件声明的包是 `scope.declaration_not_writable`，什么都不改；sheet（根、install、subos、subos new、subos use）、`docs/04-projects.md`（en、zh）、`docs/specs/xlings-toml.md` XT-40 到 XT-47、`xlings-lock.md`；单元 `test_view_compose`，e2e `test_project_variants`；台账 `SCOPE-VARIANT` |
| 仓库根的 `.xlings.json` | 保留 | 它声明 xlings 自己的构建工具，目录不是项目（`projectScope: false`，XT-28：没有 toml 形式）。试过换成根的 `xlings.toml`：仓库根成了项目，所有以它为工作目录的测试（`mtest` 的程序与脚本）的 `install` 都改写仓库自己的声明与锁（实测：fixture 包写进了 `xlings.toml`、生成了 `xlings.lock`），CI 的引导 xlings 也读不到它。换掉它要先有两件事：测试的工作目录离开仓库根，或"只声明、不是项目"的写法；两者都不在本设计内 |
| RV | 完成 | 综合自检按附录 A 的十五个角度（架构、稳定性、简洁、用户体验、agent 语义、兼容、跨平台、一致性、无感升级、测试覆盖、复现与观察、输出与配色、诊断、记录与历史、agent 的入口）逐项复核；xlings PR #768、base PR #4、luban PR #1、opensubos PR #2 各自一个 PR；`release.yml` 的 `channel=draft` 在最终的头上构建 `v2026.12.15.1` 的五个平台产物并验证；PR 说明与综合报告随之更新 |

## 附录 A：多角度检查

| 角度 | 检查 | 结论 |
|---|---|---|
| 架构 | 声明、锁、状态三个所有者；libxlings 的操作不写声明；`[policy]` 的词是 base 的，不在 xlings 里另造 | 成立（原则 1、5） |
| 稳定性 | 写入器保留其余字节；锁不满足时 `--locked` 不写任何东西；沙箱不降级；未知的表停下命令 | 成立，待 V64、V65 |
| 简洁 | 八成的文件只有 `[dependencies]`；一个文件一个环境；`[isolation]`、`project`、`base`、`[workspace]` 去掉 | 成立 |
| 用户体验 | `install` 就是加依赖；输出点名环境；`-g` 的意思与帮助文字一致；标识只回答"在哪、隔离多少" | 成立，待 V67、V68 |
| agent 语义 | 一个命令改一个文件；结果带 `scope`、`declared`、`lock`；拒绝信息带可运行的下一步；agent 模式不因写声明提问 | 成立 |
| 兼容 | 未发布，第一阶段无兼容层；旧客户端经 XT-23 的闸门停下；`layout` 不升；机器接口只增字段 | 成立，待 D126 |
| 跨平台 | 锁按平台各记各的；平台表只用 `linux`、`macosx`、`windows`；`grants` 的边界效力只在 Linux 的后端 | 成立，待 V65 |
| 一致性 | 约束、策略、挂载、层次、标识各复用已有的词；术语表（环境、视图、系统）不变 | 成立 |
| 无感升级 | 旧 home 不回填；旧项目的 `.xlings.json` 经 XT-27 生成新写法；profile 的幂等判断含旧形式 | 成立，待 V68 |
| 测试覆盖 | 每条决定有验证项；规范先于代码；台账按条款 | 成立 |
| 复现与观察 | 声明与锁在版本库；`info` 回答来源与 `ambient`；`subos info` 回答层次与是否进入 | 成立 |
| 输出与配色 | 默认两行以内；颜色取已有的九个角色；字形一张表；没有颜色时句子不变；TUI 内联且与 cli 的结论块逐字相同 | 成立，待 V73 |
| 诊断 | 每个新行为的失败是一条带来源、事实、可运行出路的诊断；人与 agent 是同一条记录；拒绝先于写入并带 `nothingChanged` | 成立，待 V74 |
| 记录与历史 | 写用户的文件进操作日志，前后的值可还原一行；日志不写变量的值；命令的历史就是 `argv`，不另建 | 成立，待 V75 |
| agent 的入口 | 根 sheet 有环境与 `xlings.toml` 的介绍、场景与完整的文档地址；其余 sheet 写各自的新行为；上限 100 行有检查 | 成立，待 V76 |

### 自检发现与处理

| 发现 | 处理 |
|---|---|
| 变量在表、`config`、`subos` 与配方里是四个词（`[vars]`、`--var`、`--env`、`envs`），而"environment"指整个 SubOS | 一个词 `env`：表 `[envs]`，选项 `--env` 一族（D125） |
| 表清单若漏掉 `[runners]` 与 `[bindings]`，词表就不封闭；`[bindings]` 的点号键与带点的包名无法区分 | 两张表都列入；`[bindings]` 用嵌套写法（D125） |
| 若认为 `[policy]` 只在进入时约束程序，经 shim 派发的程序会被误判为不受约束；`view/isolation.cpp` 与 XT-20 的实际是两条路径都约束 | 写成经派发与进入都约束同一批程序（D120、§5.6、§5.8） |
| 命令行没有按另一个平台解析的选项，一份含所有平台的锁无法由一台机器写出 | 锁按平台各记各的；为所有平台写锁留作后续（D117、V65） |
| `use` 若能改写声明，两个命令改同一处，XT-7 的"选择不压过声明"就失去意义 | 保留 XT-7；改版本的路径是 `install <包>@<版本>`（D118） |
| `install::apply` 若写声明，mcpp 经 libxlings 往自己的环境装包时会改它不拥有的文件 | 库不写声明，写入是另一个保留的操作，由二进制组合（D118、§5.4） |
| 全封闭的默认使用户自己的程序在每个项目目录里失效（每个程序都是 shim） | 解析分两步，未声明的程序是 `ambient`，在进入、`[policy]`、`XLINGS_CLOSED=1` 下关闭（D121） |
| 每次命中写日志会落在派发的热路径上 | 来源由 `info`、`list` 按需回答（D121、§5.7） |
| 变体放在子目录会按"最近优先"遮住根项目 | 并列文件，靠命名发现（D123） |
| 变体与基础环境各自解析时，索引在两次之间前移，共有的包会取到不同的版本 | 变体的解析以基础环境的锁行为起点，只有变体自己的约束排除它才换（D124、V72） |
| 括号语法的改动波及测试与已发布的文本 | DC9 同时改 `subos_shell_level_test.sh` 与 fresh-install 的断言；profile 的幂等判断含旧形式（§5.10） |
| 新增的选项与变量要更新命令树的各处 | `--locked`、`--no-declare`、`XLINGS_CLOSED` 各自更新规格、sheet、生成的文档与测试（§5.4） |
