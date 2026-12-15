# Releasing

**English** | [简体中文](zh/92-release.md)

How a version of xlings reaches users. A release is not finished when the
release workflow is green: two steps run outside it.

## The version

`YYYY.M.D.N`, `N` from 1; `.0` is reserved for a formal release. The version is
in two places that must agree — `mcpp.toml` and `libxlings/src/core/config.cppm`. Luban OS (luban,
luban-os, xdesk) is released from its own repositories (luban-os/*): an xlings archive carries
xlings alone.

## Two release forms

- **Platform single-file archives** — `xlings-<version>-<os>-<arch>.tar.gz`, `.zip` on Windows.
  The archive's `bin/xlings` (`bin/xlings.exe`) is one file carrying that architecture's ok image,
  the initial home files and the contentless entry. The first run in a cold home bootstraps the
  store and the home; later runs use the store.
- **Cross-platform okb archive** — `xlings-<version>-okb.tar.gz`: both architectures' ok images and
  the native entry doors of Linux x86_64, Linux aarch64, macOS arm64 and Windows x86_64. One archive
  runs on every supported system and needs no external `okrun`.

Both forms are built from the same ok images (built once on Linux) and checked by the release
workflow's candidate jobs on every system.

## Steps

1. The change is merged (squash) to `main`.
2. The release workflow builds Linux (x86_64, aarch64), macOS and Windows,
   and publishes the GitHub release with a `.sha256` per asset.
3. **The China mirror**: the assets are pushed to GitCode from a machine in
   China (`tools/mirror-latest.sh xlings`), and each is verified by downloading it (GET, not HEAD)
   and comparing its sha256.
4. **The index**: `pkgs/x/xlings.lua` in xim-pkgindex gets the new version for
   every platform with its sha256, and `latest` points at it
   (`tools/bump_index.py <version> <index>`). The package is not updated by the index's bot: its
   versions are the release's.
5. CI runs on `main` again, and the published index artifact is rebuilt.
6. The release is verified for real: a fresh install, the host matrix, the
   index's acceptance.

## What CI never does

CI never pins a released xlings version for the fresh-install suite: it installs
what `latest` resolves to, which is what a first-time user gets
(`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` enforces it).
