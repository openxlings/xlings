# 自我管理

[English](../06-self-management.md) | **简体中文**

`xlings self` 管理 xlings 自身：升级客户端、检查并修复 home、清理缓存。日常几乎用不到——升级之后，
或者某个命令开始报奇怪的错时，从这里开始。

## 升级

```bash
xlings self update
```

```text
✓ index   updated xim 2026.12.17 -> 2026.12.18
✓ xlings  2026.12.17.1 -> 2026.12.18.1
✓ home    brought forward · backup kept
```

它同步索引，把最新的 xlings 作为一个包安装并选中，最后由新版本升级 home：home 的格式、每个 SubOS 的命令路由，以及
与 `self doctor` 相同的检查。升级要改写的 home 状态文件先保存在 `state/upgrade-backups/`。自己做不到的说一次，每一项带上
修复它的命令；日志是 `logs/upgrade.ndjson`。经由其他途径（`install xlings`、`use xlings`、安装脚本）到达的版本，由它第一条
修改 home 的命令完成升级。

xlings 的版本属于 home：`self update`、`install xlings` 与 `use xlings` 改变的是所有 SubOS 与项目的版本，不论当前活动的是
哪一个。上一个版本还在时，回去只要一条命令：

```bash
xlings use xlings 2026.12.17.1
```

`xlings remove xim:xlings@<版本>` 删除的版本既不能是运行这条命令的版本，也不能是 home 的入口启动的版本；这两者被拒绝
（退出码 2），并写出出路：先选择另一个版本，或以 `xlings self uninstall` 删除 xlings 本身。

`--check` 说出有没有更新的版本、本版本有没有公告，不安装任何东西：

```bash
xlings self update --check
```

`xlings update` 会说出更新的 xlings；其他命令在本次同步索引时看到它，至多每周在末尾说一次
（`xlings config --update-notice false` 关闭）。索引为本版本列出的缺陷每天说一次，直到升级。不会为了查看而单独联网。

`self update` 无法完成时，它会说该试什么：另一个镜像（`xlings config --mirror CN`），或者安装脚本——它覆盖安装，保留 home
里的一切。结束时入口启动的不是它选中的版本，它同样失败，并写出安装脚本。在 SubOS 会话里它被拒绝：home 属于会话的所有者。旧版本启动的会话在 `xlings subos ps` 里标为 "older xlings"；
`xlings subos stop <name>` 结束它，下一次 `subos use` 由本版本启动新会话。规则见[自我更新](../specs/self-update.md)与
[升级与兼容](../specs/upgrade-and-compatibility.md)。

## 体检

```bash
xlings self doctor
```

只读。它检查以下几层是否一致：

| 层 | 检查什么 |
|---|---|
| workspace | 当前 SubOS 声明的活跃版本 |
| 版本数据库 | 每个 `包@版本` 的注册记录 |
| shim | `bin/` 下的转发链接 |
| payload | 记录指向的目录及其中的程序 |
| sysroot | `lib/`、`lib64/`、`usr/`、`etc/`、`share/` 下的链接 |

退出码 0 表示当前 SubOS 健康；只有告警不会让它失败。

```bash
xlings self doctor --show-ok          # every check, the good ones too
xlings self doctor --subos work       # another SubOS
xlings self doctor --isolation        # what this machine can sandbox with (see 11)
```

## 修复

```bash
xlings self doctor --fix
```

一次跑完，把能修的都修掉：

- 补上缺失的 shim，删除多余的；
- 丢掉指向不存在版本的绑定；
- 指向未注册版本的活跃项取消激活——包括其他 SubOS 的；
- payload 坏掉的包重新注册，不行就重装；
- 断掉的 sysroot 链接按版本数据库**重新指回去**，没有任何记录说明它该指向哪里时才删除；
- 应该在却不在的链接放回去；
- 被整体挪动过的 home，记录重新指向当前位置（见下文）；
- 依据宿主文件配置、而这些文件此后变了的包（宿主驱动升级后，链接仍以旧版本命名），重新配置；
- 任何东西都救不回来、也没有索引提供的记录被清除。

结束后会再检查一遍：你看到的报告是修复**之后**的状态。修复是否成功，看发现项是否真的消失，而不是看命令的退出码；
重装之后发现项仍在，报告为检查本身的问题。移除在包自己的卸载步骤之后由 xlings 删除包的目录，
随后的重装从空目录开始（[派生状态](../specs/derived-state.md)）。

修复另一个 SubOS 时执行的 `self doctor --fix` 没有终端：它启动的任何程序都不会停下来等密码，Ctrl-C 能结束它，
它的输出在 `logs/doctor/<subos>.log`。包声明了需要管理员权限的步骤（`system.admin_step`）而当时没人能确认的，
`self doctor` 每次都会列出，在终端里执行 `--fix` 时补做。

### `.xlings.json` 中的笔误

home 的 `.xlings.json` 可以手工编辑。其中的笔误（多一个逗号、少一个引号）只影响它所在的那一项设置。每个命令都会指出
行与列；下一个改动 home 的命令修复该文件，把旧文件以 `.xlings.json.corrupt-<时间>` 留在旁边，然后继续执行。
`self doctor --fix` 立即修复（[`.xlings.json`](../specs/xlings-json.md)）。

### 运行时

```bash
xlings config --runtime glibc@2.44.3   # pin this home's default runtime
xlings config --runtime glibc@latest   # follow the newest installed again
```

这个 home 里绑定 glibc 的包都运行在同一个运行时上：锁定的版本，否则是已安装的最新版本。改变它只是切换链接
（`<home>/abi`），不改写任何包；`abi.json` 说明当前是什么，`logs/abi.ndjson` 记录何时、为何改变。

包也可以声明自己的一个运行时族，例如 openkal 程序的共享运行时；它以同样的方式选择和锁定，写的是这个包的名字
（`xlings config --runtime libokrt@<版本>`），各系统上都一样（[运行时族](../specs/derived-state.md#9-a-homes-run-time-families)）。
SubOS 选择这类包的哪个版本，不改变这个 home 的程序所用的运行时；二者不同时，`xlings use` 与 `xlings install` 会指出。

```bash
xlings self doctor --fix --dry-run    # what it would do, changing nothing
```

### 清除记录

只有同时满足这些条件，`--fix` 才会删除一条注册记录：payload 已经不在、重新注册和重装都失败、没有索引提供它、
没有别的 SubOS 在用它。这会丢失一个事实（"它曾经装过"），所以这样的运行不会以 `OK` 结束，而是说明清除了几条。
删除 sysroot 链接同样如此。退出码仍是 0：它回答的是"这个 home 还需不需要人来处理"。

### 挪动过的 home

用 `mv` 搬动 home 不受支持：payload 里的程序把旧路径写在 `PT_INTERP` 和 `RPATH` 里。`self doctor` 会说明：

```text
✗ home relocated   this home is at <new path>, but its records were written for <old path>
  → run            xlings self doctor --fix
  • note           re-points the versions database and the sysroot links;
                   binaries that baked the old path into PT_INTERP/RPATH are
                   NOT repaired — re-provision the home if the toolchain fails
```

`--fix` 把 xlings 自己的记录和所有 SubOS 的 sysroot 链接指向当前根。它不会因此宣称工具链能用了。

### 建议的命令一定能跑

报告里 `→ run` 后面是可以直接粘贴的完整命令。它给出的是**包**，不是程序名（`nm` 由 llvm 提供，没有叫 `nm` 的包）。
没有任何东西能提供某个条目时，它会直说，而不是给一条跑不通的命令。

### 重置元数据

```bash
xlings self doctor --reset-metadata
```

它和 `--fix` 分开，因为它会丢信息：读不出来的发布元数据被丢弃，条目退回成一个可单独切换的版本。
只在元数据已经损坏、重装也救不回来时使用。

## 清理

```bash
xlings self clean            # caches, and payloads nothing references
xlings self clean --dry-run  # what it would delete
```

home 中任何东西引用的载荷都会保留：SubOS 的登记与它安装的包、SubOS 目录树中的链接、根代、
使用者的安装记录所列的依赖，以及其他程序登记在 `data/roots/<所有者>/` 下的**根**（mcpp 为构建所用的
每个载荷登记一个根）。其中任何一处读不到时，不删除任何东西，并说明是哪一处。根的格式见 [store roots](../specs/store-roots.md)。

SubOS 的 home 是用户数据，从不被清理：只有用户发起并确认的删除（`subos remove`）才会删除它。

## 其他命令

```bash
xlings self config     # the home, the current SubOS, the mirror
xlings self install    # install from a release tarball (what the installer runs)
xlings self init       # create the home's directories
xlings self migrate    # bring the home to this client's format now (--dry-run: what it would do)
xlings self uninstall  # remove xlings, asking first
```

## 选择 home

home 分两步选定，与 mcpp 相同（mcpp SPEC-010）。原始 home 依次为已设置的 `XLINGS_HOME`、
自包含安装的根目录、`~/.xlings`。原始 home 可以含有 `home.json`，指向实际 home；它只被跟随一次。

```bash
xlings self init --home /data/xlings           # initialize /data/xlings and select it
xlings self init --force --home /data/other    # replace that selection
xlings self init --home ~/.xlings              # back to the raw home; home.json is removed
xlings --home /tmp/h install gcc               # this run only, as XLINGS_HOME=/tmp/h
```

命令行上的 `--home`（或 `--home=`）指定本次运行的 home，优先于 `XLINGS_HOME`，也优先于单文件入口交给
映像的 home（2026.12.21.2；此前该入口的 home 生效，`--home` 被忽略）。

不含 xlings 的 home 在第一次 `install` 时得到它：正在运行的 xlings 放入 `bin/`（由系统包管理器安装的
xlings 则链接过去），建立 home 的目录，软件包的命令随之生成。不改动任何 shell 配置文件。无法放入 xlings
时，安装在装入任何软件包之前失败（2026.12.25.1）。

选择不移动、不删除任何数据。定位文件指向的目录不存在时，每条命令都给出修复命令并停止，
不回退到其他 home。`xlings self config` 显示实际 home、定位文件与前一个 home。
Luban 系统的 home 属于管理员，不读取定位文件。

一个 home 只有一个名字：它创建时的路径，记录在 `.xlings-home` 中，且该路径仍指向这个目录
（2026.11.17.2）。经另一个名字（例如指向它的符号链接）访问的 home 仍是同一个 home，使用它自己
的名字：运行时链接、包内程序的解释器与搜索路径，以及命令为以后写下的每个路径，都使用 home
自己的路径，另一个名字可以被移除。被移动或复制的 home 以访问它的路径为名。

## 其他系统的软件包

一个 home 属于一个系统（操作系统与架构）：缺省为本机，除非 home 另有陈述。`--system <系统>-<架构>`
作用于所选 home 之下该系统的 home `<home>/systems/<系统>-<架构>/`，第一次使用时建立。它写在命令之前或之后均可；
`install --system` 之后没有系统时，指本机的[系统层](12-roots-and-generations.md)。

```bash
xlings --system linux-aarch64 install openssl
xlings --system linux-aarch64 list
XLINGS_HOME=~/.xlings/systems/linux-aarch64 xlings list    # the same home
```

这项陈述在建立 home 时写入，之后不变：与它不同的 `--system` 被拒绝。该 home 读取上一级 home 的下载与
软件包索引，软件包、环境与版本则是它自己的；它的任何内容都不在上一级 home 中登记。软件包描述及其钩子
读到的是该 home 的系统（`os.host()`、`pkginfo.arch()`），它的文件也按那个系统的规则写：Windows home 中是
`.exe` 名字，Linux 或 macOS home 中的名字是符号链接。它的入口是它自己的 `xlings` 包
（`xlings --system <系统>-<架构> install xlings`）。

对在别处运行的 home（本机以外系统的 home，或在其系统中位于别处的 home，见下文 `--at`）：

- 需要运行包内程序的钩子被拒绝，指明软件包、命令以及属于两种情况中的哪一种；钩子对文件的操作照常执行；
- 文件系统不能表示软件包中的某个符号链接，或只以大小写区分的两个名称时，该软件包被拒绝；
- 不建立动态加载器的缓存；缓存由目标系统建立（`xlings self doctor --fix`）。

本机的 xlings 不放入其他系统的 home。

只读取的命令（`list`、`search`、`info`）不建立 home。

在一台机器上组成、用于另一台机器上某个位置（例如容器或磁盘映像的根）的 home，在建立时指明该位置：

```bash
xlings --system linux-aarch64 --at /xlings install gcc
```

文件仍在 `<home>/systems/linux-aarch64/` 之下；写入文件的内容（ELF 文件的解释器与搜索路径、脚本、记录）
以 `/xlings` 书写，home 内部的链接为相对链接，目录放到目标位置后可以直接使用。文件在写它的钩子执行完之后改写，
由一个权限与时间相同的文件替换它。home 中记录本机工作的部分（`logs/`、`run/`）保持原样。不能改写的文件使命令失败，
指明该文件与原因。`--at` 只接受绝对路径，
需要与 `--system` 一起使用，之后不变。

## 一条命令做了什么

每条命令写一份操作日志 `logs/ops/<日期>/<trace>.ndjson`；它运行的每个进程（hook、修复、SubOS 里的命令）按继承的 trace
写进同一个文件。里面有各个阶段、耗时和失败；工具自己的输出（limine、mkfs 的）放在旁边的文件里。

```bash
xlings self log                      # the latest operations
xlings self log 4ed6cd2b             # one of them (a prefix of its trace)
xlings self log 4ed6cd2b --bundle    # one file for a bug report, without your paths or name
```

日志只留在本机；两周前的会被删除。格式见[操作日志](../specs/operation-journal.md)。

## 出问题时

```bash
xlings self doctor                   # what is wrong
xlings self doctor --fix --dry-run   # what it would do
xlings self doctor --fix             # repair
xlings self doctor                   # exit 0: clean
```

还有剩余问题时，报告逐条说明原因。属于其他 SubOS 的 payload 问题不在这里修——那会把包拉进当前 SubOS——报告会指出是哪个 SubOS。
