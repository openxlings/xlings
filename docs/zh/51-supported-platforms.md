# 支持的平台

[English](../51-supported-platforms.md) | **简体中文**

## 平台

| 平台 | 发布 | 包 | SubOS 沙箱 | Luban 根与镜像 |
|---|---|---|---|---|
| Linux x86_64 | 静态（musl） | 是 | openkal、bwrap、landlock、proot | 是；镜像在 BIOS 和 UEFI 上启动 |
| Linux aarch64 | 静态（musl） | 是 | openkal、bwrap、landlock、proot | 是；镜像在 UEFI 上启动 |
| macOS 14+ arm64 | 是 | 是 | 重定向 home（advisory） | 在 Luban 宿主机里（`vz`，Apple 芯片） |
| Windows x86_64 | 是 | 是 | 重定向 `%USERPROFILE%`（advisory） | 经 `wsl2` 承载 |
| Windows aarch64 | 是（2026.12.20.1+） | 条目列出 aarch64 的包 | 重定向 `%USERPROFILE%`（advisory） | — |

aarch64 镜像在虚拟机（`virt`）上启动；在 aarch64 真机上启动需要为它准备的内核，索引里暂时还没有。

## CPU 架构

| 级别 | 架构 | 含义 |
|---|---|---|
| 一级 | Linux x86_64 | 客户端、Luban 与索引的全部包；每个 PR 的 CI |
| 二级 | Linux aarch64 | 客户端、Luban（桌面除外）、工具链；原生 CI；索引的包以覆盖表为准 |
| 单一 | macOS arm64、Windows x86_64 | 各一种架构 |
| 新增 | Windows aarch64（2026.12.20.1+） | 客户端与条目列出 aarch64 的包；发布前在 Windows 11 Arm 机器上跑候选。发布只有一个 `bin\xlings.exe`，即 x86_64 的 door；在 ARM64 机器上它把每次调用交给包里的 ARM64 door，home 的入口与 shim 随后都是它 |
| 目标 | riscv64、loongarch64、裸机 arm 等 | 只作为交叉编译的目标，没有原生客户端 |

一个 home 只有一种机器：它所运行的 xlings 二进制的架构。在 aarch64 的机器上仿真运行 x86_64 的 xlings，
装的是 x86_64 的包，那个 home 里一切都是 x86_64。包的条目写明它提供哪些架构；条目没列出的架构，下载之前就被拒绝，
并一次说出闭包里缺这个架构的每个包（[xpkg](../specs/xpkg.md) §4.4）；宿主要从载荷里运行的文件必须是宿主的机器
（[载荷规则](../specs/payload-rules.md)，规则 M）。

新增一种宿主架构要动的地方：libxpkg 的架构表（一行）、该架构的标准 loader 路径与镜像属性、xlings 的发布构建与一条 CI 腿、
索引为它构建资源、基础闭包的资产（glibc、GCC 运行时、工具链），以及每个与架构无关的条目各加一个键（由脚本完成）。
之后索引的覆盖表会多出一列。

## 机器需要提供什么

三层决定 xlings 运行的每样东西来自哪里：

| 层 | 内容 | 规则 |
|---|---|---|
| **T0 —— 操作系统** | 内核及其能力（user namespace、Landlock、seccomp、KVM）；一次性设置与 `--system` 用的 `sudo`；`apparmor_parser`；经提权执行的 `mount` 与 `chown`；macOS 和 Windows 自带的工具（`pbcopy`、`clip`、`wsl.exe`、`msiexec`） | 唯一可以来自机器的一层；xlings 写明它是什么以及原因 |
| **T1 —— 索引** | 其余所有程序和数据文件：bwrap、pasta、proot、curl、e2fsprogs、limine、qemu、UEFI 固件、剪贴板工具、WSL | 索引里的包，每个架构都有；可以用机器自带的副本，但缺失时给出的永远是 `xlings install <package>`，从不是机器的包管理器 |
| **T2 —— 进程内** | GPT、FAT、ISO 9660 与 El Torito、混合分区表、qcow2、tar 包、文件克隆 | 不需要任何程序 |

所以一台干净的 Linux 机器只需要 `curl`（或浏览器）来安装 xlings，任何功能都不再需要别的。
`xlings self doctor --isolation` 显示这台机器给了什么、每个工具来自哪里。

标准路径上没有 glibc loader 的 Linux（Alpine 等 musl 发行版，没装 gcompat 时）以同样的方式支持：包的 hook 在那里于一个
worker 中运行：worker 看到的这台机器与 hook 本来看到的相同（每个目录在原处，对你可写的照样可写），只多了
`/lib64/ld-linux-x86-64.so.2`（`/lib/ld-linux-aarch64.so.1`）上环境的 glibc，所以 hook
下载后启动的程序如同在 glibc 发行版上一样运行。这个 worker 由 openkal 或 bwrap 守住，两者都需要 user
namespace；都起不了时 hook 照旧运行，失败时说明这台机器没有这个 loader，以及 `xlings self doctor --isolation` 缺什么。
在 glibc 发行版上 hook 用机器自己的 glibc；需要更新 glibc 的程序会失败，并同时写明两者的版本。

## home 可以放在哪里

xlings 会实测 home 所在的文件系统，并按那个文件系统允许的方式写入，不按平台去假设。

| 文件系统 | 有什么不同 |
|---|---|
| ext4、XFS、Btrfs、tmpfs、overlay、ZFS、APFS、NTFS、ReFS | 没有：全部原生 |
| NFSv3、部分 FUSE 与 SMB 挂载（没有原子 rename 标志） | 条目以硬链接发布，目录改名到一个空闲的名字；都不会覆盖已有的条目。`xlings self doctor` 会说明。openkal bundle 同样如此；自 2026.12.21.3 起，它在 NFS 与集群文件系统（Ceph、Lustre、GPFS、GFS2、OCFS2）上解包的程序可以启动 |
| FAT、exFAT（没有符号链接） | 不能作为 home：在那里建 home 会被拒绝，并写明文件系统和怎么做（把 `XLINGS_HOME` 设到别处） |

项目在它的目录所在之处。项目的 SubOS（`<project>/.xlings/subos/_`）里，包的文件在链接能到达 home 时是链接——符号链接；Windows 上是硬链接，要求同一个卷——到达不了时是有记录的复制件：项目与 home 不在同一个盘，或在没有链接的文件系统上（[派生状态](../specs/derived-state.md) §5）。

## 版本

发布按日期编号：`YYYY.M.D.N`，`N` 从 1 开始（`.0` 保留给正式版本）。`luban` 与它旁边的 xlings 一起发布，版本相同。

| 对象 | 版本方式 |
|---|---|
| xlings 与 luban | 发布日期 |
| Luban 的 edition、策略、启动层 | 各自的日期；已发布版本的输出永不改变 |
| 包 | 上游版本；payload 或配置变化时在版本上提升 `revision` |
| 索引快照 | 自己的版本；写明支持哪些客户端（[specs/index-version-contract](../specs/index-version-contract.md)） |

### 兼容

- **`min_client`**：用到较新客户端字段的 edition 或策略，写明能理解它的最旧客户端；更旧的客户端会给出升级命令并拒绝，而不是误读。
- 旧客户端会忽略的字段，被设计成忽略也安全。
- `xlings self update` 升级后的 home 用现有的东西照常工作；旧记录的修复用 `xlings self doctor --fix`。
- 升级从不删除：SubOS 的 home 以及任何属于用户的东西。
