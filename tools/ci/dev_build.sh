#!/usr/bin/env bash
# The development build the Linux test lanes run on, one profile:
#
#   dev_build.sh dev      xlings, luban, the Luban OS app, xdesk, and the test programs
#   dev_build.sh asan     xlings and the test programs instrumented (mcpp.toml [profile.asan])
#   dev_build.sh release  the release candidate (tools/linux_release.sh, from the
#                         state it starts with)
#
# The test programs (mcpp test --no-run: one per directory, X1) are part of the
# state, so a lane only runs them. In CI it names what it built in $GITHUB_ENV
# (LUBAN_OS_BIN, XDESK_BIN).
set -euo pipefail
profile="${1:?usage: dev_build.sh dev|asan|release}"
if [[ "$profile" == release ]]; then
  SKIP_NETWORK_VERIFY=1 XLINGS_RELEASE_REUSE=1 bash tools/linux_release.sh
  exit 0
fi
flags=()
[[ "$profile" == dev ]] || flags=(--profile "$profile")
# `mcpp build` can transiently fail with "dependency '...': index entry not
# found in local clone" when the cached package index is stale: mcpp refreshes
# the index ON that failure, so a second attempt succeeds.
mcpp build "${flags[@]}" || {
  echo "::warning::mcpp build failed (likely stale index entry); retrying after auto-refresh"
  mcpp build "${flags[@]}"
}
if [[ "$profile" == dev ]]; then
  # luban, the Luban OS app and xdesk beside the xlings the tests run
  # (luban/tests/e2e/test_luban*.cpp; the app's headless tests under SDL's offscreen
  # driver; xdesk as luban-os's desktop).
  mcpp build -p luban-tool
  mcpp build -p luban-os
  mcpp build -p xdesk-app
fi
mcpp test --no-run "${flags[@]}"
# The newest: a restored build state keeps the build directory of an older
# configuration (another mcpp, another toolchain) beside this one's, and the
# first one found was that stale program -- every lane then tested it.
# By the program's name under a bin/ directory: where mcpp places a member's program
# (bin/<member>/, or bin/ for the selected one) is the engine's to decide.
find_bin() { find "$PWD/target" -path "*/bin/*" -name "$1" -type f -perm -111 -printf '%T@ %p\n' | sort -rn | head -1 | cut -d' ' -f2-; }
env_out="${GITHUB_ENV:-/dev/null}"
if [[ "$profile" == dev ]]; then
  luban_os="$(find_bin luban-os)"
  xdesk="$(find_bin xdesk)"
  if [[ ! -x "$luban_os" || ! -x "$xdesk" ]]; then
    echo "::error::the build left no luban-os or xdesk program (found: '${luban_os}' '${xdesk}')" >&2
    find "$PWD/target" -maxdepth 5 -type d -name bin -exec ls {} \; >&2
    exit 1
  fi
  { echo "LUBAN_OS_BIN=$luban_os"; echo "XDESK_BIN=$xdesk"; } >> "$env_out"
  "$xdesk" --probe
fi
