# Releasing

**English** | [简体中文](zh/92-release.md)

How a version of xlings reaches users. A release is not finished when the
release workflow is green: two steps run outside it.

## The version

`YYYY.M.D.N`, `N` from 1; `.0` is reserved for a formal release. The version is
in four places that must agree — `mcpp.toml`, `libxlings/mcpp.toml`, `libxlings/src/core/config.cppm`
and the door's `XLINGS_DOOR_BUILD` marker (`apps/door/src/main.cpp`), by which the entry moves only
forward. Luban OS (luban,
luban-os, xdesk) is released from its own repositories (luban-os/*): an xlings archive carries
xlings alone.

## Release artifacts

Each artifact has a `.sha256` sidecar. xlings is distributed as openkal images, in two forms: the
openkal bundle, an archive that starts on every supported system by itself, and the okb, the package
an xlings already installed takes.

- **openkal bundle** — `xlings-<version>-openkal-bundle.tar.gz` (unpacked to
  `xlings-<version>-openkal-bundle/`): the universal cold-start and install-script
  bundle for Linux x86_64/aarch64, macOS arm64 and Windows x86_64. Its root carries both
  architectures' ok images (`lib/<arch>/xlings.oke`), the four host doors
  (`libexec/xlings/<os>-<arch>/xlings-door[.exe]`), the POSIX launcher `bin/xlings`, the Windows
  door `bin/xlings.exe`, the initial home seed (`.xlings.json`, `config/themes/`,
  `data/xim-pkgindex/`) and `mcpp-package.json`. `quick_install.sh`/`.ps1` fetch it and run the
  host door's `self install`; the installed home no longer refers to the unpacked bundle.
- **okb** — `xlings-<version>.okb`: the openkal-image ok package built once for both
  architectures (`okb.json`, `x86_64/xlings.oke`, `aarch64/xlings.oke`). It is the payload of every
  `xlings install xlings` and `xlings self update`. The release appends the four host doors under
  `libexec/xlings/<os>-<arch>/` as extra archive members; loaders read the images, while an older
  client's `xlings.lua` recipe extracts the host door as its native `xlings` entry.
- **source archive** — `xlings-<version>.tar.gz` (unpacked to `xlings-<version>/`): the released
  tree, which the AUR package `xlings` builds from.

The platform single-file archives (`xlings-<version>-<os>-<arch>.tar.gz`, `.zip` on Windows) are
no longer released (design 2026-12-17 D159). The install scripts fall back to them only for a
version that has no openkal bundle (HTTP 404), so pinned historical versions stay installable.

The openkal bundle and the okb share the ok images built once on Linux and are checked by the
release workflow's candidate on every system. The release is published only when the website's
one-line installers (`https://d2learn.org/xlings-install.sh`, `…/xlings-install.ps1.txt`) are the
commit's `tools/other/quick_install.sh` and `.ps1` byte for byte; `tools/ci/hosted_installers.sh
[<ref>]` checks it and names each copy to sync.

## Arch Linux packages

`.github/workflows/aur-publish.yml` brings two packages of the AUR to the latest release with
[`mcpp-community/aur-publish`](https://github.com/mcpp-community/aur-publish):

| Package | Where the files come from |
| --- | --- |
| `xlings-bin` | the openkal bundle's door and image of the machine's architecture, unstripped |
| `xlings` | built from the source archive by the release's steps (`tools/ci/okb_package.sh`), with the mcpp the release pins in `.xlings.json` |

Both install `/usr/bin/xlings` and `/usr/lib/xlings/<arch>/xlings.oke`, for `x86_64` and `aarch64`,
and conflict with each other. Before a push `tests/e2e/aur_package_test.sh` checks the package on
both architectures, and `xlings` is pushed only when its two files are the release's byte for byte.

The templates are `config/aur/<package>/PKGBUILD`; the workflow writes the version and the
checksums. It runs after a release, every six hours and on request. A run on request reports unless
`publish` is `true`, or `create` for the first publication of a package; the other runs publish only
while the repository variable `AUR_AUTOPUBLISH` is `true`. The key of the AUR account is the secret
`AUR_CI_AUR_AUTOPUBLISH`.

## Upgrades

- A new install through `quick_install` bootstraps a new-architecture home from the bundle: the
  store's `xim:xlings` image, the contentless door entry, the home seed and shim records.
- `xlings install xlings` and `xlings self update` follow the index's okb-only entry. The recipe
  registers `xlings.okb` with `format = "ok"` on the new client, whose entry carries libokrun; on
  an older client it extracts the host door from the same `.okb` and registers the payload root,
  whose `use` replaces the home entry with the door. No external `okrun` package is needed.
- Historical versions keep their platform-archive entries; `xlings use xlings <version>` rolls
  back across forms, and the entry stays the newest door, which loads them all.
- A release is upgraded to in one `self update` from every version of its starting set
  ([upgrade and compatibility](specs/upgrade-and-compatibility.md) §6).

## Steps

1. The change is merged (squash) to `main`.
2. The release workflow (`release.yml`, a `draft`, `prerelease` or `release` channel) runs six
   stages: the version; the ok images, built once; the doors of every system (Linux both
   architectures); the bundle, the raw `.okb` and their sidecars; one candidate per system (the
   install script from the bundle, the okb, an older client's upgrade with a second SubOS); the
   GitHub release. A change of the workflow is first released as a `draft` from its branch.
3. **The China mirror**: the bundle, the okb and their sidecars are pushed to GitCode from a
   machine in China (`tools/mirror-latest.sh xlings`), and each is verified by downloading it (GET,
   not HEAD) and comparing its sha256. The source archive is not mirrored: the AUR package that
   builds from it takes it from GitHub.
4. **The index**: `tools/bump_index.py <version> <index>` reads only
   `xlings-<version>.okb.sha256` and writes for every platform block an okb-only entry (the
   explicit GLOBAL/CN `.okb` URL template, with the same digest for every architecture) and
   `latest`. The package is not updated by the index's bot: its versions are the release's.
5. CI runs on `main` again, and the published index artifact is rebuilt.
6. The release is verified for real: a fresh install, the host matrix, the
   index's acceptance.

## Retiring older clients

Retiring old-client support: declare the floor in `index-compat.json` (`requires.xlings.min`)
after confirming the pointer's `history` carries an old-compatible snapshot, move the release
gate's starting points with it, and direct a client below it to the `quick_install` reinstall
command. A known defect of released clients is named by the pointer's `client_advisories`, not by a
floor.

## What CI never does

CI never pins a released xlings version for the fresh-install suite: it installs
what `latest` resolves to, which is what a first-time user gets
(`tests/e2e/fresh-install/no_xlings_version_pin_check.sh` enforces it).
