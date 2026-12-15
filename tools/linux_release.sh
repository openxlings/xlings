#!/usr/bin/env bash
# Build a bootstrap xlings package for Linux x86_64.
#
# Directory layout:
#   xlings-<ver>-linux-x86_64/
#   ├── .xlings.json
#   ├── data/xim-pkgindex/        # bundled index snapshot
#   └── bin/
#       └── xlings
#
# Remaining runtime directories are created lazily by `xlings self init`.
#
# Output:  build/xlings-<ver>-linux-x86_64.tar.gz
# Usage:   ./tools/linux_release.sh
# Env:     SKIP_NETWORK_VERIFY=1   skip network-dependent tests
#          GIT_CONNECT_TIMEOUT=N   git TCP timeout seconds (default 30)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

VERSION=$(sed -n 's/.*VERSION = "\([^"]*\)".*/\1/p' "$PROJECT_DIR/libxlings/src/core/config.cppm" | head -1)
[[ -z "$VERSION" ]] && VERSION="0.2.0"

# Cross-build aware: derive the package arch from the mcpp target triple, so the
# same script emits xlings-<ver>-linux-{x86_64,aarch64}.tar.gz. The aarch64
# release job sets MCPP_TARGET=aarch64-linux-musl + SKIP_RUN_VERIFY=1 (the cross
# ELF can't execute on the x86_64 builder).
MCPP_TARGET="${MCPP_TARGET:-x86_64-linux-musl}"
ARCH="${MCPP_TARGET%%-*}"   # x86_64 / aarch64
PKG_NAME="xlings-${VERSION}-linux-${ARCH}"
OUT_DIR="$PROJECT_DIR/build/$PKG_NAME"

TEST_DATA=""
VERIFY_HOME=""
cleanup() {
  [[ -n "$TEST_DATA" && -d "$TEST_DATA" ]] && rm -rf "$TEST_DATA"
  [[ -n "$VERIFY_HOME" && -d "$VERIFY_HOME" ]] && rm -rf "$VERIFY_HOME"
  return 0  # never fail the script (TEST_DATA is empty on SKIP_RUN_VERIFY cross builds)
}
trap cleanup EXIT

info()  { echo "[release] $*"; }
fail()  { echo "[release] FAIL: $*" >&2; exit 1; }

cd "$PROJECT_DIR"

# ── 1. Build C++ ─────────────────────────────────────────────────
info "Version: $VERSION  |  Arch: $ARCH"
info "Building C++ binary..."
MCPP_BIN="${MCPP_BIN:-mcpp}"
MCPP_TARGET="${MCPP_TARGET:-x86_64-linux-musl}"
command -v "$MCPP_BIN" >/dev/null 2>&1 || fail "mcpp not found; run xlings install first"

# A release is built from nothing. CI's candidate may start from the last
# round's build instead (XLINGS_RELEASE_REUSE=1, its state settled by content:
# tools/ci/build_state.sh); release.yml never sets it.
reuse=()
if [[ "${XLINGS_RELEASE_REUSE:-}" != 1 ]]; then
  rm -rf "$PROJECT_DIR/target/$MCPP_TARGET"
  reuse=(--no-cache)
fi
# --profile dist: -O3 + link-time strip. mcpp's default profile is dev
# (-O0 -g) -- that default is what shipped 127 MB release binaries; the
# artifact checks below make a silent fallback to dev fail instead.
"$MCPP_BIN" build --profile dist --target "$MCPP_TARGET" --print-fingerprint "${reuse[@]}" 2>&1 || fail "mcpp build failed"

# NEWEST by mtime, not last by fingerprint.
#
# This was `| sort | tail -1`, which orders by the hex fingerprint directory
# name -- so with two builds present it packages whichever hash sorts higher,
# not the one you just built. Measured 2026-08-22 on a tree with
# 98909161fe906353 (08:08) and e4d05cf9f1b951d4 (08:00): it chose the OLDER
# one. CI never sees this because a fresh checkout has exactly one fingerprint,
# and the version string is identical either way, so the obvious check --
# "does the artifact report the right version?" -- passes on the wrong binary.
#
# `ls -t` is what .github/workflows/xlings-ci-linux.yml already uses for the
# same job.
BIN_SRC="$(find "$PROJECT_DIR/target/$MCPP_TARGET" -path '*/bin/xlings' -type f -perm -111 -exec ls -t {} + | head -1)"
[[ -f "$BIN_SRC" ]] || fail "C++ binary not found at $BIN_SRC"

if command -v file &>/dev/null; then
  file "$BIN_SRC" | grep -qi "statically linked" || fail "binary is not statically linked"
elif command -v ldd &>/dev/null; then
  ldd "$BIN_SRC" 2>&1 | grep -Eq "not a dynamic executable|statically linked" || fail "binary is not statically linked"
fi
info "OK: binary is fully static"

# dist-profile gate, checked on the artifact rather than the build command: a
# dev build (-O0 -g) passes every functional check below -- it just unpacks,
# runs, and dispatches shims an order of magnitude slower. "not stripped" is
# rejected explicitly because it contains "stripped" as a substring.
if command -v file &>/dev/null; then
  FILE_OUT="$(file "$BIN_SRC")"
  if echo "$FILE_OUT" | grep -Eqi "not stripped|with debug_info"; then
    fail "binary is not stripped / carries debug_info — release artifact must be dist profile (-O3 + stripped); if you see this, the build profile fell back to dev. file says: $FILE_OUT"
  fi
  if ! echo "$FILE_OUT" | grep -qi "stripped"; then
    fail "binary is not stripped — release artifact must be dist profile (-O3 + stripped); if you see this, the build profile fell back to dev. file says: $FILE_OUT"
  fi
fi
BIN_SIZE="$(wc -c < "$BIN_SRC")"
if (( BIN_SIZE > 80 * 1024 * 1024 )); then
  fail "binary is ${BIN_SIZE} bytes (> 80 MB) — release artifact must be dist profile (-O3 + stripped, expect ~15-30 MB); a dev-profile (-O0 -g) build is ~127 MB. If you see this, the build profile fell back to dev"
fi
info "OK: binary is dist profile (-O3 + stripped)"

# ── 2. Assemble package ─────────────────────────────────────────
info "Assembling $OUT_DIR ..."
rm -rf "$OUT_DIR"

mkdir -p "$OUT_DIR/bin"

cp "$BIN_SRC"         "$OUT_DIR/bin/xlings"

chmod +x "$OUT_DIR/bin/"*

# .xlings.json — release packages default to GLOBAL. Users can switch mirror
# locally after install, and CI also keeps GLOBAL for github.com endpoints.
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
if command -v jq &>/dev/null && [[ -f config/xlings.json ]]; then
  jq --arg version "$VERSION" --arg mirror "$MIRROR" \
     --arg res_server "$RES_SERVER_URL" --arg index_repo "$INDEX_REPO_URL" \
     --arg repo "$REPO_URL" \
     '. + {"version":$version,"mirror":$mirror,"activeSubos":"default","subos":{"default":{"dir":""}}}
      | .xim["res-server"] = $res_server
      | .xim["index-repo"] = $index_repo
      | .repo = $repo' \
    config/xlings.json > "$OUT_DIR/.xlings.json"
else
  cat > "$OUT_DIR/.xlings.json" << DOTJSON
{"activeSubos":"default","subos":{"default":{"dir":""}},"version":"$VERSION","need_update":false,"mirror":"$MIRROR","xim":{"mirrors":{"index-repo":{"GLOBAL":"https://github.com/openxlings/xim-pkgindex.git","CN":"https://gitee.com/sunrisepeak/xim-pkgindex.git"},"res-server":{"GLOBAL":"https://github.com/xlings-res","CN":"https://gitcode.com/xlings-res"}},"res-server":"$RES_SERVER_URL","index-repo":"$INDEX_REPO_URL"},"repo":"$REPO_URL"}
DOTJSON
fi

bash "$PROJECT_DIR/tools/package_xim_index.sh" "$OUT_DIR"

info "Package assembled: $OUT_DIR"

# ── 4. Verification ─────────────────────────────────────────────
info "=== Verification ==="

# 4a. Check bootstrap files exist
for f in bin/xlings; do
  [[ -x "$OUT_DIR/$f" ]] || fail "$f is missing or not executable"
done
info "OK: all binaries present and executable"

# 4b. Check .xlings.json
[[ -f "$OUT_DIR/.xlings.json" ]] || fail ".xlings.json missing"
if command -v jq &>/dev/null; then
  AS=$(jq -r '.activeSubos' "$OUT_DIR/.xlings.json" 2>/dev/null)
  [[ "$AS" == "default" ]] || fail ".xlings.json activeSubos != 'default' (got '$AS')"
fi
info "OK: .xlings.json present and valid"

[[ -d "$OUT_DIR/data/xim-pkgindex/pkgs" ]] || fail "bundled xim-pkgindex missing"
[[ -f "$OUT_DIR/data/xim-pkgindex/pkgs/p/patchelf.lua" ]] || fail "bundled xim-pkgindex missing patchelf"
info "OK: bundled xim-pkgindex snapshot present"

# 4c. Functional tests (bootstrap home detection). Skipped on cross builds —
# the aarch64 ELF can't execute on the x86_64 builder; the user's device runs
# self-init via `xlings self install` (from quick_install.sh) on first use.
if [[ -n "${SKIP_RUN_VERIFY:-}" ]]; then
  info "Skip: functional run tests (SKIP_RUN_VERIFY set — cross build)"
else
info "Testing bootstrap home execution..."
TEST_DATA="$PROJECT_DIR/build/.release_verify_$$"
mkdir -p "$TEST_DATA"

export XLINGS_HOME="$OUT_DIR"
export PATH="$OUT_DIR/bin:$PATH"

set +e
HELP_OUT=$("$OUT_DIR/bin/xlings" -h 2>&1)
HELP_RC=$?
set -e
if [[ $HELP_RC -ne 0 ]]; then
  info "xlings -h returned exit code $HELP_RC"
  info "xlings -h output: $HELP_OUT"
  fail "xlings -h failed with exit code $HELP_RC"
fi
echo "$HELP_OUT" | grep -q "subos" || fail "xlings -h missing 'subos' command"
info "OK: xlings -h shows subos/self commands"

CONFIG_OUT=$("$OUT_DIR/bin/xlings" config 2>&1) || fail "xlings config failed"
echo "$CONFIG_OUT" | grep -q "XLINGS_HOME" || fail "config output missing XLINGS_HOME"
info "OK: xlings config prints correct paths"

# Shipped example themes, copied as DATA.
#
# They used to be C++ raw string literals in
# `libxlings/src/core/xself/theme_resources.cppm`, written to disk by `self init` during
# packaging and read back at runtime -- a round trip through source code for
# content that is a config file at both ends. `default` stays compiled in
# (theme::builtin_default), because "the config directory is empty" must still
# have colours; these two are examples of the format users copy and edit, and
# an example must be a file.
if [[ -d config/themes ]]; then
  mkdir -p "$OUT_DIR/config/themes"
  cp config/themes/*.json "$OUT_DIR/config/themes/"
else
  fail "config/themes missing from the source tree"
fi

INIT_OUT=$("$OUT_DIR/bin/xlings" self init 2>&1) || fail "xlings self init failed"
echo "$INIT_OUT" | grep -q "init ok" || fail "self init output missing success marker"
for d in data/xpkgs data/runtimedir data/xim-index-repos data/local-indexrepo subos/default/bin subos/default/lib subos/default/usr subos/default/generations config/shell; do
  [[ -d "$OUT_DIR/$d" ]] || fail "directory $d missing after self init"
done
[[ -L "$OUT_DIR/subos/current" ]] || fail "subos/current symlink missing after self init"
[[ "$(readlink "$OUT_DIR/subos/current")" == "$OUT_DIR/subos/default" || "$(readlink "$OUT_DIR/subos/current")" == "default" ]] || fail "subos/current does not point to default after self init"
[[ -x "$OUT_DIR/subos/default/bin/xlings" ]] || fail "subos/default/bin/xlings missing after self init"
# Assert the themes are IN the artifact.
#
# There was no check at all while they were generated by `self init`, so
# "the tarball carries the themes" was an assumption nobody tested -- and
# openxlings/xim-pkgindex#672 was filed because a different link in the same
# chain silently dropped them. Now they are a plain copy, and a plain copy is
# exactly the kind of step that fails by producing fewer files rather than an
# error.
for t in mono high-contrast; do
  [[ -f "$OUT_DIR/config/themes/$t.json" ]] \
    || fail "config/themes/$t.json missing from the package"
done
python3 -c "import json,sys; [json.load(open(p)) for p in sys.argv[1:]]" \
  "$OUT_DIR/config/themes/mono.json" "$OUT_DIR/config/themes/high-contrast.json" \
  || fail "a shipped theme is not valid JSON"
info "OK: shipped themes present and parseable"
info "OK: self init materialized bootstrap home"
fi  # end SKIP_RUN_VERIFY gate

export XLINGS_DATA="$OUT_DIR/data"
export XLINGS_SUBOS="$OUT_DIR/subos/current"
export PATH="$OUT_DIR/subos/current/bin:$OUT_DIR/bin:$PATH"

# 4e. Network-dependent tests
if [[ "${SKIP_NETWORK_VERIFY:-}" == "1" ]]; then
  info "Skip: network-dependent tests (SKIP_NETWORK_VERIFY=1)"
else
  export GIT_TERMINAL_PROMPT=0
  export GIT_CONNECT_TIMEOUT="${GIT_CONNECT_TIMEOUT:-30}"

  run_with_timeout() {
    local t="$1"; shift
    if command -v timeout &>/dev/null; then timeout "$t" "$@"; else "$@"; fi
  }

  # Verify against a COPY of the package, never the package itself.
  #
  # These two commands install into whatever home they are pointed at, and
  # they used to be pointed at $OUT_DIR -- the very directory tar'd up on the
  # next screen. A local run therefore shipped an artifact carrying 152 MB of
  # payloads under data/xpkgs, ~170 entries in .xlings.json, and a subos
  # workspace claiming glibc/openssl/d2x as active: the user's first `xlings`
  # would start from someone else's machine state, with payload paths that do
  # not exist for them.
  #
  # Invisible in CI, and for the worst reason: every CI caller sets
  # SKIP_NETWORK_VERIFY=1, so the branch that causes it never runs there. The
  # released tarballs are clean; anyone following this script's own usage line
  # got the polluted one. Found 2026-08-02 when the packaged d2x made
  # E2E-12 skip elfpatch entirely -- it had nothing left to install.
  VERIFY_HOME="$PROJECT_DIR/build/.release_verify_home_$$"
  rm -rf "$VERIFY_HOME"
  cp -r "$OUT_DIR" "$VERIFY_HOME"

  info "Verify: xlings update (timeout 300s)..."
  if ! run_with_timeout 300 bash -c \
    'PATH="$1/subos/current/bin:$1/bin:/usr/local/bin:/usr/bin:/bin" XLINGS_HOME="$1" XLINGS_DATA="$1/data" XLINGS_SUBOS="$1/subos/current" "$1/bin/xlings" update' _ "$VERIFY_HOME"; then
    fail "xlings update failed (network?). Set SKIP_NETWORK_VERIFY=1 to skip."
  fi

  info "Verify: xlings install d2x@0.1.3 -y (timeout 300s)..."
  if ! run_with_timeout 300 bash -c \
    'PATH="$1/subos/current/bin:$1/bin:/usr/local/bin:/usr/bin:/bin" XLINGS_HOME="$1" XLINGS_DATA="$1/data" XLINGS_SUBOS="$1/subos/current" "$1/bin/xlings" install d2x@0.1.3 -y' _ "$VERIFY_HOME"; then
    fail "install d2x@0.1.3 failed. Set SKIP_NETWORK_VERIFY=1 to skip."
  fi
  # The check below reads the home the install actually wrote to. Both this
  # and the per-command XLINGS_DATA above are needed: the exported one still
  # points at $OUT_DIR, and an inherited data dir would put the payloads back
  # into the package no matter which home was named.
  XLINGS_DATA="$VERIFY_HOME/data"

  # The payload store is keyed by `<namespace>-x-<name>`, so d2x from the xim
  # index lands in `xim-x-d2x`. This looked for a bare `d2x` and had been
  # failing since the namespaced layout arrived -- unnoticed because every CI
  # caller sets SKIP_NETWORK_VERIFY=1, so the only check that would have caught
  # it is the one that never ran. Both spellings are accepted: a package from
  # an unnamespaced repo really is stored bare.
  XPKG_D2X=""
  for candidate in "$XLINGS_DATA/xpkgs"/*-x-d2x "$XLINGS_DATA/xpkgs/d2x"; do
    if [[ -d "$candidate" ]] && compgen -G "$candidate/*" > /dev/null 2>&1; then
      XPKG_D2X="$candidate"
      break
    fi
  done
  if [[ -n "$XPKG_D2X" ]]; then
    info "OK: ${XPKG_D2X#"$XLINGS_DATA/"} installed successfully"
  else
    fail "no d2x payload under data/xpkgs after install"
  fi
fi

cleanup
trap - EXIT

# ── 4f. The artifact ships a FRESH home, not this machine's ──────
#
# The gate, not the intention. Every verification above runs commands that
# install things, and the only reason they no longer install them into the
# package is that each was pointed elsewhere by hand -- one future edit away
# from shipping a home full of local payloads again, silently, because a
# 152 MB tarball still unpacks and still runs. This asks the artifact instead
# of trusting the procedure.
info "Verify: the package carries no local state"
if compgen -G "$OUT_DIR/data/xpkgs/*" > /dev/null 2>&1; then
  info "  offending entries:"
  ls -1 "$OUT_DIR/data/xpkgs" | head -10
  fail "data/xpkgs is not empty — a verification step installed into the package"
fi
if command -v python3 &>/dev/null; then
  python3 - "$OUT_DIR" <<'PY' || fail "the package carries registered state (see above)"
import json, sys, pathlib
root = pathlib.Path(sys.argv[1])
bad = []
def count(path, *keys):
    if not path.is_file():
        return
    try:
        data = json.loads(path.read_text())
    except Exception as exc:                     # unreadable is its own defect
        bad.append(f"{path}: unreadable ({exc})")
        return
    for key in keys:
        data = data.get(key, {}) if isinstance(data, dict) else {}
    if data:
        names = ", ".join(list(data)[:5])
        bad.append(f"{path.relative_to(root)}: {len(data)} entr(ies) — {names} …")
count(root / ".xlings.json", "versions")
for ws in (root / "subos").glob("*/.xlings.json"):
    count(ws, "workspace")
for line in bad:
    print(f"[release]   {line}")
sys.exit(1 if bad else 0)
PY
else
  info "  (python3 absent — state check limited to data/xpkgs)"
fi
info "OK: package is a fresh home"

# ── 4g. No index cache: it records this machine's absolute paths ─
#
# `.xlings-index-cache.json` is derived (rebuilt from the index on first
# use) and names every recipe by the absolute path it had HERE
# (/home/runner/work/...). Shipped, `self install` copied it into users'
# homes; where that path exists but is unreadable -- a CI runner, a shared
# machine -- the catalog failed on it (the host matrix found it).
find "$OUT_DIR" -name .xlings-index-cache.json -type f -delete
if [[ -n "$(find "$OUT_DIR" -name .xlings-index-cache.json -print -quit)" ]]; then
  fail "an index cache is still in the package"
fi
info "OK: no index cache in the package"


# ── 4h. Single-file entry: the carried image, snapshot and entry ──
#
# The archive's `bin/xlings` is the native entry with this architecture's ok image, the initial
# home files and the contentless entry in its carried section (design 2026-12-14 E9, N3). It
# bootstraps a cold home on first run and needs no external runner.
info "Building single-file entry (carried ok image, snapshot and entry)..."
python3 "$PROJECT_DIR/tools/ci/build_single_file.py" \
  --project-dir "$PROJECT_DIR" \
  --template "$OUT_DIR" \
  --out "$OUT_DIR/bin/xlings" \
  --arch "$ARCH" \
  --target "${MCPP_TARGET}" \
  --version "$VERSION" || fail "single-file build failed"
[[ -x "$OUT_DIR/bin/xlings" ]] || fail "single-file entry missing after build"
if command -v file &>/dev/null; then
  FINAL_FILE="$(file "$OUT_DIR/bin/xlings")"
  echo "$FINAL_FILE" | grep -Eqi "not stripped|with debug_info" \
    && fail "single-file entry is not stripped: $FINAL_FILE"
  FINAL_SIZE="$(wc -c < "$OUT_DIR/bin/xlings")"
  (( FINAL_SIZE < 90 * 1024 * 1024 )) || fail "single-file entry is ${FINAL_SIZE} bytes (> 90 MB)"
fi
info "OK: single-file entry built (carried image + snapshot + contentless entry)"

if [[ "$(basename "$OUT_DIR/bin/xlings")" == "xlings" && -z "${SKIP_RUN_VERIFY:-}" ]]; then
  info "Verify: single-file first run on a cold home..."
  SF_HOME="$PROJECT_DIR/build/.single_file_verify_$$"
  rm -rf "$SF_HOME"
  mkdir -p "$SF_HOME/data"
  cp "$OUT_DIR/.xlings.json" "$SF_HOME/.xlings.json"
  cp -a "$OUT_DIR/config" "$SF_HOME/config"
  cp -a "$OUT_DIR/data/xim-pkgindex" "$SF_HOME/data/xim-pkgindex"
  [[ -d "$OUT_DIR/data/xim-index-repos" ]] && cp -a "$OUT_DIR/data/xim-index-repos" "$SF_HOME/data/xim-index-repos"
  SF_ARCH="$ARCH"
  [[ "$SF_ARCH" == "arm64" ]] && SF_ARCH=aarch64
  set +e
  SF_OUT="$(env -u XLINGS_DATA -u XLINGS_SUBOS XLINGS_HOME="$SF_HOME" HOME="$SF_HOME-home" "$OUT_DIR/bin/xlings" --version 2>&1)"
  SF_RC=$?
  set -e
  if [[ $SF_RC -ne 0 ]]; then
    echo "$SF_OUT"
    rm -rf "$SF_HOME"
    fail "single-file first run failed"
  fi
  grep -q "^xlings $VERSION" <<<"$SF_OUT" || { echo "$SF_OUT"; rm -rf "$SF_HOME"; fail "single-file first run answered differently"; }
  [[ ! -e "$SF_HOME/.xlings-bootstrap" ]] || { rm -rf "$SF_HOME"; fail "single-file staging directory left behind"; }
  [[ -f "$SF_HOME/data/xpkgs/xim-x-xlings/$VERSION/lib/$SF_ARCH/xlings.oke" ]] \
    || { rm -rf "$SF_HOME"; fail "single-file first run did not install the carried image"; }
  env -u XLINGS_DATA -u XLINGS_SUBOS XLINGS_HOME="$SF_HOME" HOME="$SF_HOME-home" \
    "$SF_HOME/bin/xlings" self doctor >/dev/null 2>&1 \
    || { rm -rf "$SF_HOME"; fail "single-file home failed self doctor"; }
  rm -rf "$SF_HOME"
  info "OK: single-file first run bootstrapped a cold home"
fi

# ── 5. Create archive ───────────────────────────────────────────
info ""
info "All checks passed. Creating release archive..."

ARCHIVE="$PROJECT_DIR/build/${PKG_NAME}.tar.gz"
tar -czf "$ARCHIVE" -C "$PROJECT_DIR/build" "$PKG_NAME"

info ""
info "Done."
info "  Package:  $OUT_DIR"
info "  Archive:  $ARCHIVE"
info ""
info "  Unpack & install:"
info "    tar -xzf ${PKG_NAME}.tar.gz"
info "    cd $PKG_NAME"
info "    ./bin/xlings self install"
info ""
info "  Or use without installing:"
info "    ./bin/xlings self init"
info "    export PATH=\"\$(pwd)/subos/current/bin:\$(pwd)/bin:\$PATH\""
info "    xlings config"
info ""
