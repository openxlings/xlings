#!/usr/bin/env bash
# The raw ok package loaded by this release's entry on each system (design 2026-12-16 V78,
# OKB-RAW): the `.okb` holds both architectures' images and okb.json, this release's xlings-door
# loads it with --argv0=xlings, answers --version, and a home made by the bundle passes
# self doctor with the raw image.
#
#   okb-smoke.sh <xlings-<ver>.okb> <its .sha256> <xlings-<ver>-openkal-bundle.tar.gz>
set -euo pipefail

fail() { echo "candidate-okb: $*" >&2; exit 1; }

okb=${1:?raw okb required}
sidecar=${2:?sidecar required}
bundle=${3:?bundle archive required}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

expected=$(awk 'NR == 1 && $1 ~ /^[0-9a-fA-F]{64}$/ {print tolower($1)}' "$sidecar")
[[ -n "$expected" ]] || fail "$sidecar holds no sha256"
if command -v sha256sum >/dev/null 2>&1; then actual=$(sha256sum "$okb" | awk '{print $1}')
else actual=$(shasum -a 256 "$okb" | awk '{print $1}'); fi
[[ "$actual" == "$expected" ]] || fail "$(basename "$okb") is $actual; $(basename "$sidecar") says $expected"

py=""
for candidate in python3 python; do
  if command -v "$candidate" >/dev/null 2>&1 \
      && "$candidate" -c 'import sys; sys.exit(0 if sys.version_info[0] >= 3 else 1)' >/dev/null 2>&1; then
    py=$(command -v "$candidate")
    break
  fi
done
[[ -n "$py" ]] || fail "python 3 is needed to inspect the okb archive"
"$py" - "$okb" <<'PY'
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
if "okb.json" not in names:
    raise SystemExit("okb.json is missing from the archive")
for arch in ("x86_64", "aarch64"):
    if f"{arch}/xlings.oke" not in names:
        raise SystemExit(f"the {arch} image is missing from the archive")
for system, door in (("linux-x86_64", "xlings-door"), ("linux-aarch64", "xlings-door"),
                     ("macos-aarch64", "xlings-door"), ("windows-x86_64", "xlings-door.exe")):
    if f"libexec/xlings/{system}/{door}" not in names:
        raise SystemExit(f"the host door of {system} is missing from the archive")
PY

mkdir -p "$work/unpacked" "$work/fakehome"
tar -xzf "$bundle" -C "$work/unpacked"
bundle_root=$(find "$work/unpacked" -mindepth 1 -maxdepth 1 -type d | head -1)
[[ -n "$bundle_root" ]] || fail "the bundle unpacked to nothing"

case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) os=windows ;;
  Darwin*) os=macos ;;
  *) os=linux ;;
esac
case "$(uname -m)" in
  x86_64|amd64|AMD64) arch=x86_64 ;;
  aarch64|arm64|ARM64) arch=aarch64 ;;
  *) fail "unsupported architecture $(uname -m)" ;;
esac
system="$os-$arch"
door_member="libexec/xlings/$system/xlings-door"
[[ "$os" == windows ]] && door_member="$door_member.exe"
# Run the host door carried inside the raw .okb, the file an older client's recipe extracts as
# its native entry; the bundle's copy is checked by candidate-bundle.
door="$work/host-door"
[[ "$os" == windows ]] && door="$door.exe"
"$py" - "$okb" "$door_member" "$door" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    with archive.open(sys.argv[2]) as src, open(sys.argv[3], "wb") as dst:
        dst.write(src.read())
PY
[[ -f "$door" ]] || fail "could not extract the host door $door_member from the .okb"
chmod +x "$door" 2>/dev/null || true

fakehome="$work/fakehome"
# The default home of the process ($HOME/.xlings), as an installed user's is.
home="$fakehome/.xlings"
entry_name=xlings; [[ "$os" == windows ]] && entry_name=xlings.exe
bundle_entry="$bundle_root/bin/$entry_name"
[[ -f "$bundle_entry" ]] || fail "the bundle has no bin/$entry_name"
if [[ "$os" == windows ]]; then
  # Keep the Windows environment a native program needs (SystemRoot, ComSpec, TEMP); clear only
  # the shell's xlings state, which would point the test at the agent's real home.
  clean_env=(env -u XLINGS_HOME -u XLINGS_ACTIVE_SUBOS -u XLINGS_SUBOS_MODE -u XLINGS_SUBOS_LIB \
    -u XLINGS_BIN -u XLINGS_SHIM_DEPTH -u XLINGS_VERSION -u XLINGS_BASE_URL \
    PATH="$PATH" HOME="$fakehome" USERPROFILE="$fakehome" XLINGS_HOME="$home")
else
  clean_env=(env -i PATH="$PATH" HOME="$fakehome" USERPROFILE="$fakehome" XLINGS_HOME="$home")
fi
(cd "$bundle_root" && "${clean_env[@]}" XLINGS_NON_INTERACTIVE=1 NO_COLOR=1 \
  XLINGS_INSTALL_MIRROR=GLOBAL "$bundle_entry" self install) \
  || fail "the bundle's self install failed"
[[ -x "$home/bin/$entry_name" || -f "$home/bin/$entry_name" ]] || fail "the bundle install made no home entry"

version=$("${clean_env[@]}" "$door" --argv0=xlings -- "$okb" --version 2>&1) \
  || fail "this release's entry could not load the raw .okb: $version"
echo "$version"
grep -q '^xlings ' <<<"$version" || fail "the raw .okb answered --version with: $version"
"${clean_env[@]}" "$door" --argv0=xlings -- "$okb" self doctor \
  || fail "self doctor with the raw .okb reports a defect in the home"

# A door copied out of its home into a tool's private one (mcpp copies the xlings on PATH into its
# registry, `<registry>/bin/xlings`, and runs `self init` there): it runs the image of its own
# release from the default home's store (design 2026-12-18 D177). xlings 2026.12.17.1 exited 127.
registry="$work/registry"
mkdir -p "$registry/bin"
cp "$home/bin/$entry_name" "$registry/bin/$entry_name"
copied_env=("${clean_env[@]}")
copied_env[${#copied_env[@]}-1]="XLINGS_HOME=$registry"
version=$("${copied_env[@]}" "$registry/bin/$entry_name" --version 2>&1) \
  || fail "a door copied out of its home could not run its release: $version"
grep -q '^xlings ' <<<"$version" || fail "a copied door answered --version with: $version"
"${copied_env[@]}" XLINGS_NON_INTERACTIVE=1 NO_COLOR=1 "$registry/bin/$entry_name" self init >/dev/null \
  || fail "self init in a copied door's home failed"
echo "candidate-okb: ok ($(basename "$okb"))"
