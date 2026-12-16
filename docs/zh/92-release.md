# 发布

[English](../92-release.md) | **简体中文**

xlings 的一个版本怎样到达用户。release 工作流变绿并不代表发布完成：还有两步在它之外。

## 版本号

`YYYY.M.D.N`，`N` 从 1 开始；`.0` 保留给正式版本。版本号写在两处且必须一致——`mcpp.toml` 与 `libxlings/src/core/config.cppm`。Luban OS（luban、luban-os、xdesk）由它自己的仓库
（luban-os/*）发布：xlings 的包里只有 xlings。

## 发布产物

每个产物附一份 `.sha256` sidecar。

- **bundle**——`xlings-<version>-bundle.tar.gz`：面向 Linux x86_64/aarch64、macOS arm64、Windows x86_64 的通用冷启动与安装脚本包。根目录含两种架构的 ok 镜像
  （`lib/<arch>/xlings.oke`）、四个系统的宿主门（`libexec/xlings/<os>-<arch>/xlings-door[.exe]`）、
  POSIX 启动器 `bin/xlings`、Windows 门 `bin/xlings.exe`、初始 home 种子（`.xlings.json`、`config/themes/`、
  `data/xim-pkgindex/`）与 `mcpp-package.json`。`quick_install.sh`/`.ps1` 取它并运行宿主门的 `self install`；
  安装后的 home 不再引用解压出的 bundle。
- **原始 ok 包**——`xlings-<version>.okb`：一次为两种架构构建的 openkal-image ok 包（`okb.json`、
  `x86_64/xlings.oke`、`aarch64/xlings.oke`）。它是所有 `xlings install xlings` 与 `xlings self update` 的载荷。
  发布流程把四个宿主门以额外成员的形式追加在 `libexec/xlings/<os>-<arch>/` 下：加载器只读镜像，
  旧客户端的 `xlings.lua` 配方则从中解出宿主门作为其原生 `xlings` 入口。
- **平台单文件归档**——`xlings-<version>-<os>-<arch>.tar.gz`，Windows 为 `.zip`：过渡期内保留，供旧
  `quick_install` 脚本副本使用。索引不再引用它们；新脚本优先取 bundle，只在 bundle 资产不存在（HTTP 404）时
  回退到这些归档，因此固定的历史版本仍可安装。

bundle 与原始 ok 包共用 Linux 上构建一次的 ok 镜像，并由发布工作流在各系统的候选作业中检查。

## 升级

- 通过 `quick_install` 的新安装从 bundle 引导新架构的 home：store 中的 `xim:xlings` 镜像、无内容门入口、home 种子与
  shim 记录。
- `xlings install xlings` 与 `xlings self update` 走索引中 okb-only 的条目。配方在新客户端以 `format = "ok"`
  登记 `xlings.okb`，由入口自带的 libokrun 加载；在旧客户端上从同一份 `.okb` 中解出宿主门并登记 payload 根，
  旧客户端的 `use` 把 home 入口替换为该门。不需要外部 `okrun` 包。
- 历史版本保留其平台归档条目；`xlings use xlings <版本>` 可跨形态回退。

## 步骤

1. 变更 squash 合入 `main`。
2. release 工作流构建 Linux（x86_64、aarch64）、macOS 和 Windows，用共享镜像装配 bundle 与原始 `.okb`，
   在各系统上检查每个候选（`candidate-bundle`、`candidate-okb`、`candidate-old-upgrade` 与过渡期的平台归档候选），
   发布 GitHub release，每个资产附 `.sha256`。
3. **中国大陆镜像**：从中国大陆的机器把资产推到 GitCode（`tools/mirror-latest.sh xlings`），每个都下载（GET，不是 HEAD）并核对 sha256。
4. **索引**：`tools/bump_index.py <版本> <索引>` 只读 `xlings-<version>.okb.sha256`，为每个平台块写入 okb-only 条目
   （显式的 GLOBAL/CN `.okb` URL 模板，各架构记录同一摘要）与 `latest`。这个包不由索引的机器人更新：它的版本归发布流程。
5. `main` 上重新运行 CI，重新生成发布的索引 artifact。
6. 真实验证发布：全新安装、host matrix、索引的验收。

## 退役过渡形态

不再预期有旧 `quick_install` 脚本副本之后：停止构建、镜像与发布平台单文件归档（届时发布物为 bundle、原始 `.okb`
及其 sidecar）；索引条目仍为 okb-only，`tools/bump_index.py` 不变。退役旧客户端支持另行处理：在确认指针的 `history`
含有旧兼容快照之后，在 `index-compat.json` 声明下限（`requires.xlings.min`），并把低于它的客户端指向
`quick_install` 重装命令。

## CI 从不做的事

CI 从不在 fresh-install 套件里固定一个已发布的 xlings 版本：它安装 `latest` 解析到的版本，也就是首次安装的用户得到的版本
（`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` 会强制这一点）。
