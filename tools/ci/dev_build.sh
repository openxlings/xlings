#!/usr/bin/env bash
# The development build the Linux test lanes run on, one profile:
#
#   dev_build.sh dev      xlings and the test programs
#   dev_build.sh asan     xlings and the test programs instrumented (mcpp.toml [profile.asan])
#   dev_build.sh release  the release candidate (tools/linux_release.sh, from the
#                         state it starts with)
#
# The test programs (mcpp test --no-run: one per directory, X1) are part of the
# state, so a lane only runs them. Luban OS, its desktop and its devices are built and tested in
# their own repositories (luban-os/*, design 2026-12-11 supplement three).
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
mcpp test --no-run "${flags[@]}"
