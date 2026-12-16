#!/usr/bin/env bash
set -euo pipefail

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/release_test_lib.sh"

ARCHIVE_PATH="${1:-$ROOT_DIR/build/release.tar.gz}"
require_release_archive "$ARCHIVE_PATH"

PKG_DIR="$(extract_release_archive "$ARCHIVE_PATH" release_self_install)"
INSTALL_USER_DIR="$RUNTIME_ROOT/release_self_install_user"
rm -rf "$INSTALL_USER_DIR"
mkdir -p "$INSTALL_USER_DIR"

[[ -f "$PKG_DIR/.xlings.json" ]] || fail "bootstrap config missing in release package"
[[ -x "$PKG_DIR/bin/xlings" ]] || fail "bootstrap binary missing in release package"

HOME="$INSTALL_USER_DIR" \
PATH="$(minimal_system_path)" \
env -u XLINGS_HOME "$PKG_DIR/bin/xlings" self install

INSTALLED_HOME="$INSTALL_USER_DIR/.xlings"
[[ -x "$INSTALLED_HOME/bin/xlings" ]] || fail "installed home missing bin/xlings"
[[ -L "$INSTALLED_HOME/subos/current" ]] || fail "installed home missing subos/current link"
[[ -f "$INSTALLED_HOME/config/shell/xlings-profile.sh" ]] || fail "installed home missing shell profile"

# 0.4.8 collapsed to a single canonical entry point. The xim/xvm/xself/xsubos/
# xinstall shims were removed (see libxlings/src/core/compact/xself.cppm).
[[ -x "$INSTALLED_HOME/subos/default/bin/xlings" ]] || fail "shim xlings missing after self install"
for legacy in xim xvm xsubos xself xinstall; do
  [[ ! -e "$INSTALLED_HOME/subos/default/bin/$legacy" ]] || \
    fail "legacy alias shim '$legacy' should NOT be created (removed in 0.4.8)"
done

INSTALLED_PATH="$INSTALLED_HOME/subos/current/bin:$INSTALLED_HOME/bin:$(minimal_system_path)"
HOME="$INSTALL_USER_DIR" PATH="$INSTALLED_PATH" env -u XLINGS_HOME "$INSTALLED_HOME/bin/xlings" -h >/dev/null
# Verify config command runs successfully (exit code check)
HOME="$INSTALL_USER_DIR" PATH="$INSTALLED_PATH" env -u XLINGS_HOME \
  "$INSTALLED_HOME/bin/xlings" --verbose config >/dev/null 2>&1 \
  || fail "installed home config command failed"

# Payloads are relocated by xlings itself (luban.okelf): no tool is installed beside it.
if [[ "$(uname -s)" == "Linux" ]]; then
  [[ ! -e "$INSTALLED_HOME/data/xpkgs/xim-x-patchelf" ]] || \
    fail "self install put a patchelf in the store: payloads are relocated in process"
fi

# Installing over a home replaces what the release SHIPS and nothing else.
# Step 1 used to delete every top-level entry except data/, subos/ and
# .xlings.json, so whatever a person kept under XLINGS_HOME -- and a subos
# home is only one step away -- went with every upgrade, and `quick_install`
# runs that step without asking. A second install from the same package, with
# nobody at the terminal, must keep all of it.
mkdir -p "$INSTALLED_HOME/my-work" "$INSTALLED_HOME/subos/default/home/u"
echo "keep me" > "$INSTALLED_HOME/my-work/notes.txt"
echo "keep me" > "$INSTALLED_HOME/subos/default/home/u/notes.txt"
HOME="$INSTALL_USER_DIR" \
PATH="$(minimal_system_path)" \
env -u XLINGS_HOME "$PKG_DIR/bin/xlings" self install </dev/null >/dev/null 2>&1 \
  || fail "second self install over an existing home failed"
[[ -f "$INSTALLED_HOME/my-work/notes.txt" ]] \
  || fail "self install deleted a directory the release does not ship (my-work/)"
[[ -f "$INSTALLED_HOME/subos/default/home/u/notes.txt" ]] \
  || fail "self install deleted a subos home"
[[ -x "$INSTALLED_HOME/bin/xlings" ]] || fail "second self install left no bin/xlings"

log "PASS: release self install scenario"
