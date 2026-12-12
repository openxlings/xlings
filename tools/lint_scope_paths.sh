#!/usr/bin/env bash
# Lint: a scope's places are said in one place each.
#
# Where a project declares itself (xlings.toml, or the .xlings.json a person wrote) and where its
# commands write (<project>/.xlings/: the state file, its environments, its data) are
# view::ProjectPlace's, in src/core/view; where a home keeps its environments (<home>/subos/<n>),
# their policy (config/subos), sockets (run/subos) and logs (logs/subos) are
# xlings.subos.home_view's HomeView (design 2026-12-11 §5.2, XT-4). A path to them joined anywhere
# else is a second answer to "where does this scope keep it", which is how one reader followed a
# layout the others had left (#764).
#
# Flagged in xlings' and Luban's code. Not checked: tests, which describe the layout from outside, and
# luban/os/window, which may import only base (luban/DEPENDENCIES.toml) and looks for the fonts a home
# installed as a program outside xlings would.
#   - `"xlings.toml"` joined to a directory, `".xlings"` followed by `"subos"`, `".xlings.json"` or
#     `"data"`, outside src/core/view;
#   - `"subos"` joined to a directory (`/ "subos" /`, or at the end of a path), and `"config"`,
#     `"run"` or `"logs"` followed by `"subos"`, outside home_view.cppm and src/core/view.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

dirs=(src modules base luban/os luban/host luban/kits luban/services)
project='/ "xlings\.toml"|"\.xlings" / "(subos|\.xlings\.json|data)"'
home='/ "subos"( /|;|\)|,|\})|/ "subos/|"(config|run|logs)" / "subos"'
bad=0
while IFS= read -r hit; do
  echo "::error::a project's place joined outside src/core/view (use view::ProjectPlace): $hit"
  bad=$((bad + 1))
done < <(grep -rnE "$project" "${dirs[@]}" --include='*.cpp' --include='*.cppm' 2>/dev/null | grep -v '^src/core/view/' || true)
while IFS= read -r hit; do
  echo "::error::a home environment's place joined outside HomeView (use xlings.subos.home_view): $hit"
  bad=$((bad + 1))
done < <(grep -rnE "$home" "${dirs[@]}" --include='*.cpp' --include='*.cppm' 2>/dev/null \
           | grep -v -e '^modules/subos/src/model/home_view.cppm:' -e '^src/core/view/' -e '^luban/os/window/' || true)

if [ "$bad" -ne 0 ]; then
  echo "lint_scope_paths: $bad finding(s)"
  exit 1
fi
echo "lint_scope_paths: ok"
