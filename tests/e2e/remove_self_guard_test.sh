#!/usr/bin/env bash
# E2E: `xlings remove xim:xlings@<v>` refuses the version that backs the
# running image (xlings#780): this process's release, or the version the
# home's entry starts. Removing it deletes the client's image, and every
# command after it ends with "no xlings image found". The refusal does not
# depend on how many versions are installed, nor on a version record: a home
# a bundle installed holds the running release's payload without one.
#
# Removing a version that is neither keeps working, and the entry stays.
#
# Fixture: local registrations of the candidate binary at 1.0.0 and 2.0.0,
# and the candidate's own release as an unrecorded payload (a bundle home).
# Commands use XLINGS_BIN throughout.

set -euo pipefail

# shellcheck source=./project_test_lib.sh
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

require_fixture_index

RUNTIME_DIR="$ROOT_DIR/tests/e2e/runtime/remove_self_guard"
HOME_DIR="$RUNTIME_DIR/home"
LOCAL_INDEX_DIR="$RUNTIME_DIR/xim-pkgindex"
FIXTURE_PKG="$LOCAL_INDEX_DIR/pkgs/x/xlings.lua"

cleanup() { rm -rf "$RUNTIME_DIR"; }
trap cleanup EXIT
cleanup

XLINGS_BIN="$(find_xlings_bin)"

RUN() {
    xlings_args_ "$@"
    ( cd /tmp && env -i HOME="$HOME" PATH=/usr/bin:/bin XLINGS_HOME="$HOME_DIR" "$XLINGS_BIN" "${XLINGS_ARGS[@]}" )
}

# RUN_RC: like RUN but captures both stdout/stderr and exit code without
# letting `set -e` abort the script. Returns the exit code via $? from a
# tail call so callers can stash it.
RUN_RC() {
    local out
    set +e
    out="$(RUN "$@" 2>&1)"
    local rc=$?
    set -e
    printf '%s' "$out"
    return "$rc"
}

xlings_versions() {
    python3 - "$HOME_DIR" <<'PY'
import json, sys, pathlib
home = sys.argv[1]
data = json.loads(pathlib.Path(home, ".xlings.json").read_text())
vers = sorted((data.get("versions") or {}).get("xlings", {}).get("versions", {}))
print(",".join(vers))
PY
}

xlings_active() {
    python3 - "$HOME_DIR" <<'PY'
import json, sys, pathlib
home = sys.argv[1]
ws = json.loads(pathlib.Path(home, "subos/default/.xlings.json").read_text())
entry = (ws.get("workspace") or {}).get("xlings")
# 0.4.19+: workspace value is {active, installed[]} object form. Pre-0.4.19
# files (or the absent-entry case) still give a plain string / None.
if isinstance(entry, dict):
    print(entry.get("active", "<none>"))
elif isinstance(entry, str):
    print(entry)
else:
    print("<none>")
PY
}

mkdir -p "$HOME_DIR"

# Private copy of the shared fixture index, neutralise sub-index repos.
cp -r "$FIXTURE_INDEX_DIR" "$LOCAL_INDEX_DIR"
printf 'xim_indexrepos = {}\n' > "$LOCAL_INDEX_DIR/xim-indexrepos.lua"
rm -f "$LOCAL_INDEX_DIR/.xlings-index-cache.json"
mkdir -p "$(dirname "$FIXTURE_PKG")"

# Override the recipe with a local candidate copy and no downloads.
cp "$XLINGS_BIN" "$(dirname "$FIXTURE_PKG")/candidate-xlings"
cat > "$FIXTURE_PKG" <<'LUA'
package = {
    spec = "1",
    name = "xlings",
    description = "Local fixture for tests/e2e/remove_self_guard_test.sh",
    authors = {"xlings-ci"},
    licenses = {"MIT"},
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    categories = {"test-fixture"},

    xpm = {
        linux   = { ["1.0.0"] = {}, ["2.0.0"] = {}, ["@RUNNING@"] = {} },
        macosx  = { ["1.0.0"] = {}, ["2.0.0"] = {}, ["@RUNNING@"] = {} },
        windows = { ["1.0.0"] = {}, ["2.0.0"] = {}, ["@RUNNING@"] = {} },
    },
}

import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
import("xim.libxpkg.system")

function install()
    local bindir = path.join(pkginfo.install_dir(), "bin")
    os.tryrm(pkginfo.install_dir())
    os.mkdir(bindir)
    os.cp(path.join(system.xpkgdir(), "candidate-xlings"), path.join(bindir, "xlings"))
    return true
end

function config()
    xvm.add("xlings", { bindir = path.join(pkginfo.install_dir(), "bin") })
    return true
end

function uninstall()
    xvm.remove("xlings")
    return true
end
LUA

RUNNING="$("$XLINGS_BIN" --version | awk '{print $2}')"
[[ -n "$RUNNING" ]] || fail "the candidate states no version"
sed -i.bak "s/@RUNNING@/$RUNNING/g" "$FIXTURE_PKG" && rm -f "$FIXTURE_PKG.bak"

# Seed XLINGS_HOME pointing at our private (neutralised) index.
mkdir -p "$HOME_DIR/subos/default/bin" "$HOME_DIR/bin"
cp "$XLINGS_BIN" "$HOME_DIR/bin/xlings"
cat > "$HOME_DIR/.xlings.json" <<EOF
{
  "mirror": "GLOBAL",
  "index_repos": [
    { "name": "xim", "url": "$LOCAL_INDEX_DIR" }
  ]
}
EOF

log "init sandbox"
RUN self init >/dev/null 2>&1 || fail "self init failed"
mkdir -p "$HOME_DIR/data/xim-index-repos"
printf '{}\n' > "$HOME_DIR/data/xim-index-repos/xim-indexrepos.json"

expect_refused() {   # <target> <what the refusal names>
    local out rc
    set +e
    out="$(RUN remove "$1" -y 2>&1)"
    rc=$?
    set -e
    [[ "$rc" -eq 2 ]] || { echo "$out"; fail "remove $1: expected exit code 2, got $rc"; }
    echo "$out" | grep -qF "$2" || { echo "$out"; fail "remove $1: the refusal does not say '$2'"; }
    echo "$out" | grep -qF "xlings use xlings <version>" \
        || { echo "$out"; fail "remove $1: the refusal does not name 'xlings use xlings <version>'"; }
    echo "$out" | grep -qF "self uninstall" \
        || { echo "$out"; fail "remove $1: the refusal does not name 'xlings self uninstall'"; }
}

# ── Scenario 1: the only version, which the entry starts, is refused ────
log "scenario 1: the version the entry starts is refused"
RUN install "xim:xlings@1.0.0" -y > "$RUNTIME_DIR/install.log" 2>&1 \
    || { cat "$RUNTIME_DIR/install.log"; fail "install xim:xlings@1.0.0 failed"; }
RUN use xlings 1.0.0 >/dev/null 2>&1 || fail "use xlings 1.0.0 failed"
[[ "$(xlings_versions)" == "1.0.0" ]] \
    || fail "post-install: expected versions=1.0.0, got '$(xlings_versions)'"

expect_refused "xim:xlings@1.0.0" "is the version the home's entry starts"
[[ "$(xlings_versions)" == "1.0.0" ]] \
    || fail "a refused remove must not change the version records; got '$(xlings_versions)'"
log "  ok: refused with rc=2, version records intact"

# ── Scenario 2: the running release, without a record, is refused ──────
log "scenario 2: the running release in a bundle home is refused"
BUNDLED="$HOME_DIR/data/xpkgs/xim-x-xlings/$RUNNING"
mkdir -p "$BUNDLED/bin"
cp "$XLINGS_BIN" "$BUNDLED/bin/xlings"
[[ "$(xlings_versions)" == "1.0.0" ]] || fail "the bundled release must have no record"

expect_refused "xim:xlings@$RUNNING" "is the running xlings"
[[ -x "$BUNDLED/bin/xlings" ]] || fail "the running release's payload was removed"
RUN --version >/dev/null 2>&1 || fail "xlings --version fails after the refused remove"
log "  ok: refused with rc=2, the payload stays and the client runs"

# ── Scenario 3: a version that is neither is removed ────────────────────
log "scenario 3: a version neither running nor started by the entry is removed"
RUN install "xim:xlings@2.0.0" -y > "$RUNTIME_DIR/install.log" 2>&1 \
    || { cat "$RUNTIME_DIR/install.log"; fail "install xim:xlings@2.0.0 failed"; }
RUN use xlings 2.0.0 >/dev/null 2>&1 || fail "use xlings 2.0.0 failed"
[[ "$(xlings_versions)" == "1.0.0,2.0.0" ]] \
    || fail "post-install: expected versions=1.0.0,2.0.0, got '$(xlings_versions)'"
[[ "$(xlings_active)" == "2.0.0" ]] \
    || fail "post-install: expected active=2.0.0, got '$(xlings_active)'"

RUN remove "xim:xlings@1.0.0" -y > "$RUNTIME_DIR/remove.log" 2>&1 \
    || { cat "$RUNTIME_DIR/remove.log"; fail "remove of the version the entry does not start failed"; }
[[ "$(xlings_versions)" == "2.0.0" ]] \
    || fail "after removing 1.0.0: expected versions=2.0.0, got '$(xlings_versions)'"
[[ "$(xlings_active)" == "2.0.0" ]] \
    || fail "after removing 1.0.0: expected active=2.0.0, got '$(xlings_active)'"
log "  ok: removed, the entry still starts 2.0.0"

# ── Scenario 4: the entry's version stays refused with others installed ─
log "scenario 4: the entry's version is refused while another is installed"
RUN install "xim:xlings@1.0.0" -y > "$RUNTIME_DIR/install.log" 2>&1 \
    || { cat "$RUNTIME_DIR/install.log"; fail "reinstall xim:xlings@1.0.0 failed"; }
RUN use xlings 2.0.0 >/dev/null 2>&1 || fail "use xlings 2.0.0 failed"
expect_refused "xim:xlings@2.0.0" "is the version the home's entry starts"
[[ "$(xlings_versions)" == "1.0.0,2.0.0" ]] \
    || fail "a refused remove must not change the version records; got '$(xlings_versions)'"
log "  ok: refused while 1.0.0 is installed too"

log "PASS: remove_self_guard_test"
