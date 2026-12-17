#!/usr/bin/env bash
# The old-client upgrade path (design 2026-12-16 V80, OLD-UPGRADE): the previously published
# client (2026.12.5.3, libxpkg 0.0.69) upgrades through an okb-only index entry and the single
# recipe. The recipe copies the raw .okb to the payload root, extracts the host door from it as
# the payload root's native xlings[.exe] and registers the payload root; the old client's `use`
# replaces the home entry with that door, which loads the active version's xlings.okb. No external
# okrun package is installed.
#
# The home has a second SubOS the old client made (design 2026-12-17 V88-V90, #773): after the
# upgrade it runs the home's xlings there too, also once its records are stale; what the upgrade
# rewrote is kept. (A switch back to a native version is the entry's unit cases: this home has no
# registration of the old client, which `self init` of an archive does not make.)
#
#   old-upgrade-smoke.sh <new-version> <xlings-<ver>.okb> <its .sha256> <xlings recipe> <old-version>
set -euo pipefail

fail() { echo "candidate-old-upgrade: $*" >&2; exit 1; }

version=${1:?new version required}
okb=${2:?raw okb required}
sidecar=${3:?okb sidecar required}
recipe=${4:?xlings recipe required}
old_version=${5:-2026.12.5.3}
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
work=$(mktemp -d)
server_pid=
cleanup() {
  [[ -z "$server_pid" ]] || kill "$server_pid" 2>/dev/null || true
  rm -rf "$work"
}
trap cleanup EXIT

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
[[ -n "$py" ]] || fail "python 3 is needed for the old-client smoke"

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
case "$os-$arch" in
  linux-x86_64) old_platform=linux-x86_64 ;;
  linux-aarch64) old_platform=linux-aarch64 ;;
  macos-aarch64) old_platform=macosx-arm64 ;;
  windows-x86_64) old_platform=windows-x86_64 ;;
  *) fail "no old-client release asset for $os-$arch" ;;
esac
entry_name=xlings; [[ "$os" == windows ]] && entry_name=xlings.exe
door_member="libexec/xlings/$os-$arch/xlings-door"
[[ "$os" == windows ]] && door_member="$door_member.exe"

# The previous published client (platform archive, not the new forms).
if [[ "$os" == windows ]]; then old_ext=zip; else old_ext=tar.gz; fi
old_archive="$work/xlings-$old_version-$old_platform.$old_ext"
old_url="https://github.com/openxlings/xlings/releases/download/v$old_version/xlings-$old_version-$old_platform.$old_ext"
curl -fsSL --retry 3 --connect-timeout 20 --max-time 300 -o "$old_archive" "$old_url" \
  || fail "could not download the old client $old_url"
mkdir -p "$work/old"
if [[ "$old_ext" == zip ]]; then
  "$py" - "$old_archive" "$work/old" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    archive.extractall(sys.argv[2])
PY
else
  tar -xzf "$old_archive" -C "$work/old" || fail "could not unpack the old client archive"
fi
old_dir=$(find "$work/old" -mindepth 1 -maxdepth 1 -type d | head -1)
old_bin="$old_dir/bin/$entry_name"
[[ -f "$old_bin" ]] || fail "the old client archive has no bin/$entry_name"

# A local index with an okb-only entry for this release, derived with the same writer as the
# official index, and the raw .okb served locally.
idx="$work/idx"
serve="$work/serve"
sha_dir="$work/sha"
mkdir -p "$idx/pkgs/x" "$serve" "$sha_dir" "$work/home/bin" "$work/fakehome"
cp "$recipe" "$idx/pkgs/x/xlings.lua"
printf 'xim_indexrepos = {}\n' > "$idx/xim-indexrepos.lua"
cp "$okb" "$serve/xlings-$version.okb"
cp "$sidecar" "$serve/xlings-$version.okb.sha256"
cp "$sidecar" "$sha_dir/xlings-$version.okb.sha256"
"$py" "$root/tools/bump_index.py" "$version" "$idx" --sha256-dir "$sha_dir" >/dev/null \
  || fail "bump_index.py could not write the okb-only entry"
port=$((28000 + $$ % 10000))
"$py" - "$idx/pkgs/x/xlings.lua" "$port" <<'PY'
import sys
path, port = sys.argv[1], sys.argv[2]
text = open(path, encoding="utf-8").read()
base = f"http://127.0.0.1:{port}/${{name}}-${{version}}.okb"
for url in (
    "https://github.com/xlings-res/xlings/releases/download/${version}/${name}-${version}.okb",
    "https://gitcode.com/xlings-res/xlings/releases/download/${version}/${name}-${version}.okb",
):
    if url not in text:
        raise SystemExit(f"missing okb URL template: {url}")
    text = text.replace(url, base)
open(path, "w", encoding="utf-8").write(text)
PY
"$py" -m http.server "$port" --bind 127.0.0.1 --directory "$serve" >"$work/server.log" 2>&1 &
server_pid=$!
for _ in $(seq 1 50); do
  if "$py" -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:$port/xlings-$version.okb.sha256', timeout=2).read()" >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done

# The old client's cold home: its binary as the entry, the local index, no network sub-indexes.
home="$work/home"
fakehome="$work/fakehome"
home_env="$home"
fakehome_env="$fakehome"
idx_env="$idx"
if [[ "$os" == windows ]] && command -v cygpath >/dev/null 2>&1; then
  home_env=$(cygpath -w "$home")
  fakehome_env=$(cygpath -w "$fakehome")
  idx_env=$(cygpath -m "$idx")
fi
cp "$old_bin" "$home/bin/$entry_name"
chmod +x "$home/bin/$entry_name"
mkdir -p "$home/data/xim-index-repos"
printf '{}\n' > "$home/data/xim-index-repos/xim-indexrepos.json"
"$py" - "$home/.xlings.json" "$idx_env" <<'PY'
import json, sys
json.dump({
    "activeSubos": "default",
    "subos": {"default": {"dir": ""}},
    "mirror": "GLOBAL",
    "updateNotice": False,
    "index_repos": [{"name": "xim", "url": sys.argv[2]}],
}, open(sys.argv[1], "w"))
PY

# A user's shell has the home's bin on PATH (self init adds it); the old client's `self update`
# runs `xlings use xlings latest` through PATH.
user_path="$home/bin:$PATH"
if [[ "$os" == windows ]]; then
  clean_env=(env -u XLINGS_HOME -u XLINGS_ACTIVE_SUBOS -u XLINGS_SUBOS_MODE -u XLINGS_SUBOS_LIB \
    -u XLINGS_BIN -u XLINGS_SHIM_DEPTH -u XLINGS_VERSION -u XLINGS_BASE_URL \
    PATH="$user_path" HOME="$fakehome_env" USERPROFILE="$fakehome_env" USER="${USER:-user}" XLINGS_HOME="$home_env")
else
  clean_env=(env -i PATH="$user_path" HOME="$fakehome_env" USERPROFILE="$fakehome_env" XLINGS_HOME="$home_env")
fi
run_old() {
  (cd "$work" && "${clean_env[@]}" XLINGS_NON_INTERACTIVE=1 NO_COLOR=1 \
    no_proxy=127.0.0.1,localhost NO_PROXY=127.0.0.1,localhost "$home/bin/$entry_name" "$@")
}
old_version_out=$(run_old --version 2>&1) || fail "the old client did not run: $old_version_out"
grep -q "^xlings $old_version" <<<"$old_version_out" \
  || fail "expected the old client $old_version, got: $old_version_out"

run_old self init >"$work/init.log" 2>&1 || { cat "$work/init.log" >&2; fail "the old client self init failed"; }
run_old subos new dev >"$work/subos.log" 2>&1 || { cat "$work/subos.log" >&2; fail "the old client could not make a second SubOS"; }
set +e
run_old self update >"$work/update.log" 2>&1
status=$?
set -e
cat "$work/update.log"
[[ $status -eq 0 ]] || fail "the old client self update failed (exit $status)"

version_out=$("${clean_env[@]}" NO_COLOR=1 "$home/bin/$entry_name" --version 2>&1) \
  || fail "the upgraded xlings did not run: $version_out"
grep -q "^xlings $version" <<<"$version_out" || fail "the upgraded entry answered: $version_out"

"$py" - "$okb" "$door_member" "$home/bin/$entry_name" <<'PY'
import hashlib, sys, zipfile
def digest(data):
    return hashlib.sha256(data).hexdigest()
with zipfile.ZipFile(sys.argv[1]) as archive:
    expected = digest(archive.read(sys.argv[2]))
actual = digest(open(sys.argv[3], "rb").read())
if actual != expected:
    raise SystemExit(f"the home entry {sys.argv[3]} is not the host door from the .okb")
PY

# The second SubOS runs the home's xlings (#773: it failed with "no xlings image found").
in_dev() {
  local shim="$home/subos/dev/bin/$entry_name"
  [[ -f "$shim" ]] || shim="$home/bin/$entry_name"
  "${clean_env[@]}" NO_COLOR=1 XLINGS_ACTIVE_SUBOS=dev "$shim" "$@"
}
dev_out=$(in_dev --version 2>&1) || fail "xlings in the second SubOS did not run: $dev_out"
grep -q "^xlings $version" <<<"$dev_out" || fail "the second SubOS ran: $dev_out"
# The upgrade kept what it rewrote.
ls "$home/state/upgrade-backups"/*/manifest.json >/dev/null 2>&1 \
  || fail "the upgrade rewrote the registration without keeping it in state/upgrade-backups"
# A change of the home makes every record stale: the entry resolves the selection again.
"${clean_env[@]}" NO_COLOR=1 "$home/bin/$entry_name" config --update-notice true >/dev/null 2>&1 \
  || fail "xlings config did not run after the upgrade"
dev_out=$(in_dev --version 2>&1) || fail "xlings in the second SubOS did not run after a home change: $dev_out"
grep -q "^xlings $version" <<<"$dev_out" || fail "the second SubOS ran after a home change: $dev_out"
[[ -f "$home/logs/upgrade.ndjson" ]] && cat "$home/logs/upgrade.ndjson"
"${clean_env[@]}" NO_COLOR=1 "$home/bin/$entry_name" self doctor --fix >"$work/doctor.log" 2>&1 || true
cat "$work/doctor.log"
"${clean_env[@]}" NO_COLOR=1 "$home/bin/$entry_name" self doctor >"$work/doctor2.log" 2>&1 \
  || { cat "$work/doctor2.log" >&2; fail "self doctor after the old-client upgrade reports a defect"; }
echo "candidate-old-upgrade: ok ($old_version -> $version)"
