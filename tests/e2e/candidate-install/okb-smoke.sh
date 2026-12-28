#!/usr/bin/env bash
# The raw ok package loaded by this release's entry on each system (design 2026-12-16 V78,
# OKB-RAW): the `.okb` holds both architectures' images and okb.json, this release's xlings-door
# loads it with --argv0=xlings, answers --version, and a home made by the bundle passes
# self doctor with the raw image; a copied door runs its release; a hook's process layer works.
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
# The systems whose host doors the okb carries: all five for a release, the ones a lane assembled
# otherwise (BUNDLE_SYSTEMS, as bundle_package.sh reads it).
systems="${BUNDLE_SYSTEMS:-linux-x86_64 linux-aarch64 macos-aarch64 windows-x86_64 windows-aarch64}"
# shellcheck disable=SC2086 # one system per word
"$py" - "$okb" $systems <<'PY'
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
if "okb.json" not in names:
    raise SystemExit("okb.json is missing from the archive")
for arch in ("x86_64", "aarch64"):
    if f"{arch}/xlings.oke" not in names:
        raise SystemExit(f"the {arch} image is missing from the archive")
for system in sys.argv[2:]:
    door = "xlings-door.exe" if system.startswith("windows-") else "xlings-door"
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
# Under the name that recipe gives it, `xlings[.exe]`: the door takes okrun's words (the loader
# form below) only under its own names, and under any other one it is a shim (SHIM-ARGV-INTACT).
mkdir -p "$work/entry"
door="$work/entry/xlings"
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

# A start that keeps nothing: a runner keeps a snapshot of an image after its first start, and where it can
# keep none (a service without a home, a read-only cache, a confined run) the image's data is mapped from the
# .okb itself. What follows the image in the archive reached the start of its .bss, and 2026.12.28.2 ended
# with SIGSEGV there while every start with a cache answered. The cache named here lies beneath a file, and
# with no home of its user the runner has no other place (with one, it keeps the snapshot there).
: > "$work/no-directory"
kept=$("${clean_env[@]}" env -u HOME -u USERPROFILE -u LOCALAPPDATA -u XDG_CACHE_HOME \
       OKRUN_CACHE="$work/no-directory/cache" "$door" --argv0=xlings -- "$okb" --version 2>&1) \
  || fail "the raw .okb does not start where its runner can keep nothing: $kept"
grep -q '^xlings ' <<<"$kept" || fail "the raw .okb started without a snapshot answered --version with: $kept"

# Started under its own file's name, as a downloaded file is, it is xlings and no command's shim.
named=$("${clean_env[@]}" "$door" -- "$okb" --version 2>&1) || fail "$(basename "$okb") under its own name: $named"
[[ "$named" == "$version" ]] || fail "$(basename "$okb") under its own name answered --version with: $named"

# In a SubOS sandbox every start asks the host door who runs it, and a raw image is its own door: that
# program asked for a door again, and each started the next. It answers, and leaves no program behind.
if [[ "$os" == linux ]]; then
  sandboxed=$(timeout -s KILL 60 "${clean_env[@]}" XLINGS_SUBOS_MODE=sandbox \
              "$door" --argv0=xlings -- "$okb" --version 2>&1) \
    || fail "the raw .okb does not end in a SubOS sandbox: $(tail -n 3 <<<"$sandboxed")"
  [[ "$sandboxed" == "$version" ]] || fail "the raw .okb in a SubOS sandbox answered --version with: $sandboxed"
fi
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

# A hook's process layer in the image of each system (design 2026-12-18 D178, xlings#775): the
# fixture recipe lists a directory through io.popen as xim:llvm's recipe lists its bin/, and runs
# commands through os.iorun and os.execute. An image on Windows has no /bin/sh, and 2026.12.17.1's
# io.popen answered nil there: the install failed. A home of its own, a local index, no network.
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
hook_home="$work/hook-home"
hook_idx="$work/hook-index"
mkdir -p "$hook_home/bin" "$hook_home/data/xim-index-repos" "$hook_idx/pkgs/h"
printf 'xim_indexrepos = {}\n' > "$hook_idx/xim-indexrepos.lua"
printf '{}\n' > "$hook_home/data/xim-index-repos/xim-indexrepos.json"
cp "$root/tests/e2e/fixtures/hook_process/hookpopen.lua" "$hook_idx/pkgs/h/hookpopen.lua"
cp "$home/bin/$entry_name" "$hook_home/bin/$entry_name"
hook_home_env="$hook_home"
hook_idx_env="$hook_idx"
if [[ "$os" == windows ]] && command -v cygpath >/dev/null 2>&1; then
  hook_home_env=$(cygpath -w "$hook_home")
  hook_idx_env=$(cygpath -m "$hook_idx")
fi
"$py" - "$hook_home/.xlings.json" "$hook_idx_env" <<'PY'
import json, sys
json.dump({
    "activeSubos": "default",
    "subos": {"default": {"dir": ""}},
    "mirror": "GLOBAL",
    "updateNotice": False,
    "index_repos": [{"name": "xim", "url": sys.argv[2]}],
}, open(sys.argv[1], "w"))
PY
hook_env=("${clean_env[@]}")
hook_env[${#hook_env[@]}-1]="XLINGS_HOME=$hook_home_env"
run_hook() {
  "${hook_env[@]}" XLINGS_NON_INTERACTIVE=1 NO_COLOR=1 "$hook_home/bin/$entry_name" "$@"
}
run_hook update >"$work/hook-update.log" 2>&1 \
  || { cat "$work/hook-update.log" >&2; fail "the image could not read the local index"; }
run_hook install xim:hookpopen@1.0.0 -y >"$work/hook-install.log" 2>&1 \
  || { cat "$work/hook-install.log" >&2; fail "a hook's io.popen, os.iorun or os.execute failed in the image"; }
layers="$hook_home/data/xpkgs/xim-x-hookpopen/1.0.0/layers.txt"
[[ -f "$layers" ]] || { cat "$work/hook-install.log" >&2; fail "the hook recorded nothing"; }
grep -q '^popen=alpha,beta' "$layers" || fail "io.popen listed: $(cat "$layers")"
grep -q '^iorun=iorun-ok' "$layers" || fail "os.iorun answered: $(cat "$layers")"
grep -q '^execute=true' "$layers" || fail "os.execute answered: $(cat "$layers")"

# A shim's arguments are its program's (SHIM-ARGV-INTACT): okrun's words first are the door's own
# only under its own names. From 2026.12.17.1 to 2026.12.20.1 `basename -- x` and `npm cache clean`
# started okrun through every shim.
cp "$root/tests/e2e/fixtures/hook_process/shimwords.lua" "$hook_idx/pkgs/h/shimwords.lua"
run_hook update >"$work/hook-update2.log" 2>&1 \
  || { cat "$work/hook-update2.log" >&2; fail "the image could not read the local index again"; }
run_hook install xim:shimwords@1.0.0 -y >"$work/shimwords-install.log" 2>&1 \
  || { cat "$work/shimwords-install.log" >&2; fail "the shimwords fixture did not install"; }
shim="$hook_home/subos/default/bin/shimwords"
[[ "$os" == windows ]] && shim="$shim.exe"
[[ -e "$shim" ]] || { cat "$work/shimwords-install.log" >&2; fail "no shim at $shim"; }
for word in -- cache --argv0=x; do
  said=$("${hook_env[@]}" "$shim" "$word" tail 2>&1 | tr -d '\r') \
    || fail "the shim with '$word' first exited non-zero: $said"
  [[ "$said" == "[$word][tail]" ]] || fail "the shim with '$word' first gave its program: $said"
done

# A request to end a shim reaches its program (SHIM-TERM-PASSED): `timeout 3` on a shim whose
# program waits 60 seconds ends both, and the pipe the caller reads closes. Through 2026.12.20.2 an
# image's shim ran its program in a process group of its own; timeout's TERM ended the shim alone,
# and nvim under xim-pkgindex's completion probe held a CI job until its 60 minutes ran out.
if [[ "$os" != windows ]] && command -v timeout >/dev/null 2>&1; then
  cp "$root/tests/e2e/fixtures/hook_process/shimwait.lua" "$hook_idx/pkgs/h/shimwait.lua"
  run_hook update >"$work/hook-update3.log" 2>&1 \
    || { cat "$work/hook-update3.log" >&2; fail "the image could not read the local index a third time"; }
  run_hook install xim:shimwait@1.0.0 -y >"$work/shimwait-install.log" 2>&1 \
    || { cat "$work/shimwait-install.log" >&2; fail "the shimwait fixture did not install"; }
  started=$(date +%s)
  "${hook_env[@]}" timeout 3 "$hook_home/subos/default/bin/shimwait" 60 </dev/null | cat >/dev/null || true
  waited=$(( $(date +%s) - started ))
  (( waited < 20 )) || fail "the shim's program outlived timeout's TERM: its caller waited ${waited}s for a 3s limit"
fi

echo "candidate-okb: ok ($(basename "$okb"))"
