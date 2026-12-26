# 发布

[English](../92-release.md) | **简体中文**

xlings 的一个版本怎样到达用户。release 工作流变绿并不代表发布完成：还有两步在它之外。

## 版本号

`YYYY.M.D.N`，`N` 从 1 开始；`.0` 保留给正式版本。版本号写在四处且必须一致——`mcpp.toml`、`libxlings/mcpp.toml`、
`libxlings/src/core/config.cppm` 与门的 `XLINGS_DOOR_BUILD` 标记（`apps/door/src/main.cpp`），入口据此只升不降。Luban OS（luban、luban-os、xdesk）由它自己的仓库
（luban-os/*）发布：xlings 的包里只有 xlings。

## 发布产物

每个产物附一份 `.sha256` sidecar。xlings 以 openkal 镜像分发，有两种形态：openkal bundle，一个在每个受支持系统上
自行启动的归档；okb，已安装的 xlings 所取的包。

- **openkal bundle**——`xlings-<version>-openkal-bundle.tar.gz`（解压为 `xlings-<version>-openkal-bundle/`）：面向 Linux x86_64/aarch64、macOS arm64、Windows x86_64 的通用冷启动与安装脚本包。根目录含两种架构的 ok 镜像
  （`lib/<arch>/xlings.oke`）、四个系统的宿主门（`libexec/xlings/<os>-<arch>/xlings-door[.exe]`）、
  POSIX 启动器 `bin/xlings`、Windows 门 `bin/xlings.exe`、初始 home 种子（`.xlings.json`、`config/themes/`、
  `data/xim-pkgindex/`）与 `mcpp-package.json`。`quick_install.sh`/`.ps1` 取它并运行宿主门的 `self install`；
  安装后的 home 不再引用解压出的 bundle。
- **okb**——`xlings-<version>.okb`：一次为两种架构构建的 openkal-image ok 包（`okb.json`、
  `x86_64/xlings.oke`、`aarch64/xlings.oke`）。它是所有 `xlings install xlings` 与 `xlings self update` 的载荷。
  发布流程把四个宿主门以额外成员的形式追加在 `libexec/xlings/<os>-<arch>/` 下：加载器只读镜像，
  旧客户端的 `xlings.lua` 配方则从中解出宿主门作为其原生 `xlings` 入口。
- **源码归档**——`xlings-<version>.tar.gz`（解压为 `xlings-<version>/`）：发布的源码树，AUR 包 `xlings`
  由它构建。

平台单文件归档（`xlings-<version>-<os>-<arch>.tar.gz`，Windows 为 `.zip`）不再发布（设计 2026-12-17 D159）。
安装脚本只在某个版本没有 openkal bundle（HTTP 404）时回退到它们，因此固定的历史版本仍可安装。

openkal bundle 与 okb 共用 Linux 上构建一次的 ok 镜像，并由发布工作流在每个系统的候选中检查。网站托管的一行安装脚本
（`https://d2learn.org/xlings-install.sh`、`…/xlings-install.ps1.txt`）与该提交的 `tools/other/quick_install.sh`、
`.ps1` 逐字节相同时，发布才会公开；`tools/ci/hosted_installers.sh [<ref>]` 检查这一点，并写出需要同步的副本。

## Arch Linux 软件包

`.github/workflows/aur-publish.yml` 以 [`mcpp-community/aur-publish`](https://github.com/mcpp-community/aur-publish)
使 AUR 上的两个软件包跟到最新的发布：

| 软件包 | 文件的来源 |
| --- | --- |
| `xlings-bin` | openkal bundle 中本机架构的门与镜像，不剥离 |
| `xlings` | 以发布在 `.xlings.json` 中指明的 mcpp，按发布的步骤（`tools/ci/okb_package.sh`）由源码归档构建 |

两者都安装 `/usr/bin/xlings` 与 `/usr/lib/xlings/<arch>/xlings.oke`，支持 `x86_64` 与 `aarch64`，彼此冲突。推送之前
`tests/e2e/aur_package_test.sh` 在两种架构上检查软件包；`xlings` 只有在两个文件与发布的逐字节相同时才推送。

模板为 `config/aur/<软件包>/PKGBUILD`，版本与校验值由工作流写入。工作流在发布之后、每六小时与手动时运行。手动运行只作
报告，除非 `publish` 为 `true`（软件包的第一次发布用 `create`）；其余运行只在仓库变量 `AUR_AUTOPUBLISH` 为 `true`
时推送。AUR 账号的私钥是机密 `AUR_CI_AUR_AUTOPUBLISH`。

## 升级

- 通过 `quick_install` 的新安装从 bundle 引导新架构的 home：store 中的 `xim:xlings` 镜像、无内容门入口、home 种子与
  shim 记录。
- `xlings install xlings` 与 `xlings self update` 走索引中 okb-only 的条目。配方在新客户端以 `format = "ok"`
  登记 `xlings.okb`，由入口自带的 libokrun 加载；在旧客户端上从同一份 `.okb` 中解出宿主门并登记 payload 根，
  旧客户端的 `use` 把 home 入口替换为该门。不需要外部 `okrun` 包。
- 历史版本保留其平台归档条目；`xlings use xlings <版本>` 可跨形态回退，入口保持最新的门，它能加载所有这些版本。
- 一个发布在一次 `self update` 内可从其起点集合中的任一版本升级到达（[升级与兼容](../specs/upgrade-and-compatibility.md) §6）。

## 步骤

1. 变更 squash 合入 `main`。
2. release 工作流（`release.yml`，渠道 `draft`、`prerelease` 或 `release`）运行六段：版本；ok 镜像（构建一次）；
   各系统的门（Linux 两种架构）；bundle、原始 `.okb` 与它们的 sidecar；每个系统一个候选（bundle 经安装脚本、okb、
   旧客户端带第二个 SubOS 的升级）；GitHub release。工作流本身的改动先从其分支以 `draft` 渠道发布一次。
3. **中国大陆镜像**：从中国大陆的机器把 bundle、okb 及其校验文件推到 GitCode（`tools/mirror-latest.sh xlings`），每个都下载（GET，不是 HEAD）并核对 sha256。源码归档不做镜像：由它构建的 AUR 包从 GitHub 取。
4. **索引**：`tools/bump_index.py <版本> <索引>` 只读 `xlings-<version>.okb.sha256`，为每个平台块写入 okb-only 条目
   （显式的 GLOBAL/CN `.okb` URL 模板，各架构记录同一摘要）与 `latest`。这个包不由索引的机器人更新：它的版本归发布流程。
5. `main` 上重新运行 CI，重新生成发布的索引 artifact。
6. 真实验证发布：全新安装、host matrix、索引的验收。

## 退役旧客户端

退役旧客户端支持：在确认指针的 `history` 含有旧兼容快照之后，在 `index-compat.json` 声明下限（`requires.xlings.min`），
同时移动发布门禁的起点，并把低于它的客户端指向 `quick_install` 重装命令。已发布客户端的已知缺陷由指针的
`client_advisories` 说明，不靠下限。

## CI 从不做的事

CI 从不在 fresh-install 套件里固定一个已发布的 xlings 版本：它安装 `latest` 解析到的版本，也就是首次安装的用户得到的版本
（`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` 会强制这一点）。
