#!/usr/bin/env bash
# Build a bootstrap xlings package for macOS arm64.
#
# Directory layout:
#   xlings-<ver>-macosx-arm64/
#   ├── .xlings.json
#   ├── data/xim-pkgindex/        # bundled index snapshot
#   └── bin/
#       └── xlings
#
# Remaining runtime directories are created lazily by `xlings self init`.
#
# Output:  build/xlings-<ver>-macosx-arm64.tar.gz
# Usage:   ./tools/macos_release.sh
# Env:     SKIP_NETWORK_VERIFY=1   skip network-dependent tests

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

VERSION=$(sed -n 's/.*VERSION = "\([^"]*\)".*/\1/p' "$PROJECT_DIR/libxlings/src/core/config.cppm" | head -1)
[[ -z "$VERSION" ]] && VERSION="0.2.0"

ARCH="arm64"
PKG_NAME="xlings-${VERSION}-macosx-${ARCH}"
OUT_DIR="$PROJECT_DIR/build/$PKG_NAME"

TEST_DATA=""
OKB_IMAGE_DIR=""
cleanup() {
  [[ -n "$TEST_DATA" && -d "$TEST_DATA" ]] && rm -rf "$TEST_DATA"
  [[ -n "$OKB_IMAGE_DIR" && -d "$OKB_IMAGE_DIR" ]] && rm -rf "$OKB_IMAGE_DIR"
}
trap cleanup EXIT

info()  { echo "[release] $*"; }
fail()  { echo "[release] FAIL: $*" >&2; exit 1; }

cd "$PROJECT_DIR"

# ── 1. Build C++ ─────────────────────────────────────────────────
info "Version: $VERSION  |  Arch: $ARCH"
info "Building C++ binary..."
MCPP_BIN="${MCPP_BIN:-mcpp}"
command -v "$MCPP_BIN" >/dev/null 2>&1 || fail "mcpp not found; run xlings install first"

# The prebuilt ok image a lane shares lies under target/; keep it across the clean build.
if [[ -n "${XLINGS_SINGLE_FILE_IMAGE:-}" && -f "${XLINGS_SINGLE_FILE_IMAGE}" && "${XLINGS_SINGLE_FILE_IMAGE}" == "$PROJECT_DIR/target/"* ]]; then
  OKB_IMAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/xlings-okb-image.XXXXXX")"
  cp "$XLINGS_SINGLE_FILE_IMAGE" "$OKB_IMAGE_DIR/xlings.oke"
  export XLINGS_SINGLE_FILE_IMAGE="$OKB_IMAGE_DIR/xlings.oke"
fi
rm -rf "$PROJECT_DIR/target"
# --profile dist: -O3 + link-time strip. mcpp's default profile is dev
# (-O0 -g) -- that default is what shipped 127 MB release binaries; the
# artifact checks below make a silent fallback to dev fail instead.
MCPP_ARGS=(build --profile dist --print-fingerprint --no-cache)
if [[ -n "${MCPP_TARGET:-}" ]]; then
  MCPP_ARGS+=(--target "$MCPP_TARGET")
fi
"$MCPP_BIN" "${MCPP_ARGS[@]}" 2>&1 || fail "mcpp build failed"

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
BIN_SRC="$(find "$PROJECT_DIR/target" -path '*/bin/xlings' -type f -perm -111 -exec ls -t {} + | head -1)"
[[ -f "$BIN_SRC" ]] || fail "C++ binary not found at $BIN_SRC"

info "Verifying no LLVM toolchain dependency..."
if otool -L "$BIN_SRC" | grep -q "llvm"; then
    otool -L "$BIN_SRC"
    fail "binary still links against LLVM runtime dylibs"
else
    info "OK: binary has no LLVM runtime dependency"
fi

# macOS min-version support (0.4.50+): when MACOSX_DEPLOYMENT_TARGET is
# set (release CI pins 11.0), assert the binary actually carries that
# floor and is statically linked against LLVM libc++ (no system libc++
# dylib dependency — older macOS lacks LLVM-20-era C++23 symbols).
# See .agents/docs/2026-06-05-macos-min-version-support.md.
if [[ -n "${MACOSX_DEPLOYMENT_TARGET:-}" ]]; then
    info "Verifying LC_BUILD_VERSION minos ${MACOSX_DEPLOYMENT_TARGET} ..."
    if ! otool -l "$BIN_SRC" | grep -A4 LC_BUILD_VERSION | grep -q "minos ${MACOSX_DEPLOYMENT_TARGET}"; then
        otool -l "$BIN_SRC" | grep -A4 LC_BUILD_VERSION
        fail "binary minos does not match MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET}"
    fi
    info "Verifying no system libc++ dylib dependency ..."
    if otool -L "$BIN_SRC" | grep -q "libc++"; then
        otool -L "$BIN_SRC"
        fail "binary still links the system libc++ dylib (static libc++ expected)"
    fi
    info "OK: minos ${MACOSX_DEPLOYMENT_TARGET}, static libc++"
fi

# dist-profile gate, checked on the artifact rather than the build command: a
# dev build (-O0 -g) passes every functional check below -- it just unpacks,
# runs, and dispatches shims an order of magnitude slower.
#
# What CAN be asserted about a macOS binary, learned on CI 2026-10-04 the
# hard way (two failed runs, two wrong predicates):
#
#   * `file(1)` never says stripped/debug_info for Mach-O -- those strings
#     are ELF-only.
#   * A stripped Mach-O does NOT have an empty symbol table: the LC_SYMTAB
#     load command stays, and it MUST keep the undefined (imported) symbols
#     dyld binds against -- measured: 451 imports survive a full strip.
#     So "no LC_SYMTAB" and "nsyms == 0" are both unsatisfiable.
#
# What actually separates dev from dist here is MAGNITUDE: a -O0 -g build
# carries a symbol table entry (plus STABS debug-map entries) per function,
# tens of thousands; a stripped dist build carries only its imports,
# hundreds. Strip unconditionally (strip(1) is on every runner, so the
# artifact's strippedness does not depend on the mcpp version driving the
# build), then assert the residual count is in import territory. The 80 MB
# size cap below is the second, size-based dev detector.
strip "$BIN_SRC"
SYM_COUNT="$(otool -l "$BIN_SRC" | awk '/LC_SYMTAB/{f=1; next} f && /nsyms/{print $2; exit}')"
if [[ -n "$SYM_COUNT" && "$SYM_COUNT" -gt 5000 ]]; then
    fail "binary carries $SYM_COUNT symbols — release artifact must be dist profile (-O3 + stripped; a stripped build keeps only its dyld imports, hundreds); if you see this, the build profile fell back to dev (-O0 -g, tens of thousands of symbols)"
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

cp "$BIN_SRC"          "$OUT_DIR/bin/xlings"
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

for f in bin/xlings; do
  [[ -x "$OUT_DIR/$f" ]] || fail "$f is missing or not executable"
done
info "OK: all binaries present and executable"

OTOOL_OUT="$(otool -L "$OUT_DIR/bin/xlings")"
echo "$OTOOL_OUT" | grep -q "llvm" && fail "packaged bin/xlings still links against LLVM runtime dylibs"
info "OK: packaged bin/xlings has no LLVM runtime dependency"

[[ -f "$OUT_DIR/.xlings.json" ]] || fail ".xlings.json missing"
info "OK: .xlings.json present"

[[ -d "$OUT_DIR/data/xim-pkgindex/pkgs" ]] || fail "bundled xim-pkgindex missing"
[[ -f "$OUT_DIR/data/xim-pkgindex/pkgs/p/patchelf.lua" ]] || fail "bundled xim-pkgindex missing patchelf"
info "OK: bundled xim-pkgindex snapshot present"

TEST_DATA="$PROJECT_DIR/build/.release_verify_$$"
mkdir -p "$TEST_DATA"

export XLINGS_HOME="$OUT_DIR"
export PATH="$OUT_DIR/bin:$PATH"

HELP_OUT=$("$OUT_DIR/bin/xlings" -h 2>&1)
echo "$HELP_OUT" | grep -q "subos" || { echo "[release] xlings -h output: $HELP_OUT"; fail "xlings -h missing 'subos' command"; }
info "OK: xlings -h shows subos/self commands"

CONFIG_OUT=$("$OUT_DIR/bin/xlings" config 2>&1)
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
echo "$INIT_OUT" | grep -q "the home is ready" || fail "self init output missing success marker"
for d in data/xpkgs data/runtimedir data/xim-index-repos data/local-indexrepo subos/default/bin subos/default/lib subos/default/usr subos/default/generations config/shell; do
  [[ -d "$OUT_DIR/$d" ]] || fail "directory $d missing after self init"
done
[[ -L "$OUT_DIR/subos/current" ]] || fail "subos/current symlink missing after self init"
[[ -x "$OUT_DIR/subos/default/bin/xlings" ]] || fail "subos/default/bin/xlings missing after self init"
[[ -L "$OUT_DIR/subos/default/bin/xlings" ]] || fail "subos/default/bin/xlings should be a symlink on macOS"
info "OK: self init materialized bootstrap home"
# Assert the themes are IN the artifact.
#
# There was no check at all while they were generated by `self init`, so
# "the tarball carries the themes" was an assumption nobody tested -- and
# openxlings/xim-pkgindex#672 was filed because a different link in the same
# chain silently dropped them. Now they are a plain copy, and a plain copy is
# exactly the kind of step that fails by producing fewer files rather than an
# error.
for t in mono high-contrast indigo; do
  [[ -f "$OUT_DIR/config/themes/$t.json" ]] \
    || fail "config/themes/$t.json missing from the package"
done
python3 -c "import json,sys; [json.load(open(p)) for p in sys.argv[1:]]" \
  "$OUT_DIR/config/themes/mono.json" "$OUT_DIR/config/themes/high-contrast.json" "$OUT_DIR/config/themes/indigo.json" \
  || fail "a shipped theme is not valid JSON"
info "OK: shipped themes present and parseable"

export XLINGS_DATA="$OUT_DIR/data"
export XLINGS_SUBOS="$OUT_DIR/subos/current"
export PATH="$OUT_DIR/subos/current/bin:$OUT_DIR/bin:$PATH"

SHIM_HELP_OUT=$("$OUT_DIR/subos/current/bin/xlings" -h 2>&1) || fail "subos/current/bin/xlings -h failed"
echo "$SHIM_HELP_OUT" | grep -q "subos" || fail "shim xlings help output missing subos command"
info "OK: symlink shim dispatch works with bundled runtime"

if [[ "${SKIP_NETWORK_VERIFY:-}" == "1" ]]; then
  info "Skip: network-dependent tests (SKIP_NETWORK_VERIFY=1)"
else
  export GIT_TERMINAL_PROMPT=0
  export GIT_CONNECT_TIMEOUT="${GIT_CONNECT_TIMEOUT:-30}"

  run_with_timeout() {
    local t="$1"; shift
    if command -v timeout &>/dev/null; then timeout "$t" "$@"; else "$@"; fi
  }

  info "Verify: xlings update (timeout 300s)..."
  if ! run_with_timeout 300 bash -c \
    'PATH="$1/subos/current/bin:$1/bin:/usr/local/bin:/usr/bin:/bin" "$1/bin/xlings" update' _ "$OUT_DIR"; then
    fail "xlings update failed (network?). Set SKIP_NETWORK_VERIFY=1 to skip."
  fi

  info "Verify: xlings install d2x -y (timeout 300s)..."
  if ! run_with_timeout 300 bash -c \
    'PATH="$1/subos/current/bin:$1/bin:/usr/local/bin:/usr/bin:/bin" "$1/bin/xlings" install d2x -y' _ "$OUT_DIR"; then
    fail "install d2x failed. Set SKIP_NETWORK_VERIFY=1 to skip."
  fi

  XPKG_D2X="$XLINGS_DATA/xpkgs/d2x"
  if [[ -d "$XPKG_D2X" ]] && compgen -G "$XPKG_D2X/*" > /dev/null 2>&1; then
    info "OK: data/xpkgs/d2x installed successfully"
  else
    fail "data/xpkgs/d2x not found after install"
  fi
fi

[[ -n "$TEST_DATA" && -d "$TEST_DATA" ]] && rm -rf "$TEST_DATA"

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
  --target "${MCPP_TARGET:-}" \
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
  SF_WORK="$PROJECT_DIR/build/.single_file_verify_$$"
  SF_HOME="$SF_WORK/home/.xlings"
  rm -rf "$SF_WORK"
  mkdir -p "$SF_WORK/home"
  SF_ARCH="$ARCH"
  [[ "$SF_ARCH" == "arm64" ]] && SF_ARCH=aarch64
  mkdir -p "$SF_WORK/bin"
  cp "$OUT_DIR/bin/xlings" "$SF_WORK/bin/xlings"
  chmod +x "$SF_WORK/bin/xlings"
  set +e
  SF_OUT="$(env -u XLINGS_HOME -u XLINGS_DATA -u XLINGS_SUBOS -u XLINGS_ACTIVE_SUBOS HOME="$SF_WORK/home" "$SF_WORK/bin/xlings" --version 2>&1)"
  SF_RC=$?
  set -e
  if [[ $SF_RC -ne 0 ]]; then
    echo "$SF_OUT"
    rm -rf "$SF_WORK"
    fail "single-file first run failed"
  fi
  grep -q "^xlings $VERSION" <<<"$SF_OUT" || { echo "$SF_OUT"; rm -rf "$SF_WORK"; fail "single-file first run answered differently"; }
  [[ ! -e "$SF_HOME/.xlings-bootstrap" ]] || { rm -rf "$SF_WORK"; fail "single-file staging directory left behind"; }
  [[ -f "$SF_HOME/data/xpkgs/xim-x-xlings/$VERSION/lib/$SF_ARCH/xlings.oke" ]] \
    || { rm -rf "$SF_WORK"; fail "single-file first run did not install the carried image in the default home"; }
  env -u XLINGS_HOME -u XLINGS_DATA -u XLINGS_SUBOS -u XLINGS_ACTIVE_SUBOS HOME="$SF_WORK/home" \
    "$SF_HOME/bin/xlings" self doctor >/dev/null 2>&1 \
    || { rm -rf "$SF_WORK"; fail "single-file home failed self doctor"; }
  rm -rf "$SF_WORK"
  info "OK: single-file first run bootstrapped a cold default home"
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
