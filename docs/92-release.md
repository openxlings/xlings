# Releasing

**English** | [简体中文](zh/92-release.md)

How a version of xlings reaches users. A release is not finished when the
release workflow is green: two steps run outside it.

## The version

`YYYY.M.D.N`, `N` from 1; `.0` is reserved for a formal release. The version is
in three places that must agree — `mcpp.toml`, `src/core/config.cppm` and
`luban/os/service/src/service.cppm` (the Luban OS app's): luban and luban-os
are released with the xlings beside them.

**Luban's releases are paused** (design 2026-12-05-fix-release-2026.12.5.3
§3.6), and so are its CI lanes. A release is xlings' alone unless the release
workflow is run with `luban`: `bin/luban` stays in every xlings archive, the
three versions still move together, but no Luban OS app, xdesk, pointer theme
or `luban-*` payload is built, mirrored or written into the index -- the
index's `luban`, `luban-os` and `xdesk` stay where they are, working with the
newer xlings through `Port`'s protocol version. Luban's CI runs again when the
repository variable `LUBAN_CI` is `on` (a PR: the label `ci:luban`).

## Steps

1. The change is merged (squash) to `main`.
2. The release workflow builds Linux (x86_64, aarch64), macOS and Windows,
   and publishes the GitHub release with a `.sha256` per asset; luban is also
   its own asset (`luban-<version>-<platform>`, `bin/luban` of each xlings archive).
3. **The China mirror**: the assets are pushed to GitCode from a machine in
   China (`tools/mirror-latest.sh xlings`; with Luban, then `luban`, `luban-os`, `xdesk`,
   `luban-cursors`), and each is verified by downloading it (GET, not HEAD) and comparing its sha256.
4. **The index**: `pkgs/x/xlings.lua` in xim-pkgindex gets the new version for
   every platform with its sha256, and `latest` points at it
   (`tools/bump_index.py <version> <index>`); with Luban (`--luban`) so do
   `pkgs/luban/luban.lua`, `luban-os.lua` and `pkgs/x/xdesk.lua` -- all four, or none -- and
   `cursors.lua` when the pointer theme changed. These packages are not updated by the index's
   bot: their versions are the release's.
5. CI runs on `main` again, and the published index artifact is rebuilt.
   What tests the published experience waits for it: `xlings-ci-luban-fresh`
   (while `LUBAN_CI` is `on`), started by the release, first waits until the
   published index's `xlings` and `luban-os` `latest` are this version.
6. The release is verified for real: a fresh install, the host matrix, the
   index's acceptance.

## What CI never does

CI never pins a released xlings version for the fresh-install suite: it installs
what `latest` resolves to, which is what a first-time user gets
(`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` enforces it).
