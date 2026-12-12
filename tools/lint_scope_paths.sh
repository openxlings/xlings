#!/usr/bin/env bash
# Lint: a project's places are said in one module.
#
# Where a project declares itself (xlings.toml, or the .xlings.json a person wrote) and where its
# commands write (<project>/.xlings/: the state file, its environments, its data) are
# view::ProjectPlace's, in src/core/view (design 2026-12-11 §5.2). A path to them joined anywhere
# else is a second answer to "where does this project keep it", which is how one reader followed a
# layout the others had left (#764).
#
# Flagged outside src/core/view: `"xlings.toml"` joined to a directory, and `".xlings"` followed by
# `"subos"`, `".xlings.json"` or `"data"`.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

pattern='/ "xlings\.toml"|"\.xlings" / "(subos|\.xlings\.json|data)"'
bad=0
while IFS= read -r hit; do
  echo "::error::a project's place joined outside src/core/view (use view::ProjectPlace): $hit"
  bad=$((bad + 1))
done < <(grep -rnE "$pattern" src modules base luban --include='*.cpp' --include='*.cppm' | grep -v '^src/core/view/' || true)

if [ "$bad" -ne 0 ]; then
  echo "lint_scope_paths: $bad finding(s)"
  exit 1
fi
echo "lint_scope_paths: ok"
