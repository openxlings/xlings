# 宿主之门：协议族、客户端 kit 与提供者（M4 / X2b）

| 项 | 值 |
|---|---|
| 状态 | 实施中：D1–D4、D6 完成；D5（镜像的门程序位置随 X5a 的入口）、D7（宿主登记）待做 |
| 上位设计 | `2026-12-11-ecosystem-reference-architecture-design.md` 第 6 节（D40）、第 10.2 节（M4）；`2026-12-11-ecosystem-unified-design.md` §9.3 |
| 取代 | `xlings.subos.elevation`（提权的唯一入口）、`xlings.subos.tools`（外部程序的唯一表）、`xlings.platform:os` 里"宿主之门的"一组声明（身份、所有者、用户数据库） |

## 1. 问题

xlings 今天向宿主系统要的东西分散在三处：`subos.elevation` 以管理员身份运行命令并记日志；`subos.tools` 解析外部
程序；`platform:os` 声明身份、所有者、用户的 home，由每个目标一个宿主单元定义。镜像（`<arch>-openkal`）里这些都
不存在：openkal 不定义身份、所有者与提权（SPEC 12.2），镜像的宿主单元回答"不知道"或 126。于是同一个产品在镜像
里少了一组能力，且少在哪里只能从各处的返回值推断。

## 2. 模型

宿主之门是一个**协议族**：一组动词，一个客户端，若干提供者。调用方只见客户端；客户端经一个传输到达提供者。

```
调用方（installer、root、self install、doctor ...）
        │  hostdoor::Client（kit，不导入 xlings.*）
        ├─ 进程内传输 ── 本机的提供者（xlings 本机构建：动词就是函数调用）
        └─ 通道传输 ──── `xlings __door`（原生程序，镜像经 spawn_options::input_channel 启动它）
```

- **动词按能力声明。** 提供者回答 `hello`：每个动词是"可用"，或"不可用"及理由。没有提供者的地方（镜像找不到原生
  程序）客户端回答同一种"不可用"，理由写明。调用方对"不可用"走各自已有的可移植路径或给出出路，不再按目标判断。
- **不提升权限，不常驻，没有可连接的端点**（主设计 §9.3）：门以调用者的身份运行；"提权启动"是向人或系统的提权
  工具请求；门随请求它的程序启动、随通道关闭结束；通道是一对端点，不按名字监听。
- **一条消息一个请求或回答。** 请求与回答是 JSON 对象（字节部分），需要句柄的动词把句柄作为消息的附带（openkal
  通道的 `streams`）：提权时人的终端（标准输入、输出、错误三个流）。

## 3. 动词（xlings 一侧）

| 动词 | 请求 | 回答 | 取代 |
|---|---|---|---|
| `hello` | 客户端的协议版本 | 协议版本、每个动词的可用性与理由 | — |
| `identity` | — | `user`、`uid`、`gid`、`admin`（是否管理员身份）、`home` | `platform_impl::is_root` |
| `home_of` | `user` | `home` 或不存在 | `home_for_user_` |
| `owner` | `path` | `uid`、`gid` 或不可读 | `owner_uid` |
| `own` | `path`、`uid`、`gid`、`tree`（是否整棵） | 成功，或第一个失败的路径与原因 | `lchown_path_`、`chown_tree` |
| `writable` | `path` | 是否可写（有效身份） | `can_write` |
| `can_ask` | — | 提权的询问能否到达一个人：标准输入是终端且在它的前台（agent 模式等策略由调用者在 `elevate` 的 `ask` 里给出） | `elevation::can_ask` |
| `elevate` | `argv`、`purpose`、`log`（记录写到哪个文件）、`ask`（调用者是否允许问人）；附带三个流 | 退出码；没人能问且不需要询问的权限也没有时为 77，未运行 | `elevation::run` |
| `end_program` | `id`、`grace_ms` | 是否已结束：先请求结束，过了宽限再强制（不是本程序启动的程序，如旧版留下的会话守护进程；Windows 直接结束） | `send_signal` 给任意进程号 |
| `devices` | `kind`（今天只有 `gpu`） | 这台机器上这一类设备的节点与旁边的视图（`gpu`：NVIDIA 的控制、UVM、modeset 节点与每块 GPU 一个，`/dev/dri`，WSL 的 `/dev/dxg`；视图 `/sys` 只读）；没有就是空表。只有以绑定节点给设备的系统（Linux）回答，其他系统说明理由（分层设计 H2） | `xlings.subos.gpu` 自己探测设备节点 |
| `restart_user_space` | — | 机器的 init 被请求把用户空间交给下一个条目（busybox init 的重启动作）；只有 Linux 的 init 回答 | `send_signal(1, sig::quit)` |
| `tool` | `name`、`home` | 候选列表（路径、来源 `root-owned` / `payload` / `runtimedir` / `host`），或未知 | `tools::candidates`、`tools::first` |
| `tool_hint` | `name` | 获得它的一句话（T0 的系统部分，或 `xlings install <pkg>`） | `tools::how_to_get`、`install_hint` |

规则不变：外部程序只来自一张表（T0、T1、T2）；管理员权限只经 `elevate` 一处并写 `<home>/logs/elevation.ndjson`；
没人能回答的地方从不询问（`can_ask` 为假时 `elevate` 只用不需要询问的权限，否则不运行并回答 77）。

Luban 的提供者（`luban-init`）在这组之上加命名空间、挂载、Landlock、设备授予、虚拟机（主设计 §9.3 的表），由同一
客户端以同一协议到达；那些动词不在本文的实施范围。

## 4. 组成

| 部分 | 位置 | 导入 |
|---|---|---|
| 协议：请求、回答、动词表、`hello`、编码 | `base/kits/hostdoor`（模块 `luban.hostdoor`） | 标准库、nlohmann.json（mcpp-index） |
| 客户端与传输（进程内、通道、为它启动的门、不可达） | 同上 | 上一项、`mcpplibs.os`（通道、启动） |
| 提供者的骨架：按动词分派、未提供的动词回答"不可用" | 同上 | 同上 |
| 宿主系统上的提供者：身份、所有者、用户数据库、可写、能否问人、提权 | `base/kits/hostdoor-host`（模块 `luban.hostdoor.host`），每个系统一个单元，由清单选择 | kit、`mcpplibs.os` |
| 环境的动词：外部程序的表（`tool`、`tool_hint`） | SubOS 的 kit（X3d 之后 `base/kits/subos`）；之前由 xlings 的 `modules/subos` 登记到提供者上 | kit |
| xlings 的客户端：构造、登记环境的动词、"能不能问人"的策略 | `modules/subos`（`xlings.subos.door`） | 以上 |
| 门的程序 | `xlings __door`；Luban 的是 `luban-init` 的同一组动词加它自己的 | 以上 |

按 Luban OS 划分（参考架构 §6.3，D42）：宿主之门是 Luban OS 的一个协议族，它的 kit 与宿主上的提供者在 base，
xlings 只是使用者。身份、所有者、用户数据库与提权的系统调用随提供者离开 `modules/platform`（`platform:os` 里标着
"宿主之门的"那一组声明），提供者的单元是 base 在这一边界上持有系统调用的地方。

kit 不导入 `xlings.*` 与 `luban.*`（`tools/lint_layer_deps.sh`）。`platform:os` 里身份、所有者、用户数据库的声明随
迁移改为只被 `xlings.subos.door` 使用（lint），之后成为它的私有单元。

## 5. 镜像

镜像里的客户端用通道传输：启动 `xlings __door`，把通道的一端放在它的标准输入。原生程序的位置由入口给出（X5a：
入口知道自己的原生程序在哪）；入口之前，镜像的客户端读 `XLINGS_DOOR`（原生程序的路径），没有时每个动词回答
"不可用：没有宿主之门的程序"，与今天镜像里的结果相同而理由写明。门的通道关闭即结束。

## 6. 决定

| 编号 | 决定 | 状态 |
|---|---|---|
| HD1 | 动词与回答按第 3 节；"不可用"总带理由 | 采纳 |
| HD2 | 本机构建走进程内传输，镜像走通道传输；两者经同一个客户端接口，测试对两个传输跑同一组用例 | 采纳 |
| HD3 | 一条消息一个请求，JSON 对象；提权的终端作为三个流附带 | 采纳 |
| HD4 | 门的程序是 `xlings __door`；Luban 的是 `luban-init` 的同名动词 | 采纳 |
| HD5 | 迁移完成后，身份、所有者、提权、外部程序只经客户端（lint 检查 `platform_impl::is_root` 等只在 `xlings.subos.door` 中出现） | 采纳 |
| HD6 | 宿主登记（shell 配置、PATH）作为动词随 `self install` 的迁移加入，不在第一段 | 采纳 |
| HD7 | 宿主上的提供者是 `base/kits/hostdoor-host`，动词的系统单元从 `modules/platform` 移入；外部程序的表是环境登记的动词；"能不能问人"由调用者给出（`ask`），提供者只回答终端的事实 | 采纳 |

## 7. 计划与任务依赖

| 任务 | 内容 | 依赖 | 完成标准 |
|---|---|---|---|
| D1 | kit：协议、编码、客户端、进程内传输、提供者骨架；单元测试（编码往返、未知动词、不可用的理由） | — | 测试通过 |
| D2 | 宿主上的提供者 `base/kits/hostdoor-host`：身份、所有者、用户数据库、可写、能否问人、提权，系统单元搬自 `platform:os`；xlings 的客户端 `xlings.subos.door` 登记 `tool` 并给出 `ask` | D1 | 提供者的用例在三个系统上通过；原有的 elevation / tools 测试改经客户端仍然通过 |
| D3 | 调用方迁移：elevation 的 4 处、tools 的 14 处、身份与所有者的各处改用客户端；删去 `xlings.subos.elevation` 与 `xlings.subos.tools` | D2 | 构建通过；lint（HD5）加入并通过 |
| D4 | 通道传输与 `xlings __door`；测试：一个子进程作门，同一组用例经通道再跑一遍 | D1、D2 | 两个传输的用例都通过（Linux、macOS、Windows） |
| D5 | 镜像的客户端：`XLINGS_DOOR` 与"不可用"的理由；镜像的宿主单元里对应的"不知道"删去 | D4 | 镜像构建通过 |
| D6 | 文档：AGENTS.md 的规则（"一张表、一处提权"改为经宿主之门）、`docs/` 的架构说明；条款 `HOSTDOOR-*` 由用例的 `clause` 说明并进 mtest 的 ledger（D43） | D3 | 文档测试与 lint 通过 |
| D7 | 宿主登记的动词（HD6） | D3 | `self install` 经它 |

D1–D6 是 M4 的一段，结束时推送一次、CI 一次（第 10.3 节）。

**状态（2026-12-12）。** D1：`base/kits/hostdoor`（`luban.hostdoor`），用例覆盖编码、`hello`、不可用的理由、进程内与
通道两种传输。D2：`base/kits/hostdoor-host`（`luban.hostdoor.host`），POSIX、Windows 与镜像的单元；`elevate` 在调用者
不许问人或没人能问且没有不需询问的权限时不运行并记录。D3：`xlings.subos.elevation` 删去，提权、身份、所有者与外部
程序的调用方改经 `xlings.subos.door`；`run_elevated`、`is_elevated`、`elevation_needs_no_question` 离开
`modules/platform`。D4：`xlings __door`，用例经通道启动它，得到与进程内相同的回答。D6：AGENTS.md 的规则。
`self install` 的 sudo 调用者（home 与归还所有权）随 D7 的宿主登记移动；Luban 机器里客体的所有权由 `luban-init` 承担。

