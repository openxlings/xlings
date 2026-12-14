# 发布

[English](../92-release.md) | **简体中文**

xlings 的一个版本怎样到达用户。release 工作流变绿并不代表发布完成：还有两步在它之外。

## 版本号

`YYYY.M.D.N`，`N` 从 1 开始；`.0` 保留给正式版本。版本号写在两处且必须一致——`mcpp.toml` 与 `libxlings/src/core/config.cppm`。Luban OS（luban、luban-os、xdesk）由它自己的仓库
（luban-os/*）发布：xlings 的包里只有 xlings。

## 步骤

1. 变更 squash 合入 `main`。
2. release 工作流构建 Linux（x86_64、aarch64）、macOS 和 Windows，发布 GitHub release，每个资产附 `.sha256`。
3. **中国大陆镜像**：从中国大陆的机器把资产推到 GitCode（`tools/mirror-latest.sh xlings`），每个都下载（GET，不是 HEAD）并核对 sha256。
4. **索引**：xim-pkgindex 的 `pkgs/x/xlings.lua` 为每个平台写入新版本和 sha256，`latest` 指向它（`tools/bump_index.py <版本> <索引>`）。这个包不由索引的机器人更新：它的版本归发布流程。
5. `main` 上重新运行 CI，重新生成发布的索引 artifact。
6. 真实验证发布：全新安装、host matrix、索引的验收。

## CI 从不做的事

CI 从不在 fresh-install 套件里固定一个已发布的 xlings 版本：它安装 `latest` 解析到的版本，也就是首次安装的用户得到的版本
（`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` 会强制这一点）。
