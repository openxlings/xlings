#!/usr/bin/env bash
# The openkal family a change here is reviewed with before it is released: UNRELEASED names the branch its
# repositories share, and without it this does nothing. The family's packages are listed in this machine's
# index (openkal's tools/unreleased.py); with --okrun <dir>, the okrun openkal-image's pull request packed
# for this system is unpacked there instead (GITHUB_TOKEN reads it). For a machine of one CI run.
#
#   tools/ci/unreleased.sh [--okrun <dir>]
set -euo pipefail
[[ -n "${UNRELEASED:-}" ]] || exit 0
python=python3; case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) python=python ;; esac
script="${RUNNER_TEMP:-${TMPDIR:-/tmp}}/unreleased.py"
curl -fsSL --retry 5 -o "$script" "https://raw.githubusercontent.com/openkal-org/openkal/$UNRELEASED/tools/unreleased.py"
# A restored cache keeps what an earlier round fetched under a version the branch still moves.
if [[ $# == 0 && -n "${GITHUB_ACTIONS:-}" ]]; then
  for store in "$HOME/.mcpp" "${GITHUB_WORKSPACE:-$PWD}/.mcpp"; do
    rm -rf "$store"/xpkgs/mcpplibs-x-openkal* "$store"/registry/data/xpkgs/mcpplibs-x-openkal*
  done
fi
"$python" "$script" "$UNRELEASED" "$@"
