#!/usr/bin/env bash
# T0 (design 2026-12-11 §25.2, §26.3): export a part of a repository with its history.
#
#   tools/split/export.sh <part> <source-repo> <rev> [<push-url> <branch>]
#
# <part> names tools/split/<part>.paths (git filter-repo --paths-from-file syntax).
# The source is cloned at <rev> into a scratch directory and only that history is
# rewritten, so the same <rev> always gives the same exported commit (it prints it).
# With <push-url> and <branch> the result is pushed there; credentials come from the
# environment's git credential helper, never from the URL.
#
# Needs git-filter-repo (`xlings install git-filter-repo`).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
part="${1:?part}"; src="${2:?source repository}"; rev="${3:?revision}"
push_url="${4:-}"; branch="${5:-}"
paths="$here/$part.paths"
[[ -f "$paths" ]] || { echo "export: no $paths" >&2; exit 2; }
command -v git-filter-repo >/dev/null 2>&1 || git filter-repo --version >/dev/null 2>&1 \
  || { echo "export: git-filter-repo is missing; run: xlings install git-filter-repo" >&2; exit 2; }

work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
git clone --quiet --no-local --no-checkout "$src" "$work/repo"
cd "$work/repo"
commit="$(git rev-parse --verify "$rev^{commit}")"
git update-ref refs/heads/export "$commit"
# Only the exported branch is rewritten; every other ref is dropped first so the
# result depends on <rev> alone.
git for-each-ref --format='%(refname)' | grep -v '^refs/heads/export$' | xargs -r -n1 git update-ref -d
git filter-repo --quiet --force --refs refs/heads/export --paths-from-file <(grep -v '^#' "$paths")
out="$(git rev-parse refs/heads/export)"
echo "export: $part from $commit -> $out ($(git rev-list --count "$out") commits)"
if [[ -n "$push_url" ]]; then
  [[ -n "$branch" ]] || { echo "export: a push needs a branch" >&2; exit 2; }
  git push --quiet "$push_url" "refs/heads/export:refs/heads/$branch"
  echo "export: pushed to $push_url $branch"
fi
