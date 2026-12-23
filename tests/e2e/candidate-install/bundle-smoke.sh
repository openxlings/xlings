#!/usr/bin/env bash
# The install-script path of the release (design 2026-12-16 V79, QUICK-INSTALL-BUNDLE): the
# bundle is checked by its sidecar, then quick_install.sh fetches it from a local direct source,
# verifies it, unpacks it and runs its host door's `self install`; the installed home works after
# the temporary unpack is gone.
#
#   bundle-smoke.sh <xlings-<ver>-openkal-bundle.tar.gz> <its .sha256>
#
# BUNDLE_SMOKE_DOMAIN=1 (Linux, with user namespaces and XDEV_BWRAP naming a bwrap): the installed release
# also makes a system's home at /xlings, where its launcher is the dispatcher (what `luban new` asks first),
# and builds a layered home's catalog as inside a system, behind the Landlock write fence.
set -euo pipefail

fail() { echo "candidate-bundle: $*" >&2; exit 1; }

bundle=${1:?bundle archive required}
sidecar=${2:?sidecar required}
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
work=$(mktemp -d)
server_pid=
cleanup() {
  [[ -z "$server_pid" ]] || kill "$server_pid" 2>/dev/null || true
  rm -rf "$work"
}
trap cleanup EXIT

fail_with_output() { echo "$2" >&2; fail "$1"; }

expected=$(awk 'NR == 1 && $1 ~ /^[0-9a-fA-F]{64}$/ {print tolower($1)}' "$sidecar")
[[ -n "$expected" ]] || fail "$sidecar holds no sha256"
if command -v sha256sum >/dev/null 2>&1; then actual=$(sha256sum "$bundle" | awk '{print $1}')
else actual=$(shasum -a 256 "$bundle" | awk '{print $1}'); fi
[[ "$actual" == "$expected" ]] || fail "$(basename "$bundle") is $actual; $(basename "$sidecar") says $expected"

name=$(basename "$bundle")
version=${name#xlings-}
version=${version%-openkal-bundle.tar.gz}
[[ "$version" != "$name" && -n "$version" ]] || fail "cannot read the version from $name"

py=""
for candidate in python3 python; do
  if command -v "$candidate" >/dev/null 2>&1 \
      && "$candidate" -c 'import sys; sys.exit(0 if sys.version_info[0] >= 3 else 1)' >/dev/null 2>&1; then
    py=$(command -v "$candidate")
    break
  fi
done
[[ -n "$py" ]] || fail "python 3 is needed for the local asset server"
serve="$work/serve"
mkdir -p "$serve" "$work/fakehome"
cp "$bundle" "$serve/$name"
cp "$sidecar" "$serve/$name.sha256"
port=$((24000 + $$ % 12000))
"$py" -m http.server "$port" --bind 127.0.0.1 --directory "$serve" >"$work/server.log" 2>&1 &
server_pid=$!
for _ in $(seq 1 50); do
  curl -fsS "http://127.0.0.1:$port/$name.sha256" -o /dev/null 2>/dev/null && break
  sleep 0.1
done

fakehome="$work/fakehome"
# The installer runs without XLINGS_HOME, as a first user does: it installs into $HOME/.xlings.
home="$fakehome/.xlings"
clean_env=(env -i PATH="$PATH" HOME="$fakehome" USERPROFILE="$fakehome")
set +e
output=$("${clean_env[@]}" XLINGS_NON_INTERACTIVE=1 NO_COLOR=1 \
  XLINGS_INSTALL_MIRROR=GLOBAL XLINGS_VERSION="$version" XLINGS_BASE_URL="http://127.0.0.1:$port" \
  bash "$root/tools/other/quick_install.sh" 2>&1)
status=$?
set -e
[[ $status -eq 0 ]] || fail_with_output "quick_install.sh failed (exit $status)" "$output"
if grep -q 'initializing package sub-indexes' <<<"$output"; then
  fail_with_output "the cold install fetched sub-indexes instead of using the bundle snapshot" "$output"
fi

entry="$home/bin/xlings"
[[ -x "$entry" ]] || fail_with_output "no home entry at $entry" "$output"
clean_run=(env -i PATH="$PATH" HOME="$fakehome" USERPROFILE="$fakehome" XLINGS_HOME="$home")
version_out=$("${clean_run[@]}" "$entry" --version 2>&1) || fail "the installed xlings did not run: $version_out"
echo "$version_out"
grep -q "^xlings $version" <<<"$version_out" || fail "the installed entry answered: $version_out"
"${clean_run[@]}" "$entry" self doctor || fail "self doctor reports a defect in the home quick_install made"
[[ ! -e "$home/libexec" ]] || fail "the bundle's libexec was copied into the home"
[[ -f "$home/data/xpkgs/xim-x-xlings/$version/lib/x86_64/xlings.oke" || -f "$home/data/xpkgs/xim-x-xlings/$version/lib/aarch64/xlings.oke" ]] \
  || fail "the xlings image is not in the home's store"
for theme in mono high-contrast indigo; do
  [[ -f "$home/config/themes/$theme.json" ]] || fail "shipped theme $theme.json is missing"
done
[[ -d "$home/data/xim-pkgindex/pkgs" ]] || fail "the bundled index snapshot is missing"
if [[ "${BUNDLE_SMOKE_DOMAIN:-}" == 1 ]]; then
  checked=$("${clean_run[@]}" XDEV_BWRAP="${XDEV_BWRAP:?}" "$entry" subos __domain-check /xlings 2>&1) \
    || fail "the installed release cannot make a system's home at /xlings: $checked"
  # Inside a system nested user namespaces are forbidden and bwrap cannot start: a home of its own
  # there, layered on the system's, builds its catalog behind a Landlock write fence, which the door
  # puts up for the image. A recipe that writes outside its worker is refused. Its user is root, the
  # system's administrator, as its own is.
  layered="$work/layered"
  index="$work/fence-index"
  system="$work/system"   # what a system home declares: a store its users share
  mkdir -p "$system" "$layered" "$index/pkgs/f"
  echo '{"mode":"multi"}' > "$system/.xlings-home"
  echo '{}' > "$system/.xlings.json"
  cat > "$index/pkgs/f/fence.lua" <<EOF
local f = io.open("$work/written-by-a-recipe", "w")
if f then f:write("x"); f:close() end
package = { spec = "1", name = "fence", description = "probe", type = "package", xpm = { linux = { ["1.0.0"] = {} } } }
EOF
  printf '{"index_repos":[{"name":"xim","url":"%s"}]}\n' "$index" > "$layered/.xlings.json"
  fenced=$("$XDEV_BWRAP" --unshare-user --uid 0 --gid 0 --disable-userns --bind / / --dev-bind /dev /dev --proc /proc -- \
    env -i PATH="$PATH" HOME="$fakehome" XLINGS_HOME="$layered" XLINGS_SYSTEM_LAYER="$system" \
    XLINGS_ROOT_INSTANCE=smoke "$entry" update -v 2>&1) \
    || fail "a layered home inside a system does not build its catalog: $fenced"
  grep -q 'Landlock write fence' <<<"$fenced" || fail "the catalog was not built behind the fence: $fenced"
  [[ ! -e "$work/written-by-a-recipe" ]] || fail "a recipe wrote outside its worker: $fenced"
fi
echo "candidate-bundle: ok ($name)"
