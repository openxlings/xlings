#!/usr/bin/env bash
# One script of the release's shell suite, as an mtest program (design 2026-12-11 §16.1, X1).
#
#   bash tests/e2e/run_one.sh <tests/e2e/name_test.sh>
#
# The suite is the TESTS table of run_all.sh: a script whose row says T is given the release
# tarball ($XLINGS_TARBALL, else build/release.tar.gz); a script that is not in the table belongs
# to another job (its ORPHAN_EXEMPT line names it) and exits 77, which mtest records as a skip.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
cd "$ROOT"
script="$(basename "${1:?script}")"
row="$(grep -E "^[[:space:]]*\"E2E-[0-9a-z]+ *\|${script//./\\.}\|" tests/e2e/run_all.sh | head -1)"
if [[ -z "$row" ]]; then
    echo "SKIP: $script is not in the release suite (run_all.sh); another job runs it"
    exit 77
fi
export XLINGS_NON_INTERACTIVE=1
flags="$(echo "$row" | cut -d'|' -f3)"
tarball="${XLINGS_TARBALL:-build/release.tar.gz}"
if [[ "$flags" == *T* ]]; then
    [[ -f "$tarball" ]] || { echo "FATAL: release tarball not found at $tarball (set XLINGS_TARBALL)"; exit 1; }
    tarball="$(cd "$(dirname "$tarball")" && pwd)/$(basename "$tarball")"
    exec bash "tests/e2e/$script" "$tarball"
fi
exec bash "tests/e2e/$script"
