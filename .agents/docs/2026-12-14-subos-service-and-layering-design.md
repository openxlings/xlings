# SubOS 服务与分层：Luban OS 的地基、xlings 与 luban 命令的边界，以及本轮的其余项（补充六）

- 日期：2026-12-14；D103 起补于 2026-12-15。状态：D90 到 D92、D100、D103、D104 已定；D93 到 D102、D105 到 D111 待 review；验证项 V50 到 V63 见 §6，实施计划与任务依赖在 §7。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充六**。修订收敛方案 `2026-12-13-ecosystem-convergence-design.md`
  的 D82（环境的边界）并细化 D89；修订 opensubos 规范 §6.2 的接口 B；把补充五 `2026-12-14-version-graph-and-native-entry-design.md`
  的 N1 到 N3 由"延后"改为本轮实施（D100）。其余章节不变。
- 范围：base 的 SubOS 子系统（新增服务层）、xlings 的 `subos` 命令与接口 A、luban 命令对 xlings 的使用、opensubos 规范、
  `xlings update` 的触发与输出、`--agent-skill-doc` 的覆盖；删除类命令对 bound 边的判定（§5.13）；xlings 的库面 libxlings 与二进制的两个视角，
  以及前端与通用部分的归属（§5.14 到 §5.16）。不含 hal、xdesk 与桌面。
- 依据：xlings eco/split 在 790001db 的代码（`libxlings/src/core/subos`、`libxlings/src/core/view`、`libxlings/src/cli/spec.cpp`、`src/interface.cppm`）；
  luban eco/split 的 `os/service`（`port`、`root`、`session`、`service`）；base 的 `subos`（`instance`、`root`、`kit`、
  `session`、`sandbox`、`carrier`）；opensubos 规范 §1、§2、§6、§13；对开发构建的 `xlings update` 的实测。

## 1. 问题

1. **所有权与访问路径不一致。** SubOS 的模型、根格式、沙箱、会话、镜像与载体是 Luban OS 的地基（base）的；
   而"新建、使用、删除、配置、运行、启动、停止、升级"这些动词的编排在 xlings 里，luban 命令要靠
   `xlings subos …` 才能驱动自己的子系统。依赖链成了 luban → xlings → base，而 luban 与 base 在语义上是同一边。
2. **两个二进制之间有一次往返。** 根的变更是 xlings 写内容表、再运行呈现者（`luban __present`）；内容表的
   `links`、`view` 由 xlings 带的 base 版本生成，由 luban 带的 base 版本消费，两个版本之间多了一份隐含的格式契约。
   呈现者在 luban 里是 274 行，全部是对 base 模块的组合调用。
3. **xlings 里仍有按名字引用 luban 程序的功能代码**（约 24 处），以及 17 处提示文字；`boot-stage0` 这一格式步骤
   既不在 `compat/` 下，也没有 `COMPAT` 标记。
4. **词不统一。** "luban"同时指生态、命令与地基；environment、SubOS、system、root 互相指代。
5. **两个入口的语义要一致。** 用户从 `xlings subos` 和 `luban` 得到的同一类实例，行为不能因入口而异。
6. **本轮的其余项**：N1 到 N3 的延后理由是风险叠加，现在改为本轮实施（§5.10）；`xlings update` 每次都整包重取索引，
   默认输出逐行打印步骤（§5.11）；`--agent-skill-doc` 只检查结构，不检查新功能是否写进 sheet（§5.12）。
7. **删除类命令不认 bound 边。** `remove`、`remove --older-than` 与 `remove --unused` 共用 `removal_check`，它只看依赖方对 payload 的链接，
   以及"只运行程序、且还有别的版本满足范围"。依赖方绑定（bound）到某个版本、范围内另有版本激活时，被绑定的版本被判为可删：探针里
   `binder` 绑定 `dep@2.0.0`、`dep@1.0.0` 激活，`remove dep --unused` 删掉了 2.0.0 的 payload，提示仍是"从 PATH 运行，1.0.0 保留"，
   而按绑定视图 binder 运行在 2.0.0 上。补充五的 `XVGRAPH-GC-ROOT` 用例没有发现它：夹具里另一个版本恰在范围之外，删除因此被拒绝。
8. **xlings 只有一个面。** 核心函数为命令行而写：打印、提问、返回退出码、读进程级的 `Config`；使用者只有 `cli.cpp` 与接口 A。mcpp 作为第二个使用者，
   经 NDJSON 启动二进制，并按 xlings 的磁盘布局自己实现了一份 `Layout`（store 命名、索引目录、roots、环境描述）：xlings 的布局知识有两份。
9. **`src` 混着前端与功能。** 前端、渲染与事件机制在同一个包里，分层只靠 lint；核心只依赖它们的两样东西（§2）。

## 2. 事实

| 项 | 现状（eco/split，2026-12-14） |
|---|---|
| base 的 `subos` | 约 13k 行：carrier 1.1k、host 0.3k、image 1.0k、kit 1.8k、root 3.9k、sandbox 2.2k、session 2.75k，另有顶层的实例模型、策略与角色表 |
| xlings 的 `libxlings/src/core/subos` | 12.4k 行：动词编排约 6.4k（`cmd` 1,858、`create` 937、`configure` 685、`run` 469、`sandbox` 1,640、`cmd_remove` 249、`audit` 448、`offline`、`ports`），根 2.4k，域 1.7k，载体 0.6k |
| `xlings subos` 的动词 | 21 个：`new use list remove info stop exec start cp config status doctor requests approve deny report ps log upgrade diff pack runtime` |
| 该区域与 xlings 内部的耦合 | `Config::` 76 处、`log::` 108、`EventStream` 88、`stream.emit` 151、`xvm::` 47、`xim::` 51；导入 `xlings.core.config` 17 次、`home` 16、`xvm.db` 15、`xim.commands` 13、`xself` 11 |
| luban 对 xlings 的访问 | `Port`：`subos(argv)`（经接口 A 的 `subos_command`）、`capability`、`json`、`terminal`、`install`；管道命令 `subos __owner-run`、`__restore`、`__export-home`、`__domain-check` |
| 这些管道命令的出处 | `__owner-run`、`__restore`、`__export-home` 与 `subos new --owner` 只在本分支，未发布；`__domain-check` 在 main 上 |
| 握手 | xlings 提供 `xlings-interface=2`、`presenter=1`；luban 需要 `xlings-interface` 1（opencaps，`test_luban_handshake`） |
| 呈现者 | `luban.service.root::present`：读拥有者文件的 kind、role、tree，`rootfs::plan/commit/lay_out`、`root_etc` 的 `/etc` 与用户、`library_cache`；xlings 已链接这些 base 模块（`rootfs` 16 处导入、`roles` 20、`root_etc` 6、`library_cache` 5） |
| 接口 A 的能力 | 包与版本类：`install_packages`、`remove_package`、`use_version`、`list_packages`、`plan_install`、`package_info`、`scope_vars`；环境类：`create_subos`、`remove_subos`、`list_subos`、`switch_subos`、`subos_exec`、`subos_start`、`subos_stop`、`subos_events`、`subos_env`、`list_subos_shims`；以及透传 `subos_command` |
| 规范 | opensubos §1：SubOS 是内容、视图与内核；视图层级 `overlay`、`sandbox`、`root`、`machine`；§1.4：每个操作由"操作 × 种类 × 角色"一张表决定；§6：接口 A（环境的拥有者调内容的拥有者）、B（内容的拥有者调作用域的拥有者）、C（委托）；§13：轻量环境的 kit 不认识包，也不认识机器 |
| 名字耦合的位置 | 功能性：`root/root.cpp`、`root/store_closure.cpp`、`root/root_export.cpp`、`carrier_image.cpp`、`root/root_cmd.cpp`、`main.cpp`（`xlings-init` 交给 `luban-init`，已标 `COMPAT … 2027.4`）、`xself/upgrade.cpp`（`boot-stage0`，无标记）；提示文字：`cli.cpp`、`cli_scope.cpp`、`sandbox.cpp`、`carriers.cpp`、`commands.cpp`、`info_panel.cpp`、`diag_codes.cpp` |
| `xlings update` | 每次取指针后整包下载并解压索引，再强制重建目录；`.xlings-index-version` 只写不比较；开发构建连续三次耗时 11.6、8.6、7.4 s，每次重取同一个 3.8 MB 的快照；默认输出 13 行；`update <pkg>` 对未安装的包也先同步 |
| skill sheet | 结构检查：每个可见命令有 sheet，≤100 行，纯 ASCII，示例可解析，带 effect 与 scope，`Related` 存在；不检查选项或诊断码是否入 sheet。字面粗测：168 个选项中 92 个未出现在所属 sheet 里；`[bindings]`、绑定视图、`doctor` 的 `FollowOutsideRange` 与 `RunnerUnresolved` 在任何 sheet 里都没有 |
| `removal_check` 的判定 | 读依赖方的解析记录（`.xlings-resolution.json`）：`libdirs` 或脚本写了 payload 路径为"链接"，阻止；只运行程序者，仅在没有别的已装版本满足范围时阻止。不读 `bound`/`follow`。`xvm.graph` 已有 `Edge{from, to, range, resolved, kind}` 与 `apply_bindings` |
| 探针 | `binder`（`dep@>=1 <4`，默认 bound）装在 `dep@2.0.0` 上，再装 `dep@1.0.0`、`dep@4.0.0`，`use dep 1.0.0`：`remove dep --unused` 计划删除 2.0.0 与 4.0.0，执行后 2.0.0 的 payload 不存在。`1.0.0` 不装时，2.0.0 因"没有别的版本满足范围"被保留 |
| `src` 的组成 | 核心 80.8k 行；前端 `cli*` 3.7k、`interface` 0.7k、`capabilities` 1.5k、`main` 0.4k；渲染 `ui` 2.5k、`agent` 0.2k；事件机制 `runtime` 0.7k；`compat` 0.8k；命令树 `cli/spec`、`completion` 0.4k |
| 核心对前端的反向依赖 | 只有 `xlings.runtime`（44 处）与 `xlings.cli.spec`（10 处）；`ui` 依赖核心的叶子模块 `palette`、`glyph`、`console`、`uimode`、`owner_commands`，前端没有被核心引用 |
| 工作区的形态 | 根 `mcpp.toml` 既是 workspace 又是包。试验：根为 lib、成员 `apps/app` 以 `path = "../.."` 依赖根，不成环；`mcpp build` 在根只构建根包，`--workspace` 或 `-p` 构建成员；成员的二进制在 `bin/<包>/<目标>` |
| mcpp 对 xlings 的使用 | `mcpp.provider` 端口：`Provider` 47 个操作、`Layout` 36 个布局查询；经 NDJSON 调用的能力：`install_packages`、`payload_status`、`update_packages`、`sync_index`、`system_status`、`add_repo`、`remove_repo`、`list_repos`、`probe_url`、`network_endpoints`、`search_packages`、`plan_install` |
| 测试 | 104 个单元测试程序中 22 个 import 前端或渲染模块；e2e 只驱动二进制，没有一个 import 前端 |

## 3. 原则

1. **所有权决定住处，前端不拥有子系统。** 一个概念的模型、机制与用例（动词）在同一个子系统里；命令行只是它的前端。
2. **依赖只向下。** luban → xlings → base，luban → base。向上只允许一个由下层定义、没有实现也能工作的扩展点。
3. **一个概念一个拥有者、一份实现。** 同一个动词不能在两个前端各写一遍。
4. **核心返回结构化结果，前端渲染。** 提问经 `Asker`，事件经 `Sink`。
5. **包操作经端口。** 地基不认识包管理器，包管理器不认识系统；两者之间只有一个端口。
6. **按声明，不按名字。** xlings 的功能代码不出现 luban 的程序名。
7. **做彻底，不留过渡。** 不为旧程序保留重新实现的动词；拒绝时给出精确的下一步。
8. **二进制与库是同一功能的两个视角。** 命令行视角（文本、选项、默认值、确认、退出码、一句结论）属于 xlings 二进制；库视角（值与类型、错误、事件、取消、可组合的小操作）属于 libxlings。二进制是 libxlings 的第一个使用者，没有私有通路。
9. **库面由原子操作组成，组合在使用者。** 一个操作做一件事；每个改动先有一个纯的规划值，再应用；使用者可以只用规划、只用应用，或在两者之间加自己的策略。
10. **库不打印、不提问、不退出。** 它返回值，经观察者报告事件，错误是一个对象；确认、渲染与退出码是应用的。
11. **公开面小，内部自由。** 只有声明导出的模块是契约，按语义版本演进；内部模块可随时改名与拆分。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| D90 | **术语与三层。** Luban OS 是生态与系统概念；`luban` 是 Luban OS 里管理系统生命周期的命令；base 是 Luban OS 的地基（SubOS 子系统、平台层、宿主门、公共库），独立可用；xlings 是通用包管理器，是 Luban OS 选用的包管理器，也是 base 的使用方。一个 SubOS 是一个环境，由内容（xlings）、视图（base）与系统（luban）三个名词说明（§5.1） | 沿用现有说法：同一个词指三样东西，评审与文档一直要解释 | 已定 |
| D91 | **SubOS 服务在 base，xlings 与 luban 是它的两个前端。** 新增 `luban.subos.service`：动词的用例层，返回结构化结果；`xlings subos` 与 `luban` 都调用它；luban 不再经 `xlings subos` 驱动环境，`subos_command` 与四个管道命令退役 | ① 动词留在 xlings、luban 继续借用：所有权与访问路径持续相反；② 动词全部移进 luban 命令：xlings 的隔离环境要装 luban 才能用，且 overlay 与系统各写一份动词 | 已定 |
| D92 | **本轮完整实现，不分期**：D91 到 D99 的实现、补充五的 N1 到 N3、`update`、skill 的覆盖，都在本轮；各自一个检查点、一次 CI（§7） | 先决定边界、实现放到下一列：边界与代码长期不一致，已经写好的根代码要搬两次 | 已定 |
| D93 | **内容端口 `ContentPort`**：服务需要包管理器做的事（装、卸、选版本、列出、读内容表、恢复某一代、解析模板链、产生域、写载体的 home）只经这一个端口。xlings 在进程内实现；luban 经接口 A 实现；两个实现过同一套一致性用例（§5.3） | 服务直接链接 xlings 的核心：地基反过来依赖包管理器；luban 自己再写一套包操作：两份语义 | 建议 |
| D94 | **视图种类与呈现。** 实例在拥有者文件里声明 `kind`；`overlay` 与 `rootfs` 的呈现器是服务的一部分，由改动内容的那个前端进程内调用；失败保留上一代。接口 B 退为扩展点，只为 base 不认识的种类；`luban __present` 退役；拥有者文件加 `requires`（§5.4） | 保持 xlings 运行 luban 的呈现者：两个二进制之间一份格式契约与一次往返；拉取模型（xlings 只标记、luban 稍后呈现）：根里的 `xlings install` 要等下一次协调才生效，且无法因呈现失败而失败 | 建议 |
| D95 | **动词的划分由"操作 × 种类 × 角色"表决定**（opensubos §1.4，已在 base 的 `roles`）：同一份服务，`xlings subos` 对 `view` 种类提供全部动词，对 `rootfs` 种类只提供读类动词并给出 luban 的命令；`luban` 对 `rootfs` 种类提供全部动词（§5.5） | 两个前端各自判断：表会分叉 | 建议 |
| D96 | **实例级的单写者锁在 base**：两个前端、两个进程都可能写同一个实例，写动词先取锁，读动词不取（§5.8） | 靠调用约定避免并发：无法检查 | 建议 |
| D97 | **域、载体与"在实例所在处运行"。** 载体的机制已在 base（`carrier/`），服务按操作 × 种类 × 角色选择；产生域的 home 与写载体里的 home 是 xlings 对自己 home 格式的知识，经 `ContentPort` 由 xlings 实现；`__owner-run` 的角色由服务的 `run_where_it_lives` 承担，进入域的命名空间经 `ContentPort.run_in_domain`（§5.6）。细化 D89：D89 的结论不变，只是调用者从 luban 命令变成服务 | 把域的生产移进 base：base 要认识 xlings 的 home 格式 | 建议 |
| D98 | **名字耦合归零。** xlings 的功能代码不出现 luban 程序名，提示文字取自拥有者文件的 `owner` 键与一张集中表；为旧机器保留的 `xlings-init` 交接与 `boot-stage0` 迁入 `libxlings/src/compat` 并标记；`tools/lint_no_owner_names.sh` 检查，允许名单只有诊断码表与 `compat/`（§5.7） | 只改功能代码、保留提示里的名字：下一次改名又要全仓库查找 | 建议 |
| D99 | **旧 luban 与新 xlings。** 为旧 luban 不保留任何动词的兼容实现。旧 luban 调到被移走的动词时，xlings 按操作表拒绝，动作行写出可直接运行的更新命令；luban 先发布，xlings 随后发布（§5.9） | 为旧 luban 保留 `--rootfs`、`rollback`、`export`：把这一轮删掉的根逻辑搬回 xlings，与 D91 相反 | 建议 |
| D100 | **N1 到 N3 本轮实施。** 先做 V42 到 V45 的可行性验证；顺序 N1 → N2 → N3，各自一个检查点；入口只链接 base 的平台层、libokrun 与一个读记录的模块，单文件只带 xlings（§5.10） | 继续延后：okb 发布物保持目录形态，Windows 的 ok 线保留三个排除用例 | 已定（2026-12-15），已实现 |
| D101 | **`xlings update`：条件拉取、持久的检查时间与输出收敛。** 取指针后比较本客户端会选的快照与本地标记，一致则不下载、不重建；`update <pkg>` 在 TTL（默认 10 分钟，可配置）内不重复同步；默认输出是节点行加总结，步骤归 `-v`（§5.11） | 只改输出：每次仍整包下载；对全部命令加 TTL：裸 `update` 失去"现在就检查"的含义 | 建议 |
| D102 | **skill sheet 的覆盖有测试。** 通用的检查（每个选项出现在所属 sheet，或在带理由的允许清单里）作为 `mcpplibs.cmdline` 的 `agent_skills::check` 的选项做在上游；xlings 的允许清单初始装入现有缺口，之后新增的选项必须入 sheet；补齐本轮的缺口（§5.12） | 在 xlings 里自写一份检查：通用能力的第二份实现 | 建议 |
| D103 | **删除类命令认 bound 边。** `remove`、`--older-than`、`--unused` 共用一条规则：候选版本 V 是某条 `bound` 边的解析结果、且该边的依赖方在某个 SubOS 或项目里装着时，V 在用，保留并写原因（`bound by <依赖方>@<版本>`）。只看直接边；边的类型先套用作用域的 `[bindings]`；孤儿依赖方的边不算；记录读不出来则停下并点名；任一作用域在用则在所有作用域保留；`--force` 仍可强删，之后由 `self doctor` 报告依赖方；profile 的历史代不算"在用"，汇总里提示（§5.13） | 只让 `--unused`、`--older-than` 严格、普通 `remove` 保持：两条路径语义不同，显式 `remove` 仍会弄坏依赖方；逐 SubOS 的部分保留：规则更细、输出更复杂，可以后加 | 已定 |
| D104 | **两个包，同一仓库：xlings 与 libxlings。** 根 `mcpp.toml` 既是 workspace 也是二进制包 `xlings`，它的源在 `src/`（命令行、接口 A、`main`）；库是包 `libxlings/`（目标 `libxlings`，源在 `libxlings/src`），根包以路径依赖它，它不是 workspace 的成员（D112）。`modules/` 在 libxlings 之下，`src` 在其上；库不能 import 它的使用者，构建本身拒绝。`capabilities` 与 `interface` 是二进制的第二个前端，随二进制。二进制仍由 `mcpp build` 构建，路径仍是 `bin/xlings` | 根成为库、二进制成为依赖根的成员包：同样不成环，但 `mcpp build` 只构建库，二进制落在 `bin/xlings/xlings`，约 32 处路径、各系统的工作流、mtest 的程序划分要一起改，收益只是目录名；只搬目录、仍编进一个包：分层只靠 lint | 已定 |
| D105 | **公开面：`libxlings.*` 是契约，`xlings.*` 是内部。** 公开模块在 `libxlings/src/libxlings/`，由 `[modules] exports` 声明；`src` 只 import 公开模块；尚未迁移的命令列在一份只减不增的清单里，每一项有名字，由 `tools/lint_public_api.sh` 检查（§5.14） | 公开全部内部模块：契约等于 25 万行里的所有细节；本轮一次改完所有命令：无法同时保证 21 个命令族的行为不变 | 待 review |
| D106 | **库面的形态：值、`Problem`、观察者、取消、规划与应用、显式作用域。** 错误是 base 的 `luban.diag::Diagnostic`（code、summary、facts、actions 的一个对象），不再有退出码；事件词汇与接口 A 相同，NDJSON 是一个观察者；改动操作分为纯的 `plan` 与 `apply`；每个操作取显式的 `Scope`（§5.14） | 每个操作自带回调参数：组合困难；把 NDJSON 作为库的唯一面：每次调用经序列化 | 待 review |
| D107 | **两个真实使用者。** xlings 二进制与 mcpp 都是 libxlings 的使用者：公开面按原则 8 到 11 设计，不按任一使用者的需要；mcpp 的 `Provider` 与 `Layout` 端口只作充分性的检查（覆盖矩阵与一个只用公开模块的使用者测试），矩阵里 mcpp 自己的策略留在 mcpp（§5.16）。mcpp 一侧的改动由 mcpp 决定，本仓库不改 mcpp | 按 mcpp 的端口设计公开面：mcpp 的策略与布局的偶然性进入契约 | 待 review |
| D108 | **通用部分与前端的归属。** 事件机制 `runtime` → `modules/runtime`；终端原语与渲染（`palette`、`glyph`、`console`、`uimode`、`ui`、agent 文本渲染）→ `modules/ui`；`cli`（分发、渲染、作用域、设置）、`interface`、`capabilities`、`main`、sheet 表 → `src`；命令树声明 `cli/spec`、核心、`compat` 留在 libxlings。`owner_commands` 留在核心，补救行以数据交给渲染（§5.15） | `ui` 留在 libxlings：渲染进入库面；`owner_commands` 下沉到 `modules/ui`：功能文案进入渲染层 | 待 review |
| D109 | **工作流与路径不变。** 二进制仍由 `mcpp build` 构建，路径仍是 `bin/xlings`；测试仍在根包的 `tests/unit` 与 `tests/e2e`，mtest 的程序划分不变；库有自己的清单与版本号（`Info::VERSION`、根与 `libxlings/mcpp.toml` 三处同步，`test_version_consistency` 覆盖）；`lint_layer_deps` 多两条规则：modules 不 import libxlings，libxlings 不 import 二进制的模块（§5.15） | 二进制移入成员包：路径、工作流、测试划分随之全改（D104 的第二种做法） | 待 review |
| D110 | **libxlings 的版本与发布。** 公开面带 `api_level`（整数，不兼容变更时递增）与 `features`（编译期可探测）；与二进制同一次发布；进 mcpp-index 在第一个稳定的 `api_level` 之后，不在本轮 | 本轮即发布：公开面第一组尚未经第二个使用者验证 | 待 review |
| D111 | **头文件用 mwrap 的模块替代。** libxlings、`src` 与 `modules/` 不含 `#include`（`lint_c_headers`、`lint_platform_headers` 已守）；需要 C 库时用 `mcpplibs.mwrap` 的模块。base 里 30 个文件含 `#include`，其中 ISO C 的约 65 行（`<cerrno>` 18、`<cstring>` 13、`<cstdio>` 8、`<cstdlib>` 7、`<cstddef>` 6、`<csignal>`、`<time.h>` 各 4 等）换成 `import std;` 与 `mcpplibs.mwrap.libc`（宏如 `errno` 取自 `.macros`）；POSIX 与 Windows 的系统头（`unistd.h`、`fcntl.h`、`sys/*`、`windows.h` 等）仍在 `luban.platform` 的绑定模块里，直到 mwrap 或 `mcpplibs.os` 有对应的模块——那是通用能力，按规则在上游做子设计与 PR，不在本轮 | 本轮把 base 的头文件全部换掉：23 个文件同时含 ISO C 与系统头，只换一半不能去掉全局模块片段，收益小而要多一轮 base、xlings、luban 的钉版；在 xlings 里再写一份系统头的包装：重复 | 待 review |
| D112 | **目录与成员。** 二进制是根包，源在 `src/`（mcpp 的默认源目录与 `src/main.cpp`，根清单不再覆盖 `sources` 与 `main`）；库是包 `libxlings/`，源在 `libxlings/src`，接口根是 mcpp 的默认 `libxlings/src/libxlings.cppm`，公开模块在 `libxlings/src/libxlings/`（不再写 `[lib] path`）；`apps/` 只剩 `door`。libxlings 以路径依赖，不列入 `[workspace] members`：CI 与工具不使用 `--workspace` 与 `-p`；实测只移出它时构建通过且无警告，整个删去 `[workspace]` 则 mcpp 对二进制尚未迁出的每处内部 import 报 W3（45 条），所以 `[workspace]` 留给 `modules/*`。`[modules] exports` 的断言由 `test_libxlings_docs` 检查。相对 main，二进制的文件留在原处，搬动的是库的约 230 个 `core` 文件（纯重命名） | 库留在 `src/`、二进制在 `apps/xlings`（LX4 的做法）：根包要用 `[build] sources` 与 `main` 绕开嵌套在自己默认源目录里的另一个包；库仍作成员：W3 对同工作区免除，但 `-p`、`--workspace` 无人使用，且每次构建带一组位置读取的弃用警告 | 已定（2026-12-15） |

## 5. 设计要点

### 5.1 术语与分层（D90）

| 词 | 指什么 | 在哪 |
|---|---|---|
| Luban OS | 生态与系统概念：环境、系统、机器、镜像、桌面 | `luban-os` 组织 |
| `luban` | 管理系统生命周期的命令与它的服务：new、enter、run、stop、rollback、export、boot、桌面 | `luban-os/luban` |
| base | Luban OS 的地基：SubOS 子系统（模型、服务、kit、会话、根、镜像、载体）、平台层、宿主门、公共库；模块 `luban.*` | `luban-os/base` |
| xlings | 通用多版本包管理器，以及 `xlings subos`：base 的服务在 `view` 种类上的前端 | `openxlings/xlings` |
| 内容 | 一个作用域里选了哪些包与版本、哪些变量，以及它的世代 | 拥有者：xlings |
| 视图 | 内容如何出现在进程眼前：`overlay`、`rootfs`；格式与执行器 | 拥有者：base |
| 系统 | 一个 `rootfs` 环境的生命周期与策略 | 拥有者：luban |

依赖方向（箭头是"依赖"）：

```
luban ──────── 包操作：接口 A，作为程序运行 ────────► xlings
  │                                                    │
  └──────────────── 链接 ────────► base ◄────── 链接 ──┘
                      SubOS 服务、kit、会话、根、载体、平台层、公共库
```

允许的箭头只有这五条：luban → xlings（接口 A，运行一个程序，不链接）、luban → base、xlings → base、前端 → 服务、
服务 → `ContentPort`（由前端提供实现）。禁止：base → 任何上层；xlings → luban 的程序名或接口；luban 链接 xlings 的源码
（D72）。检查：`lint_layer_deps.sh`（导入向下）与 `lint_no_owner_names.sh`（D98）。

Luban 的发行物里带着 xlings；xlings 的发行物里没有 luban。`xlings install luban` 只是安装一个包。

### 5.2 SubOS 服务（D91）

位置：base 的 `subos/src/service/`，按职责拆分，每个文件小于 2,000 行。命名按 Luban OS 的角色，不按 xlings 的模块。

| 模块 | 内容 |
|---|---|
| `service.context` | `Context`：home 视图、配置值（作为参数传入，不读环境变量，D64）、`Sink`、`Asker`、`ContentPort`、日志 |
| `service.events` | 类型化事件与结果；两个前端各自把它映射为自己的事件流（xlings 的 `EventStream`，luban 的 `Event`） |
| `service.content` | `ContentPort` 的接口与一致性套件（§5.3） |
| `service.lifecycle` | `create`、`remove`、`list`、`info`、`use`、`upgrade`、`diff`、`pack`、`runtime` |
| `service.policy` | `config`、`status`、`doctor`、`requests`、`approve`、`deny`、`report`、`log`、`ps` |
| `service.run` | `exec`、`start`、`stop`、`cp`、`run_where_it_lives`；会话的组装建在 kit 上 |
| `service.root` | `rootfs` 种类的动词：回滚与历史（经 `restore` 加呈现）、导出、自检、启动 |
| `service.present` | 视图呈现器（§5.4） |
| `service.lock` | 实例级的单写者锁（§5.8） |

xlings 今天的文件到服务的去向（实施时在各任务内逐文件核对）：

| xlings 的文件 | 去向 |
|---|---|
| `cmd.cpp` | 动词移入服务；命令的解析、作用域解析与渲染留在 xlings 的前端 |
| `create.cpp`、`cmd_remove.cpp`、`offline.cpp` | `service.lifecycle`；"只有确认的删除才移除 SubOS 的 home"（`userdata::delete_subos`）由服务强制 |
| `configure.cpp`、`audit.cpp` | `service.policy` |
| `run.cpp`、`sandbox.cpp` | `service.run` 与 kit |
| `root/root_cmd.cpp`、`root_export.cpp`、`root_upgrade.cpp`、`root.cpp` | `service.root` 与 `service.present` |
| `root/store_closure.cpp` | 留在 xlings：它回答"这个作用域的包需要哪些 store 目录"，是内容 |
| `domain/` | 留在 xlings，作为 `ContentPort` 的 `produce_domain`（D97） |
| `carriers.cpp` | 选择逻辑进服务，机制已在 base 的 `carrier/` |
| `carrier_image.cpp` | 留在 xlings，`ContentPort` 的 `write_carrier_home`（D97） |

与 xlings 内部的耦合按下表解开：

| 今天 | 在服务里 |
|---|---|
| `Config::…` | `Context` 的字段，由前端填入 |
| `log::…` | `Sink` 的日志事件与 base 的 journal |
| `EventStream`、`stream.emit` | `Sink`；xlings 与 luban 各写一个适配器 |
| `xvm::`、`xim::` | `ContentPort` |
| `confirmed_or_refused_` | `Asker` |
| `destructive_log`、诊断码 | base 的 journal 与 `luban.diag` |

### 5.3 内容端口（D93）

| 操作 | 用于 | 接口 A 的能力 |
|---|---|---|
| `install(scope, plan 或 packages)` | `create`、`upgrade`、模板展开 | 现有：`install_packages`（feature `install_into_subos`）、`plan_install` |
| `remove(scope, packages)` | `remove`、`upgrade` | 现有：`remove_package` |
| `select(scope, name, version)` | `use`、`runtime` | 现有：`use_version` |
| `list(scope)`、`variables(scope)` | `list`、`info`、`diff` | 现有：`list_packages`、`scope_vars` |
| `content_table(scope)` | 呈现、导出、回滚 | 新增 |
| `restore(scope, generation)` | `service.root` 的回滚 | 新增（取代 `subos __restore`） |
| `template_plan(spec)` | `create --dry-run`、`upgrade`、`diff` | 新增（取代 `subos new --dry-run` 的透传） |
| `run_in_domain(scope, argv)` | `service.run_where_it_lives`（根的回滚、会话在实例所在处运行） | 新增（取代 `subos __owner-run`） |
| `produce_domain(prefix, …)`、`domain_check` | `create --domain` | 新增（取代 `subos new --domain` 与 `__domain-check` 的透传） |
| `write_carrier_home(…)` | `create --carrier` | 新增（取代 `__export-home` 的透传） |

两个实现：xlings 的 `xlings.subos.content_port`（进程内，调用 xlings 的安装器与登记）；luban 的 `luban.service.content_port`
（经接口 A 的 NDJSON，事件转成服务的 `Sink` 事件，取消时结束子进程）。一致性套件在 base，对两个实现各跑一次；
这是"两个前端语义一致"的证据（需求 `PORT-CONTENT-EQ`）。握手：xlings 提供的 `xlings-interface` 升一级，luban 的
需求随之提高；级别由 opensubos 规范给出。

### 5.4 视图种类与呈现（D94）

流程：前端改变内容（经 `ContentPort`）→ 服务写出内容表的下一代 → `service.present(scope)` 按拥有者文件的 `kind`
选呈现器 → 提交一代；呈现失败时保留上一代，这次变更是失败（`PRESENT-KEEPS-PREVIOUS`，不变）。

| `kind` | 呈现器 | 做什么 |
|---|---|---|
| `view`（`overlay`、`sandbox`） | 内置 | 写作用域的 shim 与路由 |
| `rootfs` | base 的 `service.present` | 规划并提交 `/usr` 的一代、铺开根树、`/etc` 与用户、库缓存、修剪世代；`tree == "/"` 时挂载这一代 |
| 其他名字 | 外部呈现者 | 接口 B 的现有机制：已安装包的 `presents` 声明；规范称它为扩展点；没有实现时服务拒绝并说出拥有者文件与键 |

拥有者文件（`config/subos/<n>/instance.json`）的键：`schema`、`kind`、`role`、`tree`、`carrier`、`domain`、`owner`（创建它的命令，仅用于提示文字）、`requires`（本实例要求的呈现器与格式的版本，opencaps 的写法）、`presenter`
（仅扩展点）。读者遇到比自己新的 `requires` 或 `schema` 时拒绝，并说出要升级的程序（`INSTANCE-SCHEMA` 的现有规则）。
内容表保留，作为世代的记录与回滚的依据；它不再是两个二进制之间的契约。

### 5.5 动词与前端（D95）

| 入口 | 对 `view` 种类 | 对 `rootfs` 种类 |
|---|---|---|
| `xlings subos` | 21 个动词全部 | 只读类：`list`、`info`、`status`、`ps`、`log`、`report`、`diff`；其余按表拒绝，动作行写 `luban` 的命令（`subos.luban_tier`） |
| `luban` | 不提供 | `new`（`create`）、`enter`/`run`（`exec`）、`stop`、`ls`、`status`、`config`、`upgrade`、`history`/`rollback`（`restore` 加呈现）、`rm`（`remove`）、`export`、`import`、`boot`、`setup` |

luban 另有 `search`、`logs`、`display`、`write`、`interface` 等动词，与 SubOS 服务无关，不变。

本分支新增而未发布的选项与管道命令随之取消：`subos new --owner`、`subos __owner-run`、`subos __restore`、
`subos __export-home`；`__domain-check` 由服务调用 `ContentPort.domain_check`；接口 A 的 `subos_command` 退役。
接口 A 中类型化的环境能力（`create_subos`、`list_subos`、`switch_subos`、`subos_exec` 等）继续由 xlings 的前端提供给
agent，实现改为调用服务；退役前核对接口 A 的使用方与 agent 的使用（V55）。

### 5.6 域、载体与在实例所在处运行（D97）

- **载体：** 选择由服务按操作 × 种类 × 角色决定，机制在 base 的 `carrier/`。
- **域：** 产生域的 home（入口的镜像、索引与配置的同步、shim）是 xlings 对自己 home 格式的管理，经
  `ContentPort.produce_domain` 实现；`domain_producer_source`（把域当作层来读）是 xlings 的 home 分层，不动。
- **在实例所在处运行：** 一个系统的实例可能在域的命名空间里，进入域的命名空间是 xlings 对自己 home 的知识。
  `service.run_where_it_lives` 取代 `subos __owner-run`：服务调用 `ContentPort.run_in_domain`，让域里的 xlings 运行服务的动词；
  不再是"xlings 进去运行 luban 的某个子命令"。

### 5.7 名字耦合的清理（D98）

| 位置 | 处理 |
|---|---|
| `root/root.cpp`、`store_closure.cpp`（把 `luban`、`luban-init` 投进每个根）、`root_export.cpp`、`root_cmd.cpp` | 随服务搬到 `service.root`；投影哪些程序由根的角色表（数据）给出，不写程序名 |
| `carrier_image.cpp` | 载体里 home 的内容由 `ContentPort.write_carrier_home` 的参数给出；luban 在调用时把要带的程序传入 |
| `main.cpp` 的 `xlings-init` → `luban-init` | 迁入 `libxlings/src/compat`，保留 `COMPAT(2026.10.13 -> drop in 2027.4)`；旧机器的 `init=<home>/boot/xlings-init` 在到期前仍能启动 |
| `xself/upgrade.cpp` 的 `boot-stage0` | 迁入 `libxlings/src/compat`，补标记，到期同上 |
| 17 处提示文字 | 提示的命令取自拥有者文件的 `owner` 键与 `diag_codes` 里的一张集中表；功能代码里没有 `"luban …"` 字面量 |
| `tools/lint_no_owner_names.sh` | 在 xlings 的 `src`、`modules`、`apps` 里查找 luban 的程序名；允许名单：`diag_codes.cpp` 的提示表、`libxlings/src/compat` |

### 5.8 并发与实例锁（D96）

写动词（`create`、`remove`、`use`、`config`、`upgrade`、`restore`、呈现）先取实例目录下的锁（`instance.lock`，
平台层的文件锁，持有者的进程与前端名写进锁文件）；读动词不取。取不到时说出持有者与等待的办法，不无限等待。
`create` 在 home 级别另有一个名字锁，防止两个前端同时创建同名实例；已有的"名字被占用、半成品被说出并清除"的行为由服务承担。

### 5.9 兼容与升级（D99）

- **home 格式：** 不变，`layout` 不升。拥有者文件的 `schema` 保持 1，新键为可选键；旧客户端忽略它们。
- **新 luban + 旧 xlings：** luban 的握手发现 `xlings-interface` 级别不足，说出 `xlings self update`。
- **旧 luban + 新 xlings：** 旧 luban 调 `xlings subos new … --rootfs`、`subos rollback`、`subos export`；新 xlings
  的操作表拒绝，错误事件的动作行写出 `xlings install luban`。旧 luban 能否把这条事件原样显示给用户，由 V52 验证；
  不能时，改写拒绝信息的第一行，使它单独成立。不为旧 luban 保留动词。
- **旧归档放进 home 的 `bin/luban`、`bin/luban-init`、`bin/xbus`：** 它们是普通文件。安装 luban 的包之后，包的版本应
  取代它们；这一步由 luban 的包安装与一个 `compat/` 格式步骤承担，验证见 V52。
- **发布顺序：** ① luban 合入并发布（包声明 `min_client` 为本版 xlings，在 xlings 发布前不能安装）；② xlings 合入并
  发布；③ luban 的包随之可装。luban 的 `test ubuntu` 作业改用 xlings 的候选，使它不必等 xlings 的发布才变绿。

### 5.10 N1 到 N3 本轮实施（D100）

沿用补充五的 E7 到 E10，状态改为本轮实施。

- **先验证，后实现：** V42（`.incbin` 与按目标选择单元）、V43（macOS 签名覆盖嵌入的段）、V44（Windows 硬链接 shim 的跨卷与误报）、
  V45（进程内进入镜像的开销）、V47（单文件体积）。结果决定机制；mcpp 的缺口只提 issue，过渡期用 `objcopy`、`-sectcreate` 或资源编译器。
- **N1：** `sync_shim_tables` 写 shim 记录（目标、格式、展开的运行器命令、绑定视图前缀、作用域变量、依据文件的签名）；分发读记录，
  过期则交给完整的 xlings 并写回。先把 V41 的 5.5 ms 拆成"进程启动"与"解析"两部分，再确认 N1 单独的收益。
- **N2：** `xlings-door` 链接 libokrun，做 shim、okrun、宿主门三个角色；`xlings` 自身也是一个 shim；Windows 用硬链接；
  去掉 `xshim.oke`；`xim:okrun` 变为可选。入口只链接 base 的平台层、libokrun 与读记录的模块，不链接 xlings 的核心，也不带 luban。
  清除 `gap:okb-windows-shim`（两个用例）与 `OPENKAL-COEXIST`。
- **N3：** 嵌入 okb 与索引快照，首次运行装好 home；单文件只带 xlings，不带 `luban`、`luban-init`、`xbus`；旧客户端的 `self update`
  取到的归档名与目录约定不变，`bin/xlings` 是新单文件（V48）。V48 失败时的出路沿用补充五：归档保留原生的完整 xlings，迁移推迟到下一次升级。
- **门槛：** 四个系统的候选安装冒烟与 `OKB-UPGRADE`；R1 的版本号再核对一次未被占用，并重跑 `channel=draft`。

**实施记录（2026-12-15）。**

- **N1：** 记录模块 `xlings.entry.record`（`apps/entry`）定义 `<scope>/shim-records/<name>.json` 的读写与新鲜度；依据是 `.xlings.json`、`data/versions.json`、`<scope>/.xlings.json` 的大小与内核修改时间（`mcpplibs.os` 的 `stamp_of`，各 C++ 运行库一致）。`sync_shim_tables` 是唯一写者，写目标文件、格式、运行器、绑定视图前缀、作用域变量、依据和回退标记。入口读记录：本机格式直接 exec；ok 格式以 `@loader` 经自身 okrun 角色另起进程（openkal 在程序启动时固定环境）；记录缺失、回退或依据过期交给完整映像，映像在派发前由 `refresh_shim_record_if_stale` 重写记录。项目作用域仍由映像处理声明与变体。
- **N2：** `apps/door` 构建为原生入口 `xlings-door`，链接 `mcpplibs.openkal-run` 0.8.0 的 libokrun 与 `xlings.entry`（记录 `record` 与交互交接 `exec`），不链接 xlings 核心。角色：`__door` 或无参数以 `xlings-door` 运行是宿主门；以 `okrun` 之名或 okrun 命令行启动是 okrun（`okrun_main`）；以 `xlings` 启动运行 store 中最高版本的 `xim:xlings` 映像（或单文件的 carried 映像）；其余名字按记录分发。宿主门经 base 的 `door::client()` 用 `__door` 启动（`__door` 参数起于 `cfe87d2`；base `3d8708b`、`692b6cb` 给出入口路径 `door::program()`，`f36264a` 让 carrier 的主机事实也随映像运行所在的系统，`ee86397` 让延迟探测经代理并尊重映像中阻塞的连接）。映像的会话经由入口的 `__session-host` 角色运行：监督者、session-init 与 netns 持有者是原生入口，映像保留通道上的发现与加入；入口以启动参数 `__door-program` 把自己的路径交给映像（包布局仍按 `libexec/xlings/<os>-<arch>/xlings-door` 回退）。映像的宿主门取自身可执行文件、`libexec/xlings/<os>-<arch>/xlings-door`、同包 `bin/xlings` 或映像本身。`xlings` 这一名字由入口直接取 store 中最高版本的 `xim:xlings` 映像（或单文件的 carried 映像），不写自身记录；程序要求的运行器条件入口所带 libokrun 0.8.0 不满足时仍交回映像解析。okb 包的启动器与 Windows 的 `bin/xlings.exe` 都使用该入口，不再需要外部 okrun。映像的交互式 `subos use` 经 `xlings.entry.exec` 把 `cwd`、shell 参数与环境写入启动参数 `__exec-handoff` 指定的文件；入口（单文件以 `xlings` 启动，或 okb 包启动器经 okrun 命令行启动）以子进程运行该命令，读到请求后在自己的进程中 `exec` shell，保留调用者的进程号与终端；记录对 `ldd`（Linux 上经文件自身 `PT_INTERP` 的委托）与带隔离策略的作用域回退，交由映像执行。
- **N3：** `tools/ci/build_carried.py` 生成单文件容器：`mcpp pack` 产出 okb 后取其中本架构的 `xlings.oke` 装入容器，64 KiB 头（`XLINGS_CARRIED1`、版本、镜像/快照/入口的偏移与大小）后接 64 KiB 对齐的该 ok 镜像、初始 home 快照（`.xlings.json`、`config/`、`data/xim-pkgindex/`、有则含 `data/xim-index-repos/`）与不带内容的入口。`apps/door/build.mcpp` 按目标格式（ELF `.rodata`、Mach-O `__DATA,__const`、COFF `.rdata`）生成 `.incbin` 汇编单元，`XLINGS_CARRIED_BIN` 给出容器；`tools/ci/build_single_file.py` 编排镜像打包、无内容入口、容器与单文件入口。首次运行由入口从自身段进入 xlings，把镜像与入口装进 store、释放初始 home 文件并布局 home；首次运行只在冷 home（没有 `.xlings.json` 或 `subos/`）且命令不是 `self init` 时引导（已有的 home 只读运行 carried 映像，不写入）；入口把解析出的 home（环境变量、home 标记、包根自包含 home 或默认 home，含 `home.json` 重定位）作为启动参数交给映像。映像引导时装入 store 的镜像与无内容入口，并在 home 尚无入口时安装 carried 入口；系统包的二进制（`describe_entry` 判为 root 拥有、位于 `/usr` 等位置的二进制，经宿主门的 `owner` 回答）则链接为 home 的入口，AUR 等系统安装因此保留包管理的入口。空 home 先写空的子索引标记供布局解析默认运行时，随后删除，首次安装再取子索引；`self install` 把源包 `data/xpkgs/xim-x-xlings` 的载荷带到目标 home。此后入口只读 store 中的镜像，不再读单文件。
- **发布物两种形态：** ① 各平台的单文件归档 `xlings-<ver>-<os>-<arch>.tar.gz`/`.zip`，其 `bin/xlings(.exe)` 是带本架构 ok 镜像、初始 home 快照与无内容入口的单文件，首个运行冷 home 即完成引导；② 跨平台 okb 归档 `xlings-<ver>-okb.tar.gz`，含 x86_64 与 aarch64 两种 ok 镜像和四个系统的原生入口（宿主门/okrun/分发三角色），一份归档可在支持的平台上直接运行，不依赖外部 okrun，因而不必按平台分别做 okb 打包。三个平台的发布脚本各自装配模板后调用 `build_single_file.py` 产出单文件入口，并在新 home 上验证首次运行与 `self doctor`；两种形态共用 Linux 作业一次构建的两种架构 ok 镜像（`XLINGS_SINGLE_FILE_IMAGE`），平台作业不再各自运行 `mcpp pack`。
- **跨平台映像的平台分支：** ok 映像按运行所在系统而非构建目标选择平台路径（base 的 `on_posix`、`on_linux`、`on_windows`）；沙箱入口在 Linux 映像上走 POSIX 会话分支，先读索引判断目标支持再决定是否取后端，macOS 与 Windows 映像以及原生 Windows 走 home-redirect 直接进入，原生 Linux/macOS 保持原分支。Linux 映像的会话发现、加入与停止走通道；监督者与 session-init 是原生入口的隐藏角色（`__session-host`、`__session-init`、`__netns`），由 base `3d8708b` 的 `luban.subos.session` 在映像中把 Launch 交给入口（`692b6cb` 把 glibc 版本、shell 选择、日志父进程等主机事实也按运行所在系统判断，`f36264a` 把 carrier 探测与 `luban` 辅助程序的查找也按运行所在系统判断，`ee86397` 让 `luban.http::probe_latency` 在配置代理或映像中不再直连探测）；工具表与能力探测经宿主门的 `tool` 回答（`caps`），文件系统的无覆盖改名与挂载表类型由 `fs_openkal` 自行测量，内核版本读 `/proc/sys/kernel/osrelease`，运行期平台判断把会话、sandbox、tools 与 situation 的 Linux 路径在映像里打开（`on_linux()`）。base `9c26048` 的 openkal 平台单元让被持有的文件以改名让位、再换入新文件（`displace_locked_file`、`atomic_replace_executable`）；`luban::platform::exec` 经带实时环境的进程接口启动系统 shell（单文件 Windows 上脚本包的别名）；在 Windows 上设置变量时替换仅大小写不同的同名项，xlings 经 `utils::env_value` 在 Windows 不区分大小写地读取环境名（如 `Path` 与 `PATH`）；映像内 `get_executable_path` 先取启动参数 `argv[0]` 所指的实际程序文件（包启动器、入口或 shim 传入的路径），否则取加载它的程序（`os::env::loader()`），最后按映像路径取包的入口（`bin/<name>`）；Base 不按程序名区分任何角色，shim 的交接指向真实入口。Windows 的入口（`xlings-door` 及单文件内的无内容入口）带 UTF-8 `activeCodePage` 与长路径清单（`apps/door/res`），在非 ANSI 代码页的目录中可用（mcpp#693）。映像的 `std::filesystem` 在 Windows 上保留 `/`，而 openkal 的 Windows libc 没有 `fchmod`：显示路径经 `utils::native_path_string` 转为系统的分隔符；复制覆盖改为先删目标再复制（`copy_file_replacing_`、`copy_tree_replacing_`），`self install` 合并源包 store 与刷新内置主题在已有目标上也成功。

### 5.11 `xlings update`（D101）

**条件拉取。** 对每个索引：

1. 取指针（几 KB，保持现有的镜像与路由）；
2. 用 `choose_snapshot` 为本客户端与固定的 pin 选出快照（不是指针的头，路由会让两者不同）；
3. 与本地的 `.xlings-index-version`、sha256 与镜像比较，且 `pkgs/` 完整：一致则不下载、不解压、不换目录；
4. 目录只在某个仓库变了、或缓存键（仓库头、客户端版本、本地 overlay 集合）变了时重建；git 来源的索引取回后比较头。

**检查时间。** 新增派生状态 `index-checked.json`，每个索引记 `checked_at`、版本、镜像、pin；每次成功的检查都写，包括"没变"。
设置 `index.refresh_ttl`，默认 600 秒，0 表示每次检查。

| 触发 | 是否受 TTL 约束 |
|---|---|
| `xlings update`（无目标） | 否，永远检查；条件拉取使它很便宜 |
| `xlings update <pkg>` | 是；并且先查包是否已安装，未安装就不联网 |
| 安装缺包时的按需刷新 | 否，缺包正是索引可能过期的时刻；条件拉取使它只花一次指针请求 |
| `xlings self update` | 否，它固定最新快照（`XLINGS_INDEX_PIN=newest`，避免旧客户端回不到新索引的死锁） |
| 首次运行、目录损坏 | 否 |

**输出。** `sync_all_repos` 返回 `SyncReport`：每个索引一项，`Updated{from, to, bytes}`、`Unchanged`、`Skipped{reason}`、`Failed{reason}`，
以及检查时间。默认布局：

```
$ xlings update
  ✓ index   4 sources · xim 9ba5231d unchanged · 1,028 packages        0.4 s
  ✓ xlings  2026.12.15.1 is the latest

$ xlings update cmake
  ✓ index   up to date (checked 3 min ago)
  ✓ cmake   3.31.5 -> 4.0.1, active
```

- 终端上，每个节点一行，就地刷新，完成后定格成 `✓`；非终端与 CI 不刷新，每个节点一行。
- `-v` 恢复逐步骤与下载行；细节在 `<home>/logs/`；`--agent` 的 NDJSON 事件形状不变，新增字段只增不改（`index.checked_at`、`index.fresh`）。
- 降级与失败不被收掉：git 回退、镜像滞后（"该镜像自某日起一直是这个快照"）、300 秒预算跳过，都进总结行的警告。
- `self update` 的两个子进程（更新索引、安装 `xlings@latest`）各自静默运行，由父进程输出同样的节点行。

### 5.12 skill sheet 的覆盖（D102）

- **缺口：** `[bindings]` 与绑定视图（`xlings-use`、`xlings-config`）、`doctor` 的 `FollowOutsideRange`、`RunnerUnresolved` 及处理（`xlings-self`）、
  `info` 的 `(follow)` 标注（`xlings-info`）、`xlings-update` 的 TTL 与新输出，以及本轮新增的 `service` 相关提示码；场景级内容放在根 sheet，
  受 100 行限制，超出的写进 `docs/` 并在 sheet 里给出路径。
- **检查：** `agent_skills::check` 增加 `options_named`：命令的每个选项必须出现在它的 sheet 里，或在一份带理由的允许清单里。
  这是通用能力，按规则在 `mcpplibs.cmdline` 里做（子设计、PR、发布，xlings 随后固定版本）；清单是调用方的数据，只许减少，
  采用当天的缺口写进清单，补上一个就删一条，清单里已被写出的条目本身是问题。xlings 的 92 个缺口在采用前已全部补进 sheet，清单为空。

### 5.13 删除与 bound 边（D103）

依赖方在安装时记录它的每条依赖边：依赖的包、它写的范围、解析到的版本、绑定方式（`bound` 运行在解析版本上，`follow` 跟随作用域的激活版本）。
删除一个版本时，这些边回答"谁在用它"。规则：

| 情形 | 判定 |
|---|---|
| V 是某条 `bound` 边的解析结果，该边的依赖方在某个 SubOS 或项目里装着 | 在用：保留，原因 `bound by <依赖方>@<版本>` |
| 边被作用域的 `[bindings]` 改为 `follow`（项目覆盖环境，环境覆盖 home） | 不钉：依赖方跟随激活版本，非激活的 V 不受它约束 |
| 依赖方的 payload 还在 store 里，但没有任何作用域装着它 | 不钉：孤儿的边不算 |
| 依赖方的依赖方 | 不钉：只看直接边，与 `use` 的"向外一步"一致 |
| 依赖方是否链接（`libdirs`、脚本写了 payload 路径） | 与现状一致，阻止 |
| 依赖方是旧客户端装的、没有解析记录 | 解析到的版本不可知，保持现状：链接则阻止，只运行程序则看是否有别的版本满足范围 |
| 解析记录读不出来或不是对象，而配方声明依赖该包 | 阻止并点名文件："读不出来"不是"没有"；依赖方不在该包的依赖里则不相干 |
| 任一作用域（SubOS、已知项目）里 V 在用 | 在所有作用域保留，与现在的"激活"判定一致 |

规则放在 `removal_check`，一处修复同时作用于 `remove`、`--older-than`、`--unused`；图的读取留在 xvm（`graph::read`、`apply_bindings`）。
删除分为规划与应用：`plan(scope, 选择器)` 返回 `RemovalPlan{ remove[{版本, 字节}], keep[{版本, 原因}] }`，`apply(plan)` 执行；命令行渲染规划、
确认一次、再应用；接口 A 的 `remove_plan` 事件就是这个规划。选择器是：一个版本、全部、`unused`、`older_than`。

对既有契约的影响：`XIM-REMOVE-GUARD-VERSION` 里"只运行程序、还有别的版本的依赖方被允许，并告知保留哪个版本"是 PATH 时代的语义；绑定视图下依赖方
运行在解析版本上。改为：绑定到被删版本的依赖方，拒绝并点名（退出码 2）；`follow` 的依赖方保持原语义；`--force` 强删，之后由 `self doctor` 报告依赖方（现状不变）。
profile 的历史代引用的版本不算"在用"（否则 `--unused` 几乎无物可删）；汇总在有此类引用时说一句：回滚到那些代会缺这些版本。

测试：探针升为用例，台账 `XVGRAPH-REMOVE-BOUND`——范围内另有版本激活时被绑定的版本保留并写原因；`[bindings]` 改为 `follow` 后可删；孤儿依赖方不钉；
普通 `remove` 拒绝；读不出来的记录保留它可能运行的版本并点名；`remove --unused` 在 1 000 个载荷的 home 上留在 `HomePerf` 的预算内（V58）。已知项目里装的依赖方由该项目自己的作用域判定，跨作用域的 `--unused` 对项目只读激活版本，其 bound 边的钉住是后续项。

### 5.14 libxlings 的公开面（D104 到 D107、D110）

**两个视角。** 同一个项目的两个面，功能一样，设计的倾向不同：

| | xlings 二进制（命令行视角） | libxlings（库视角） |
|---|---|---|
| 输入 | 词与选项、默认值；由当前目录与环境推断作用域 | 值：`Scope`、`PackageRef`、选项结构体；不读环境、不推断 |
| 输出 | 一句结论与下一步、颜色、进度行、退出码 | 返回值、事件、`Problem`；不打印、不退出 |
| 询问 | 终端或 `--yes`；agent 模式失败并给出回答它的选项 | 不问；规划值带 `destructive` 与需要确认的原因，由应用决定 |
| 状态 | 进程级的 `Config` | 显式的 `Home`、`Scope` |
| 稳定性 | 命令树、退出码、接口 A 的协议 | 公开模块的语义版本与 `api_level` |
| 倾向 | 一个命令做一个人要做的整件事 | 一个操作做一件小事，组合在使用者 |

**公开模块与第一组操作（`api_level` 1）。** 名字是名词，操作是动词；"纯"表示不改任何状态。每个名字的声明由导出单元生成
（`docs/generated/libxlings-interface.md`），说明在 `docs/specs/libxlings.md`。

| 模块 | 内容 | 性质 |
|---|---|---|
| `libxlings.version` | `api_level`、`features`、`has_feature`、`release`：编译期的探测，取代握手 | 常量 |
| `libxlings.events` | `Problem`（即 `luban.diag::Diagnostic`）、`Result<T>`、`Event` 与它的各类、`Observer`、`Cancel`、`Call` | 类型 |
| `libxlings.package` | `PackageRef`（`[namespace:]name[@version]`）、`parse_package_ref`：与命令行同一个文法 | 纯 |
| `libxlings.layout` | `store_name`、`payload_dir`、`payload_of`、`entries(store)`：仓库的布局，不读任何 home | 纯 |
| `libxlings.home` | `Home::open`（一进程一个 home，`home_busy`、`no_home`）、`Layout`、`Scope{home, environment}`、`Change` | 读；占用进程 |
| `libxlings.index` | `find`、`describe`、`sync`（`SyncReport`）、`stage`（把一个索引取到调用者给的目录） | 读；同步 |
| `libxlings.resolve` | `payloads(scope, refs)`：引用解析为什么、载荷在不在、完整、可用、最新 | 读 |
| `libxlings.install` | `plan(scope, refs, 选项)` → `Plan`；`apply(scope, plan)` → `Change` | 读；改 |
| `libxlings.installed` | `list(scope, filter)`：作用域已选入的包 | 读 |
| `libxlings.versions` | `list(scope, 程序)`；`activate(scope, 程序, 版本, 选项)` → `Change` | 读；改 |
| `libxlings.remove` | `plan(scope, 选择)` → `Plan`（RM1 的规划）；`apply(scope, plan)`；`exact(scope, ref, 选项)`（只删一个指定的版本） | 读；改 |
| `libxlings` | 门面：转出以上全部 | — |

**保留的名字（不在 `api_level` 1）。** `store`（`collect`、`bundle`、`dedupe`、`upstreams`）、`environment`（`vars`、`runtime_info`、
`sysroot`、`shims`）、`network`（`check`、`endpoints`）、项目作用域、环境的创建、`index::status` 与 `index::seed`、`resolve::resolve` 的依赖闭包。它们不以缩减的形态先放出；
操作的规划与应用形态设计好时再加入，加入是新增（`features`），不升 `api_level`。

**形态规则。**

1. 一个操作做一件事，名字是动词加名词；没有改变返回类型的布尔开关。
2. 改动先规划后应用：`plan` 是纯的，返回一个值；`apply` 只需要这个值。规划可序列化为 JSON，接口 A 的 `plan_install`、`remove_plan` 事件就是它。
3. 作用域显式：每个操作取 `Scope`（含 home）。
4. 不打印、不提问、不退出：返回值与事件；确认、渲染与退出码是应用的。
5. 错误是一个 `Problem`：稳定的 code、一行 summary、facts、actions。actions 带可运行的命令文本（给终端）；`Action` 另加一个可选的结构化形式（操作名与参数），库的使用者不必解析命令行——这是 base 的 `luban.diag` 的通用增补，在 base 里做。
6. 事件词汇与接口 A 相同；接口 A 的 NDJSON 适配器是一个 `Observer`，本身不含逻辑。
7. 取消与期限是参数（`Cancel`、`deadline`），不是全局。
8. 兼容：导出的模块遵守语义版本，不兼容变更递增 `api_level`；新增能力进 `features`；内部模块随意。

**一进程一个活动 home。** 内部状态仍是进程级的（`Config`：路径、版本库、工作区；`override_home`、`reload_state`）。公开的 `Home::open` 在同一进程再开不同路径的 home 时返回
`Problem`（`libxlings.home_busy`），不静默串台；去掉单例是后续的内部重构，对公开面不是变化。

**本轮交付与迁移。** 第一组已经过公开面实现并有使用者测试（`tests/libxlings`）。二进制的命令这一轮没有迁到公开面：它们仍直接调用核心里发出事件的 `cmd_*` 函数——
公开操作正是写在同一批函数之上的类型化适配（以收集事件的消费者运行，把数据事件读成值，日志与 `diag` 观察者留在值里而不到终端）。`src` 对 `xlings.core.*`
的 149 处 import 逐项列在 `tools/lint_public_api.allow`：新增一项或留着一条已无人 import 的项都使 `lint_public_api` 失败，所以清单只减不增；随命令族的动词移入 base（D91）与公开操作成熟而迁出。
这是迁移的方式，不是第二套面；未做的两件事是：二进制的命令改走公开面，与 `luban.diag::Action` 的结构化形式（规则 5 的第二句，base 的通用增补）。

### 5.15 前端与通用部分的归属（D108、D109）

依赖只向下：`modules/{runtime, ui, home, i18n, subos}` → `libxlings/` → `src/`（二进制；`apps/door` 是另一个程序）。

| 现在 | 去向 | 行数 | 理由 |
|---|---|---|---|
| `src/runtime`（事件、事件流、capability、任务） | `modules/runtime` | 0.7k | 只依赖自己；核心引用 44 次，应在核心之下 |
| `src/core` 的 `palette`、`glyph`、`console`、`uimode` | `modules/ui` | 0.2k | 终端原语，无功能依赖；`palette` 依赖 `luban.platform` 与 `xlings.theme` |
| `src/ui`、`src/agent` | `modules/ui` | 2.8k | 渲染事件与记录，不决定做什么 |
| `src/cli.cpp`、`cli_render`、`cli_scope`、`cli_settings` | 根包 `src/` | 3.7k | 命令行视角：分发、选项、渲染 |
| `src/interface*`、`capabilities*` | 根包 `src/` | 2.2k | 接口 A：第二个前端，把 JSON 映射到公开面 |
| `src/main.cpp`、`build.mcpp` 的 sheet 表 | 根包 `src/` | 0.4k | 入口复用器；sheet 是前端的文档 |
| `src/cli/spec`、`completion` | libxlings（`libxlings/src/cli`） | 0.4k | 命令树是功能的声明；核心用它判断全局选项 |
| `src/core`、`src/compat` | libxlings（`libxlings/src/core`、`libxlings/src/compat`） | 81.6k | 功能 |

**`owner_commands` 是什么。** `libxlings/src/core/owner_commands` 是一张表，把"让一个实例的拥有者去做某事"变成一条命令行：拥有者程序名（取拥有者文件的 `owner`）与动词（新建、回滚、导出……）。
它是 D98 的产物：xlings 的功能代码不拼拥有者的命令，提示与拒绝都取这张表，`lint_no_owner_names` 只允许它、`diag_codes` 与 `compat/` 出现拥有者的名字。
三处使用它：`diag_codes` 的补救行、`luban_tier_` 的拒绝、`ui/info_panel` 的提示。拆包时的问题是 `ui` 搬进 `modules/ui` 之后在 libxlings 之下，不能 import 核心的这张表。
处理：补救行是核心产生的数据（`Problem.actions`），渲染只渲染收到的数据；`info_panel` 要的提示由调用方作为参数传入，不再自己查表。库的使用者得到同一份结构化的补救。

**路径与工作流（D109）。** 根包 `xlings` 仍是二进制：`mcpp build` 构建它，落在 `bin/xlings`，`mcpp test` 仍在根包跑 `tests/unit` 与 `tests/e2e`；工作流、`tools`、`tests/support` 与 mtest 不动。
库是包 `libxlings/`，以路径被根包依赖（D112），构建二进制即构建它：它的清单自己写依赖，源与接口根都取 mcpp 的默认（`libxlings/src`、`libxlings/src/libxlings.cppm`），根包的源也取默认的 `src/`，两处覆盖都不再需要。
版本号：`Info::VERSION`、根与 `libxlings/mcpp.toml` 三处同步，`test_version_consistency` 覆盖。`lint_layer_deps` 两条规则：`modules/` 不 import libxlings，libxlings 不 import 二进制的模块；`lint_public_api` 新增（§5.14）。

**测试的划分。** 所有测试留在根包：根依赖 libxlings，二进制与库的模块都看得见，所以 104 个单元测试程序与 e2e 一个也不用搬，用例数不变（V59）。公开面的使用者测试（LX7）是根包里自成一个程序的目录 `tests/libxlings`，只 import 公开模块：一个进程只持有一个 home（`home_busy`），所以它不与其他用例共用进程；mtest 的集合 `cxx` 含它，台账是 `LIBXLINGS-CONTRACT`、`LIBXLINGS-HOME`、`LIBXLINGS-FLOW`。

### 5.16 mcpp 作为使用者（D107）

充分性的检查，不是设计的来源。左列是 mcpp 的端口，右列是 libxlings 里回答它的地方：

| mcpp 的 `Provider`、`Layout` | libxlings |
|---|---|
| `payload`、`pinned`、`versions`、`status`（`PayloadStatus`） | `resolve::payload_status`、`versions::list` |
| `install_with_progress`、`install_direct`、`call("install_packages")`、`call("plan_install")` | `install::plan`、`install::apply` 与观察者 |
| `download_to`、`install_from`、`adopt_index_snapshot` | `store::bundle`、`index::adopt` |
| `collect_store`、`duplicates`、`link_to_upstream`、`set_upstreams` | `store::collect`、`store::dedupe`、`store::upstreams` |
| `seed`、`own_indices`、`set_mirror`、`mirror`、`default_index_status`、`official_index_status`、`index_roots`、`call("sync_index")` | `index`、`home` |
| `check_network`、`call("probe_url")`、`call("network_endpoints")` | `network` |
| `runtime_info`、`sysroot`、`bin_dir`、`environment`、`description` | `environment` |
| `Layout` 的 `store_of`、`entries`、`entry_of`、`kind_of`、`roots_of`、`stores_of`、`index_roots_of`、`indices_of`、`revision_of`、`index_revision`、`is_store`、`store_of_home`、`home_of_store`、`project_home`、`is_default_environment`、`declared_system_root`、`system_home` | `layout`（纯函数） |
| `ProviderInfo`（握手） | `version`（编译期的 `api_level` 与 `features`） |
| `call("search_packages")`、`call("update_packages")`、`call("add_repo")`、`call("remove_repo")`、`call("list_repos")`、`call("system_status")` | `index`、`install::plan`、`home` |
| 留在 mcpp：`remember`、`beside`、`beside_tool`、`beside_binary`、`declared_dependency`、`environment_of`、`legacy_install_dir`、`home_store`、`own_store`、`in_home_store`、`upstream_of`、`ensure_ninja`、`ensure_patchelf`、`usable_nasm`、`placed_nasm` | 工具链语义与 mcpp 自己的 home 的组合，不是 xlings 的功能 |
| `kStateTurn`（使用者自己的状态锁） | libxlings 的改动操作自己取状态锁，使用者不必再串行（V62） |

两条路径并存：mcpp 今天经二进制的 NDJSON，将来经 libxlings；本仓库不改 mcpp，在上游缺陷登记里记一条"mcpp 使用 libxlings"。验证是一个只 import 公开模块的使用者测试，
按 mcpp 的流程走一遍：`seed` → `sync` → `payload_status` → `plan` → `apply` → `payload_status` → `remove` → `collect`（V62）。

## 6. 验证项

| 编号 | 要回答的问题 | 方法 | 不成立时 |
|---|---|---|---|
| V50 | 动词移入服务之后，isolation 与沙箱的用例无回归 | 同一批用例在 base 的服务层（假的 `ContentPort`）与 xlings 的 e2e 各跑一遍；isolation 台账 21 条、requirements 台账不降 | 逐文件回退该文件的搬动，查原因 |
| V51 | 两个 `ContentPort` 实现语义一致 | 一致性套件对进程内与接口 A 两个实现各跑一次 | 以套件为准修正实现；不放宽套件 |
| V52 | 旧 luban（2026.12.5.2）对新 xlings 的拒绝能被用户读懂；安装新 luban 包后，旧 `bin/luban` 被取代 | 在已发布版建的 home 上换新 xlings，运行旧 luban 的 `new`、`rollback`、`export`，再 `xlings install luban` | 拒绝信息改写成单独成立；取代步骤放进 luban 包的钩子 |
| V53 | 两个前端同时写同一个实例时锁的行为 | 并发的 `use` 与 `restore`、两个同名 `create` | 缩小锁的范围；仍无法排除时，写动词串行化 |
| V54 | 条件拉取的比较键在路由、pin、镜像切换下不误判 | 切换 `index use`、镜像、固定旧快照后各跑 `update`；对比下载量 | 把误判的因素加入比较键 |
| V55 | 退役 `subos_command` 不影响接口 A 的使用方与 agent | 核对接口 A 的使用方与 agent sheet | 保留 `subos_command` 作为类型化能力的别名，给出移除版本 |
| V56 | skill 的选项检查在带 `-g` 简写与别名的选项上没有误报 | 对现有 168 个选项运行，复核每个误报 | 检查改按选项的全部写法匹配 |
| V57 | `update` 的 TTL 默认值 | 观察 `update <pkg>` 的实际间隔分布；刚发布的版本在 10 分钟内的可见性 | 默认值改为 5 分钟或 60 分钟 |
| V58 | bound 边的判定在 `follow` 覆盖、孤儿依赖方、旧记录与读不出来的记录下正确 | `XVGRAPH-REMOVE-BOUND` 的夹具；含探针的两种布局 | 判定改按作用域逐个计算 |
| V59 | 拆包前后构建与测试等价：三个系统与 aarch64 的 `mcpp build`、单元与 e2e 的用例数不降 | 拆前后各记一次用例数与台账；`mtest gate` | 回退到只搬目录（一个包），记下原因 |
| V60 | 成员依赖根包的拓扑下，`-p`、`--workspace` 与根的构建互不使对方的缓存失效；二进制的路径与包名稳定 | 连续构建的计时与缓存命中；`tools`、工作流里的路径逐处核对 | 以 `--workspace` 为唯一入口，向 mcpp 提 issue |
| V61 | 公开模块只依赖公开模块与核心；`src/`（二进制）对内部模块的每一处 import 都在清单里（现 149 处，全部是直接调用核心） | `lint_public_api` 对导出清单与 import 图的检查；清单只减不增 | 清单里的项补上名字与期限 |
| V62 | 一个只用公开模块的使用者完成 mcpp 的流程，并在两个线程并发改动时状态不坏 | 隔离 home 上的使用者测试；并发的 `apply` 与 `activate` | 缩小公开面的并发承诺，写进文档 |
| V63 | 一进程一个活动 home 的约束被明确拒绝而不是串台 | 同进程先后 `Home::open` 两个路径 | 在公开面加显式的 `Home::close` |

## 7. 实施计划与任务依赖

### 任务

| 编号 | 内容 | 仓库 | 依赖 |
|---|---|---|---|
| SV0 | 术语表（D90）写入 AGENTS.md、主方案、docs 的架构章；`lint_no_owner_names.sh` 骨架 | xlings | — |
| SV1 | opensubos 规范：§1 术语、§6.2 接口 B 改为扩展点、§6.1 增补 `ContentPort` 的能力、一致性用例；合入（B 类） | openlifa | SV0 |
| SV2 | base：服务骨架（`Context`、`Sink`、`Asker`、`ContentPort`）、实例锁、`ContentPort` 的一致性套件 | base | SV1 |
| SV3 | base：生命周期动词（`create remove list info use upgrade diff pack runtime`） | base | SV2 |
| SV4 | base：策略与运行动词（`config status doctor requests approve deny report log ps`；`exec start stop cp run_where_it_lives`），会话的组装并入 kit | base | SV2 |
| SV5 | base：视图呈现器（`overlay`、`rootfs`）、`rootfs` 种类的动词（回滚、历史、导出、自检、启动）、拥有者文件的 `requires` | base | SV3、SV4 |
| SV6 | xlings：前端接线（`subos` 命令、接口 A 的能力、进程内 `ContentPort`、`EventStream` 与 `Sink` 的适配）；删除已搬出的代码；清理名字耦合，迁入 `compat/`；启用 `lint_no_owner_names`；规格与 sheet 精简（取消 `--owner` 与四个管道命令） | xlings | SV3 到 SV5 |
| SV7 | luban：前端接线（`Port` 改为服务加经接口 A 的 `ContentPort`）；删除 `luban __present`；测试与台账迁移；握手的提示；`test ubuntu` 用 xlings 的候选 | luban | SV5、SV6 的接口 A 能力 |
| SV8 | 跨仓库验证：V50 到 V55；发布顺序的演练（候选）；旧 home 加新 xlings 加新 luban | xlings、luban | SV6、SV7 |
| N0 | V42 到 V45、V47 的验证 | xlings、apps/door | — |
| N1、N2、N3 | §5.10 | xlings | N0；N2 依赖 N1，N3 依赖 N2 |
| UP1 | `update`：条件拉取、检查时间与 `SyncReport`（V54） | xlings | — |
| UP2 | `update` 的输出收敛、`self update` 的合并、TTL（V57）、测试 | xlings | UP1 |
| SK1 | `mcpplibs.cmdline` 的 `agent_skills::check` 选项检查（上游）；xlings 的允许清单与 sheet 缺口 | cmdline、xlings | UP2、SV6（sheet 内容） |
| HD1 | base：ISO C 的 `#include` 换成 `import std;` 与 `mcpplibs.mwrap.libc`（D111 的第一段）；系统头的 mwrap 或 `mcpplibs.os` 模块的上游子设计 | base、mwrap | — |
| RM1 | 删除类命令认 bound 边（D103）：`removal_check` 读版本图、规划与应用两段、旧用例的契约改写、台账 `XVGRAPH-REMOVE-BOUND`、`HomePerf` 预算 | xlings | — |
| LX1 | `src/runtime` → `modules/runtime`（模块名不变），对应单元测试随之 | xlings | — |
| LX2 | 终端原语与渲染 → `modules/ui`（`palette`、`glyph`、`console`、`uimode`、`ui`、agent 文本渲染） | xlings | LX1 |
| LX3 | `owner_commands` 的补救行以数据交给渲染；`info_panel` 取参数 | xlings | LX2 |
| LX4 | 拆包：库成为包 `libxlings/`，二进制的 `cli`、`interface`、`capabilities`、`main` 在根包的 `src/`，根包 `xlings` 以路径依赖库（D112）；`lint_layer_deps` 与文档同步 | xlings | LX3 |
| LX5 | 公开面第一部分：`events`（含 `Problem`、`Observer`、`Cancel`）、`version`、`home`、`layout`、`index`、`resolve`；`lint_public_api` 与清单 | xlings、base（`Action` 的结构化形式） | LX4 |
| LX6 | 公开面第二部分：`install`、`remove`、`versions`、`installed` 的规划与应用；RM1 的规划即 `remove::plan`。（`store`、`network`、`environment` 与二进制命令改走公开面：保留，见 §5.14） | xlings | LX5、RM1 |
| LX7 | 使用者测试（只 import 公开模块，走 mcpp 的流程）与 §5.16 的覆盖矩阵；并发与 `home_busy` 的用例（V62、V63） | xlings | LX6 |
| LX8 | 文档：`docs/` 的架构章（en、zh）、`AGENTS.md`、xlings-build 的 skill、公开面的参考（由导出清单生成）；上游缺陷登记里记"mcpp 使用 libxlings" | xlings | LX7 |
| RV | 综合 review 与 PR 说明更新（XC9、RP1），交所有者审核合入 | — | 以上全部 |

### 依赖与关键路径

```
SV0 ─► SV1 ─► SV2 ─┬─► SV3 ─┐
                   └─► SV4 ─┴─► SV5 ─► SV6 ─► SV7 ─► SV8 ─┐
N0 ─► N1 ─► N2 ─► N3 ───────────────────────────────────────┤
UP1 ─► UP2 ─► SK1 ──────────────────────────────────────────┴─► RV
```

关键路径是 SV0 → SV1 → SV2 → SV3/SV4 → SV5 → SV6 → SV7 → SV8；N 系列与 UP 系列与它并行，只在 SV6 与 N2、UP2 同时改动
`src/cli.cpp` 与 `apps/door` 附近时按检查点顺序合并。

```
RM1 ──────────────────────────────────────┐
LX1 ─► LX2 ─► LX3 ─► LX4 ─► LX5 ─► LX6 ─► LX7 ─► LX8 ─► RV
```

RM1 与 LX 系列并行，在 LX6 汇合（`remove::plan`）。LX4 搬动前端的源文件，所以它单独一次 CI，且不与 N2 的入口改动同一个检查点；N2 在 LX4 之后重做 `src` 的入口，
`src/` 与 `apps/door` 的分工（door 做 shim、okrun 与宿主门，`src/` 是完整命令行）到那时才定型。

### 检查点与合入

- 每个检查点一次 CI，在阶段末推送：阶段一 SV0 到 SV2；阶段二 SV3、SV4；阶段三 SV5 到 SV7（base、xlings、luban 三个仓库互相对候选通过）；
  阶段四 N0 到 N3（N1、N2、N3 各一次）；阶段五 UP1、UP2、SK1；阶段六 RM1；阶段七 LX1 到 LX3（模块名不变的搬移）；阶段八 LX4（拆包，单独一次；二进制的路径不变）；阶段九 LX5、LX6；阶段十 LX7、LX8。
- 合入规则不变：base、openlifa、luban 为 B 类（CI 通过、一次综合 review、合入 main，使用方按 `git` 加 `rev` 依赖）；xlings #768 不合入，
  达到合入标准（D85）：本补充的 D91 到 D99 完成、台账无 planned 豁免、综合 review 无未处理的发现、PR 说明写明合入时的前提（luban 已可安装）。
- 每个任务完成时，本节的"状态"表更新；开始实施前所有任务为"未开始"。

### 任务的状态

状态在 2026-12-14 记录；"完成"指代码、测试与文档都在分支上且本地与 CI 的相应用例通过，"部分"列出已做与未做。

| 编号 | 状态 | 说明 |
|---|---|---|
| SV0 | 完成 | 术语表在 `AGENTS.md`、`docs/91-architecture`（en、zh）；`tools/lint_no_owner_names.sh` 通过，功能代码不出现 luban 的程序名 |
| SV1 | 完成 | opensubos 规范：术语、接口 B 为扩展点、`ContentPort` 与 `scope_restore` 能力（openlifa PR） |
| SV2 | 部分 | base 已有 `luban.subos.service.{content,lock,present,root}`：`Scope`、`ContentPort{restore}`、实例锁（`.instance.lock`、持有者 `.instance.holder`）、进程内呈现、代与回滚、启动、自检；5 个用例。未做：`ContentPort` 的其余操作（安装、移除、选择、列出、内容表、模板计划、域的生产与检查、载体 home 的写入），两个实现的一致性套件 |
| SV3、SV4 | 未做 | 动词仍在 xlings 的 `libxlings/src/core/subos`（约 13 000 行，依赖 xim 与 xvm 的内部）。移入服务要先有 `ContentPort` 的其余操作，再按生命周期、策略、运行三组各搬一次，每次一轮三个系统的 CI；一次搬完的回退范围不可控 |
| SV5 | 部分 | `overlay` 呈现器在进程内（`present_root`），`rootfs` 种类的回滚、启动、自检在 base；导出、历史、`requires` 仍随 SV3 的动词。ok 映像的 `luban.platform:machine_etc` 经宿主门把锚定目录操作交给原生入口（base `b7ce0de`、`506db71`、`7c3384b`、`c7b3ece`、`15b0974`：门进程持有锚定目录句柄，映像转发打开、创建、链接、读、写与追加；`read_only_mount` 读挂载表；只有可执行属性、没有模式字的卷上，过滤根视图、库缓存暂存、载体写入与原子写不再因 `chmod` 失败，beneath 复制（钩子载荷发布）与钩子影子副本（`refresh_payload`，xlings 经 `luban.platform::copy_tree`）从源保留可执行属性；映像的钩子工作进程经其描述符捕获配方输出；载体机器镜像带入主机的 CA 信任根，使镜像内的 HTTPS 在安装 ca-certificates 前可用；net=proxy 钩子工作进程的网关经 openkal 通道把接入连接作为流句柄交给宿主机，并由 `mcpplibs.os` 的回环监听器提供监听，映像与原生同样可用）；Windows 的原生入口没有锚定机器目录，由原生 xlings 呈现，相关用例标 `gap:okb-machine-etc` |
| SV6 | 部分 | 已做：能力 `scope_restore`、进程内呈现、名字耦合清理（拥有者命令一张表、旧归档与 stage-0 的名字在 `compat/companions`）、`lint_no_owner_names` 启用、`update` 与 sheet。未做：退役 `subos_command` 与四个管道命令（`__owner-run`、`__restore`、`__export-home`、`__domain-check`）、取消 `subos new --owner` |
| SV7 | 部分 | luban 已用 base 的根服务与 `XlingsContent`（经接口 A 的 `scope_restore`），删除 `luban __present`，台账与测试迁移。未做：`Port` 改为服务加完整的 `ContentPort`（随 SV3） |
| SV8 | 部分 | 本地与 CI 已验证：呈现、实例锁、拥有者文件、`Layering`、`Root*`、`Presenter` 用例；未验证：V50、V51、V53、V55（依赖 SV3 到 SV5 的未做部分）；V52 的决定是新 xlings 对旧 luban 的 `new --rootfs`、`rollback`、`export` 拒绝并写出命令，先发布 luban |
| N0 | 部分 | V42 在 Linux 通过（`.incbin` 在 mcpp 的 `.s` 单元里可用）；macOS 与 Windows 只能在 CI 里验证。V45：发布的原生入口 `--version` 1.78 ms，经 okrun 进入 okb 镜像 6.96 ms，okrun 自身 6.4 ms。V43、V44、V47 未测 |
| N1、N2、N3 | 完成（Linux 本地已验证，其余系统随 CI 核对） | N1 记录模块与写者、过期回退与映像重写；缺失记录只重建工作区路由过的名字，环境中的既有 shim 不再被删；N2 `apps/door` 三角色入口、宿主门 `__door`、okb 包启动器与 Windows `bin/xlings.exe` 使用包内入口；N3 carried 容器、`.incbin` 单元、`build_single_file.py`、首次运行引导 store 与 home。发布提供单文件归档与跨平台 okb 两种形态（§5.10）。单元 `test_entry_record`、台账 `ENTRY-RECORD`；Linux 本地验证记录快路径、过期回退、冷 home 首次运行（0.36 s）、环境 shim 保留、单文件映像呈现根与无 okrun 的 okb 启动器；性能用例的隔离 home 先引导 store 映像再计时，预算量度派发而非 carried 容器装载。其余平台的单文件构建、签名段与 `OKB-UPGRADE` 待 CI 与草稿发布核对 |
| UP1、UP2 | 完成 | 先问发布者的指针，快照不是这里的才下载；`SyncReport`；一行一个索引的总结；`--index-ttl`；`index_synced` 事件；测试与台账 `UPDATE-QUIET-DEFAULT`、`INDEX-CONDITIONAL`、`INDEX-TTL` |
| SK1 | 完成 | sheet 补全（`[bindings]`、`doctor` 两项检查、`(follow)`、`subos new/use/config/start` 各自一张、其余选项），cmdline 0.6.0 的 `options_named`（mcpplibs/cmdline#23，已发布并进 mcpp-index）；xlings 已固定 0.6.0 并启用，允许清单为空；base 的 `climodel` 随之固定 0.6.0 |
| RM1 | 完成 | `remove`、`--older-than`、`--unused` 认 bound 边：`removal_check` 读版本图；`plan_removal` 与 `apply_removal` 两段；`--force` 仍可越过；旧用例的契约按 D103 改写；台账 `XVGRAPH-REMOVE-BOUND`、`XIM-REMOVE-UNUSED`；e2e 312 例通过 |
| LX1 到 LX3 | 完成 | `modules/runtime`；`palette`、`glyph`、`console`、`uimode`（模块名 `xlings.ui.*`）、渲染与 agent 文本渲染在 `modules/ui`；`info_panel` 的提示取参数；单元与 e2e 全部通过 |
| LX4 | 完成 | 库包 `libxlings/`、二进制在根包 `src/`（D112）；二进制路径不变；单元 1747 例通过；`lint_layer_deps` 新增两条规则；目录互换后 `lint`、契约脚本与 `tests/libxlings` 通过 |
| LX5 | 完成 | `events`、`version`、`package`、`home`、`layout`、`index`、`resolve`；`[modules] exports` 与 `strict`；`lint_public_api` 与清单（149 项）；一进程一个 home 与 `home_busy`；空环境名取 home 记录的当前环境，不读进程的环境变量与工作目录 |
| LX6 | 部分 | `install`、`installed`、`versions`、`remove` 完成；`store`、`network`、`environment` 与项目作用域保留；二进制命令仍直接调用核心（清单里 149 项），`Action` 的结构化形式未做 |
| LX7 | 完成 | `tests/libxlings`：契约与布局的纯用例、`no_home`、一个使用者的完整流程（打开、查找、解析、规划、应用、列出、切换、规划删除、应用、`home_busy`）；覆盖矩阵（§5.16）里 `store`、`network`、`environment` 三组不在第一级 |
| LX8 | 完成 | `docs/specs/libxlings.md`（说明）、`docs/generated/libxlings-interface.md`（由导出单元生成，`tools/gen_libxlings_interface.py`，`test_libxlings_docs` 检查）、`91-architecture`（en、zh）、`AGENTS.md`、`test_version_consistency` 覆盖 `libxlings/mcpp.toml` |
| HD1 | 未开始 | D111；ISO C 的 65 行在 base 的 23 个文件里，每个文件同时含系统头 |
| RV | 进行中 | 综合 review 与 PR 说明 |

## 附录 A：多角度检查

| 角度 | 检查 | 结论 |
|---|---|---|
| 架构 | 依赖只向下；服务的两个前端不互相认识；包操作只经 `ContentPort`；扩展点由 xlings 定义且无实现也能工作 | 成立（原则 2、5） |
| 稳定性 | 呈现失败保留上一代；写动词取实例锁；两个 `ContentPort` 实现过同一套件；拒绝信息带可运行的下一步 | 成立，待 V51、V53 |
| 可维护 | 一个动词一份实现；服务按职责拆分、每个文件小于 2,000 行；名字耦合由 lint 守住 | 成立 |
| 简洁 | 接口 B 不再是主路径；不再有 `subos_command`、四个管道命令与 `--owner`；一份内容表契约只在同一二进制内 | 成立 |
| 用户体验 | 两个入口对同一实例行为一致；根里的 `xlings install` 不依赖 luban 在场；`update` 默认一屏、无新内容时秒级 | 成立，待 V54、V57 |
| 兼容 | 不升 `layout`；`schema` 保持 1；旧 luban 被明确拒绝而不是被静默支持；旧机器的启动入口在 `compat/` 内保留到 2027.4 | 成立，待 V52 |
| 跨平台 | 根与机器只在 Linux（含 WSL 载体）；服务的其余动词与 kit 的后端按系统选择，没有预处理器分支 | 成立 |
| 一致性 | 术语表与规范、AGENTS.md、docs 同步；D82、D89、接口 B 的修订在本文与规范里写明 | 成立 |
| 无感升级 | 新 luban 对旧 xlings 给出升级命令；旧 luban 对新 xlings 给出更新命令；发布顺序固定 | 成立，待 V52 |
| 测试覆盖 | 每条决定有需求与用例：`SUBOS-SERVICE-ONE-IMPL`、`DEP-DOWNWARD`、`PRESENT-IN-PROCESS`、`INSTANCE-LOCK`、`PORT-CONTENT-EQ`、`INDEX-CONDITIONAL`、`INDEX-TTL`、`UPDATE-QUIET-DEFAULT`、`SKILL-OPTIONS-NAMED` | 成立 |
| 发布 | luban 先于 xlings 合入与发布；R1 的版本号发布前再核对；`channel=draft` 重跑 | 成立 |
| 库面（D104 到 D110） | 公开面小、由导出清单声明、有 lint；二进制没有私有通路；规划与应用分开，库不打印不提问不退出；错误复用 base 的一个对象；两个使用者各有一个真实的测试 | 成立，待 V59 到 V63 |
| 删除（D103） | 一条规则在 `removal_check`，三条命令共用；"读不出来"停下；`--force` 之后由 `self doctor` 报告依赖方 | 成立，待 V58 |

### 自检发现与处理

| 发现 | 处理 |
|---|---|
| D95 的"`xlings subos` 对 `rootfs` 只读"与 D82 的"`xlings subos` 给出转到 luban 的提示"表述不同 | 写成同一张操作表的两列；只读类动词保留，其余按表拒绝并给出命令；D82 的这一句由本文替换 |
| 接口 A 的 `subos_command` 退役，使用方不止 luban 时会破坏它们 | V55 退役前核对；不成立时保留为类型化能力的别名并给出移除版本 |
| `store_closure` 属内容还是属根 | 判为内容：它回答作用域的包需要哪些 store 目录；写进 §5.2 的去向表 |
| `__domain-check` 在 main 上已发布 | 由服务调用 `ContentPort.domain_check` 取代；发布说明里列出，不保留兼容实现（D99） |
| 术语表可能与已发布文档的措辞冲突 | SV0 同时更新 `docs/` 与 `docs/zh/` 的架构章，`tools/lint_privacy.sh` 与现有 lint 复核 |
| 本轮范围大，PR #768 更难评审 | 每个检查点单独推送、单独 CI；PR 说明按检查点列出台账与测试的变化 |
| 按 mcpp 的端口设计公开面，会把 mcpp 的策略与布局的偶然性写进契约 | 公开面按原则 8 到 11 设计；端口只作覆盖矩阵，矩阵里 mcpp 自己的策略列为"留在 mcpp"（§5.16） |
| 核心有进程级单例，而公开面声称显式作用域 | 公开面写明"一进程一个活动 home"，第二个不同路径的 home 被拒绝（V63）；去掉单例是内部重构，不改公开面 |
| `ui` 搬到 `modules/ui` 后不能 import 核心的 `owner_commands` | 补救行是核心产生的数据，渲染只渲染收到的数据（§5.15） |
| 普通 `remove` 变严改变既有契约 `XIM-REMOVE-GUARD-VERSION` | D103 记录该变化，用例与台账同步改写；`--force` 保留强删 |
| 拆包后 `mcpp build` 与二进制的路径变化 | 不变：根包仍是二进制；库是成员，由根依赖（D104）。根为库、二进制为成员的做法要改约 32 处路径与 mtest 的划分，已列为不取 |
| 公开面第一组之外的命令仍经内部路径 | 列在只减不增的清单里（D105），随 D91 的动词移入 base 迁出；清单里的每一项有名字 |
| bound 边判定要读 store 里所有载荷的记录 | 版本图的读取是小文件的扫描；`remove --unused` 纳入 `HomePerf` 的预算（§5.13） |
