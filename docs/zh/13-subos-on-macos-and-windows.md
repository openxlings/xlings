# macOS 与 Windows 上的 SubOS

[English](../13-subos-on-macos-and-windows.md) | **简体中文**

SubOS 的内容在各平台上相同；不同的是平台能强制什么，以及 SubOS 在哪里运行。

## 各平台强制什么

| 平台 | 沙箱 | 边界 | 会话 |
|---|---|---|---|
| Linux | openkal、bwrap | `kernel` | 是 |
| Linux | landlock | `agreed`，写入由内核守住 | 是 |
| Linux | proot | `agreed` | 是 |
| macOS 14+ | 重定向 home | `agreed` | 否 |
| Windows | 重定向 `%USERPROFILE%` | `agreed` | 否 |
| macOS、Windows | 载体上的 Linux SubOS | `separate` | 是 |

三个词在每个系统上相同（[11](11-sandbox-and-policy.md#如何守住)）。

macOS 与 Windows 上，`--sandbox` 让工具不往你真正的 home 里写东西；它拦不住试图逃逸的代码。
`xlings subos status <name>` 和 `xlings subos doctor` 显示这台机器实际给了什么——它们打印的表来自各后端自己的探测。

## 另一个盘上的项目（Windows）

项目的 SubOS 在项目里（`<project>/.xlings/subos/_`），包的 payload 在 home 里。Windows 上放进去的文件是硬链接，
硬链接不能跨卷：项目在 `D:`、home 在 `C:`（GitHub 的 Windows runner，或第二块盘上的工作区）时，xlings 把链接不了的文件
**复制**过去（2026.12.5.3 起；之前安装会停在 "cannot create derived link"，#755）。目录是 junction，可以跨卷。
复制件记录在 SubOS 里（`.placed-files.json`），跟随 `xlings use`，包重装时被替换，随包移除；你改过的复制件归你，会被保留
（[派生状态](../specs/derived-state.md) §5）。不需要任何设置：把 home 放在项目所在的盘（`XLINGS_HOME`）可以避免复制，但不放也不会失败。

## Windows 上的 Linux SubOS

payload 是 Linux 程序的 SubOS 运行在一个**承载（carrier）**里：Windows 上是这个 home 专属的一个 WSL2 发行版，
你从不需要进入它。Windows 上的 `xlings subos …` 会转发给里面的 xlings。

```powershell
luban new box --edition tiny --carrier wsl2
xlings subos exec box -- uname -a
```

与 Windows 之间的隔离由该发行版的配置保证：不自动挂载 Windows 驱动器，不开启 interop（在里面运行 `.exe`）。
Windows 目录只能以授权的方式进入 SubOS：只挂载那一个目录。

### 一次性设置

Windows 机器上的第一个 Linux SubOS 需要 WSL2。xlings 把它带来：来自索引的 WSL（`xim:wsl-installer`，
微软的安装程序，按摘要锁定），以及它运行所需的虚拟机平台，各自经提权提示（UAC）执行。`subos new` 在需要时当场询问，
也可以自己运行：

```powershell
xlings self doctor --isolation          # is WSL2 ready here
xlings self doctor --isolation --fix    # install WSL and turn on the Virtual Machine Platform
```

Windows 要求重启时，`subos new` 以退出码 3 结束：重启一次，然后再创建 SubOS。agent 模式下不提问：命令以退出码 2 结束并给出这项设置。

## macOS 上的 Linux SubOS

`vz` 承载在 Luban 宿主机里运行 Linux SubOS：每个 home 一台小型 Linux 机器，由发布包里的 luban
（`luban __vm`，带 virtualization 权限签名）经 Virtualization.framework 运行。它的文件在 `<home>/carriers/vz` 下一个
大小写敏感的 APFS 卷上（用系统自带的 `hdiutil` 创建并挂载），经 virtio-fs 交给机器；第一次使用时取回这个版本的 Linux 构建
与机器内核。不能运行虚拟机的 Mac（Intel Mac，或者它本身就是虚拟机）会以这个原因被拒绝，本机原生的 SubOS 不受影响。

## host machine 是什么，从这台电脑上看到什么

Luban host machine（WSL2 的发行版、Mac 上的虚拟机）不是一个自成一体的 Linux 发行版：里面是静态的 xlings 与 luban、
busybox、bwrap 和 home 的运行时（`/xlings/abi`；其中的 `/lib64` 指向它），没有这台电脑的任何工具。包的 hook 在那里
运行，所以假设发行版工具的配方，表现会和在 Linux 桌面上不同。

- **错误回到这里。** 经接口调用的命令（luban、Agent）在那里以 `xlings interface` 运行，它说的话作为它自己的事件
  到达你这里：失败的 hook 的消息与输出末尾，而不是 "no error detail"。它指向的日志被取回到本 home 的
  `<home>/logs/carriers/<承载>/`，消息里写的是这份副本；host machine 在事件之外打印的内容留在
  `<home>/logs/carriers/<承载>/stderr.log`。
- **它保持在这个版本。** 每次调用之前，报告了另一个版本的 host machine 会得到这台电脑上同版本的 Linux 构建
  （随发布取得、按摘要校验；只读授予，两个程序以改名的方式替换）——host machine 不需要联网。它还会把 xlings 以外的
  部分带到这个版本的修订（busybox 的 applet、`/lib64` 的链接）。失败时这次调用被拒绝，给出原因与日志
  （`<home>/carriers/<承载>/update.log`），下一次调用再试；`luban status` 显示 host machine 的 xlings 版本与没有成功的更新。
  比这个客户端新的 host machine 不动它。

## 选择承载

```bash
xlings subos new box --carrier local     # this machine (the default where the payloads are native)
xlings subos new box --carrier wsl2      # Windows
xlings subos new box --abi linux         # whatever runs Linux payloads here
```

由 payload 的目标决定：Windows 上的 Linux 程序需要 `wsl2`；Linux 上承载是 `local`。
