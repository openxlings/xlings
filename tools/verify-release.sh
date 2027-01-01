#!/usr/bin/env bash
# Post-release verification for xlings <version>.
#
# Every release job in this repo can go green having changed nothing, so each
# check below reads the ARTIFACT rather than the job status:
#
#   * a job status is a claim about work; the release is the work
#   * `gh release view` (GraphQL) and `gh api .../releases` (REST) have
#     disagreed for minutes at a time -- REST is the one to trust
#   * a gitcode asset answers 401 to HEAD and 206 to a ranged GET even when
#     truncated, so presence is proved by downloading and hashing
#   * the index is bumped by a PR (`tools/bump_index.py`), so `latest` is
#     read directly, on main, in ALL THREE platform tables
#
# Usage: verify_release.sh 2026.8.17.1
set -uo pipefail
V="${1:?usage: verify_release.sh <version>}"
FAIL=0
note() { printf '\n=== %s ===\n' "$*"; }
bad()  { printf '  ✗ %s\n' "$*"; FAIL=1; }
ok()   { printf '  ✓ %s\n' "$*"; }

# The release forms (design 2026-12-17 D159): the cross-platform bundle and the raw ok package,
# and the source archive, each with its sidecar; the script names every required asset instead of
# counting only.
note "1. GitHub release assets (bundle, raw okb, source + 3 sha256 sidecars)"
ASSETS=$(gh api "repos/openxlings/xlings/releases" --jq \
  ".[] | select(.tag_name==\"v$V\") | .assets[].name" 2>/dev/null | sort)
N=$(printf '%s\n' "$ASSETS" | grep -c . )
printf '%s\n' "$ASSETS" | sed 's/^/    /'
EXPECTED="xlings-$V-openkal-bundle.tar.gz xlings-$V.okb xlings-$V.tar.gz"
for a in $EXPECTED; do
  for sidecar in "$a" "$a.sha256"; do
    if printf '%s\n' "$ASSETS" | grep -qx "$sidecar"; then :; else bad "missing release asset: $sidecar"; fi
  done
done
[ "$N" -eq 6 ] && ok "6 assets" || bad "expected 6 assets, got $N"

note "2. sha256 computed here, vs the published sidecar"
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
for a in $(printf '%s\n' "$ASSETS" | grep -v '\.sha256$'); do
  url="https://github.com/openxlings/xlings/releases/download/v$V/$a"
  curl -fsSL "$url" -o "$TMP/$a" || { bad "download failed: $a"; continue; }
  mine=$(sha256sum "$TMP/$a" | cut -d' ' -f1)
  theirs=$(curl -fsSL "$url.sha256" 2>/dev/null | tr -d ' \n' | cut -d' ' -f1)
  theirs=${theirs%%[!0-9a-f]*}
  if [ "$mine" = "$theirs" ]; then ok "$a  $mine"
  else bad "$a  computed=$mine sidecar=$theirs"; fi
done

# The okb is the images every system starts: a recipe with a table of them has the release there alone, and the systems
# inherit it; one without has it in the table of each system.
note "3. index 'latest' on xim-pkgindex main"
REC=$(gh api "repos/openxlings/xim-pkgindex/contents/pkgs/x/xlings.lua?ref=main" \
        --jq '.content' 2>/dev/null | base64 -d 2>/dev/null)
if [ -z "$REC" ]; then bad "could not read pkgs/x/xlings.lua"; else
  plats="linux macosx windows"
  grep -qE '^        openkal = \{' <<<"$REC" && plats=openkal   # no pipe: it would end at the match, and `pipefail` reads that as none
  for plat in $plats; do
    line=$(printf '%s' "$REC" | awk -v p="$plat" '
      $0 ~ "^[[:space:]]*"p"[[:space:]]*=" {inb=1}
      inb && /\["latest"\][[:space:]]*=/ {print; exit}')
    if printf '%s' "$line" | grep -q "$V"; then ok "$plat latest -> $V"
    else bad "$plat latest does not name $V: ${line:-<not found>}"; fi
    url=$(printf '%s' "$REC" | awk -v p="$plat" -v v="$V" '
      $0 ~ "^[[:space:]]*"p"[[:space:]]*=" {inp=1}
      inp && $0 ~ ("\\[\"" v "\"\\][[:space:]]*=") {iny=1}
      iny && /\$\{name\}-\$\{version\}\.okb/ {print; exit}')
    if [ -n "$url" ]; then ok "$plat entry $V is okb-only"
    else bad "$plat entry $V has no .okb URL template"; fi
  done
fi
OPEN=$(gh pr list -R openxlings/xim-pkgindex --state open --json number,title \
        --jq '.[] | "#\(.number) \(.title)"' 2>/dev/null)
[ -n "$OPEN" ] && printf '  open index PRs (a bump is live once merged):\n%s\n' \
  "$(printf '%s\n' "$OPEN" | sed 's/^/    /')"

# The assets tools/mirror_res.sh mirrors: what an xlings or an install script downloads. The source
# archive is not among them: the AUR package that builds from it takes it from GitHub.
note "4. CN mirror — full download and hash, not HEAD"
for a in "xlings-$V-openkal-bundle.tar.gz" "xlings-$V.okb"; do
  url="https://gitcode.com/xlings-res/xlings/releases/download/$V/$a"
  if curl -fsSL "$url" -o "$TMP/cn-$a" 2>/dev/null; then
    cn=$(sha256sum "$TMP/cn-$a" | cut -d' ' -f1)
    gh_=$(sha256sum "$TMP/$a" 2>/dev/null | cut -d' ' -f1)
    if [ "$cn" = "$gh_" ]; then ok "CN $a matches GitHub byte for byte"
    else bad "CN $a differs (cn=$cn github=$gh_)"; fi
  else bad "CN $a not downloadable"; fi
done

note "RESULT"
[ "$FAIL" -eq 0 ] && echo "  all checks passed" || echo "  SOME CHECKS FAILED"
exit "$FAIL"
