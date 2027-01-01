#!/usr/bin/env bash
# E2E: `xlings self update` ends with the entry starting the version it selected
# (xlings#780). 2026.12.17.1 exited 0 from `self update` with its entry still
# starting 2026.12.17.1: every check read the records, and the records were
# right. The postcondition asks the entry; an entry that starts another version
# fails the update, which names the install script that reinstalls over the
# home. An entry that starts the selected version passes. `self doctor` then
# names that script, not the `use` that left the entry where it is.
#
# Fixture: a local index whose xlings `latest` is the candidate's own release,
# installed as a copy of the candidate. The entry is a door (it carries the
# loader marker, so `use` keeps it in place) that answers `--version` with the
# version a test states and hands every other command to the candidate.

set -euo pipefail

# shellcheck source=./project_test_lib.sh
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

require_fixture_index

RUNTIME_DIR="$ROOT_DIR/tests/e2e/runtime/self_update_entry_postcondition"
HOME_DIR="$RUNTIME_DIR/home"
LOCAL_INDEX_DIR="$RUNTIME_DIR/xim-pkgindex"
FIXTURE_PKG="$LOCAL_INDEX_DIR/pkgs/x/xlings.lua"

cleanup() { rm -rf "$RUNTIME_DIR"; }
trap cleanup EXIT
cleanup

XLINGS_BIN="$(find_xlings_bin)"
RUNNING="$("$XLINGS_BIN" --version | awk '{print $2}')"
[[ -n "$RUNNING" ]] || fail "the candidate states no version"

RUN() {
    xlings_args_ "$@"
    ( cd /tmp && env -i HOME="$HOME" PATH="$HOME_DIR/bin:/usr/bin:/bin" XLINGS_HOME="$HOME_DIR" \
        "$XLINGS_BIN" "${XLINGS_ARGS[@]}" )
}

# The entry: a door of the release `$1`, as `--version` reports it.
entry_door() {
    cat > "$HOME_DIR/bin/xlings" <<EOF
#!/bin/sh
# XLINGS_DOOR_LOADER_V1
[ "\$1" = "--version" ] && { echo "xlings $1"; exit 0; }
[ "\$1" = "__entry-loader" ] && { echo "xlings $RUNNING"; exit 0; }   # an image it starts says its own release
exec "$XLINGS_BIN" "\$@"
EOF
    chmod 0755 "$HOME_DIR/bin/xlings"
}

mkdir -p "$HOME_DIR/bin"
cp -r "$FIXTURE_INDEX_DIR" "$LOCAL_INDEX_DIR"
printf 'xim_indexrepos = {}\n' > "$LOCAL_INDEX_DIR/xim-indexrepos.lua"
rm -f "$LOCAL_INDEX_DIR/.xlings-index-cache.json"
mkdir -p "$(dirname "$FIXTURE_PKG")"
cp "$XLINGS_BIN" "$(dirname "$FIXTURE_PKG")/candidate-xlings"
cat > "$FIXTURE_PKG" <<LUA
package = {
    spec = "1",
    name = "xlings",
    description = "Local fixture for tests/e2e/self_update_entry_postcondition_test.sh",
    authors = {"xlings-ci"},
    licenses = {"MIT"},
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    categories = {"test-fixture"},

    xpm = {
        linux   = { ["latest"] = { ref = "$RUNNING" }, ["$RUNNING"] = {} },
        macosx  = { ["latest"] = { ref = "$RUNNING" }, ["$RUNNING"] = {} },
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

cat > "$HOME_DIR/.xlings.json" <<EOF
{
  "mirror": "GLOBAL",
  "index_repos": [
    { "name": "xim", "url": "$LOCAL_INDEX_DIR" }
  ]
}
EOF

entry_door "$RUNNING"
log "init sandbox"
RUN self init > "$RUNTIME_DIR/init.log" 2>&1 || { cat "$RUNTIME_DIR/init.log"; fail "self init failed"; }
mkdir -p "$HOME_DIR/data/xim-index-repos"
printf '{}\n' > "$HOME_DIR/data/xim-index-repos/xim-indexrepos.json"

# ── An entry that starts the selected version: the update succeeds ──────
log "scenario 1: the entry starts the selected version"
entry_door "$RUNNING"
set +e
out="$(RUN self update 2>&1)"
rc=$?
set -e
[[ "$rc" -eq 0 ]] || { echo "$out"; fail "self update with a current entry: expected 0, got $rc"; }
log "  ok: exit 0"

# ── An entry that still starts an older release: the update fails ───────
log "scenario 2: the entry still starts an older release"
entry_door "2026.12.17.1"
set +e
out="$(RUN self update 2>&1)"
rc=$?
set -e
[[ "$rc" -ne 0 ]] || { echo "$out"; fail "self update left the entry on 2026.12.17.1 and exited 0"; }
echo "$out" | grep -qF "still starts xlings 2026.12.17.1" \
    || { echo "$out"; fail "the failure does not name the version the entry starts"; }
echo "$out" | grep -qF "quick_install" \
    || { echo "$out"; fail "the failure does not name the install script"; }
log "  ok: exit $rc, the entry's version and the install script named"

# ── `self doctor` names the command that places the door, not `use` ────
log "scenario 3: self doctor's remedy for the unmoved entry"
set +e
out="$(RUN self doctor 2>&1)"
set -e
echo "$out" | grep -qF "the selected version's door is not in place" \
    || { echo "$out"; fail "self doctor does not report the unplaced door"; }
echo "$out" | grep -qF "quick_install" \
    || { echo "$out"; fail "self doctor does not name the install script"; }
if echo "$out" | grep -qF "xlings use xlings $RUNNING"; then
    echo "$out"; fail "self doctor names \`xlings use xlings $RUNNING\`, which left the entry where it is"
fi
log "  ok: the install script named, not \`use\`"

# ── A release taken from `openkal`: its record names the platform, the entry the version alone ──────
# The recipe's systems have no row any more (design 2027-01-01 §5.7); the release is that of `xpm.openkal`. Its image lies
# apart from a door, as in the release: `bin/xlings` of a payload is the door a home takes, and the candidate may be one.
log "scenario 4: the release is an image's"
mkdir -p "$LOCAL_INDEX_DIR/pkgs/o"
cat > "$LOCAL_INDEX_DIR/pkgs/o/okrun.lua" <<'LUA'
package = { spec = "1", name = "okrun", description = "starts images", type = "package", archs = {"x86_64", "aarch64"},
  xpm = { linux = { ["0.10.5"] = {} }, macosx = { ["0.10.5"] = {} } } }
import("xim.libxpkg.pkginfo")
function install() os.mkdir(pkginfo.install_dir()) io.writefile(path.join(pkginfo.install_dir(), "okrun"), "") return true end
LUA
python3 - "$FIXTURE_PKG" "$RUNNING" <<'PY'
import re, sys
path, version = sys.argv[1:]
text = open(path).read()
text, n = re.subn(r"        linux   = .*\n        macosx  = .*\n",
                  '        openkal = { deps = { runner = "xim:okrun@>=0.10.0" }, ["latest"] = { ref = "%s" }, ["%s"] = {} },\n' % (version, version), text)
assert n == 1
native = 'xvm.add("xlings", { bindir = path.join(pkginfo.install_dir(), "bin") })'
assert text.count(native) == 1
text = text.replace(native, 'xvm.add("xlings", { file = "bin/xlings.oke", format = "ok" })')
placed = 'path.join(bindir, "xlings"))'
assert text.count(placed) == 1
text = text.replace(placed, 'path.join(bindir, "xlings.oke"))')
open(path, "w").write(text)
PY
rm -f "$LOCAL_INDEX_DIR/.xlings-index-cache.json"
entry_door "$RUNNING"
set +e
out="$(RUN self update 2>&1)"
rc=$?
set -e
[[ "$rc" -eq 0 ]] || { echo "$out"; fail "self update to an image's release: expected 0, got $rc"; }
[[ -d "$HOME_DIR/data/xpkgs/xim-x-xlings/$RUNNING+openkal" ]] || { echo "$out"; fail "the release of openkal was not taken"; }
set +e
out="$(RUN self doctor 2>&1)"
rm_out="$(RUN remove "xim:xlings@$RUNNING" --platform openkal -y 2>&1)"
rm_rc=$?
set -e
if echo "$out" | grep -qF "but this subos has"; then
    echo "$out"; fail "self doctor takes the platform of the record for another version"
fi
[[ "$rm_rc" -ne 0 ]] || { echo "$rm_out"; fail "the release in use was removed"; }
[[ -d "$HOME_DIR/data/xpkgs/xim-x-xlings/$RUNNING+openkal" ]] || { echo "$rm_out"; fail "the release in use is gone"; }
log "  ok: updated, no drift, not removed while in use"

log "PASS: self_update_entry_postcondition_test"
