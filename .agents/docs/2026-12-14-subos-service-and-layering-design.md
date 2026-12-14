# SubOS 服务与分层：Luban OS 的地基、xlings 与 luban 命令的边界，以及本轮的其余项（补充六）

- 日期：2026-12-14。状态：D90 到 D92 已定；D93 到 D102 待 review；验证项 V50 到 V56 见 §6，实施计划与任务依赖在 §7。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充六**。修订收敛方案 `2026-12-13-ecosystem-convergence-design.md`
  的 D82（环境的边界）并细化 D89；修订 opensubos 规范 §6.2 的接口 B；把补充五 `2026-12-14-version-graph-and-native-entry-design.md`
  的 N1 到 N3 由"延后"改为本轮实施（D100）。其余章节不变。
- 范围：base 的 SubOS 子系统（新增服务层）、xlings 的 `subos` 命令与接口 A、luban 命令对 xlings 的使用、opensubos 规范、
  `xlings update` 的触发与输出、`--agent-skill-doc` 的覆盖。不含 hal、xdesk 与桌面。
- 依据：xlings eco/split 在 790001db 的代码（`src/core/subos`、`src/core/view`、`src/cli/spec.cpp`、`src/interface.cppm`）；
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

## 2. 事实

| 项 | 现状（eco/split，2026-12-14） |
|---|---|
| base 的 `subos` | 约 13k 行：carrier 1.1k、host 0.3k、image 1.0k、kit 1.8k、root 3.9k、sandbox 2.2k、session 2.75k，另有顶层的实例模型、策略与角色表 |
| xlings 的 `src/core/subos` | 12.4k 行：动词编排约 6.4k（`cmd` 1,858、`create` 937、`configure` 685、`run` 469、`sandbox` 1,640、`cmd_remove` 249、`audit` 448、`offline`、`ports`），根 2.4k，域 1.7k，载体 0.6k |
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

## 3. 原则

1. **所有权决定住处，前端不拥有子系统。** 一个概念的模型、机制与用例（动词）在同一个子系统里；命令行只是它的前端。
2. **依赖只向下。** luban → xlings → base，luban → base。向上只允许一个由下层定义、没有实现也能工作的扩展点。
3. **一个概念一个拥有者、一份实现。** 同一个动词不能在两个前端各写一遍。
4. **核心返回结构化结果，前端渲染。** 提问经 `Asker`，事件经 `Sink`。
5. **包操作经端口。** 地基不认识包管理器，包管理器不认识系统；两者之间只有一个端口。
6. **按声明，不按名字。** xlings 的功能代码不出现 luban 的程序名。
7. **做彻底，不留过渡。** 不为旧程序保留重新实现的动词；拒绝时给出精确的下一步。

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
| D98 | **名字耦合归零。** xlings 的功能代码不出现 luban 程序名，提示文字取自拥有者文件的 `owner` 键与一张集中表；为旧机器保留的 `xlings-init` 交接与 `boot-stage0` 迁入 `src/compat` 并标记；`tools/lint_no_owner_names.sh` 检查，允许名单只有诊断码表与 `compat/`（§5.7） | 只改功能代码、保留提示里的名字：下一次改名又要全仓库查找 | 建议 |
| D99 | **旧 luban 与新 xlings。** 为旧 luban 不保留任何动词的兼容实现。旧 luban 调到被移走的动词时，xlings 按操作表拒绝，动作行写出可直接运行的更新命令；luban 先发布，xlings 随后发布（§5.9） | 为旧 luban 保留 `--rootfs`、`rollback`、`export`：把这一轮删掉的根逻辑搬回 xlings，与 D91 相反 | 建议 |
| D100 | **N1 到 N3 本轮实施。** 先做 V42 到 V45 的可行性验证；顺序 N1 → N2 → N3，各自一个检查点；入口只链接 base 的平台层、libokrun 与一个读记录的模块，单文件只带 xlings（§5.10） | 继续延后：okb 发布物保持目录形态，Windows 的 ok 线保留三个排除用例 | 建议 |
| D101 | **`xlings update`：条件拉取、持久的检查时间与输出收敛。** 取指针后比较本客户端会选的快照与本地标记，一致则不下载、不重建；`update <pkg>` 在 TTL（默认 10 分钟，可配置）内不重复同步；默认输出是节点行加总结，步骤归 `-v`（§5.11） | 只改输出：每次仍整包下载；对全部命令加 TTL：裸 `update` 失去"现在就检查"的含义 | 建议 |
| D102 | **skill sheet 的覆盖有测试。** 通用的检查（每个选项出现在所属 sheet，或在带理由的允许清单里）作为 `mcpplibs.cmdline` 的 `agent_skills::check` 的选项做在上游；xlings 的允许清单初始装入现有缺口，之后新增的选项必须入 sheet；补齐本轮的缺口（§5.12） | 在 xlings 里自写一份检查：通用能力的第二份实现 | 建议 |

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
agent 与 GUI，实现改为调用服务；退役前核对 `apps/gui` 与 agent 的使用（V55）。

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
| `main.cpp` 的 `xlings-init` → `luban-init` | 迁入 `src/compat`，保留 `COMPAT(2026.10.13 -> drop in 2027.4)`；旧机器的 `init=<home>/boot/xlings-init` 在到期前仍能启动 |
| `xself/upgrade.cpp` 的 `boot-stage0` | 迁入 `src/compat`，补标记，到期同上 |
| 17 处提示文字 | 提示的命令取自拥有者文件的 `owner` 键与 `diag_codes` 里的一张集中表；功能代码里没有 `"luban …"` 字面量 |
| `tools/lint_no_owner_names.sh` | 在 xlings 的 `src`、`modules`、`apps` 里查找 luban 的程序名；允许名单：`diag_codes.cpp` 的提示表、`src/compat` |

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
  ✓ xlings  2026.12.14.1 is the latest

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

## 6. 验证项

| 编号 | 要回答的问题 | 方法 | 不成立时 |
|---|---|---|---|
| V50 | 动词移入服务之后，isolation 与沙箱的用例无回归 | 同一批用例在 base 的服务层（假的 `ContentPort`）与 xlings 的 e2e 各跑一遍；isolation 台账 21 条、requirements 台账不降 | 逐文件回退该文件的搬动，查原因 |
| V51 | 两个 `ContentPort` 实现语义一致 | 一致性套件对进程内与接口 A 两个实现各跑一次 | 以套件为准修正实现；不放宽套件 |
| V52 | 旧 luban（2026.12.5.2）对新 xlings 的拒绝能被用户读懂；安装新 luban 包后，旧 `bin/luban` 被取代 | 在已发布版建的 home 上换新 xlings，运行旧 luban 的 `new`、`rollback`、`export`，再 `xlings install luban` | 拒绝信息改写成单独成立；取代步骤放进 luban 包的钩子 |
| V53 | 两个前端同时写同一个实例时锁的行为 | 并发的 `use` 与 `restore`、两个同名 `create` | 缩小锁的范围；仍无法排除时，写动词串行化 |
| V54 | 条件拉取的比较键在路由、pin、镜像切换下不误判 | 切换 `index use`、镜像、固定旧快照后各跑 `update`；对比下载量 | 把误判的因素加入比较键 |
| V55 | 退役 `subos_command` 不影响 `apps/gui` 与 agent | 核对接口 A 的使用方与 agent sheet | 保留 `subos_command` 作为类型化能力的别名，给出移除版本 |
| V56 | skill 的选项检查在带 `-g` 简写与别名的选项上没有误报 | 对现有 168 个选项运行，复核每个误报 | 检查改按选项的全部写法匹配 |
| V57 | `update` 的 TTL 默认值 | 观察 `update <pkg>` 的实际间隔分布；刚发布的版本在 10 分钟内的可见性 | 默认值改为 5 分钟或 60 分钟 |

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

### 检查点与合入

- 每个检查点一次 CI，在阶段末推送：阶段一 SV0 到 SV2；阶段二 SV3、SV4；阶段三 SV5 到 SV7（base、xlings、luban 三个仓库互相对候选通过）；
  阶段四 N0 到 N3（N1、N2、N3 各一次）；阶段五 UP1、UP2、SK1。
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
| SV3、SV4 | 未做 | 动词仍在 xlings 的 `src/core/subos`（约 13 000 行，依赖 xim 与 xvm 的内部）。移入服务要先有 `ContentPort` 的其余操作，再按生命周期、策略、运行三组各搬一次，每次一轮三个系统的 CI；一次搬完的回退范围不可控 |
| SV5 | 部分 | `overlay` 呈现器在进程内（`present_root`），`rootfs` 种类的回滚、启动、自检在 base；导出、历史、`requires` 仍随 SV3 的动词。ok 映像里 `luban.platform:machine_etc` 没有锚定的描述符（`machine_etc_none`），进程内呈现 `rootfs` 在映像中拒绝并说明原因，由原生 xlings 呈现；用例标 `gap:okb-machine-etc`，待 openkal 的目录句柄上实现锚定写入 |
| SV6 | 部分 | 已做：能力 `scope_restore`、进程内呈现、名字耦合清理（拥有者命令一张表、旧归档与 stage-0 的名字在 `compat/companions`）、`lint_no_owner_names` 启用、`update` 与 sheet。未做：退役 `subos_command` 与四个管道命令（`__owner-run`、`__restore`、`__export-home`、`__domain-check`）、取消 `subos new --owner` |
| SV7 | 部分 | luban 已用 base 的根服务与 `XlingsContent`（经接口 A 的 `scope_restore`），删除 `luban __present`，台账与测试迁移。未做：`Port` 改为服务加完整的 `ContentPort`（随 SV3） |
| SV8 | 部分 | 本地与 CI 已验证：呈现、实例锁、拥有者文件、`Layering`、`Root*`、`Presenter` 用例；未验证：V50、V51、V53、V55（依赖 SV3 到 SV5 的未做部分）；V52 的决定是新 xlings 对旧 luban 的 `new --rootfs`、`rollback`、`export` 拒绝并写出命令，先发布 luban |
| N0 | 部分 | V42 在 Linux 通过（`.incbin` 在 mcpp 的 `.s` 单元里可用）；macOS 与 Windows 只能在 CI 里验证。V45：发布的原生入口 `--version` 1.78 ms，经 okrun 进入 okb 镜像 6.96 ms，okrun 自身 6.4 ms。V43、V44、V47 未测 |
| N1、N2、N3 | 未做 | 入口的拆分与单文件分发改变安装与升级的形态，`shim_dispatch` 约 690 行要逐项等价，需要四个系统的候选安装冒烟，且依赖 V43、V44、V47 的结果；此轮的 release 仍是各系统的归档加 okb 包，`channel=draft` 已验证 |
| UP1、UP2 | 完成 | 先问发布者的指针，快照不是这里的才下载；`SyncReport`；一行一个索引的总结；`--index-ttl`；`index_synced` 事件；测试与台账 `UPDATE-QUIET-DEFAULT`、`INDEX-CONDITIONAL`、`INDEX-TTL` |
| SK1 | 完成 | sheet 补全（`[bindings]`、`doctor` 两项检查、`(follow)`、`subos new/use/config/start` 各自一张、其余选项），cmdline 0.6.0 的 `options_named`（mcpplibs/cmdline#23）；xlings 在 0.6.0 发布后固定版本并启用，允许清单为空 |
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

### 自检发现与处理

| 发现 | 处理 |
|---|---|
| D95 的"`xlings subos` 对 `rootfs` 只读"与 D82 的"`xlings subos` 给出转到 luban 的提示"表述不同 | 写成同一张操作表的两列；只读类动词保留，其余按表拒绝并给出命令；D82 的这一句由本文替换 |
| 接口 A 的 `subos_command` 退役，使用方不止 luban 时会破坏它们 | V55 退役前核对；不成立时保留为类型化能力的别名并给出移除版本 |
| `store_closure` 属内容还是属根 | 判为内容：它回答作用域的包需要哪些 store 目录；写进 §5.2 的去向表 |
| `__domain-check` 在 main 上已发布 | 由服务调用 `ContentPort.domain_check` 取代；发布说明里列出，不保留兼容实现（D99） |
| 术语表可能与已发布文档的措辞冲突 | SV0 同时更新 `docs/` 与 `docs/zh/` 的架构章，`tools/lint_privacy.sh` 与现有 lint 复核 |
| 本轮范围大，PR #768 更难评审 | 每个检查点单独推送、单独 CI；PR 说明按检查点列出台账与测试的变化 |
