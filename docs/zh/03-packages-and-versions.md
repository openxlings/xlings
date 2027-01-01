# 包与版本

[English](../03-packages-and-versions.md) | **简体中文**

同一工具的任意多个版本并存；每个 SubOS 各自选择活跃版本，payload 只存一份并共享。

## 安装指定版本

```bash
xlings install gcc@14.2.0
xlings install gcc@16.1.0
```

多个版本并行安装，互不冲突。payload 位于 `~/.xlings/data/xpkgs/<namespace>-x-<package>/<version>/`，
例如 `xim-x-gcc/16.1.0/`。命名空间是包所属的索引（官方索引为 `xim`），它同时出现在目录名和命令行坐标里。

安装会把给出的包声明到它作用的 SubOS 里（`xlings.toml` 与 `xlings.lock`，见[项目](04-projects.md)）：上面两条命令之后，
SubOS 声明 `gcc = "16.1.0"`，运行的就是这个版本。只想让一个版本与其他版本并存而不声明，用 `xlings install gcc@14.2.0 --no-declare`。

**按本机架构选版本（2026.12.20.1+）。** 不写版本、写范围（`gcc@>=15`）或写 `latest` 的请求，在配方为本机架构提供的版本中
回答。`latest` 所指的版本没有本机架构的构建时，安装本架构已有的最新版本，并说明这一点：在 Windows on ARM64 上，
`xlings install gcc` 安装 Arm 的 GCC，其版本与 x86_64 的不同。写明的版本（`gcc@15.1.0`）就是该版本，没有本机架构的
构建时被拒绝，并列出它所支持的架构。

## 更新到最新版本

```bash
xlings update gcc
```

在个人环境中，这条命令安装最新版本，使它成为运行的版本，并写进声明；旧版本仍然保留，输出给出移除它的命令。项目的文件属于共同使用
它的人，不会被改写（[项目](04-projects.md)）。声明是范围（`^16`）时声明不变，包在范围内更新。

## 切换活跃版本

```bash
xlings use gcc 14.2.0
xlings use gcc@14.2.0     # the same
```

SubOS 声明了这个包时，`xlings use` 另一个版本会被拒绝（`xvm.pinned_by_declaration`），并说出改它的命令：
`xlings install gcc@14.2.0` 把新版本写进声明，运行的就是它声明的版本，无论该版本是这次安装的还是早已安装的。
声明版本的前缀选中它（声明为 `16.1.0` 时 `xlings use gcc 16.1`）。没有被声明点名的包，照常用 `use` 切换。
`xlings self doctor` 写出 SubOS 声明了却没有运行的版本，以及让它运行的 `use`。

切换后，这个 SubOS 里的 `gcc` 就是 14.2.0。属于一个发布组的包（gcc 提供 `gcc`、`g++`、`cpp` 等）整组一起切换。

**新版本没有的程序会被点名。** 如果旧 release 注册了 `gcc-ar` 而新的没有，它继续指向你离开的那个 release，`use` 会说出来：

```text
[xlings] gcc -> 16.1.0
[warn] 1 program(s) are not part of gcc@16.1.0 and still resolve to the release you switched away from:
[warn]     gcc-ar (still 14.2.0)
```

`--strict` 拒绝这种切换，不做任何改动。

### 依赖你要离开的版本的包

依赖另一个程序的包，运行在它安装时解析到的版本上（`bound`，默认）：之后切换这个程序不会移动它；新版本超出该包
所要求的范围时，`use` 提示一次它仍运行在哪个版本上。配方写了 `bind = "follow"` 的包，运行在作用域的活动版本上，
范围之内；会让它落到范围之外的切换被拒绝，说出它、它的范围，以及这类包都允许的已安装版本，不做任何改动：

```text
[error] zlib 4.0.0 would leave app 1.0.0 outside the range it requires
        app 1.0.0 follows zlib: requires `>=1 <4`
        use a version every dependent allows: xlings use zlib 3.1.0
        or switch anyway:                     xlings use zlib 4.0.0 --force
```

`--force` 仍然切换；`xlings subos new <name> --from <当前>` 在一个独立的 SubOS 里切换。被询问的只有处于活动状态的包，
以及它们的 `bound` 依赖所解析到的版本：依赖这些的包不受这次切换的移动。

### 省略版本号：确定就执行，有歧义就列出

`xlings use <name>` 不带版本时从不弹出交互选择框：

| 当前 SubOS 已安装的版本数 | 行为 | 退出码 |
|---|---|:---:|
| 1 | 直接切换到它 | 0 |
| 多于 1 | 不做改动，列出候选并给出确切命令 | 0 |
| 0 | 报错，并给出安装命令 | 1 |

```bash
xlings use gcc            # one installed: switched; several: listed
xlings use gcc --all      # the candidates of every SubOS
```

多个候选时返回 0：不写版本是在提问，命令已经回答了。要切换就写出版本号。

### `use` 只在已安装的版本之间切换

`xlings use <name> <version>` 要求这个版本**在当前 SubOS 里装过**；新的 SubOS 里即使别的 SubOS 装过同一版本，
它也会拒绝并指向 `install`。只有 `install` 会解析并安装依赖——一个没带上 glibc 就被激活的 gcc 能运行、却编译不了。

### 坐标写法：命名空间在最前面

包由命名空间与名称确定。不写命名空间的名称是官方索引的包（`duo` 即 `xim:duo`）；官方索引没有这个包时，
是唯一的另一个同名包；有多个时，xlings 列出它们的全名，不安装任何一个（2026.12.28.1+）。

| 命令 | 在何处查找名称 |
|---|---|
| `install`、`info` | 索引中的包 |
| `remove`、`update` | 当前范围中已安装的包：只安装了 `intel:duo` 时，`remove duo` 卸载它 |
| 配方中的依赖 | 配方所在的索引，其后与 `install` 相同 |

其他索引的包写成 `<namespace>:<package>@<version>`：

```bash
xlings install local:mcpp@0.0.27
xlings install fromsource:freetype@2.13.2
```

`mcpp@local:0.0.27` 会被解析成一个叫 `local:0.0.27` 的版本号。`use` 的版本参数用版本数据库里的写法：

```bash
xlings use freetype fromsource:2.13.2
```

### 同一程序的多个发行：flavor（2026.12.20.1+）

一个程序可以由多个包注册：`gcc` 由 GCC、`musl-gcc` 以及到 musl 的交叉编译器注册；`java` 由每个 JDK 注册。
在另一发行的同名程序之外再注册它的包，以 **flavor** 注册：版本号之后的一个词（`16.1.0-musl`、`25.0.4-zulu`），
版本是包自己的，flavor 随注册一起记录（[xpkg §7.2](../specs/xpkg.md)）。交叉编译器自己的名字
（`x86_64-w64-mingw32-gcc`、`aarch64-linux-musl-gcc`）是独立的程序，按这些名字切换。

```bash
xlings use gcc 16.1              # 16.1.0: a version with no flavor is the unflavored line's
xlings use gcc 16.1.0-musl       # the musl flavor; gcc, g++, cpp, gcc-ar and gcov switch together
xlings use gcc 16.1-musl         # the same: a prefix within the flavor
xlings use x86_64-w64-mingw32-gcc 16.2.0   # a cross compiler, by its own name
xlings use java 25               # the one JDK flavor of 25 installed, or, with several, a list:
#   [error] 'java' 25 is registered by several flavors: 25.0.4-temurin, 25.0.4-zulu
#   [error]   name one: xlings use java 25.0.4-temurin
```

不带 flavor 的版本在不带 flavor 注册的版本中选择，只有一个都不匹配时才在带 flavor 的版本中选择；`latest` 同理。

不同索引的包也可以有同名的命令。安装、声明或更新另一个包时，正在提供命令的包继续提供，安装的输出写明切换的方法；
此前没有提供者时，由官方索引的包提供。`xlings use duo` 列出两者；声明了 flavor 的包按 flavor 列出与选择：

```bash
xlings use duo 3-intel           # intel:duo, registered with the flavor `intel`
xlings use duo intel:3.0.0       # intel:duo, registered without one
xlings remove intel:duo          # by the package, whatever its command's version is called
```

### 一个版本的多个平台（2027.1.2.1+）

一个包可以有给系统的发行（`linux`、`macosx`、`windows`），也可以有给 `openkal` 的：它是镜像，在每一个系统上都能启动。
平台是与版本并列的属性，不是版本的一部分。不说明平台时取系统自己的发行；没有时取 openkal 的。

```bash
xlings install jq --platform openkal     # the image, declared as { version = "1.8.1", platform = "openkal" }
xlings install jq --platform host        # the system's own again
xlings use jq --platform openkal         # the same version, the image
xlings remove jq@1.8.1 --platform linux  # one of the two
```

为两个平台安装的同一版本在存储里各有一份，并列存放。`use` 在两者之间切换并保持版本，前提是 SubOS 的声明两者都允许：声明写明了平台时，
用 `install` 改变它，与写明版本时相同。`update` 留在正在使用的平台上；
`remove jq@1.8.1` 会问要删的是哪一个。启动镜像的程序（`okrun`）随第一个需要它的包一起安装。优先取 openkal 包的 SubOS
在声明里写明顺序（[项目](04-projects.md#包从哪些平台取2027121)）。

### 查看已安装的包

```bash
xlings list                      # the current SubOS's packages, or the project's
xlings list --subos dev          # another SubOS's
xlings list --all                # every SubOS's, each row with where it is used
```

存储由所有 SubOS 共用，列表只属于一个。只有其他 SubOS 或项目使用的包不在其中，末行给出这类包的数目。

## 工作原理

### Shim

SubOS 的 `bin/` 里每个程序一个链接，指向 xlings 二进制本身。以 `gcc` 的名字运行时，xlings 读出自己的名字，
在 SubOS 的 workspace 里查到活跃版本，运行该版本 payload 中的程序。

参数按给出的样子到达程序。Windows 上 shim 直接创建程序的进程，每个参数按 Windows 程序切分命令行的规则加引号；
不经命令解释器，`"`、`&`、`%`、`^`、空格和末尾的反斜杠原样到达。程序是 `.bat` 或 `.cmd` 脚本时只能由 `cmd.exe`
运行，而无论怎样加引号，`cmd.exe` 都把 `%^&|<>"` 和换行当作自己的语法：shim 拒绝这样的参数并指出它，不运行任何
东西（退出码 126）。

### 版本视图与引用计数

所有 SubOS 共享 `~/.xlings/data/xpkgs/` 里的 payload，各自只记录自己的视图。最后一个使用者放手时 payload 才被删除。

### 重复安装与 `--reconfig`

store 里的 payload 在每个 SubOS 里配置一次：注册命令、建立 sysroot 链接、记录 SubOS 声明。每个 SubOS 记下哪些包已按哪个配方
revision 配置过（[release records](../specs/release-records.md)）：

```bash
xlings install chatgpt          # downloads, installs and configures the closure
xlings install chatgpt          # installed and configured here: nothing runs again
xlings install chatgpt --reconfig   # configure the whole closure again
```

以下情况会自动重新配置：在另一个 SubOS 里第一次安装；配方提升了 `revision`；在本 SubOS `remove` 后再装回来。
SubOS 被弄坏时用 `--reconfig` 或 `xlings self doctor --fix` 修复。

### 同一版本的新打包

上游版本不变、配方安装的内容变了时，配方提高该版本的 `revision`。按名字 `xlings install` 或 `xlings update` 这个包时，载荷替换为新打包；
替换失败时原载荷保留。没有任何操作会在用户背后替换载荷：所装的包的依赖，以及只使用这个包的程序（`xlings interface
payload_status`、mcpp 的构建），在载荷*可用*时继续用它。可用指载荷完整，且修订号不低于版本项的 `floor`；只有新修订
修复了所有已装载荷都有的缺陷时，配方才提高 `floor`。索引中的修订与已装的不同时，`xlings info <包>` 显示两者。

每次安装都从引用全部可解析的 SubOS 开始：注册已不存在的 active 版本或 `installed[]` 条目（手工编辑或中断的删除留下）
会被移除，安装会说明这一点。以前它会让之后每一个注册同名命令的包的安装都失败。

### 同时执行两个命令

一个家目录同一时间只由一个命令修改。`install` 一个尚未安装的软件包时，先下载并解包其计划中的归档，此时不占用家目录，之后才取得家目录的锁进行安装；第二个
`install` 可以同时下载，只在下载完成后等待锁。两个需要同一归档的安装只下载它一次。

需要等待的命令会提示 `waiting for another command in this home`，十分钟后放弃。`XLINGS_LOCK_TIMEOUT` 以秒为单位指定这个时限，
`0` 表示一直等待。

### 示意图

```mermaid
graph TD
    subgraph SubOS-A
        A1[".xlings.json<br/>gcc → 14.2.0"]
        A2["bin/gcc → xlings"]
    end
    subgraph SubOS-B
        B1[".xlings.json<br/>gcc → 16.1.0"]
        B2["bin/gcc → xlings"]
    end
    subgraph store
        P1["data/xpkgs/xim-x-gcc/14.2.0/"]
        P2["data/xpkgs/xim-x-gcc/16.1.0/"]
    end
    A2 -->|shim| P1
    B2 -->|shim| P2
    A1 -.->|view| P1
    B1 -.->|view| P2
```

### 本地配方（`--add-xpkg`）

`xlings config --add-xpkg <file>` 把配方复制进本地 overlay 索引，之后它就和其他包一样安装：

```bash
xlings config --add-xpkg ./mypkg.lua
xlings install mypkg@1.0.0
```

```bash
xlings config --list-xpkg              # every recipe in the local overlay
xlings config --remove-xpkg mypkg      # one of them
xlings config --clear-xpkg all         # all of them
xlings config --clear-xpkg stale       # those the index has caught up with
xlings config --clear-xpkg refused     # those the catalog does not take
```

`--list-xpkg` 说明每条与已同步索引的关系：`unique`（只有这里有）、`identical`（索引里字节相同）、`modified`、
`behind`（索引里版本更新）、`refused`（目录不收它：它的命名空间是某个索引保留的）。`stale` 指 `identical` 与 `behind`；
`xlings update` 会自动删除 `identical` 的副本。`--add-xpkg` 以退出码 2 拒绝不声明任何包的文件，以及目录会拒绝的配方。

本地配方是 `local:<名字>`，不论它声明了什么命名空间。它是某个索引所发布的包（同一命名空间与名字）的修改副本时，全名指索引的，
`local:<名字>` 指本地副本：

```bash
xlings install local:dbpp@0.4.2         # the local recipe
xlings install farnaherry:dbpp@0.4.2    # the index's
```

## 跨 SubOS

每个 SubOS 有自己的 workspace（`.xlings.json`）：在一个里 `use` 不影响另一个，同一条命令在两边可能运行不同版本。

```bash
xlings subos new dev-legacy
xlings subos new dev-latest
xlings install gcc@14.2.0 --subos dev-legacy
xlings install gcc@16.1.0 --subos dev-latest
xlings subos exec dev-legacy -- gcc --version    # 14.2.0
xlings subos exec dev-latest -- gcc --version    # 16.1.0
```

## 卸载

`xlings remove <package>` 作用于当前 SubOS 的活跃版本：

- `--all` —— 它的每一个已安装版本
- `--all-subos` —— 每一个装了它的 SubOS
- `--subos <NAME>` —— 指定的那个 SubOS
- `--unused` —— 没有任何 SubOS 或项目使用的每一个版本
- `--older-than <VERSION>` —— 早于该版本、且没有被使用的每一个版本，跨所有 SubOS
  （`--dry-run` 只列出）

```bash
xlings remove gcc --all-subos
xlings remove gcc --subos probe
xlings remove mcpp --unused --dry-run
xlings remove mcpp --older-than 2026.10.1 --dry-run
```

仍被其他 SubOS 使用的 payload 会保留。`--unused` 与 `--older-than` 先列出要删除的版本（及大小）和保留的版本及原因——
在某个 SubOS 或项目中处于激活状态、正在运行的 xlings、被其他包链接——然后只确认一次。

只有删除会弄坏依赖它的包时才拒绝：依赖方链接着这个 payload，依赖方绑定（bound，缺省）在这个版本上（它运行在安装时解析到的
那个版本上，拒绝会点名它），或者依赖方跟随（follow）作用域的版本、而删除后没有落在其范围内的已安装版本。作用域的 `[bindings]`
可以把绑定改为跟随，反之亦然。运行器同样如此：某个格式的程序解析到它、
而删除后没有别的已安装运行器可用时拒绝。`--force` 仍然删除；之后 `xlings self doctor` 列出每个选不出运行器的程序
及其安装命令。

## 平台

包能否装在你的机器上由配方决定：配方按架构列出产物且其中没有你的架构时，下载之前就被拒绝。
Linux x86_64 与 aarch64 覆盖最完整；macOS 与 Windows 上一些配方发布的产物较少。
