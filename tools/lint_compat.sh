#!/usr/bin/env bash
# Compatibility code is found in one place and removed in one step (design 2026-12-14, E15).
#
#   * a `COMPAT(<since> -> drop in <version>)` or `COMPAT(<since> -> permanent ...)` marker says
#     when the code began and when it ends; a marker of any other shape is a finding;
#   * the code of a compatibility shim lives under a `compat/` directory (libxlings/src/compat,
#     modules/<m>/src/compat, apps/<a>/src/compat), in a namespace named for the version it dates from;
#   * every file under a compat directory carries at least one marker.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
fail=0

shape='COMPAT\([^)]*(->|→)[[:space:]]*(drop in [^)]+|permanent[^)]*)\)'
while IFS= read -r hit; do
  line=${hit#*:}; line=${line#*:}
  grep -Eq "$shape" <<<"$line" || { echo "compat marker without a start and an end: $hit"; fail=1; }
done < <(git grep -n 'COMPAT(' -- 'src' 'modules' 'apps' 'tools' ':!tools/lint_compat.sh' || true)

while IFS= read -r dir; do
  while IFS= read -r file; do
    grep -Eq "$shape" "$file" || { echo "no compat marker in $file"; fail=1; }
  done < <(git ls-files "$dir" | grep -E '\.(cpp|cppm)$' || true)
done < <(git ls-files -- 'libxlings/src/compat' 'modules/*/src/compat' 'apps/*/src/compat' | xargs -r -n1 dirname | sort -u)

if git ls-files | grep -qE '(^|/)compact(/|\.cppm)'; then
  echo "a 'compact' path: compatibility code is under compat/"; fail=1
fi
[ $fail -eq 0 ] && echo "compat: ok"
exit $fail
