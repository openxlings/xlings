# 2026.12.18 发布的补充：发布形态、宿主驱动的库查找与 hook 的依赖上下文（补充十）

- 日期：2026-12-18。状态：D163 到 D181 已定（2026-12-18）；D165、D168、D169、D171、D172、D175、D178 到 D181 按推荐的做法取定，
  理由与不取的做法记在各自的行中。D163、D164 的 xlings 部分、D165 到 D167、D169、D176、D177、D180 已实现，D178、D179、D181 已实现于 libxpkg PR #64 与 PR #774（§8.4）；D168、D170
  已实现于 xim-pkgindex PR #2146（§8.4）。前提实测 V111 的 X11 部分已完成并通过（§2.4），Wayland、其他驱动版本与 WSL2 待测，索引的三个 issue 保留并各附验证方案。验证项见 §6；
  实施计划、任务依赖与实施状态在 §8。
- 关系：主方案 `2026-12-11-ecosystem-unified-design.md` 的**补充十**，补充九
  `2026-12-17-version-upgrade-design.md`（2026.12.18.1 的发布方案）的后续。D163 确认补充九 D159 的发布物命名；
  D165 到 D168 实现时修订规范 `graphics-stack-spec.md` 的 §4、§5 与 §12。
- 范围：
  - 2026.12.18.1 发布的形态与剩余步骤；
  - xim-pkgindex #2091、#2097（以及同一根因的 #1152、xlings#532）的根因、根治方案与归属；
  - xlings#775（Windows 上 hook 的 `io.popen` 返回 nil，`xim:llvm` 安装失败）的根因、归属与修复；
  - xlings 对 Lua 的依赖由 `mcpplibs.capi.lua` 迁到 `mcpplibs.mwrap.lua`；
  - 修复链：libxpkg、xlings、索引配方。

  根治的 xlings 部分并入 PR #774，随 2026.12.18.1 发布；索引的配方改动在发布之后合入（D164、D174）。
- 依据：
  - xlings `feat/version-upgrade`（2026.12.18.1，libxpkg 0.0.75）与 2026.12.5.3（libxpkg 0.0.69）的代码；
  - xim-pkgindex `main`（`7bc9b83b`）的 `glibc`、`gcc`、`libglvnd`、`nvidia-gl-host-link`、`wsl-gl-host-link`、
    `graphics` 配方与 `tools/res/graphics/patches/` 的 glibc 补丁；libxpkg `main`（0.0.75）的规范 `docs/spec/xpkg.md`；
  - 2026-12-18 的实测：原生 Linux x86_64，RTX 4080，NVIDIA 580.196.07，X11 会话，glibc 2.44.3 修订 6 的加载器
    （未改动）。

## 1. 问题

1. 发布物 `xlings-<ver>-bundle.tar.gz` 的名字没有说明它是哪种分发形态。xlings 以 openkal 镜像分发，有 bundle 与 okb
   两种形态，以后 openkal 的分发都按这两种形态出现。
2. #2091（WSL2）：Mesa 的 d3d12 驱动 `dlopen("libd3d12.so")` 失败，GTK 退回 Cairo。
3. #2097 第一部分：`libglvnd`、`nvidia-gl-host-link` 的 `config()` 找不到声明的构建依赖 patchelf，安装输出
   `dep_install_dir` 错误；ELF 改写只在宿主 PATH 上恰好有 patchelf 时成功。
4. #2097 第二部分：原生 Linux、NVIDIA 独显下，SubOS 内构建的 GTK 4 程序建不起 EGL display，退回 Cairo 或 llvmpipe。
5. #1152：NVIDIA 的 Vulkan 驱动经包的清单加载后拿不到设备，驱动按名字打开 `libnvidia-eglcore`、
   `libnvidia-glvkspirv`。xlings#532（已关闭，缺口记在规范 §5.4）：SubOS 内构建的程序带 DT_RUNPATH，拿不到 GPU。

6. xlings#775：Windows 上 xlings 2026.12.17.1 安装 `xim:llvm` 失败，`config()` 中 `io.popen` 返回 nil，列不出 `bin/`；
   2026.12.5.3 正常。索引中有 43 个配方调用 `io.popen`（`gcc`、`glibc`、`llvm`、`cuda-*` 等）。

## 2. 事实

### 2.1 2026.12.18.1 的发布状态

- PR #774 以 `8f255c05` squash 合入，版本 2026.12.18.1（四处一致）。
- 正式发布 `v2026.12.18.1` 由经验证的预发布转成（D175），资产为 `xlings-2026.12.18.1-openkal-bundle.tar.gz`、
  `xlings-2026.12.18.1.okb` 与各自的 `.sha256`，是 `releases/latest`；标签仍指向 PR 分支的头提交 `e88a044c`，不在 `main` 上。
  `config/aur/PKGBUILD` 的 sha256 取自该 bundle 的 sidecar。
- 镜像：GitHub 与 GitCode 的 `xlings-res/xlings` 各有 `2026.12.18.1` 的四个资产（GitCode 以 gitany 的镜像计划补齐，匿名 GET
  的 sha256 与 GitHub 的资产一致）。索引的条目由 xim-pkgindex PR #2144 写入（`latest` 指向它）。
- 安装脚本只由 `main` 分支提供，先取 `-openkal-bundle`，不存在时取该版本的平台归档（2026.12.17.1 及更早的版本）。
  2026.12.18.1 不发布平台归档，依赖该名字的脚本需要改为取 bundle（xim-pkgindex 的 `native-binary-hosts` 工作流是一例，见 §8.4 的 P1）。

### 2.2 加载器的缓存与默认目录

- glibc 2.44.3 自修订 2 起（索引的 `latest`，现为修订 6，x86_64 与 aarch64）带两个补丁
  （`glibc-2.44-default-dir-follows-loader.patch`、`glibc-2.44-sysconfdir-follows-loader.patch`）：加载器以
  PT_INTERP 的字面目录为第一个默认目录，缓存与 preload 文件取该目录上一级的 `etc/`；路径按字面处理，不解析符号链接。
  编译进去的前缀仍是保留的不存在路径，`strings` 看不出差别，判据是 `LD_DEBUG=libs` 的 `search cache=`。
  2.39、2.44、2.44.2 没有这一机制。
- 因此缓存的位置由程序的 PT_INTERP 决定：

  | PT_INTERP | 这样写的程序 | 缓存 |
  |---|---|---|
  | `<home>/abi/<family>/ld-linux-*` | xlings 安装时改写的包 | `<home>/abi/etc/ld.so.cache` |
  | `<glibc 载荷>/lib64/ld-linux-*` | SubOS 的 gcc 构建的程序（`gcc.lua` 把载荷的加载器写入 specs）、较早安装的包 | `<glibc 载荷>/etc/ld.so.cache` |
  | `/lib64/ld-linux-*` | 根（rootfs）内的程序 | 根内的 `/etc/ld.so.cache` |

- mcpp 构建的程序由 mcpp 自己给出 `--dynamic-linker=<registry 的 glibc 载荷>/lib64/ld-linux-*`、`-specs=` 与
  `-rpath`（本机 390 个 mcpp 构建的可执行文件全部如此），属于上表第二行；mcpp 的 registry 是一个 xlings home。
  #2097、#1152 的程序是这一类。
- ABI 的一代是一组符号链接，`abi::refresh` 以链接集合是否变化决定是否产生新的一代；根的运行时取同一组链接
  （`subos/root/root.cpp`）。运行时载荷可以来自机器的系统层（`abi.cpp` 的 `roots_`），对借用它的 home 只读。
- 没有任何一方生成缓存：载荷不带缓存文件，xlings 不写，配方不写。索引 `graphics.lua` 与 `glibc.lua` 的注释仍称
  加载器的缓存路径不存在。SubOS 内的库因此只能经各 ELF 文件自己的 DT_RPATH/DT_RUNPATH 与 glibc 自身的默认目录找到。
- 宿主驱动的用户态不是我们构建的，在内部按**裸名字** `dlopen` 私有库和依赖，自身不带搜索路径：
  NVIDIA 的 `libnvidia-glsi`、`libnvidia-eglcore`、`libnvidia-gpucomp`、`libnvidia-egl-*`，以及它们需要的
  `libdrm`、`libgbm`、`libxcb-dri3`、`libxcb-present`、`libXext`、`libwayland-*`（#2097、#1152）；Mesa d3d12 的
  `libd3d12.so`、`libdxcore.so`（#2091）。glvnd 的 GLX 与发行版的 EGL、Vulkan 清单也以裸名字给出 vendor 库。
- 加载器解析裸名字的顺序：调用者及其加载链上的 DT_RPATH 与可执行文件的 DT_RPATH（调用者没有 DT_RUNPATH 时）、
  `LD_LIBRARY_PATH`、调用者的 DT_RUNPATH、缓存、默认目录。宿主驱动库没有 RPATH/RUNPATH，缓存又不存在，它的查找只在
  加载链上某个对象恰好带传递的 DT_RPATH、且其中恰好有这些目录时成功。
- 现行的应对是在单个 ELF 上改搜索路径（规范 §5.1），每一处只覆盖一种加载链：
  - `libGLX.so.0` 强制 DT_RPATH 指向 vendor 目录（libglvnd 的 `config()`）；
  - NVIDIA 包装库（interposer）只把 `libGLX_nvidia.so.0` 转为 DT_RPATH；EGL 不转，转了会使 `eglInitialize` 失败
    （xim-pkgindex#593：DT_RPATH 的传递性把载荷闭包推进它之下的每一次查找）；
  - `libgallium` 的 DT_RUNPATH 追加 `wsl-gl-host-link/lib`（`graphics` 0.1.7，#2095）。
- 宿主链接包已有两项声明：`host_facts`（生成链接所依据的宿主文件）与 `exports.runtime.libdirs = { "lib" }`。
  声明 `host_facts` 的包共四个：`nvidia-gl-host-link`、`nvidia-video-host-link`、`libcuda-host-link`、
  `wsl-gl-host-link`。

### 2.3 `config()` 的依赖上下文

- xlings 只为运行时依赖建立解析记录（`libxlings/src/core/xim/installer_execute.cpp`，`node.runtime_deps` 的循环）；
  构建依赖的 `XLINGS_BUILDDEP_<NAME>_PATH` 只在 install hook 期间设置，`config()` 之前恢复。
- 因此 `config()` 中 `pkginfo.build_dep("xim:patchelf")` 落到显式依赖库，后者只接受精确版本，返回 nil 并输出
  `dep_install_dir` 错误；`build_dep("xim:patchelf", "0.18.0")` 可以解析。libxpkg 0.0.69 与 0.0.75 行为相同。
  `graphics.lua` 在 #2095 中把版本再写一遍，`libglvnd.lua`、`nvidia-gl-host-link.lua` 仍是只给名字的写法，
  `libglvnd` 也没有声明这个构建依赖。索引中调用 `build_dep` 的配方有 20 个。
- libxpkg 0.0.73 起提供进程内的 ELF 读写（`elf.read`、`elf.edit`），0.0.75 为 xlings 2026.12.17.1 起所带。

### 2.4 实测（V111 的 X11 部分）

布局：一个临时目录，按 home 的形状放 `abi/<family>/`（真实 ABI 绑定的链接）、一个只含宿主 NVIDIA 文件链接的驱动
目录、发布的 libglvnd（`libGLX.so.0` 恢复为 DT_RUNPATH，不含 vendor 目录）、以裸名字写的 EGL 与 Vulkan 清单。
消费者带 DT_RUNPATH。没有包装库，没有 `LD_LIBRARY_PATH`。缓存由载荷的
`sbin/ldconfig -X -f /dev/null -C <cache> <目录...>` 生成。真实 home 未被写入。

| 项 | 无缓存 | 缓存只含驱动目录 | 缓存含驱动目录与其依赖 |
|---|---|---|---|
| `libEGL_nvidia.so.0` 按名字加载 | 失败 | 成功 | 成功 |
| EGL 设备（无显示） | 0 个 | NVIDIA | NVIDIA |
| EGL on X11 | 无 display | 无 display | NVIDIA，64 个窗口配置 |
| GLX on X11 | 无 vendor | 缺 `libXext.so.6` | NVIDIA，15 个配置 |
| GTK 4（`gtk4-rendernode-tool` 改为 DT_RUNPATH） | `Failed to create EGL display`，`GskCairoRenderer` | —— | EGL，`GskNglRenderer` |
| Vulkan（`vkCreateInstance`、枚举设备） | `VK_ERROR_INCOMPATIBLE_DRIVER` | —— | NVIDIA GeForce RTX 4080 |
| PT_INTERP 写载荷加载器的消费者 | —— | —— | 同上（缓存在载荷的 `etc/`，ABI 一侧是指向它的链接） |
| 宿主有而未声明的库（`libXcursor`、`libXi`、`libxkbcommon`） | 打不开 | 打不开 | 打不开 |

- NVIDIA 的各对象都从驱动目录加载（`LD_DEBUG=libs`）；依赖先经各对象自己的 RUNPATH，找不到时才到缓存。
- `ldconfig` 总会加入它自己载荷的 `lib/`（glibc 自己的库，70 项）；带 `-X` 时除缓存文件外不写任何文件。
- 未测：Wayland 会话；其他驱动版本（550）；WSL2。

### 2.5 hook 的进程层与 `io.popen`（#775）

- 2026.12.17.1 起 Windows 的 `bin\xlings.exe` 是原生的 door，xlings 本身是 openkal 镜像（`xlings.oke`，由 okrun 加载运行）；
  2026.12.5.3 是原生程序。镜像运行在加载它的系统上，该系统的 shell 与进程接口由加载时选定（Windows 是 `cmd`，没有
  `/bin/sh`）。
- libxpkg 0.0.75 因此让 `os.execute`、`os.iorun`、`system.exec`、`system.run` 经宿主的进程层（`HostPorts.spawn`，xlings 在镜像中
  提供，`lua_boundary.cpp` 的 `image_spawn_port`）；`io.popen` 是 Lua 自带的函数，落在 C 库的 `popen` 上，后者启动
  `/bin/sh -c`。Windows 的镜像里没有该程序，`popen` 返回 NULL，Lua 的 `io.popen` 因此返回 nil。Linux 与 macOS 有
  `/bin/sh`，不受影响，与报告一致（只有 Windows）。这一机制由代码与 openkal 的接口（`posix_spawn` 之上的 `popen`）得出，
  Windows 镜像中的实测由 V120（发布候选的冒烟步骤）给出，已通过（§8.4）。
- 与 Lua 的绑定无关：xlings 的 `src/cli.cpp` 经 `mcpplibs.capi.lua`，libxpkg 经 `mcpplibs.mwrap.lua`，二者都是
  `compat.lua 5.4.7` 这同一份 C 库的封装；C 库的平台宏由 `mcpp_lua_platform_config.h` 在编译时按目标选定，mwrap 的
  feature 只能改变编译方式，不能给镜像提供它所在系统的进程层。
- `mcpplibs.capi.lua` 已废弃。生态方案（2026-12-11）要求 libxpkg 与 xlings 都换到 `mcpplibs.mwrap.lua`：libxpkg 已换，
  xlings 的二进制仍有 `src/cli.cpp` 一处旧配置读取在用（`cli.cppm`、`cli_render.cpp`、`cli_settings.cpp` 只留着
  未使用的导入），`libxlings/mcpp.toml` 的该项没有使用者。xlings 的其他 mwrap 依赖（`libarchive` 3.8.7.1、`libc`
  17.0.0.1）已是索引中的最新版。

## 3. 原则

1. **驱动属于机器，不属于程序。** 哪个 GPU 驱动在用，是宿主与运行时的事实；程序与库不携带驱动的闭包，已构建的程序
   不因驱动而重新构建。
2. **隔离不因此放松。** 运行时只按名字提供声明过的目录，宿主 `/usr/lib` 的其余部分仍不可见。
3. **改动放在拥有它的层，已有的机制不再造一遍。** 按位置找缓存是 glibc 载荷已有的行为；缓存的内容属于 xlings 的
   ABI 层；声明的格式属于 libxpkg；配方只声明。
4. **包的自足性与缓存无关。** 包自身的闭包仍由各 ELF 的搜索路径给出，由闭包检查保证；缓存不参与闭包检查。
5. **不做过渡方案。** 根治之前不增加新的搜索路径补丁。已有行为的缺陷修复不在此列（D173）。

## 4. 决定

| 编号 | 决定 | 不取的做法与代价 | 状态 |
|---|---|---|---|
| D163 | **发布物以 openkal 的两种形态命名。** openkal bundle `xlings-<ver>-openkal-bundle.tar.gz`（解压为同名目录；冷启动与安装脚本用），okb `xlings-<ver>.okb`（已安装的 xlings 所取的包），各带 `.sha256`。安装脚本先取 openkal bundle，缺少时回退到历史版本的平台归档；2026.12.17.1 的 `-bundle` 名没有用户，不回退。打包、CI、镜像、校验、AUR、测试与 `docs/92-release.md` 同步。补充九 D159 已据此修订 | 保留 `-bundle`：名字不表明形态；okb 也加 `openkal`：okb 本身即 openkal 的包格式，索引配方引用的名字不变 | 已定（2026-12-18），已实现（PR #774） |
| D164 | **根治的 xlings 部分并入 PR #774，随 2026.12.18.1 发布；索引的配方改动在发布之后合入。** 缓存的部分在没有声明时不起作用（不生成缓存，不增加链接，不产生新的一代），因此发布不等待 NVIDIA、Wayland、WSL2 的验证；hook 的两组记录（D169）对所有配方生效，由 V116 与现有的安装测试覆盖；这些验证是索引配方合入的条件。发布说明写明：机制随本版本发布，#2091、#2097 随索引的配方更新解决 | 2026.12.18.1 不带、另开 xlings PR 随后续版本：索引下限要等那个版本，#2097 多等一个发布周期，xlings 多一个 PR。所取做法的代价：PR #774 的范围增大，发布要等 libxpkg 0.0.76 | 已定（2026-12-18） |
| D165 | **运行时的加载器按名字提供宿主驱动。** 加载器的缓存只含：声明的宿主驱动目录，其后是声明包的运行时依赖闭包的库目录，以及 glibc 自身的库目录。缓存在加载顺序中位于各对象的 RPATH/RUNPATH 之后，只解析其余途径都找不到的名字；同一 soname 已加载时加载器复用它。闭包检查不读缓存 | 让每个可执行文件带包含驱动闭包的 DT_RPATH（现行规则，含链接器包装注入）：程序与驱动耦合，已构建的程序要重新构建，库上的传递 RPATH 已实测有害；`LD_LIBRARY_PATH`：传给所有子进程，包括宿主程序，违反 D64；用宿主的 `/etc/ld.so.cache`：宿主全部库可见，失去隔离；把驱动链接放进 `<home>/abi/<family>/`（默认目录）：该目录在消费者的 RPATH 中，驱动依赖的 libdrm、libwayland 会排到包自己的版本之前 | 已定（2026-12-18；X11 已实测通过） |
| D166 | **每个 glibc 载荷一份缓存，放在加载器已经读取的位置。** 缓存是 `<glibc 载荷>/etc/ld.so.cache`，由该载荷自己的 `ldconfig` 生成（格式、自身库的条目都与读取它的加载器一致）；ABI 的一代带 `etc/ld.so.cache`，是指向所绑定载荷的缓存的链接，与该代的其他链接同一性质。两种 PT_INTERP 读到同一个文件。glibc 不改动，mcpp 不改动。载荷属于系统层时由系统层的 home 生成；本 home 写不进去时 `self doctor` 指出。运行时的版本要求由宿主链接包的依赖表达（`xim:glibc@>=2.44.3`），所绑定的运行时不满足时 doctor 指出。理由见 §5.2 | 缓存放在 home 自己的目录，ABI 的一代与载荷各链接过去：home 的布局增加一项，根要另行使它可见，载荷目录仍要写入一个链接，换来的只是借用系统层载荷的 home 可以自己生成；home 一份缓存、各载荷共用：缓存中 glibc 自身库的条目属于生成它的版本，另一版本的进程会先于自己的默认目录读到；xlings 在进程内写缓存：要重新实现格式与排序，且须随 glibc 版本核对；只让工具链把 PT_INTERP 写成 ABI 的链接：mcpp 自己给出加载器，已构建的程序仍读不到 | 已定（2026-12-18） |
| D167 | **宿主链接包声明驱动目录，ABI 层是缓存的唯一写者。** libxpkg 在 `exports.runtime` 增加 `host_libdirs`：其中的库由运行时按名字提供给每个进程；`libdirs` 的含义不变（进入消费者的搜索路径）。宿主链接包声明 `host_libdirs = { "lib" }`、`libdirs = {}`。安装时 xlings 把声明写入载荷的解析记录（`.xlings-resolution.json` 的 `host_libdirs`，绝对路径），ABI 层由这些记录取 home 中每个声明包已安装的最新版本，驱动目录在前、依赖闭包的目录在后（闭包沿各依赖的解析记录广度优先，运行时本身除外），为 home 自己的每个 glibc 载荷生成缓存（临时文件加重命名），旁边的 `etc/ld.so.cache.xlings` 记录所依据的目录与各目录的修改时间。不读配方，不增加 home 的状态文件。缓存是派生状态：声明包或其闭包安装、`config()`（含 `host_facts` 变化引起的重新配置）、卸载，以及 glibc 载荷安装时重建；`self doctor` 报告缺失或过期，`--fix` 重建 | 由 `host_facts` 与 `libdirs` 推断：不增加字段，但驱动目录仍会进入消费者的搜索路径，`host_facts` 的含义（`config()` 读哪些宿主文件）也被借作他用；在 `config()` 中以函数声明（同 `subos.env`）：重建缓存要运行 hook 或另存一份记录；每个配方自行写缓存：多个包写同一文件，没有单一写者 | 已定（2026-12-18） |
| D168 | **宿主驱动不再经 RPATH 到达。** 配方删除 `libGLX.so.0` 的强制 DT_RPATH、NVIDIA 包装库与 `interposer-stub` 依赖、`libgallium` 的 RUNPATH 追加；EGL 与 Vulkan 的清单指向宿主链接包中的链接。`libGLX.so.0` 以自身的 DT_RUNPATH 到达 vendor 目录（我们自己的 vendor，即 Mesa），以 `elf.edit` 在进程内写入。三个配方不再声明 patchelf。`.wiring` 不再有 `needs-transitive-consumer`；`xlings-gl-doctor` 以缓存中有无 vendor 判定。规范 §5.1 的规则（可执行文件 DT_RPATH）不变，但不再是到达宿主驱动的条件；§4、§5.4、§12 随实现修订 | 保留现有补丁并加上缓存：两套机制并存，`.wiring` 的判定无法说明是哪一套生效 | 已定（2026-12-18） |
| D169 | **每个 hook 的依赖上下文一致。** xlings 为每个 hook（install、config 与重新配置）提供两组记录：运行时依赖（进入闭包与 RPATH 计算）与构建依赖（`resolved_build_deps`，不进入闭包）。记录取自本次计划中的构建依赖节点，重新配置的计划与安装相同，构建依赖的载荷由计划保证在场；记录所指的载荷不在 store 中时 `build_dep` 返回 nil 并说明如何找回。libxpkg 的 `pkginfo.build_dep(name)` 先按构建记录以声明的坐标解析，不需要重复版本，不回退到宿主 PATH。`XLINGS_BUILDDEP_*` 保留为兼容。与 D165 到 D168 相互独立 | 把构建依赖并入运行时记录：`elfpatch.closure_lib_paths` 会把工具的目录写进产物的搜索路径；只在 install hook 提供：`config()` 与 reconfig 继续不一致 | 已定（2026-12-18） |
| D170 | **旧客户端由索引的下限隔开。** D168 的配方版本合入时，索引的 `requires.xlings.min` 升到带 D167 的 xlings 版本（2026.12.18.1）；更旧的客户端按指针路由到此前的快照，得到现在的配方与行为。提升之前指针的历史中已有可回退的快照 | 配方内以能力探测拒绝旧客户端：要为探测增加一个别无用途的函数，旧客户端在下载之后才被拒绝；配方内保留两套机制：同 D168 所不取 | 已定（2026-12-18） |
| D171 | **缓存属于 home，不属于某个 SubOS。** 一个 SubOS 安装的宿主链接包，使同一 home 中使用同一 glibc 载荷的程序都能按名字找到宿主驱动。依据是原则 1；载荷与 ABI 绑定本来就是 home 一级的。根（rootfs）内的 `/etc/ld.so.cache` 属于系统的拥有者，不在本补充范围内，同一声明可供它使用 | 每个 SubOS 一份缓存：加载器的位置是 home 一级的，一份缓存无法按 SubOS 区分 | 已定（2026-12-18） |
| D172 | **issue 的去向。** #2091 在 WSL2 上验证 `graphics` 0.1.7 后关闭（根治后改走缓存，不影响关闭）；#2097 第一部分随 D173 关闭，第二部分在根治发布并通过 V112 后关闭；#1152 同根治关闭；mcpp 的 registry 由 mcpp 所用的 xlings 生成缓存，向 mcpp 提 issue 采用该版本（mcpp 只提 issue）；规范 §5.4 的缺口（xlings#532）中到达宿主驱动的部分随之消除 | 各自修补：同一根因修四遍 | 已定（2026-12-18） |
| D173 | **#2097 第一部分作为索引的缺陷修复先行。** `libglvnd.lua`、`nvidia-gl-host-link.lua` 按 `graphics.lua`（#2095）的写法解析 patchelf（声明构建依赖，`build_dep(name, version)`，`system.run`），升 `revision`。它使现有行为按设计工作，不增加搜索路径补丁，不依赖 xlings 的发布；D168 实现时这段代码随补丁一起删除 | 等根治：在此之前每次安装 `xim:graphics` 输出三条错误，宿主没有 patchelf 的机器上 vendor 目录的改写不发生 | 已定（2026-12-18） |
| D174 | **每个仓库一个 PR。** libxpkg 一个（`host_libdirs` 与构建记录，发布 0.0.76）；xlings 并入 PR #774；xim-pkgindex 的根治改动一个。索引另有两个 PR 是必要的：D173 的缺陷修复须先于提升下限合入并发布指针，旧客户端回退到的快照才包含它；发布后的 `bump_index` 由发布流程产生 | D173 并入根治的索引 PR：低于下限的客户端停在不含该修复的快照上；xlings 另开 PR：见 D164 | 已定（2026-12-18） |
| D175 | **版本保持 2026.12.18.1；预发布重出一次，正式发布复用经验证的预发布。** 旧预发布及其标签删除，从 PR #774 的新头提交 `e88a044c` 重出预发布，四个系统的候选与本机的验证在这一份字节上完成；合入后把该预发布转为正式发布（`prerelease=false`、`latest`），不重新构建：经验证的字节即发布的字节，`config/aur/PKGBUILD` 的 sha256 取自它的 sidecar。标签留在 PR 的头提交上，由此不在 `main` 的历史中；`release.yml` 在 `channel=release` 时才运行的索引发布与镜像两个任务不运行，由本地补齐（GitHub 与 GitCode 的 `xlings-res/xlings`，GitCode 以 gitany；`tools/bump_index.py` 与索引 PR） | 升到 2026.12.18.2：补充九、规范与兼容标记中以 2026.12.18.1 标注的生效版本都要改，而预发布从未被索引或 `latest` 指向；合入后在 `main` 上以 `channel=release` 重新构建：得到另一份未验证的字节（构建不可复现），要再等一轮候选 | 已定（2026-12-18），已实现 |
| D176 | **旧项目文件转换出的 `xlings.toml` 可由命令写入。** 2026.12.17.1 起，项目的 `.xlings.json` 在第一次写作用域的命令时转换为 `xlings.toml`；按平台声明的条目（`"mcpp": { "linux": "…" }`）被写成 `[dependencies.mcpp]` 子表，而声明的写者只读一行一个条目，之后每个向该项目声明的命令都在安装之后失败（libxpkg 的 macOS、Windows CI 因此失败）。转换改为把按平台的条目写成行内表（`mcpp = { linux = "…" }`），与写者读取的形式一致；按平台声明的条目仍不由命令改写（规范 `xlings-toml.md`）。CI 中只为本次任务安装的工具以 `-g` 装入 home 的 SubOS | 写者读取子表：写者以行为单位保证其余字节不变，读子表要扩大它的语法；保留现状：带按平台条目的旧项目在新版本上不能再声明任何包 | 已定（2026-12-18），已实现（PR #774；libxpkg 的 CI 在其 PR 中） |
| D177 | **复制出 home 的 door 仍运行其发行版。** mcpp 把 PATH 上的 xlings（"它自带的与 PATH 上的取较新者"）作为单个文件复制到其 registry（`<registry>/bin/xlings`）并在那里运行 `self init`；2026.12.17.1 起该文件是不含客户端的 door，registry 中没有镜像，于是以 127 退出（libxpkg 的 macOS、Windows CI 因此失败，mcpp 2026.11.22.1 与 2026.12.13.2 相同）。door 在既无登记、store 与入口旁也无镜像时，取默认 home 的 store 中**它自己的发行版**（其 `XLINGS_DOOR_BUILD`）的镜像运行；规范 `self-update.md` §2 第 5 条；发布候选的 `okb-smoke.sh` 在四个系统上复制 door 并运行 `--version` 与 `self init` | 只向 mcpp 提 issue：已发布的 mcpp 在装有 2026.12.17.1 及以后版本的机器上首次初始化 registry 时一直失败；door 携带镜像（单文件形态）作为 home 的入口：每个 home 的入口重复一份镜像，且入口前移的规则要改；在 door 中按 PATH 或位置猜测来源 home：复制之后来源已不可知，版本号是唯一与复制一同保留的事实 | 已定（2026-12-18），已实现（PR #774）；向 mcpp 提 issue：复制 xlings 的发布布局而非单个文件 |
| D178 | **#775 归属宿主侧：libxpkg 的 hook 接口修复，xlings 提供进程层，索引不改。** 失败的调用是镜像里 C 库的 `popen`，它启动镜像所在系统没有的 `/bin/sh`，与 `os.execute`、`os.iorun` 在 0.0.75 之前的缺陷同一性质。hook 的进程接口由 libxpkg 定义，宿主经 `HostPorts.spawn` 提供；缺口在接口，修复一次，索引中 43 个配方与 awesome、scode、d2x 等其他索引的配方、旧快照中的配方同时恢复 | 逐个改配方（`os.iorun`、`fs.list`）：43 个配方，其他索引与已发布的快照改不到，下一个配方还会写 `io.popen`；在 xlings 的 `lua_boundary` 中覆盖 `io.popen`：Lua 状态与兼容层归 libxpkg，每个宿主各写一份；给 Windows 的镜像提供 `/bin/sh`：配方里的命令行在 Windows 上本是 cmd 的写法（`dir /b`、`2>nul`），换 shell 改变含义，违背由宿主选择 shell 的 0.0.75 设计 | 已定（2026-12-18），已实现（libxpkg PR #64） |
| D179 | **兼容层的 `io.popen(cmd [, "r"])` 与 `os.execute`、`os.iorun` 走同一进程层，所有宿主一致。** 命令运行到结束，标准输出留给句柄，标准错误进 hook 日志；句柄提供 `read`（`"l"`、`"L"`、`"a"`、`"n"`、字节数）、`lines`、`close`（与 `os.execute` 同样的 `true, "exit", 0` 或 `nil, "exit", code`），`io.type` 识别它；写模式返回 nil 与说明（已结束的命令无从写入）。宿主不提供端口时用库自己的层，因此原生宿主与镜像的行为相同。spec 3 的配方没有 `io`，不变；兼容层冻结的原则（不增不改名字）不受影响：`io.popen` 不是新名字，是让它在每个宿主上按原来的含义工作。规范 §6.6；libxpkg 0.0.77 | 句柄保持流式（边运行边读）：进程层的接口是运行到结束再给输出，配方都是查询式用法（列目录、读版本）；写模式：需要双向管道，端口没有，且没有配方使用 | 已定（2026-12-18），已实现（libxpkg PR #64） |
| D180 | **xlings 只经 `mcpplibs.mwrap.lua` 使用 Lua。** `src/cli.cpp` 的旧配置读取改用上游的名字（`luaL_newstate`、`lua_getglobal`，宏在 `mcpplibs::mwrap::lua::macros`），删去 `cli.cppm`、`cli_render.cpp`、`cli_settings.cpp` 中未使用的导入与别名，`mcpp.toml` 的 `mcpplibs.capi.lua` 换为 `mcpplibs.mwrap.lua = "5.4.7.1"`，`libxlings/mcpp.toml` 删去没有使用者的 `mcpplibs.capi.lua`。二进制中 libxpkg 与 xlings 用同一个封装。不依 mwrap 的 feature 解决 #775：见 §2.5 | 保留 `capi.lua`：已废弃的封装与 mwrap 并存，生态方案已决定它不再被生态内的仓库依赖；用 mwrap 的 feature 提供进程层：feature 改变 C 库的编译，镜像要的是加载它的系统的进程层 | 已定（2026-12-18），已实现（PR #774） |
| D181 | **镜像里的 hook 进程层由发布候选在四个系统上验证。** 夹具配方 `hookpopen`（以 `io.popen` 列目录，如 `xim:llvm` 的 `collect_bin_apps`；再经 `os.iorun`、`os.execute` 运行命令）既是开发测试（`tests/e2e/hook_process_layer_test.sh`，ledger `HOOK-PROCESS-LAYER`），也是候选的冒烟步骤（`okb-smoke.sh` 在每个系统的镜像里安装它，Windows 的镜像是失败发生的地方）。2026.12.17.1 之前这一层没有任何测试覆盖 Windows 的镜像 | 只在 libxpkg 用假端口测试：端口之上的 xlings 与 Windows 的镜像仍无覆盖；只测 Linux：失败只在 Windows 出现 | 已定（2026-12-18），已实现（PR #774） |

## 5. 设计要点

### 5.1 合入与发布的顺序（D163、D164、D174、D175）

1. 索引：D173 的缺陷修复合入，指针发布。
2. libxpkg：`host_libdirs` 与构建记录合入，发布 0.0.76，进入 mcpp-index。
3. PR #774：ABI 层的缓存、hook 的两组记录、测试与规范；先以 libxpkg 的提交固定，0.0.76 发布后改为版本；CI 全部通过，
   自审。
4. 预发布：删除旧预发布 `v2026.12.18.1` 及其标签，从新的头提交重出；验证四个系统的候选（安装脚本、okb、旧客户端升级、
   镜像中的 hook 进程层），并以索引的根治分支在本机 NVIDIA 做端到端（V112 的 X11、580 部分）。
5. 合入 PR #774（squash；合入账号见发布流程）；取消合入触发的 CI；把预发布转为正式发布（D175）。
6. 镜像与索引：GitHub 与 GitCode 的 `xlings-res/xlings` 以本地的资产补齐（GitCode 以 gitany，以匿名 GET 验证）；
   `tools/bump_index.py 2026.12.18.1 <index>` 与索引 PR；验证新安装与旧客户端的 `self update`；关闭 #773。
7. 索引：根治的配方与下限合入。合入时 V112 的 X11、580 部分与 V117 的路由部分已通过；V115（WSL2）与 V112 的其余部分随 G1 补测，
   其风险记入 `graphics-stack-spec.md` §12 缺口 5。规范定稿；issue 在补测通过后关闭。

### 5.2 缓存的位置与读取（D165、D166）

```
<home>/data/xpkgs/xim-x-glibc/<ver>/
  ├─ lib64/ld-linux-x86-64.so.2          加载器
  ├─ sbin/ldconfig                        生成缓存（同一载荷）
  └─ etc/ld.so.cache                      缓存（ABI 层写）
<home>/abi -> abi.gen/<n>/
  ├─ <family>/ld-linux-x86-64.so.2 -> 载荷的加载器
  └─ etc/ld.so.cache -> 所绑定载荷的 etc/ld.so.cache

程序（任意 dtag，任一种 PT_INTERP）
  ├─ 各对象的 RPATH/RUNPATH：包自身的闭包（不变）
  └─ 缓存（其余途径找不到时）
       ├─ <nvidia-gl-host-link>/lib、<wsl-gl-host-link>/lib …   声明的宿主驱动目录
       ├─ <libdrm>/lib、<mesa>/lib、<libxcb>/lib、<wayland>/lib … 声明包的运行时依赖闭包
       └─ <glibc 载荷>/lib                                        ldconfig 自带
```

D166 取"放在载荷的 `etc/`"的理由：

1. 这是加载器已有的约定：以载荷的加载器启动时读载荷的 `etc/`，以 ABI 的链接启动时读 `<home>/abi/etc/`，两处由一条
   链接合一。mcpp 构建的程序（载荷拼写）不改、不重建即可读到。
2. ABI 的一代仍然只是一组链接：缓存链接是 `abi::links` 多出的一项，根取同一组链接，不需要另写代码；缓存内容更新
   （驱动升级）只替换文件，不产生新的一代。
3. home 的布局不增加条目，不需要 home 格式步骤，旧客户端读到的 home 不变。
4. 载荷是派生状态，缓存随它重建；发布的 ELF 不被改写。
5. 驱动的声明跟随运行时的拥有者：系统层部署中由系统层的 home 生成，与原则 1 一致。
6. 工具链以后改为写 ABI 的链接时，读到的仍是同一个文件，没有要迁移的东西。

- 生成：`<载荷>/sbin/ldconfig -X -f /dev/null -C <临时文件> <目录...>`，再重命名为 `etc/ld.so.cache`，旁边写
  `etc/ld.so.cache.xlings`（目录、各目录的修改时间、声明包）。只有带这份记录的缓存由本层删除。`-X` 不改动
  目录中的链接；`ldconfig` 是静态程序，作为一次启动由 xlings 给出它的环境（D64）。没有任何声明时不生成缓存、不增加链接、不产生
  新的一代，已有的缓存删除，加载器行为与现在相同。生成失败是一条发现，不使安装失败。
- 驱动升级：宿主链接包的链接由 `host_facts` 触发的重新配置更新，缓存随后重建；在此之前链接悬空，与现在相同，
  `self doctor` 与 `xlings-gl-doctor` 指出。
- 沙箱视图：缓存中的路径与现在经 RPATH 打开的是同一批文件，视图的可见性要求不变。
- 安全：缓存位置来自 PT_INTERP，不来自环境变量；缓存与加载器同在用户的 home 中，信任边界不变。

### 5.3 声明与配方（D167、D168）

声明的形状（示意；依赖的具体列表在实现时由驱动文件的 DT_NEEDED 与实测确定）：

```lua
-- nvidia-gl-host-link（wsl-gl-host-link、nvidia-video-host-link、libcuda-host-link 同）
exports = { runtime = { host_libdirs = { "lib" }, libdirs = {} } },
deps = { runtime = { "xim:glibc@>=2.44.3", "xim:libglvnd@>=1.7", "xim:libX11@>=1.8", "xim:libXext@>=1.3",
                     "xim:libxcb", "xim:libdrm", "xim:mesa", "xim:wayland" } },   -- 驱动按名字打开的依赖
```

| 配方 | 现在 | D168 之后 |
|---|---|---|
| `nvidia-gl-host-link` | 链接宿主文件；以 patchelf 从 `interposer-stub` 造包装库并改标签；清单指向包装库 | 链接宿主文件；清单指向链接；声明 `host_libdirs` 与驱动的依赖 |
| `libglvnd` | `libGLX.so.0` 强制 DT_RPATH（patchelf，`os.exec`） | `libGLX.so.0` 的 DT_RUNPATH 加 vendor 目录（`elf.edit`） |
| `graphics` | `libgallium` 的 RUNPATH 追加 WSL 桥目录（patchelf） | 不改 ELF；`.wiring` 记录缓存中的 vendor |
| `wsl-gl-host-link` | 链接宿主文件 | 同左，声明 `host_libdirs` |

### 5.4 hook 的依赖上下文（D169）

| 查询 | 现在（0.0.75） | D169 之后 |
|---|---|---|
| install 中 `build_dep("xim:patchelf")` | 环境变量命中 | 构建记录命中 |
| `config()` 中 `build_dep("xim:patchelf")` | nil，输出错误 | 构建记录命中 |
| `config()` 中 `build_dep("xim:patchelf", "0.18.0")` | 显式依赖库命中 | 构建记录命中 |
| `closure_lib_paths()` | 运行时记录 | 运行时记录（构建记录不进入） |

D168 之后图形的三个配方不再查询 patchelf；D169 是 hook API 的一致性，供其余使用构建依赖的配方，不在根治的关键路径上。

### 5.5 归属与 PR（D174）

| 归属 | 内容 | 决定 | PR |
|---|---|---|---|
| glibc 载荷 | 不改动（按位置找缓存已在 2.44.3 修订 2 起的载荷中） | D166 | —— |
| libxpkg | `exports.runtime.host_libdirs` 的读取与规范 §4.1；构建记录与 `build_dep` 的解析；发布 0.0.76，进入 mcpp-index | D167、D169 | 一个 |
| xlings（`xlings.core.abi`、`core/xim/installer_execute.cpp`、`core/xself/doctor.cpp`） | 生成与重建缓存，ABI 一代中的链接，doctor；每个 hook 的两组记录；闭包检查的说明文字；测试与规范 | D165 到 D167、D169、D171 | PR #774 |
| xim-pkgindex | #2097 第一部分的缺陷修复 | D173 | 一个（先行） |
| xim-pkgindex | 宿主链接包的声明与依赖；删除 RPATH 补丁与包装库；`glibc.lua`、`graphics.lua` 中关于缓存的注释；索引下限 | D168、D170 | 一个（发布之后） |
| libxpkg | 兼容层的 `io.popen` 经进程层，句柄的读取；规范 §6.6；发布 0.0.77，进入 mcpp-index | D178、D179 | 一个（#64） |
| xlings（`src/cli.cpp`、两个 `mcpp.toml`、`tests/e2e`） | Lua 依赖迁到 mwrap；固定 libxpkg 0.0.77；夹具配方、开发测试与候选的冒烟步骤 | D180、D181 | PR #774 |
| xim-pkgindex | #775 不改动；`io.popen` 的配方在迁到 spec 3 时改用 `system.run`、`fs.list`，不是条件 | D178 | —— |
| 规范 | xlings `.agents/docs/graphics-stack-spec.md`、`docs/specs`；libxpkg `docs/spec/xpkg.md` | §7 | 随各自的 PR |

mcpp 不改动；向 mcpp 提 issue，采用带缓存的 xlings 版本（D172）。

## 6. 验证项

| 编号 | 验证 | 形式 |
|---|---|---|
| V111 | 前提实测：缓存只含声明的目录时，DT_RUNPATH 的消费者经 EGL、GLX、Vulkan 得到 NVIDIA，GTK 4 得到 `GskNglRenderer`；无缓存时退回 Cairo；两种 PT_INTERP；未声明的宿主库打不开。X11 已通过（§2.4）；Wayland 会话待测 | 本地，记录 `LD_DEBUG=libs` 与渲染器 |
| V112 | #2097 与 #1152 的复现步骤在根治版本上得到 NVIDIA 硬件渲染与 Vulkan 设备；驱动 550 与 580；`.wiring` 与 `xlings-gl-doctor` 的结论与加载器一致；已构建的程序不重新构建 | 本地 NVIDIA 主机，`graphics/matrix.sh` 两种消费者标签 |
| V113 | 缓存的生成与重建：安装、重新配置（宿主事实变化）、卸载、glibc 载荷安装；`self doctor` 报告缺失与过期，`--fix` 重建；无声明时没有缓存 | xlings e2e，夹具宿主链接包（一个库按裸名字打开同目录的另一个库） |
| V114 | 隔离与优先级：缓存只含声明的目录；未声明的宿主库按名字打开失败；消费者自己搜索路径中的库先于缓存 | xlings e2e，同一夹具 |
| V115 | WSL2：`libd3d12.so` 经缓存解析，`libgallium` 不被改写，GTK 得到 `GskNglRenderer` | WSL2 机器 |
| V116 | `config()` 中只给名字的 `build_dep` 可解析；构建依赖不出现在 `closure_lib_paths()` 与任何产物的搜索路径中 | libxpkg 单元测试与 xlings e2e |
| V117 | 低于下限的客户端路由到此前的快照，`xim:graphics` 安装成功，行为与现在相同 | 索引的旧客户端安装测试 |
| V118 | 2026.12.18.1 正式发布：资产名、sidecar、CN 镜像 GET、`bump_index` 后的新安装与旧客户端升级；合入到发布之间安装脚本可用 | 发布流程 |
| V120 | 镜像里的 hook 进程层：夹具配方以 `io.popen` 列目录、以 `os.iorun`、`os.execute` 运行命令，在 Linux、macOS、Windows、aarch64 的镜像中安装成功；去掉修复时 Windows 的候选失败（#775 复现） | 发布候选的 `okb-smoke.sh`；开发测试 `hook_process_layer_test.sh` |
| V119 | 两种 PT_INTERP 读到同一缓存；ABI 切换到另一 glibc 载荷后两个载荷各有自己的缓存；根内以 ABI 的链接启动的程序读到缓存；所绑定的运行时不满足宿主链接包的依赖、或载荷只读时由 doctor 指出 | xlings e2e（根的部分在 CI 的 root 任务） |

## 7. 规范与约定

- `graphics-stack-spec.md`：§4 增加"宿主 vendor 与驱动的私有库经运行时的加载器缓存到达"；§5.1 注明可执行文件的
  DT_RPATH 不再是到达宿主驱动的条件；§5.4 与 §12 移除由本补充解决的缺口。随 D168 的实现修订。
- xlings `docs/specs`：ABI 层的缓存（位置、内容与顺序、写者、触发、doctor）；hook 的依赖上下文（两组记录、
  `build_dep` 的解析顺序）。
- libxpkg `docs/spec/xpkg.md` §4.1：`exports.runtime.host_libdirs`；§6.6：`io.popen` 经进程层（D179）。
- 索引：`glibc.lua`、`graphics.lua` 中"加载器不经缓存解析"的说明改为现状；`index-compat.json` 的下限（D170）。
- `docs/92-release.md`：已按 D163 修订。发布说明（2026.12.18.1）：宿主驱动的缓存机制随本版本发布，#2091、#2097 随索引的配方更新解决。

## 8. 实施计划与任务依赖

### 8.1 任务

| # | 仓库 | 任务 | 内容 | 验证 | 依赖 |
|---|---|---|---|---|---|
| I1 | xim-pkgindex | #2097 第一部分 | `libglvnd.lua`、`nvidia-gl-host-link.lua`：声明并按坐标与版本解析 patchelf，`system.run`，升 `revision`；合入，指针发布 | 索引的 Lua 用例、安装测试；本机安装无 `dep_install_dir` 错误 | —— |
| L1 | libxpkg | `host_libdirs` | `ExportsRuntime` 与加载器读取该字段；规范 §4.1 | 单元测试 | —— |
| L2 | libxpkg | 构建记录 | 执行上下文带构建依赖的记录；`pkginfo.build_dep(name)` 按声明的坐标解析；规范 | V116（库内） | —— |
| L3 | libxpkg | 发布 | L1、L2 同一个 PR 合入；0.0.76 的标签与 mcpp-index 条目 | 发布流程；指针生效后再让 CI 解析 | L1、L2 |
| L4 | libxpkg | `io.popen` | 兼容层的 `io.popen` 经进程层，句柄 `read`、`lines`、`close`；规范 §6.6；版本 0.0.77；合入、标签、CN 镜像、mcpp-index 条目 | 假端口与真实进程的单元测试（去掉修复时失败）；指针生效后再让 CI 解析 | —— |
| X1 | xlings #774 | 升级 libxpkg | PR 上先固定到 libxpkg 的提交，L3 之后改为 0.0.76 | 构建 | L1、L2（提交）；L3（版本） |
| X2 | xlings #774 | 缓存的写者 | 从 store 中已安装包的清单与解析记录取声明与依赖闭包；顺序；启动载荷的 `ldconfig`；临时文件加重命名；`abi::links` 增加缓存链接（仅在缓存存在时） | 单元测试：顺序、无声明时不起作用 | X1 |
| X3 | xlings #774 | 触发与 doctor | 安装、`config()`、卸载之后与 glibc 载荷安装之后重建；`self doctor` 的发现（缺失、过期、运行时不满足依赖、载荷只读）与 `--fix`；闭包检查的说明文字 | V113、V119 | X2 |
| X4 | xlings #774 | hook 的两组记录 | 每个 hook 得到运行时与构建两组记录；重新配置不下载构建依赖；`XLINGS_BUILDDEP_*` 保留 | V116；现有的安装测试 | X1 |
| X5 | xlings #774 | 测试 | 夹具宿主链接包与两种 PT_INTERP 的消费者（e2e）；ledger 条款与用例 | V113、V114、V116、V119；汇总门禁 | X2、X3、X4 |
| X6 | xlings #774 | 规范与文档 | `docs/specs`（ABI 的缓存、hook 的依赖上下文），`graphics-stack-spec.md` 的机制部分，本补充 | lint、文档测试 | X2 到 X4 |
| X10 | xlings #774 | Lua 依赖与 libxpkg 0.0.77 | `src/cli.cpp` 迁到 `mcpplibs.mwrap.lua`，删去 `capi.lua`；固定 libxpkg 0.0.77 | 构建；全部 lint | L4 |
| X11 | xlings #774 | 进程层的测试 | 夹具配方 `hookpopen`；开发测试与 ledger `HOOK-PROCESS-LAYER`；`okb-smoke.sh` 的步骤 | V120 | X10 |
| X7 | xlings #774 | CI 与自审 | 全部 lint；三个平台的 CI；自审 | CI 全部通过 | X5、X6、L3、X10、X11 |
| P1 | xim-pkgindex | 根治的配方（分支） | 四个宿主链接包声明 `host_libdirs` 与依赖；`nvidia-gl-host-link` 去掉包装库；`libglvnd` 以 `elf.edit` 写 RUNPATH；`graphics` 不改 ELF、`.wiring` 记录缓存中的 vendor；注释；新版本号 | 索引的 Lua 用例 | L1（字段的形状） |
| X8 | xlings #774 | 预发布与端到端 | 删除旧预发布与标签后重出；四个系统的候选（含 Windows 镜像的 `io.popen` 步骤）；以 P1 的分支在本机 NVIDIA 做端到端 | 发布流程的候选；V112 的 X11、580 部分；V120 | X7、P1 |
| X9 | xlings | 合入与正式发布 | squash 合入；删除预发布与标签；`release.yml`；CN 镜像；`bump_index` 与索引 PR；AUR 的 sha256；关闭 #773 | V118 | X8 |
| G1 | —— | 补测 | Wayland 会话、驱动 550、WSL2 的机器上的实测 | V111（Wayland）、V112、V115 | P1；X8 的预发布 |
| P2 | xim-pkgindex | 根治的配方合入 | 下限升到 2026.12.18.1；旧客户端安装测试；合入，指针发布 | V112、V115、V117 | X9、I1、G1 |
| S1 | xlings | 规范定稿 | `graphics-stack-spec.md` §4、§5.1、§5.4、§12 | lint | P2 |
| C1 | —— | 关闭 issue | #2091、#2097、#1152；向 mcpp 提 issue | V112、V115 | P2 |

### 8.2 依赖关系

```
I1 ─────────────────────────────────────────────────────────────┐
L1 ─┬─ L3 ───────────────────────────────┐                      │
L2 ─┘                                    │                      │
L1、L2 ─ X1 ─┬─ X2 ─ X3 ─┐               │                      │
             └─ X4 ──────┴─ X5 ─ X6 ─ X7 ┴─ X8 ─ X9 ─┐          │
L1 ─ P1 ─────────────────────────────────── X8       ├─ P2 ─ S1 ─ C1
                              P1、X8 ─ G1 ───────────┘
```

- **关键路径**：L1、L2 → X1 → X2 → X3 → X5 → X7 → X8 → X9 → P2。L4 → X10 → X11 → X7 在同一条线上并行，不延长它，但 X7 要等
  libxpkg 0.0.77 发布。
- 可并行：I1 与其余任务；L1、L2；X2、X3 与 X4；P1 与 X2 到 X7。
- 发布（X9）不依赖 G1：缓存的部分在没有声明时不起作用。G1 是 P2 的条件。
- 两个约束决定了顺序：`main` 只使用已发布的 libxpkg（L3 先于 X7 的最后一轮 CI 与合入）；提升下限之前，指针的历史中
  已有包含 I1 的快照（I1 先于 P2）。

### 8.3 每项任务的完成条件

- 代码任务：实现、测试与规范在同一个 PR 中；提交前运行全部 lint 与所改动的测试；CI 在 Linux、macOS、Windows 通过。
- ledger：新增的条款各有一个通过的用例（汇总门禁）。
- 对外操作（删除预发布与标签、合入、正式发布、提升下限）：各在执行前确认。

### 8.4 实施状态

| 任务 | 状态 |
|---|---|
| I1 | xim-pkgindex PR #2141：两个配方按声明的坐标与版本解析 patchelf，`system.run`，`revision = 1`；静态用例 `tests/test_patchelf_coordinate.py` |
| L1、L2 | libxpkg PR #63（合入 `2257aa8f`）：`ExportsRuntime::host_libdirs`、`ExecutionContext::resolved_build_deps`（新字段在结构末尾，指定初始化的使用者不受影响）、`build_dep` 的解析顺序、规范 §4.1 与 §4.8；CI 的工具以 `-g` 安装（D176） |
| L3 | 标签与发布 `0.0.76`；CN 镜像 `mcpp-res/xpkg` 0.0.76（匿名下载的 sha256 与 GLOBAL 的归档一致）；mcpp-index PR #1066 |
| X1 | PR #774 以版本 0.0.77 固定（含 0.0.76 的 `host_libdirs` 与构建记录），`docs/specs/xpkg.md` 与该版本的规范逐字节一致 |
| X2 | `libxlings/src/core/abi_cache.cpp`（`host_libs`、`host_cache`、`cache_of`），`abi::links` 的缓存链接；安装把 `host_libdirs` 写入解析记录 |
| X3 | 安装（声明包或运行时载荷）、卸载之后重建；`self doctor` 的发现 `HostLibCache`（缺失或过期为错误，`--fix` 重建；系统层的运行时、运行时不满足声明包的要求为提示） |
| X4 | 安装流程为每个节点提供构建记录；hook 协议携带 `resolved_build_deps` 与 `host_libdirs` |
| X5 | 单元：`test_abi`（内容与顺序、链接、不变不写、过期与删除、宿主 `ldconfig` 的格式）、`test_lua_protocol`、`test_view_declaration`（D176）；e2e：`config_hook_resolves_declared_dep_test.sh`（`config()` 中按名字解析构建依赖，不成为运行时记录）；ledger `LOADER-CACHE`、`LOADER-CACHE-CURRENT`、`HOOK-BUILD-RECORDS` |
| X6 | `docs/specs/derived-state.md` §7；`docs/30-authoring-a-package.md`（中英）；`graphics-stack-spec.md` §4 的机制说明；本补充 |
| D177 | `apps/door/src/main.cpp`（door 的镜像查找末项）、`docs/specs/self-update.md` §2、`tests/e2e/candidate-install/okb-smoke.sh`；本地：复制的 door 在空 registry 中运行默认 home 里同版本的镜像，缺少时仍以 127 说明 |
| P1、P2 | xim-pkgindex PR #2146 以一个提交合入（`c11a0cc2`）：`nvidia-gl-host-link` 0.2.0、`wsl-gl-host-link` 0.2.0 声明 `host_libdirs`，NVIDIA 去掉包装库与 patchelf、不向 SubOS 的 lib 声明驱动；`libglvnd` 修订 2 以 `elf.edit` 写 DT_RUNPATH；`index-compat.json` 的 `requires.xlings.min` 升到 2026.12.18.1（P2：I1 与索引条目先已合入并发布，指针头 `d66b6607` 的下限仍为 2026.12.5.1）；静态用例 `tests/test_host_driver_cache.py`；`verify-host-link.sh` 改为断言缓存并以 `vkprobe.c` 枚举 GPU。`graphics` 的 `libgallium` 追加与 `.wiring` 判定待随 G1（WSL2）修改 |
| X8（本地部分） | 隔离 home、P1 分支、PR 的构建，真实安装流程：缓存含驱动目录与 19 个闭包目录（libX11、libXext、libdrm、libxcb、mesa、wayland 等），`abi/etc/ld.so.cache` 链接到载荷的缓存；DT_RUNPATH 消费者以两种 PT_INTERP 得到 NVIDIA EGL 设备、EGL on X11 64 个窗口配置、GLX 15 个配置，Vulkan 得到 RTX 4080；未声明的宿主库打不开；`self doctor` 报告过期缓存，`--fix` 重写，卸载删除缓存与链接（V112 的 X11、580 部分，V113、V114、V119 的本地部分） |
| L4 | libxpkg PR #64：兼容层的 `io.popen`（Lua 实现，`_LIBXPKG_SPAWN` 之上），测试 `ApiSpawnTest.IoPopenRunsThroughTheHostPortAndItsHandleReadsTheOutput`（去掉修复时失败）与 `ShellTest.IoPopenReadsTheListingOfACommandAndAnswersItsStatus`，规范 §6.6，版本 0.0.77；本地全套 16/16，三个系统的 CI 通过；合入 `2dba20a2`，标签与发布 `0.0.77`，CN 镜像 `mcpp-res/xpkg` 0.0.77（匿名下载的 sha256 一致），mcpp-index PR #1067 |
| X10、X11 | `src/cli.cpp` 等改用 `mcpplibs.mwrap.lua`；`tests/e2e/fixtures/hook_process/hookpopen.lua`、`tests/e2e/hook_process_layer_test.sh`（本地 Linux 通过）、`okb-smoke.sh` 的步骤、ledger `HOOK-PROCESS-LAYER`；Windows 镜像中的实测：预发布候选的四个系统（Linux x86_64、Linux aarch64、macOS arm64、Windows x86_64）的 `okb-smoke.sh` 全部通过，含复制 door 与 hook 进程层两步（V120） |
| X7 | PR #774 在 `e88a044c` 上 23 项检查全部通过（Linux、macOS、Windows、aarch64 交叉构建、acceptance、host-matrix、okb、arch-package）；其间 macOS 的 runner 两次未分配（容量，重跑），一次 acceptance 的 `SubosPerf.RootEntryWithACheckedPayloadClosure…` 在 bwrap 中以 139 退出，重跑通过，原因未查明，前两个头提交上同一用例通过 |
| X8（发布部分） | 旧预发布与标签已删除；`release.yml`（channel=prerelease）在 `e88a044c` 上重出 `v2026.12.18.1`：资产四个，sidecar 与资产一致，标签指向 `e88a044c`，latest 仍是 `v2026.12.17.1`；四个系统的候选通过；`assemble` 一次因 runner 克隆索引返回 403 重跑。本机以发布的 bundle 在隔离 home 中 `self install`，`--version`、`self doctor` 通过；以镜像中的客户端与 P1 的索引分支安装 `nvidia-gl-host-link`，缓存 20 个目录，EGL on X11 64 个窗口配置、GLX 15 个配置，卸载移除缓存与 `abi/etc` 的链接。该安装后 `self doctor` 报告 `usr/lib/gbm` 的两条 `xvm-sysroot-drift`（mesa 的目录链接与 `nvidia-gl-host-link` 放入其中的 `nvidia-drm_gbm.so`），卸载后留下一个悬空链接：P1 不改动 gbm 与文件放置，`lib/gbm/nvidia-drm_gbm.so` 的声明在 main 上同样存在，记为索引的既有缺陷，不在本补充的范围 |
| 与客户端的差异（P1 的 CI） | PR #2146 的 CI 在 2026.12.18.1 的客户端上暴露四处差异，随该 PR 修正：（1）install 测试的客户端固定在 2026.12.5.2（libxpkg 0.0.69，无 `elf` 模块），`libglvnd` 的 `elf.edit` 在其上不起作用，改为下限的版本，三个脚本识别新措辞 "is identical to xim:<name> in the index 'xim'"；（2）`node` 的 glibc compat 预加载：客户端的 elfpatch 把程序头移到映像之后，patchelf 0.18 的 `--add-needed` 随后产生无法启动的 node，配方的保护使其保持原样，`node_native_modules` 以 "does not NEED libresolv.so.2" 失败；改为进程内的 `elf.edit`，`revision = 1`，无该模块的客户端仍走 patchelf；（3）`windows-test.ps1` 对客户端拒绝的移除（反向依赖保护）按 `posix-test.sh` 的终态规则判定；（4）`native-binary-hosts` 改取 openkal bundle（发布不含 `xlings-<v>-linux-<arch>.tar.gz`），客户机根目录按 carrier 镜像放入信任根，因为 2026.12.18.1 的客户端在裸根中找不到 CA 包，下载报 `no CA certificate bundle found` |
| 快照与旧客户端 | 指针头 `c11a0cc2`（下限 2026.12.18.1，历史保留 `d66b6607` 与 `283b62ea`）发布后，隔离 home 中的 2026.12.5.3 客户端解析为 `d66b6607`（"using d66b6607 instead of c11a0cc2"），`xlings self update` 升到 2026.12.18.1，`self doctor` 通过；升级后的客户端解析为 `c11a0cc2`，`nvidia-gl-host-link` 与 `wsl-gl-host-link` 为 0.2.0。这是 V117 的路由与升级部分；旧客户端上安装 `xim:graphics` 未运行 |
| X9 | PR #774 以 `8f255c05` 合入；预发布转为正式发布（D175，标签不变）；`config/aur/PKGBUILD` 的 sha256 取自 bundle 的 sidecar；GitHub 与 GitCode 的 `xlings-res/xlings` 各有四个资产，GitCode 以 gitany 的镜像计划补齐，匿名 GET 的 sha256 与 sidecar、GitHub 的资产一致（bundle `abd8bcba…`，okb `cb865c74…`）；索引条目由 xim-pkgindex PR #2144 写入，`latest` 指向 2026.12.18.1；#773 在真实索引与镜像上端到端验证后关闭 |
| I1（完成） | xim-pkgindex PR #2141 合入（`283b62ea`），指针历史含该快照，下限仍为 2026.12.5.1 |
| G1 | 未做：Wayland 会话、驱动 550、WSL2 与仅有 Mesa 的宿主。P2 先于 G1 合入：§8.2 原以 G1 为 P2 的条件，现放宽，代价是这些宿主得到 0.2.0 而其行为未经实测，以 `graphics-stack-spec.md` §12 缺口 5 与各 issue 的验证为准。xim-pkgindex #2097、#1152、#2091 与 xlings#775 保留，各附验证方案与可复现的命令（评论） |
| S1 | `graphics-stack-spec.md` §1 至 §5.1、§5.4 与 §12 按合入的机制修订：链接取代包装库，GLX 以 libglvnd 自己的 DT_RUNPATH 到达 vendor 目录，宿主驱动的依赖由缓存提供，条件（`PT_INTERP` 在 home 的 glibc 加载器上）与实测范围写明，§12 增加缺口 5（实测范围）与缺口 6（`usr/lib/gbm`）。G1 的结果出来后再核对其余各节 |
| C1 | #773 已关闭；mcpp 的 issue（mcpp-community/mcpp#1102）与 openxlings/xlings#741 的 UP-C6 已提交；#775、#2097、#1152、#2091 在验证通过后关闭 |
| 范围外的发现 | 2026.12.17.1 的客户端执行 `self update` 或 `use xlings` 时，把 2026.12.18.1 的载荷（只含 `xlings.okb`）放入 store，返回 0，入口二进制仍报 2026.12.17.1，`self doctor` 报入口与激活版本不符，其提示的命令不能解决；用 2026.12.18.1 的 bundle 安装器可升到 2026.12.18.1（已验证）。2026.12.17.1 的条目保留在 `xim:xlings` 中：索引的守卫拒绝删除已有版本（`existing version was removed`，只有整个包经 `.github/removed-packages.txt` 删除），且改动 `pkgs/x/xlings.lua` 的 PR 在 `latest` 等于 CI 客户端的版本时，安装测试卸载的是 runner 自己客户端的镜像。`usr/lib/gbm` 的冲突已由索引 PR #2152 修复（mesa 修订 1，按文件声明）；NVIDIA 宿主上仍剩 `nvidia-drm_gbm.so` 一条漂移，由 xlings 以规范化目标判断归属所致。acceptance 的一次 139 见上。`xlings install pkg@V` 对已安装版本改写声明而不切换选择与 shim，`use` 与 `self doctor` 不显示（xlings#776）。`xlings remove xim:xlings@<正在运行的版本>` 会删除当前客户端的镜像 |

## 附录 A：多角度检查

| 角度 | 检查 | 结论 |
|---|---|---|
| 架构 | 每一层只做自己拥有的事 | glibc 不改；格式在 libxpkg；缓存在 ABI 层，单一写者；配方只声明（§5.5） |
| 简洁 | 机制的数量 | 到达宿主驱动只有缓存一种；包装库、强制 RPATH、RUNPATH 追加与三处 patchelf 依赖删除 |
| 隔离 | 缓存是否让宿主库进入 SubOS | 只含声明的目录与声明包的依赖（D165、V114，§2.4 已测） |
| 优先级 | 缓存是否覆盖包自身的库 | 缓存在 RPATH/RUNPATH 之后；同一 soname 复用已加载的对象（§2.4 已测） |
| 自足性 | 缓存是否掩盖包的闭包缺失 | 闭包检查不读缓存；可被掩盖的范围限于宿主链接包的依赖闭包，且只在装有宿主链接包的机器上 |
| 稳定性 | 多个 glibc 版本并存 | 每个载荷一份缓存，由自己的 `ldconfig` 生成（D166、V119） |
| 一致性 | `.wiring` 的判定与实际加载是否一致 | 只有一套机制（D168），V112 用两种消费者标签验证 |
| 用户体验 | 已构建的程序、驱动升级 | 已构建的程序不重新构建即可用；驱动升级后的重建沿用 `host_facts` 的触发，doctor 指出过期 |
| 兼容与升级 | 旧客户端、旧载荷、已安装的 home | 只升级 xlings 的 home 行为不变，配方更新后安装即生成缓存；旧客户端经下限得到现在的配方（D170）；旧 glibc 载荷的加载器不读缓存，行为不变，doctor 指出运行时不满足依赖；缓存是派生状态，不需要 home 格式步骤 |
| 跨平台 | 非 Linux、非 glibc | 只涉及 Linux 的 glibc 运行时（x86_64、aarch64）；musl、macOS、Windows 与 openkal 镜像中的 xlings 不受影响 |
| 环境规则 | D64 | 不使用环境变量；缓存位置来自 PT_INTERP；`ldconfig` 的启动给出环境 |
| 测试覆盖 | 无 GPU 的 CI 能否验证 | 机制由夹具宿主链接包在 CI 中验证（V113、V114、V119）；NVIDIA、Wayland、WSL2 为本地验证（V111、V112、V115） |
| 发布 | 2026.12.18.1 的范围增大 | 缓存的部分在没有声明时不起作用（D164）；hook 的两组记录对所有配方生效，重新配置不因它去下载（D169）；两者由单元与 e2e 用例和重出的预发布验证；发布等待 libxpkg 0.0.77（含 0.0.76 的两项）；合入到发布之间安装脚本可用（§2.1） |
| 部署形态 | 系统层、根、mcpp 的 registry | 系统层的载荷由系统层的 home 写缓存，借用者写不进去时 doctor 指出；根取同一组链接；mcpp 的 registry 是一个 home，由它所用的 xlings 生成（D166、D172） |
| 顺序 | 仓库之间的先后 | libxpkg 发布先于 #774 合入；I1 先于提升下限；配方合入在 xlings 发布与硬件验证之后（§8.2） |
