# 编写包

[English](../30-authoring-a-package.md) | **简体中文**

一个包就是一个配方：一个 Lua 文件，声明它是什么、在每个平台和架构上 payload 从哪里来（带 sha256），
以及下载之后要做什么。精确规则见 [xpkg 包描述规范](../specs/xpkg.md)；本章是从零到装上一个包的路径。

## 第一个配方

```lua
package = {
    spec = "3",
    name = "hello",
    description = "Says hello",
    type = "package",
    archs = {"x86_64", "aarch64"},
    licenses = {"MIT"},
    programs = {"hello"},

    xpm = {
        linux = {
            strip = 1,   -- the archive holds hello-1.0.0/: drop that level
            ["latest"] = { ref = "1.0.0" },
            ["1.0.0"] = {
                url = "https://example.com/hello-1.0.0-linux-${arch}.tar.gz",
                sha256 = { x86_64 = "<sha256>", aarch64 = "<sha256>" },
            },
        },
    },
}

import("xim.libxpkg.path")
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")

function config()
    xvm.add("hello", { bindir = path.join(pkginfo.install_dir(), "bin") })
end

function uninstall()
    xvm.remove("hello")
end
```

这里没有 `install()`：任何 hook 运行之前，xlings 已经下载归档、校验 sha256，并按 `strip` 解压进
`pkginfo.install_dir()`。`install()` 只用来做剩下的调整——改权限、生成包装脚本、打补丁。

## 试一试

```bash
xlings index check ./hello.lua           # the format's rules, before anything else
xlings config --add-xpkg ./hello.lua     # into the local overlay index
xlings install hello
hello
xlings config --remove-xpkg hello
```

## 需要知道的

- **`spec = "3"`** 是现行的格式。它的 hook 看到的是标准 Lua 里做计算的部分（`string`、`table`、`math`）
  和它导入的模块——[hook 接口](../generated/xpkg-hook-api.md)：`fs`、`system`、`pkginfo`、`path`、`xvm`、`log` 等。
  一次调用是**动作**（`fs.move`、`fs.write`、`system.exec`：做不到它说的那件事时 hook 失败，并说出动作、路径和原因）、
  **询问**（`fs.is_file`、`system.run`），或交给 xlings 去做的**声明**（`xvm.add`）。recipe 要容忍的失败用 `pcall` 写出来。
  `spec` 为 1、2 的 recipe 照旧工作；要迁移一个，libxpkg `tools/` 里的 `xpkg-migrate` 改写它能改的，并列出其余的。
- **`install()` 之前下载已经放好。** 归档按条目的 `strip` 解压进 `pkginfo.install_dir()`（`strip = 1` 去掉顶层目录；
  有成员与声明不符时安装失败，并指出那个成员）；不是归档的下载按原名放进去。归档里套着的归档用 `fs.extract`。
- **顶层只做计算**：只是读 recipe（搜索、构建索引）时顶层也会运行，所以那里不调用 `fs`、`system`、`pkginfo`；
  随平台或架构不同的东西写进条目，或者写在 hook 里（`pkginfo.platform()`、`pkginfo.arch()`）。
- **每个资源都有 sha256，条目说明它提供哪些架构。** 文件按架构不同时按架构给出；只有一种架构的产物写固定 URL 加
  那一个键（`sha256 = { x86_64 = "<h>" }`）；各架构字节相同的（脚本、jar）每个键写同一个哈希。条目没列出的架构，
  在那台机器上下载之前就被拒绝；宿主要从载荷里运行的文件必须是宿主的机器
  （[载荷规则](../specs/payload-rules.md)，规则 M）。不写版本、写范围或写 `latest` 的请求，在宿主架构的版本中回答
  （2026.12.20.1+），所以只有部分架构才有的版本，写成列出这些架构的条目；配方不在加载时删除它。
- **给 `openkal` 的发行**是单独的一张表 `xpm.openkal`（2027.1.2.1+）：它的程序是镜像，在每个系统上经运行器启动，
  包写明用哪个运行器：`deps = { runner = "xim:okrun@>=0.10.0" }`。条目不需要写 `format`；与系统发行共用的安装钩子
  用 `pkginfo.platform()` 区分，`system.platform()` 是所在机器的（[xpkg §4.10](../specs/xpkg.md)）。
- **`archs`** 是各条目所列架构的并集，用于搜索；索引会检查它。
- **钩子**：`config()` 注册程序（`xvm.add`）、库和环境——声明了 `programs` 的包要注册它们，注册所写的 `file`
  不在载荷里时安装失败（2027.1.2.2+）；
  `uninstall()` 撤销 `config()` 做过而 xlings 不会自己撤销的事。hook 只要不返回 `false`、不报错就是成功。
  载荷保存安装时的 recipe 以及它导入的索引 lib，卸载运行的就是这一份：`uninstall()` 撤销的是它自己那次安装
  做过的事，不管索引那时是什么样。
- **hook 只写它的工作所需**（2026.12.31.1 起）。xlings 启动一个包的 hook 时，它们可以读取本机、使用网络，能写的是：这个包在 store 中
  自己的目录，所配置的 SubOS 或项目的内容，自己的日志与临时目录。在能守住它们的系统上（[11](11-sandbox-and-policy.md#包的-hook)），
  写到别处被拒绝，失败信息写出路径。下载的内容由 hook 改动与移动，归档解包的内容、单个文件与仓库都是如此（2026.12.31.2 起）。`HOME` 是一份私有的：
  个人的顶层文件在其中可读，`config()` 写到那里的内容会被报告而不保留；缓存与会话目录（`XDG_RUNTIME_DIR`）同样是这次启动自己的。配置个人文件的 recipe 写明它：`hook_access = { "user" }`
  （家目录、命令所在的目录、会话目录、xlings 自己的 `config/`）；工作属于管理员的写 `{ "system" }`，不受限定。新的 recipe 两者都不需要：
  `xvm.files`、`subos.env` 与 `system.admin_step` 是包影响到更远处的方式。
- **hook 需要的文件按摘要向 xlings 请求**：`fs.download(url, { sha256 = "<h>" })`，或这样的一个列表，返回各文件的路径。多个文件
  同时下载，缓存中已有的直接取用，一个地址失败时取另一个地区的，并经过核对。recipe 不启动 `curl`。发行版本身的那一个文件仍是条目的
  `url`，它在 hook 运行之前已经取得。
- **命令名就是交给 `xvm.add` 的整个名字**，包括其中的点（`ld.mold`、`python3.12`）。从程序文件名中，xlings 只去掉
  home 所属系统给程序的后缀（Windows 上的 `.exe`）。
- **包由 `namespace` 与 `name` 确定。** 不写 `namespace` 的包属于索引自身（官方索引中即 `xim:<name>`），不带命名空间的名称
  在各处都指它。与它同名的包声明自己的命名空间，并始终以全名引用。两者的命令也同名时，该包以 flavor 注册命令：`intel:duo`
  写作 `xvm.add("duo", { bindir = ..., flavor = "intel" })`，其版本列为 `3.0.0-intel`，与 `1.0.0` 并列
  （[flavor](03-packages-and-versions.md#同一程序的多个发行flavor202612201)）。
- **shell 补全用声明**，不写进 profile：
  `xvm.add("tool", { bindir = ..., completion = { bash = "share/completion/tool.bash", zsh = "share/completion/_tool", fish = "share/completion/tool.fish", pwsh = "share/completion/tool.ps1" } })`。
  载荷里的每个文件被链接到对应 shell 查找的位置，随 `xlings use` 切换、随版本卸载；xlings 的 profile 加载它们。
  程序能自己打印补全的，在 `install()` 里生成这些文件。hook 从不修改 shell 的 rc 文件或 xlings 的 profile。
- **`log.warn` 是给用户看的**：显示在命令的总结之后。进度用 `log.info`（`-v` 时显示）。
- **依赖**按平台声明（`deps = { runtime = {…}, build = {…} }`）。不带命名空间的名字指同一索引里的同名包；`name@<约束>`
  限定版本（`x@>=1 <4`、`x@^2`、`x@1.2.*`、`x@2.15.0.1`）。一个版本可以写自己的 `deps`，按字段整体替换平台的（不合并）。
  运行时依赖可以写成 `{ "x@>=1 <4", bind = "follow" }`：这个包运行在作用域的活动版本上，限于该范围，让它越界的 `use`
  被拒绝；字符串写法是 `bound`，即安装时解析到的版本。用到其中任一种的版本，须写 `min_client = "2026.12.14.1"` 或更新
  （检查器的 `deps-min-client`）。
- **构建依赖在每个 hook 中按名字可得**（xlings 2026.12.18.1）：`pkginfo.build_dep("xim:patchelf")` 在 `config()` 中与在
  `install()` 中一样得到回答，且不进入任何产物的搜索路径。更旧的客户端只在 `install()` 中回答它，面向它们时带上声明的版本：
  `build_dep(name, version)`。
- **宿主驱动经运行时的加载器到达**，而不是经写入 ELF 文件的搜索路径。链接宿主驱动用户态的包在 `exports.runtime.host_libdirs`
  中声明其目录，`libdirs` 写作 `{}`；加载器按名字把这些目录、其后是该包的运行时闭包，提供给每个进程
  （[派生状态](../specs/derived-state.md) §7）。
- 版本上的 **`revision`**：已发布版本的 payload 或 `config()` 的效果变了就提升它——这是安装该版本时（在任何一个 scope）唯一会响应的信号。
- **重装登记的是这次 `config()` 注册的全部。** 一个 revision 的 `config()` 不再注册某个程序、库或补全，重装的机器上它连同 shim 与放置的文件一起被撤回；新注册的会加进当前激活的版本。xlings 2026.12.5.3 起如此；更早的客户端遇到前一种会拒绝（`xvm-owned-group-incomplete`），所以在索引的 `requires.xlings.min` 到 2026.12.5.3 之前，revision 只增不减。
- **`installed()`** 回答安装前机器上有什么：返回非空的版本字符串表示已有，xlings 不执行 `install()`；其他返回（`nil`、`false`、`true`、`""`）都表示没有，`install()` 照常执行。返回版本，而不是 `true`。
- 已发布版本的资源不可变：新的 payload 用新的资产名，并提升 revision。
- 版本上的 **`floor`**：新 revision 修复的是每个已装副本都有的缺陷时，把 `floor` 提到这个 revision，使用它的程序和以它为依赖的安装才会替换旧副本；否则保持原值，旧副本继续可用，按名字 `xlings install` 这个包时才换成新打包。默认索引的检查要求提高 `revision` 的条目写明 `floor`。
- payload 里没有硬链接（Android 和 FAT 拒绝 `link(2)`）。
- **运行时属于环境。** 依赖 `glibc`（或 `musl`、`gcc-runtime`）的包，经 `<home>/abi/<家族>` 绑定到它所在环境的运行时，
  而不是安装时那一份 glibc：一个 payload 服务所有环境，环境换运行时也不改写它。不带版本的运行时依赖，由环境已有的运行时满足。
- **包可以声明一个运行时族。** 文件被别的包加载的包这样声明它，`${arch}` 是这个 home 的架构，
  取各系统上 image 的写法 `x86_64` 或 `aarch64`（macOS 上 `pkginfo.arch()` 回答 `arm64`）：

  ```lua
  exports = { runtime = { abi = "openkal-${arch}", libdirs = { "lib/${arch}" } } }
  ```

  装有它的 home 有 `<home>/abi/openkal-<arch>`：它的库目录，版本是锁定的那个，否则是最新的，各系统上都一样
  （[运行时族](../specs/derived-state.md#9-a-homes-run-time-families)）。依赖它的程序在 `install()` 里在自己的
  image 旁边建一个指向这个目录的链接，运行时更新后不必重装就用上新版本。目录取 `pkginfo.resolved_dep(依赖)`
  给出的那个：`source == "scope"` 时是 `libdirs[1]`（xlings 2026.12.25.1 起），否则是依赖自身 `install_dir`
  下的 `lib/<arch>`。索引的 `xim.pkgindex.library` 替 recipe 做这件事。
- **插件按它的接口注册。** 接口 `acme::Filter` 的插件是这个名字（`::` 写作 `.`）的目录下的一个目录，以它的包命名，
  其中放着插件需要在旁边的文件：

  ```lua
  xvm.files{ src = "lib/x86_64-openkal/shared", dst = "lib/openkal/plugins/acme.Filter/acme-blur",
             binding = "acme-blur@" .. pkginfo.version() }
  ```

  程序在 `XLINGS_SUBOS_LIB` 下的 `openkal/plugins/acme.Filter/` 中找到它。`mcpp pack` 写出的包由索引的
  `xim.pkgindex.library` 登记。
- **hook 启动什么。** 常见的工作接口自己完成，不启动程序：`fs.chmod`、`fs.extract`、`fs.copy`、`fs.symlink`、
  `fs.list`。启动程序用列表（`system.exec({ program, argument })`），不经过 shell。一行 shell 由系统的 `/bin/sh`
  运行；Linux 上没有它时（刚制作的根、只有一个程序的容器），计划先安装索引的 `busybox`，由它的 shell 与程序为 hook
  服务（2026.12.29.2）；所安装的配方都不启动程序时不安装它，这一点由配方的文本得出（2027.1.2.1）。只写 busybox 与 GNU 都理解的用法，并优先使用接口。
- **hook 在什么里运行。** hook 看到的是包所安装进的那个系统：xlings 自用时是这台机器，Windows、macOS 上是
  Luban host machine（静态的 xlings、busybox 与环境的运行时，没有这台电脑的任何工具），系统里是那个系统。
  这个根在标准 loader 路径（`/lib64/ld-linux-x86-64.so.2`、`/lib/ld-linux-aarch64.so.1`）上有 glibc 时，
  hook 启动的程序用它；没有时（host machine、Alpine），xlings 在那里给 hook 补上环境的运行时
  （`<home>/abi/<家族>`），所以 hook 下载后、xlings 改写之前就启动的程序也能运行——前提是包声明了运行时依赖
  （`deps = { runtime = { "xim:glibc" } }`）。由此有两点：
  - 机器的 glibc 比这个程序要求的旧时，它会失败，错误里说明 hook 看到的是哪个 glibc。要在 hook 里不依赖根的运行时
    就运行自己的 payload，先改写它（`elfpatch.set_interpreter(file, loader)`），或经环境的 loader 启动
    （`<home>/abi/<家族>/ld-linux-x86-64.so.2 <程序>`）。
  - 预编译的程序优先直接取它的平台归档（esbuild、codex、bun），不要依赖包管理器在运行时挑选平台的安装脚本。
- **hook 里不要运行 `sudo`。** 无人看守的安装没有终端可问。声明这一步，xlings 在安装结束后统一询问一次
  （没人可问时留给 `xlings self doctor --fix`）：

  ```lua
  system.admin_step({"chown", "root:root", helper}, "its sandbox helper must be root's")
  ```

  （面向 libxpkg 0.0.63 之前客户端的 spec 1、2 recipe 先探测：`if system.admin_step then ... end`。）
  索引的静态检查会拒绝未标注就运行 `sudo` 的 hook。
- **`extensions`** 给另一个程序的数据，按那个程序登记的命名空间分开（`extensions = { luban = { tier = 2 } }`）：
  xlings 原样带出、从不解读，改它不需要提升 `revision`。xlings 自己需要理解的字段，应提进规范，而不是放进 `extensions`
  （`docs/specs/xpkg.md` §3.4）。
- **`host_facts`**：`config()` 依据宿主生成内容时（以宿主当前加载的驱动版本命名的链接），按平台列出它读取的宿主文件
  （`host_facts = { linux = { "/sys/module/nvidia/version" } }`）。xlings 记录 `config()` 运行时这些文件的内容，
  文件变化后重新运行 `config()`：安装时、`xlings use` 时、进入 SubOS 时，以及 `xlings self doctor --fix`。
  按当时的宿主生成（用通配，不用文件名列表），重新运行 `config()` 即是完整的修复
  （`docs/specs/xpkg.md` §3.5）。

## 发布

先检查：`xlings index check <recipe 或索引>` 指出格式不接受的地方和所在行。比 recipe 所用格式旧的客户端只拒绝那一个包，
并说明哪个版本能读它。

发布到官方索引：向 [openxlings/xim-pkgindex](https://github.com/openxlings/xim-pkgindex) 提交 pull request，
它的文档说明了检查项、资源服务器（`xlings-res`）和 CI。发布到自己的索引：[31](31-hosting-an-index.md)。
