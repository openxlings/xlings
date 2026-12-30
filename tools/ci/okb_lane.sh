#!/usr/bin/env bash
# The ok package lane (convergence design D80): the e2e cases with xlings' ok package as the program
# under test, its images run by okrun 0.8.0, which this machine installs through xlings as a user
# does (while UNRELEASED, by the one openkal-image's pull request packed: tools/ci/unreleased.sh). Run
# after `tools/ci/okb_package.sh image|fetch` and `door`.
#
#   tools/ci/okb_lane.sh <package-dir> <out-dir> <caps> [-- <mtest run arguments>]
#
# The runner is taken from its payload, not its shim: a shim exports its home to what it starts.
set -euo pipefail
pkg="$(cd "${1:?package dir}" && pwd)"; out="${2:?out dir}"; caps="${3:?caps}"; shift 3
root="$(cd "$(dirname "$0")/../.." && pwd)"
[[ "${1:-}" == "--" ]] && shift

case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) windows=1 ;; *) windows=0 ;; esac
exe=okrun; [[ "$windows" == 1 ]] && exe=okrun.exe
if [[ -n "${UNRELEASED:-}" ]]; then
  packed="$root/target/okrun"; rm -rf "$packed"
  GITHUB_TOKEN="${GITHUB_TOKEN:-${GH_TOKEN:-}}" bash "$root/tools/ci/unreleased.sh" --okrun "$packed"
  runner="$(find "$packed" -maxdepth 3 -type f -name "$exe" | head -1)"
  [[ -n "$runner" ]] || { echo "::error::no $exe in the okrun packed for this system"; exit 1; }
else
  for attempt in 1 2 3 4 5; do
    if xlings install okrun@0.8.0 -y -g; then break; fi
    [[ "$attempt" == 5 ]] && { echo "::error::okrun 0.8.0 could not be installed"; exit 1; }
    sleep 30; xlings update >/dev/null 2>&1 || true
  done
  home="${XLINGS_HOME:-$HOME/.xlings}"
  [[ "$windows" == 1 && -z "${XLINGS_HOME:-}" ]] && home="$USERPROFILE/.xlings"
  runner="$(find "$home/data/xpkgs/xim-x-okrun/0.8.0" -type f -name "$exe" | head -1)"
  [[ -n "$runner" ]] || { echo "::error::no $exe in the okrun 0.8.0 payload under $home"; exit 1; }
fi
export XLINGS_TEST_RUNNER_DIR="$(dirname "$runner")"
entry="$pkg/bin/xlings"; [[ "$windows" == 1 ]] && entry="$pkg/bin/xlings.exe"
export XLINGS_BIN="$entry"
echo "program under test: $XLINGS_BIN (runner $runner)"
version="$(PATH="$XLINGS_TEST_RUNNER_DIR:$PATH" "$XLINGS_BIN" --version 2>&1)" || true
echo "$version"
grep -q '^xlings ' <<<"$version" || { echo "::error::the package's launcher did not answer --version"; exit 1; }
# The launcher starts the image by the package's own entry, whose loader is this commit's. A release's `.okb` is started by
# the runner a home has, and a runner refuses an image that names an operation of openkal it does not have, unless the
# image names it weakly: 2026.12.29.2 was refused by every okrun of before openkal 0.27.4.
arch="$(uname -m)"; [[ "$arch" == arm64 ]] && arch=aarch64
version="$("$runner" "$pkg/lib/$arch/xlings.oke" --version 2>&1)" || true
echo "the image alone: $version"
grep -q '^xlings ' <<<"$version" || { echo "::error::the $arch image does not start under $runner"; exit 1; }
# Only here is a home's entry the door and a shim a hard link to it: the upgrade of such a home (#800).
promised=(); [[ "$windows" == 1 ]] && promised=(--pass Upgrade.EveryShimStartsTheNewEntry)
python3 tools/ci/tests.py run --out "$out" --caps "$caps" ${promised[@]+"${promised[@]}"} -- --set e2e "$@"
