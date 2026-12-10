#!/usr/bin/env bash
# E0 (design 2026-12-11 §25.2): pin the three reported phenomena on the code as it is,
# before any structure changes. Each group prints what it observes and a verdict:
#   reproduced      the reported behaviour happens here
#   not reproduced  it does not; the observation says what happened instead
# The script exits 0 either way; it is a probe, not a test. After X1 each group becomes
# an mtest case that asserts the designed behaviour (SCOPE-BASE, SCOPE-TXN-POSTCONDITION,
# SCOPE-FOREIGN-RECORD, CLI-SHORT-CLUSTER).
#
#   G764  a project naming "subos": "develop" installs into a project-local tree that
#         the home environment `develop` never sees; doctor says all is consistent
#   G765  a project whose record points into another home: `use <v>` and
#         `install <v> -u` exit 0 without making <v> active in the project
#   GLAV  `xlings list -av` reads -av as a filter word and exits 0
#
# Usage: bash tests/e0/e0_probe.sh [G764|G765|GLAV ...]   (XLINGS_BIN to pick a build)
set -uo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=../e2e/project_test_lib.sh
source "$ROOT_DIR/tests/e2e/project_test_lib.sh"
set +e

XLINGS_BIN="$(find_xlings_bin)"
WORK="$(runtime_home_dir e0-probe)"
rm -rf "$WORK"; mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

say()     { printf '[E0] %s\n' "$*"; }
verdict() { printf '[E0] %s: %s\n' "$1" "$2"; RESULTS+=("$1: $2"); }
RESULTS=()

# A local index with one tool in three versions; each version's program prints it.
INDEX="$WORK/index"
mkdir -p "$INDEX/pkgs/e"
printf 'xim_indexrepos = {}\n' > "$INDEX/xim-indexrepos.lua"
cat > "$INDEX/pkgs/e/e0-tool.lua" <<'LUA'
package = {
    spec = "1", name = "e0-tool", description = "E0 probe fixture",
    authors = {"xlings-ci"}, licenses = {"MIT"}, type = "package",
    archs = {"x86_64", "arm64"}, status = "stable", categories = {"test-fixture"},
    programs = {"e0-tool"},
    xpm = {
        linux  = { ["1.0.0"] = {}, ["1.5.0"] = {}, ["2.0.0"] = {} },
        macosx = { ["1.0.0"] = {}, ["1.5.0"] = {}, ["2.0.0"] = {} },
    },
}
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install()
    local bindir = path.join(pkginfo.install_dir(), "bin")
    os.tryrm(pkginfo.install_dir())
    os.mkdir(bindir)
    io.writefile(path.join(bindir, "e0-tool"), "#!/bin/sh\necho e0-tool " .. pkginfo.version() .. "\n")
    os.exec("chmod +x " .. path.join(bindir, "e0-tool"))
    return true
end
function config()
    xvm.add("e0-tool", { bindir = path.join(pkginfo.install_dir(), "bin") })
    return true
end
function uninstall()
    xvm.remove("e0-tool")
    return true
end
LUA

new_home() {
  local h="$1"
  mkdir -p "$h/subos/default/bin"
  cp "$XLINGS_BIN" "$h/xlings"
  cat > "$h/.xlings.json" <<J
{ "mirror": "GLOBAL", "index_repos": [ { "name": "xim", "url": "$INDEX" } ] }
J
  X "$h" /tmp self init >/dev/null 2>&1
  mkdir -p "$h/data/xim-index-repos"
  printf '{}\n' > "$h/data/xim-index-repos/xim-indexrepos.json"
}

# X <home> <cwd> args...: the xlings of that home, from that directory, clean env.
X() {
  local h="$1" d="$2"; shift 2
  ( cd "$d" && env -i HOME="$HOME" PATH="$h/subos/default/bin:/usr/bin:/bin" \
      XLINGS_HOME="$h" ${E0_ACTIVE:+XLINGS_ACTIVE_SUBOS=$E0_ACTIVE} "$h/xlings" "$@" )
}
# S <home> <cwd> <bindir> name args...: a shim as a shell would find it.
S() {
  local h="$1" d="$2" b="$3" n="$4"; shift 4
  ( cd "$d" && env -i HOME="$HOME" PATH="$b:/usr/bin:/bin" XLINGS_HOME="$h" \
      ${E0_ACTIVE:+XLINGS_ACTIVE_SUBOS=$E0_ACTIVE} "$n" "$@" )
}

g764() {
  say "G764: project with \"subos\": \"develop\" before the home environment exists"
  local h="$WORK/h764" p="$WORK/p764"
  new_home "$h"; mkdir -p "$p"
  printf '{ "subos": "develop", "workspace": { "e0-tool": "1.0.0" } }\n' > "$p/.xlings.json"
  X "$h" "$p" install -y >"$WORK/764.install" 2>&1; local rc_install=$?
  X "$h" /tmp subos new develop >/dev/null 2>&1
  E0_ACTIVE=develop X "$h" "$p" install e0-tool@2.0.0 -y >"$WORK/764.install2" 2>&1; local rc2=$?
  E0_ACTIVE=develop X "$h" "$p" self doctor --fix >"$WORK/764.doctor" 2>&1; local rc_doc=$?
  local home_bin="$h/subos/develop/bin" proj_bin="$p/.xlings/subos/develop/bin"
  local in_home=no in_proj=no
  [[ -e "$home_bin/e0-tool" ]] && in_home=yes
  [[ -e "$proj_bin/e0-tool" ]] && in_proj=yes
  local via_home
  via_home="$(E0_ACTIVE=develop S "$h" /tmp "$home_bin:$h/subos/default/bin" e0-tool 2>&1 | head -1)"
  local via_proj
  via_proj="$(E0_ACTIVE=develop S "$h" "$p" "$home_bin:$h/subos/default/bin" e0-tool 2>&1 | head -1)"
  say "  install in project: exit $rc_install; install inside develop from the project dir: exit $rc2"
  say "  shim in ~/.xlings/subos/develop/bin: $in_home; in <project>/.xlings/subos/develop/bin: $in_proj"
  say "  e0-tool in develop, outside the project: ${via_home:-<nothing>}"
  say "  e0-tool in develop, in the project dir: ${via_proj:-<nothing>}"
  say "  doctor --fix: exit $rc_doc: $(grep -m1 -E 'OK|consistent|error|warn' "$WORK/764.doctor")"
  if [[ $in_home == no && $in_proj == yes ]]; then
    verdict G764 "reproduced (the project's tree is not the home's develop; its commands are not on develop's PATH)"
  else
    verdict G764 "not reproduced (home develop shim: $in_home, project tree shim: $in_proj)"
  fi
}

g765() {
  say "G765: a project whose record points into another home"
  local ha="$WORK/h765a" hb="$WORK/h765b" p="$WORK/p765"
  new_home "$ha"; new_home "$hb"; mkdir -p "$p"
  # Home A installs 1.0.0 into the project (anonymous project: its own state).
  printf '{ "workspace": { "e0-tool": "1.0.0" } }\n' > "$p/.xlings.json"
  X "$ha" "$p" install -y >"$WORK/765.a" 2>&1
  # Home B has 2.0.0 globally; the project now pins 1.5.0 (installed nowhere).
  X "$hb" /tmp install e0-tool@2.0.0 -y >"$WORK/765.b" 2>&1
  printf '{ "workspace": { "e0-tool": "1.5.0" } }\n' > "$p/.xlings.json"
  rm -rf "$ha"   # home A goes away; the project's record still names its path
  grep -o '"path"[^,}]*' "$p/.xlings/.xlings.json" 2>/dev/null | head -2 | sed 's/^/[E0]   project record: /'
  local out_list rc_use out_run rc_inst out_list2 out_run2
  out_list="$(X "$hb" "$p" --agent use e0-tool 2>&1 | tr '\n' ' ' | cut -c1-200)"
  X "$hb" "$p" --agent -v use e0-tool 2.0.0 >"$WORK/765.use" 2>&1; rc_use=$?
  out_run="$(S "$hb" "$p" "$hb/subos/default/bin" e0-tool 2>&1 | head -1)"
  X "$hb" "$p" --agent -v install 'e0-tool@2.0.0' -u -y >"$WORK/765.inst" 2>&1; rc_inst=$?
  out_list2="$(X "$hb" "$p" --agent use e0-tool 2>&1 | tr '\n' ' ' | cut -c1-200)"
  out_run2="$(S "$hb" "$p" "$hb/subos/default/bin" e0-tool 2>&1 | head -1)"
  say "  use e0-tool (list): $out_list"
  say "  use e0-tool 2.0.0: exit $rc_use: $(tr '\n' ' ' < "$WORK/765.use" | cut -c1-200)"
  say "  e0-tool runs: ${out_run:-<nothing>}"
  say "  install e0-tool@2.0.0 -u: exit $rc_inst: $(grep -m2 -E 'store|install|error' "$WORK/765.inst" | tr '\n' ' ' | cut -c1-200)"
  say "  use e0-tool (list) after: $out_list2"
  say "  e0-tool runs after: ${out_run2:-<nothing>}"
  # Four facts the report names (design §5.4 to §5.6, F2, F5):
  local use_silent=no inst_silent=no pin_ignored=no dangling_listed=no
  [[ $rc_use == 0 && $out_run != *"2.0.0"* ]] && use_silent=yes
  [[ $rc_inst == 0 && $out_run2 != *"2.0.0"* ]] && inst_silent=yes
  # The project pins 1.5.0, which no store has: the shim should refuse
  # (xvm.pinned_version_missing), not run another version.
  [[ $out_run2 == *"e0-tool 2.0.0"* || $out_run2 == *"e0-tool 1.0.0"* ]] && pin_ignored=yes
  [[ $out_list2 == *"h765a"* ]] && dangling_listed=yes
  say "  use 2.0.0 exits 0 without effect: $use_silent; install -u exits 0 without effect: $inst_silent"
  say "  the pin (1.5.0, not installed) is overridden by a selection: $pin_ignored"
  say "  a record into the removed home is still listed as installed: $dangling_listed"
  if [[ $use_silent == yes || $inst_silent == yes || $pin_ignored == yes || $dangling_listed == yes ]]; then
    verdict G765 "partly reproduced (silent use: $use_silent, silent install -u: $inst_silent, pin overridden: $pin_ignored, foreign record listed: $dangling_listed)"
  else
    verdict G765 "not reproduced (use exit $rc_use, install -u exit $rc_inst, runs: ${out_run2:-<nothing>})"
  fi
}

glav() {
  say "GLAV: xlings list -av"
  local h="$WORK/hlav"
  new_home "$h"
  X "$h" /tmp install e0-tool@1.0.0 -y >/dev/null 2>&1
  local out rc
  out="$(X "$h" /tmp list -av 2>&1)"; rc=$?
  say "  exit $rc: $(printf '%s' "$out" | tr '\n' ' ' | cut -c1-200)"
  if [[ $rc == 0 && $out == *"no packages"* ]]; then
    verdict GLAV "reproduced (-av read as a filter word, exit 0)"
  else
    verdict GLAV "not reproduced (exit $rc)"
  fi
}

groups=("$@"); [[ ${#groups[@]} -gt 0 ]] || groups=(G764 G765 GLAV)
say "xlings: $XLINGS_BIN ($("$XLINGS_BIN" --version 2>/dev/null | head -1))"
for g in "${groups[@]}"; do
  case "$g" in G764) g764 ;; G765) g765 ;; GLAV) glav ;; *) say "unknown group $g" ;; esac
done
say "summary:"; for r in "${RESULTS[@]}"; do say "  $r"; done
exit 0
