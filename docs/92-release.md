# Releasing

**English** | [简体中文](zh/92-release.md)

How a version of xlings reaches users. A release is not finished when the
release workflow is green: two steps run outside it.

## The version

`YYYY.M.D.N`, `N` from 1; `.0` is reserved for a formal release. The version is
in two places that must agree — `mcpp.toml` and `libxlings/src/core/config.cppm`. Luban OS (luban,
luban-os, xdesk) is released from its own repositories (luban-os/*): an xlings archive carries
xlings alone.

## Release artifacts

Each artifact has a `.sha256` sidecar.

- **Bundle** — `xlings-<version>-bundle.tar.gz`: the universal cold-start and install-script
  bundle for Linux x86_64/aarch64, macOS arm64 and Windows x86_64. Its root carries both
  architectures' ok images (`lib/<arch>/xlings.oke`), the four host doors
  (`libexec/xlings/<os>-<arch>/xlings-door[.exe]`), the POSIX launcher `bin/xlings`, the Windows
  door `bin/xlings.exe`, the initial home seed (`.xlings.json`, `config/themes/`,
  `data/xim-pkgindex/`) and `mcpp-package.json`. `quick_install.sh`/`.ps1` fetch it and run the
  host door's `self install`; the installed home no longer refers to the unpacked bundle.
- **Raw ok package** — `xlings-<version>.okb`: the openkal-image ok package built once for both
  architectures (`okb.json`, `x86_64/xlings.oke`, `aarch64/xlings.oke`). It is the payload of every
  `xlings install xlings` and `xlings self update`. The release appends the four host doors under
  `libexec/xlings/<os>-<arch>/` as extra archive members; loaders read the images, while an older
  client's `xlings.lua` recipe extracts the host door as its native `xlings` entry.
- **Platform single-file archives** — `xlings-<version>-<os>-<arch>.tar.gz`, `.zip` on Windows:
  kept during the transition for copies of older `quick_install` scripts. The index no longer
  refers to them; the new scripts prefer the bundle and fall back to these archives only when the
  bundle asset is absent (HTTP 404), so pinned historical versions stay installable.

The bundle and the raw ok package share the ok images built once on Linux and are checked by the
release workflow's candidate jobs on every system.

## Upgrades

- A new install through `quick_install` bootstraps a new-architecture home from the bundle: the
  store's `xim:xlings` image, the contentless door entry, the home seed and shim records.
- `xlings install xlings` and `xlings self update` follow the index's okb-only entry. The recipe
  registers `xlings.okb` with `format = "ok"` on the new client, whose entry carries libokrun; on
  an older client it extracts the host door from the same `.okb` and registers the payload root,
  whose `use` replaces the home entry with the door. No external `okrun` package is needed.
- Historical versions keep their platform-archive entries; `xlings use xlings <version>` rolls
  back across forms.

## Steps

1. The change is merged (squash) to `main`.
2. The release workflow builds Linux (x86_64, aarch64), macOS and Windows, assembles the bundle
   and the raw `.okb` from the shared images, checks every candidate on its system
   (`candidate-bundle`, `candidate-okb`, `candidate-old-upgrade` and the transition
   platform-archive candidates) and publishes the GitHub release with a `.sha256` per asset.
3. **The China mirror**: the assets are pushed to GitCode from a machine in
   China (`tools/mirror-latest.sh xlings`), and each is verified by downloading it (GET, not HEAD)
   and comparing its sha256.
4. **The index**: `tools/bump_index.py <version> <index>` reads only
   `xlings-<version>.okb.sha256` and writes for every platform block an okb-only entry (the
   explicit GLOBAL/CN `.okb` URL template, with the same digest for every architecture) and
   `latest`. The package is not updated by the index's bot: its versions are the release's.
5. CI runs on `main` again, and the published index artifact is rebuilt.
6. The release is verified for real: a fresh install, the host matrix, the
   index's acceptance.

## Retiring the transition

After copies of older `quick_install` scripts are no longer expected: stop building, mirroring
and publishing the platform single-file archives (the release then publishes the bundle, the raw
`.okb` and their sidecars); the index entries remain okb-only and `tools/bump_index.py` does not
change. Retiring old-client support is separate: declare the floor in `index-compat.json`
(`requires.xlings.min`) after confirming the pointer's `history` carries an old-compatible
snapshot, and direct a client below it to the `quick_install` reinstall command.

## What CI never does

CI never pins a released xlings version for the fresh-install suite: it installs
what `latest` resolves to, which is what a first-time user gets
(`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` enforces it).
