#!/usr/bin/env bash
# Assemble xlings' release bundle and publish the raw okb beside it (design 2026-12-16 §5.1/§5.2).
#
#   tools/ci/bundle_package.sh <version> <images-dir> <doors-dir> <out-dir>
#
# <images-dir> holds the expanded ok package (`xlings-okb/`: both architectures' images, the
# package metadata and the POSIX launcher) and the raw `xlings-<version>.okb` from the image build.
# <doors-dir> holds the five systems' `xlings/<os>-<arch>/xlings-door[.exe]` trees from the platform
# builds. The output is:
#   <out-dir>/xlings-<version>-openkal-bundle.tar.gz   universal cold-start/install-script bundle
#   <out-dir>/xlings-<version>.okb             raw ok package for package-manager installs and updates;
#                                              carries the five host doors under libexec/xlings/ so
#                                              an older client's recipe installs the host door as its
#                                              native `xlings[.exe]` launcher
set -euo pipefail

VER="${1:?usage: bundle_package.sh <version> <images-dir> <doors-dir> <out-dir>}"
IMAGES="${2:?usage: bundle_package.sh <version> <images-dir> <doors-dir> <out-dir>}"
DOORS="${3:?usage: bundle_package.sh <version> <images-dir> <doors-dir> <out-dir>}"
OUT="${4:?usage: bundle_package.sh <version> <images-dir> <doors-dir> <out-dir>}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"

fail() { echo "[bundle] FAIL: $*" >&2; exit 1; }

source_tree="$IMAGES/xlings-okb"
[[ -d "$source_tree" ]] || fail "no expanded ok package under $source_tree"
[[ -f "$source_tree/mcpp-package.json" ]] || fail "no mcpp-package.json in $source_tree"
for arch in x86_64 aarch64; do
  [[ -f "$source_tree/lib/$arch/xlings.oke" ]] || fail "no $arch image in $source_tree"
done

raw_okb="$IMAGES/xlings-$VER.okb"
if [[ ! -f "$raw_okb" ]]; then
  raw_okb="$(find "$IMAGES" -maxdepth 2 -type f -name 'xlings-*.okb' | head -1)"
fi
[[ -f "$raw_okb" ]] || fail "no raw .okb under $IMAGES"

work="$(mktemp -d "${TMPDIR:-/tmp}/xlings-bundle.XXXXXX")"
trap 'rm -rf "$work"' EXIT
bundle="$work/xlings-$VER-openkal-bundle"
cp -a "$source_tree" "$bundle"
mkdir -p "$bundle/libexec"
cp -a "$DOORS/." "$bundle/libexec/"
# BUNDLE_SYSTEMS: the systems this bundle carries doors for (all five for a release; a CI lane's
# Linux bundle carries Linux's).
for system in ${BUNDLE_SYSTEMS:-linux-x86_64 linux-aarch64 macos-aarch64 windows-x86_64 windows-aarch64}; do
  door="$bundle/libexec/xlings/$system/xlings-door"
  [[ "$system" == windows-* ]] && door="$door.exe"
  [[ -f "$door" ]] || fail "no host door for $system under $DOORS"
  chmod +x "$door"
done
if [[ -f "$bundle/bin/xlings" ]]; then
  chmod +x "$bundle/bin/xlings"
  grep -q 'libexec/xlings/\$os-\$arch/xlings-door' "$bundle/bin/xlings" \
    || fail "the POSIX launcher does not select libexec/xlings/<os>-<arch>/xlings-door"
fi
if [[ -f "$bundle/libexec/xlings/windows-x86_64/xlings-door.exe" ]]; then
  cp "$bundle/libexec/xlings/windows-x86_64/xlings-door.exe" "$bundle/bin/xlings.exe"
  chmod +x "$bundle/bin/xlings.exe"
fi

# The common home seed at the bundle root (same sources as the platform single-file templates).
bash "$ROOT/tools/ci/bundle_seed.sh" "$bundle" "$VER"
[[ -d "$bundle/data/xim-pkgindex/pkgs" ]] || fail "bundle seed has no index snapshot"
for t in mono high-contrast indigo; do
  [[ -f "$bundle/config/themes/$t.json" ]] || fail "bundle seed has no $t theme"
done
[[ -f "$bundle/data/xim-index-repos/xim-indexrepos.json" ]] \
  || fail "bundle seed has no empty sub-index marker"

mkdir -p "$OUT"
tar -C "$work" -czf "$OUT/xlings-$VER-openkal-bundle.tar.gz" "xlings-$VER-openkal-bundle"
cp "$raw_okb" "$OUT/xlings-$VER.okb"
# Append the host doors to the raw okb (the images stay in place and aligned; okrun ignores extra
# members): an older client's recipe extracts the host door from it as its native xlings launcher.
python3 - "$OUT/xlings-$VER.okb" "$bundle/libexec/xlings" <<'PY'
import pathlib, sys, zipfile
okb, doors = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
with zipfile.ZipFile(okb, "a", compression=zipfile.ZIP_DEFLATED) as archive:
    for path in sorted(doors.rglob("xlings-door*")):
        if path.is_file():
            archive.write(path, "libexec/xlings/" + path.relative_to(doors).as_posix())
PY
find "$bundle/libexec" -type f | sort
ls -l "$OUT"
