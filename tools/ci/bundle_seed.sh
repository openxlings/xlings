#!/usr/bin/env bash
# The initial home seed carried at the root of xlings' release bundle (design 2026-12-16 §5.1/§5.2):
# `.xlings.json` defaults, the xlings-owned themes, and the bundled index snapshot. The same sources
# the platform single-file templates use, generated once for the bundle.
#
#   tools/ci/bundle_seed.sh <out-dir> <version>
set -euo pipefail

OUT_DIR="${1:?usage: bundle_seed.sh <out-dir> <version>}"
VERSION="${2:?usage: bundle_seed.sh <out-dir> <version>}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

MIRROR="${XLINGS_RELEASE_MIRROR:-GLOBAL}"
if [[ "$MIRROR" == "CN" ]]; then
  RES_SERVER_URL="https://gitcode.com/xlings-res"
  INDEX_REPO_URL="https://gitee.com/sunrisepeak/xim-pkgindex.git"
  REPO_URL="https://gitee.com/sunrisepeak/xlings.git"
else
  RES_SERVER_URL="https://github.com/xlings-res"
  INDEX_REPO_URL="https://github.com/openxlings/xim-pkgindex.git"
  REPO_URL="https://github.com/openxlings/xlings.git"
fi

mkdir -p "$OUT_DIR/config/themes"
if command -v jq &>/dev/null && [[ -f "$ROOT_DIR/config/xlings.json" ]]; then
  jq --arg version "$VERSION" --arg mirror "$MIRROR" \
     --arg res_server "$RES_SERVER_URL" --arg index_repo "$INDEX_REPO_URL" \
     --arg repo "$REPO_URL" \
     '. + {"version":$version,"mirror":$mirror,"activeSubos":"default","subos":{"default":{"dir":""}}}
      | .xim["res-server"] = $res_server
      | .xim["index-repo"] = $index_repo
      | .repo = $repo' \
    "$ROOT_DIR/config/xlings.json" > "$OUT_DIR/.xlings.json"
else
  cat > "$OUT_DIR/.xlings.json" << DOTJSON
{"activeSubos":"default","subos":{"default":{"dir":""}},"version":"$VERSION","need_update":false,"mirror":"$MIRROR","xim":{"mirrors":{"index-repo":{"GLOBAL":"https://github.com/openxlings/xim-pkgindex.git","CN":"https://gitee.com/sunrisepeak/xim-pkgindex.git"},"res-server":{"GLOBAL":"https://github.com/xlings-res","CN":"https://gitcode.com/xlings-res"}},"res-server":"$RES_SERVER_URL","index-repo":"$INDEX_REPO_URL"},"repo":"$REPO_URL"}
DOTJSON
fi

if [[ -d "$ROOT_DIR/config/themes" ]]; then
  cp "$ROOT_DIR/config/themes/"*.json "$OUT_DIR/config/themes/"
else
  echo "[bundle] FAIL: config/themes missing from the source tree" >&2
  exit 1
fi
bash "$ROOT_DIR/tools/package_xim_index.sh" "$OUT_DIR"
# The release package root is a self-contained home to the executable when the install script
# starts `./bin/xlings self install` there without XLINGS_HOME: an empty sub-index marker keeps
# that first index lookup on the bundled snapshot instead of fetching sub-indexes.
mkdir -p "$OUT_DIR/data/xim-index-repos"
printf '{}\n' > "$OUT_DIR/data/xim-index-repos/xim-indexrepos.json"
