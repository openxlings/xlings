# Agent 与机器接口

[English](../50-agents-and-machine-interface.md) | **简体中文**

两条相互独立的轴：**谁在读**输出（人还是 agent），以及**怎么呈现**（文本、`--json`、NDJSON 接口）。
受众是声明出来的，从不猜测。

## Agent 模式

```bash
export XLINGS_AGENT_MODE=1     # or --agent on any command; 0 turns it off
```

agent 模式下命令**从不等待输入**。它回答不了的问题变成结构化错误，列出候选项和能回答它的确切参数，命令以退出码 2 结束。
输出是纯文本（无颜色、无动画）。

```bash
xlings subos remove work --agent     # exit 2: a deletion needs -y, said in the error
xlings subos remove work --agent -y  # the user asked for it: deleted
```

agent 模式下，错误的第一行写出它的代码（`[error] xim.subos_absent: no subos named 'work'`），其下缩进的各行先是事实，
再是下一步要运行的命令。诊断信息格式见 [specs/diagnostics](../specs/diagnostics.md)。

## 学会命令：`--agent-skill-doc`

每个命令都用 `--agent-skill-doc` 给出一份写给 agent 的说明：何时用、可照抄的例子、读写什么、常见的拒绝。
说明编译在二进制里，所以描述的就是正在运行的这个 xlings，也不需要 home、项目或网络。根说明列出每个命令的说明。

```bash
xlings --agent-skill-doc
xlings install --agent-skill-doc
xlings subos exec --agent-skill-doc
```

`xlings --command-reference-json` 输出命令树，带每个命令的作用（`read`、`reversible`、`irreversible`、`external`）
与范围（`home`、`subos`、`host`）。用法错误给出最相近的命令或选项和该读的帮助，退出 2；别的包管理器的动词
（`uninstall`、`add`、`upgrade`）得到 xlings 对应的命令，但不会被执行。

每条提示都有稳定的码，码与它的出路列在[提示码](../generated/diagnostic-codes.md)里
（`xlings --diagnostic-codes-json`）。agent 模式下第一行以码开头；每条出路的命令可以原样运行。
`XLINGS_TRACE=diag` 把每条提示的整条记录（码、事实、出路）作为一行 JSON 写到 stderr，接口里它是
`diagnostic` 事件。

## 退出码

| status | meaning |
|---|---|
| 0 | 成功 |
| 1 | 命令运行了，但失败 |
| 2 | 用法错误，或在运行前被拒绝（需要确认而没有人能回答） |
| 13 | 只有所有者能做，或 SubOS 的策略拒绝 |
| 75 | 请求已排队，等待所有者批准 |
| 124 | `subos exec --timeout` 超时 |
| 125 | `subos exec` 或 `subos use` 在进入之前失败 |

除此之外 `subos exec` 以它运行的命令的退出码结束；它的其余退出码见 [10](10-subos.md)。
一个单元测试核对这张表与根说明里的那张一致。

## `--json`

报告状态的命令接受 `--json`，输出一个 JSON 文档：

```bash
xlings subos status work --json
xlings subos log work --json
xlings index list --json
xlings self doctor --isolation --json
```

## NDJSON 接口

`xlings interface` 是一个基于 stdin 和 stdout 的稳定协议：每行一个 JSON 对象，每行写出即刷新。
版本 **1.13**；完整约定见 [specs/interface-ndjson-v1](../specs/interface-ndjson-v1.md)。

```bash
xlings interface --version     # {"protocol_version":"1.13"}
xlings interface --list        # every capability, with its JSON Schema
xlings interface install_packages --args '{"targets":["gcc@16.1.0"],"yes":true}'
xlings interface install_packages --args-file ./args.json
```

### Network diagnosis

`network_endpoints` 在本地发现已配置的远程索引资源。
`probe_url` 使用下载器的传输层检查一个资源，并返回脱敏后的结构化结果。
两者均不初始化 home 或安装工具。`read_only_queries` 能力也保证状态查询与
接口握手不改变选定的 home。客户端负责包含端点发现与 DNS 的总截止时间；
`socket_timeout_ms` 仅限制 socket 操作。完整字段与边界见
[协议](../specs/interface-ndjson-v1.md#network-diagnosis-113)。

### 事件（stdout）

| kind | 字段 | |
|---|---|---|
| `progress` | `phase`、`percent`、`message` | 进度 |
| `log` | `level`、`message` | 一行日志 |
| `data` | `dataKind`、`payload` | 结构化数据 |
| `prompt` | `id`、`question`、`options`、`defaultValue` | 给客户端的问题 |
| `error` | `code`、`message`、`recoverable`、`hint` | 错误 |
| `heartbeat` | `ts` | 空闲 5 秒后 |
| `result` | `exitCode`、`data` | 最后一行 |

```json
{"kind":"progress","phase":"download","percent":42,"message":"fetching gcc@16.1.0"}
{"kind":"error","code":"NotFound","message":"unknown capability: foo","recoverable":false,"hint":"run `xlings interface --list`"}
{"kind":"result","exitCode":0,"data":{"installed":true}}
```

### 请求（stdin）

| action | 字段 | |
|---|---|---|
| `cancel` | — | 停止 |
| `pause` / `resume` | — | 暂停与继续 |
| `prompt-reply` | `id`、`value` | 回答一个 prompt |

```json
{"action":"prompt-reply","id":"confirm-1","value":"yes"}
```

### 在 SubOS 里运行命令

```bash
xlings interface subos_exec --args '{"name":"agent-ws","sandbox":true,"argv":["make","test"],"timeout":"10m"}'
xlings interface subos_events --args '{"name":"agent-ws","kind":"perm"}'
```

`subos_exec` 在命令运行中分别流式输出 stdout 与 stderr 的片段（无效 UTF-8 会被标记并以 base64 编码）；`cancel` 停止它。

## 核心与呈现分离

核心代码返回结构化结果，只通过一个端口提问；它从不按受众分支，也不拼装面向用户的文本。人看到的、`--json` 打印的、
接口流出的，是同一个结果的三种呈现——所以它们不会相互偏离。
