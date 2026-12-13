#!/usr/bin/env bash
# The single archive of the release, as a user runs it (design 2026-12-14, R1): one archive that
# holds the ok package -- the images of both architectures -- and the host door of every system.
# It is checked by its sidecar, then started on this system the way a user does: the runner
# (okrun) installed through the native candidate, the package's launcher answering --version, a
# home made by it, and the doctor satisfied with that home.
#
#   okb-smoke.sh <xlings-<ver>-okb.tar.gz> <its .sha256> <the native candidate: .tar.gz or .zip>
set -euo pipefail

fail() { echo "candidate-okb: $*" >&2; exit 1; }

okb=${1:?okb archive required}
sidecar=${2:?sidecar required}
native=${3:?native candidate required}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

expected=$(awk 'NR == 1 && $1 ~ /^[0-9a-fA-F]{64}$/ {print tolower($1)}' "$sidecar")
[[ -n "$expected" ]] || fail "$sidecar holds no sha256"
if command -v sha256sum >/dev/null 2>&1; then actual=$(sha256sum "$okb" | awk '{print $1}')
else actual=$(shasum -a 256 "$okb" | awk '{print $1}'); fi
[[ "$actual" == "$expected" ]] || fail "$(basename "$okb") is $actual; $(basename "$sidecar") says $expected"

mkdir -p "$work/package" "$work/native"
tar -xzf "$okb" -C "$work/package"
pkg=$(find "$work/package" -mindepth 1 -maxdepth 1 -type d | head -1)
[[ -f "$pkg/mcpp-package.json" ]] || fail "$(basename "$okb") holds no ok package"
for arch in x86_64 aarch64; do
  [[ -f "$pkg/lib/$arch/xlings.oke" ]] || fail "no $arch image in the package"
done
# The doors of the four systems the release is for: one archive, every system.
for system in linux-x86_64 linux-aarch64 macos-aarch64 windows-x86_64; do
  ls "$pkg/libexec/xlings/$system"/xlings-door* >/dev/null 2>&1 || fail "no host door for $system in the package"
done

case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) windows=1 ;; *) windows=0 ;; esac
case "$native" in
  *.zip)
    if command -v unzip >/dev/null 2>&1; then
      unzip -q "$native" -d "$work/native" || fail "$(basename "$native") did not unpack"
    else
      # PowerShell does not know a POSIX path of this shell: it is given the system's own.
      powershell -NoProfile -Command "Expand-Archive -LiteralPath '$(cygpath -w "$(cd "$(dirname "$native")" && pwd)/$(basename "$native")")' -DestinationPath '$(cygpath -w "$work/native")' -Force" \
        || fail "$(basename "$native") did not unpack"
    fi ;;
  *) tar -xzf "$native" -C "$work/native" || fail "$(basename "$native") did not unpack" ;;
esac
native_root=$(find "$work/native" -mindepth 1 -maxdepth 1 -type d | head -1)
[[ -n "$native_root" ]] || fail "the native candidate unpacked to nothing"
native_bin=$(find "$native_root" -path '*/bin/xlings*' -type f \( -name xlings -o -name xlings.exe \) | head -1)
[[ -n "$native_bin" ]] || fail "the native candidate has no bin/xlings"

# The runner, installed the way a user installs it: through xlings, from its payload.
native_home="$work/native-home"
mkdir -p "$native_home"
export XLINGS_NON_INTERACTIVE=1 NO_COLOR=1
XLINGS_HOME="$native_home" HOME="$work" "$native_bin" --version
(cd "$native_root" && XLINGS_HOME="$native_home" HOME="$work" "$native_bin" self install)
installed="$native_home/bin/xlings"; [[ $windows == 1 ]] && installed="$native_home/bin/xlings.exe"
[[ -e "$installed" ]] || fail "the native candidate installed no xlings"
for attempt in 1 2 3 4 5; do
  if XLINGS_HOME="$native_home" HOME="$work" "$installed" install okrun@0.8.0 -y -g; then break; fi
  [[ "$attempt" == 5 ]] && fail "okrun 0.8.0 could not be installed"
  sleep 30
done
exe=okrun; [[ $windows == 1 ]] && exe=okrun.exe
runner=$(find "$native_home/data/xpkgs/xim-x-okrun/0.8.0" -type f -name "$exe" | head -1)
[[ -n "$runner" ]] || fail "no $exe in the okrun 0.8.0 payload"
runner_dir=$(dirname "$runner")

entry="$pkg/bin/xlings"; [[ $windows == 1 ]] && entry="$pkg/bin/xlings.exe"
[[ -e "$entry" ]] || fail "the package has no bin/xlings"
chmod +x "$entry" 2>/dev/null || true
version=$(PATH="$runner_dir:$PATH" "$entry" --version 2>&1) || fail "the launcher did not run: $version"
echo "$version"
grep -q '^xlings ' <<<"$version" || fail "the launcher answered --version with: $version"

# A home made by the package, and a doctor satisfied with it.
home="$work/okb-home"
mkdir -p "$home"
PATH="$runner_dir:$PATH" XLINGS_HOME="$home" HOME="$work" "$entry" self init \
  || fail "self init through the package failed"
PATH="$runner_dir:$PATH" XLINGS_HOME="$home" HOME="$work" "$entry" self doctor \
  || fail "self doctor through the package reports a defect in the home it made"
echo "candidate-okb: ok ($(basename "$okb"))"
