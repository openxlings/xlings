#!/usr/bin/env bash
# A hook's process layer (design 2026-12-18 D178, xlings#775): `io.popen`, `os.iorun` and
# `os.execute` of a recipe answer through the host's process layer. xim:llvm's recipe lists its bin/
# with io.popen; in an image on Windows the C library's popen starts /bin/sh, which is not there, and
# the install failed. The fixture recipe lists a directory the same way and fails its config() when
# the call answers nil. The same recipe runs in the image of each system in the release candidates
# (tests/e2e/candidate-install/okb-smoke.sh).

set -euo pipefail

# shellcheck source=./project_test_lib.sh
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

RUNTIME_DIR="$ROOT_DIR/tests/e2e/runtime/hook_process_layer"
HOME_DIR="$RUNTIME_DIR/xlings-home"
INDEX_DIR="$RUNTIME_DIR/index"
USER_HOME="$RUNTIME_DIR/user"

cleanup() { rm -rf "$RUNTIME_DIR"; }
trap cleanup EXIT
cleanup

XLINGS_BIN="$(find_xlings_bin)"

mkdir -p "$HOME_DIR/subos/default/bin" "$INDEX_DIR/pkgs/h" "$USER_HOME"
printf 'xim_indexrepos = {}\n' > "$INDEX_DIR/xim-indexrepos.lua"
cp "$ROOT_DIR/tests/e2e/fixtures/hook_process/hookpopen.lua" "$INDEX_DIR/pkgs/h/hookpopen.lua"

cat > "$HOME_DIR/.xlings.json" <<JSON
{
  "version": "0.4.39",
  "activeSubos": "default",
  "mirror": "GLOBAL",
  "subos": {"default": {"dir": ""}},
  "index_repos": [
    {"name": "xim", "url": "$INDEX_DIR"}
  ]
}
JSON

RUN() {
  xlings_args_ "$@"
  ( cd /tmp && env -i \
      HOME="$USER_HOME" \
      USER=xlings-test \
      SHELL=/bin/sh \
      PATH=/usr/bin:/bin \
      NO_COLOR=1 \
      XLINGS_HOME="$HOME_DIR" \
      "$XLINGS_BIN" "${XLINGS_ARGS[@]}" )
}

log "materialize the isolated index"
RUN update >/dev/null 2>&1 || fail "failed to materialize the isolated index"

log "a hook lists a directory through io.popen and runs commands through os.iorun and os.execute"
set +e
install_output="$(RUN install xim:hookpopen@1.0.0 -y 2>&1)"
install_rc=$?
set -e
[[ "$install_rc" -eq 0 ]] \
  || fail "the install failed (exit $install_rc): a hook's io.popen answered nil, or a listing was wrong
$install_output"

RESULT_FILE="$HOME_DIR/data/xpkgs/xim-x-hookpopen/1.0.0/layers.txt"
[[ -f "$RESULT_FILE" ]] || fail "config hook recorded nothing
$install_output"
grep -qx 'popen=alpha,beta' "$RESULT_FILE" || fail "io.popen listed: $(cat "$RESULT_FILE")"
grep -qx 'iorun=iorun-ok' "$RESULT_FILE" || fail "os.iorun answered: $(cat "$RESULT_FILE")"
grep -qx 'execute=true' "$RESULT_FILE" || fail "os.execute answered: $(cat "$RESULT_FILE")"

log "hook process layer: ok"
