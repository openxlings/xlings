#!/usr/bin/env bash
# Lint: the SubOS code reaches external programs through one table
# (xlings.subos.tools) and administrator rights through one door
# (the host door's elevate, xlings.subos.door) -- SubOS design part 3 §6.4, design 2026-12-12-host-door-design.md.
#
# In modules/subos, base/subos, src/core/subos, src/core/home and luban/ (its tests, in
# luban/tests, as tests/ are not):
#   1. no std::system( -- a shell line quotes a path wrong the day it has a
#      quote in it, and names a tool by whatever PATH says;
#   2. no argv that starts with a tool's literal name: resolve it
#      (`tools::first("mkfs.ext4", ...)`), so where it came from is one
#      decision and `self doctor --isolation --json` can report it;
#   3. an argv that starts with an administrator's command (mount, chown,
#      install, apparmor_parser, sudo) only as the argument of
#      door::elevate, which records it.
# The table itself (base/subos/src/sandbox/tools.cpp) names the tools; a
# line that spells a name for another reason (a package list, a JSON key, an
# argv handed to door::elevate below) says so with `tool-ok: <why>`.
set -euo pipefail
cd "$(dirname "$0")/.."

dirs=(modules/subos base/subos src/core/subos src/core/home)
[ -d luban ] && dirs+=(luban)
bad=0
flag() { echo "::error::$1: $2"; bad=$((bad + 1)); }

while IFS= read -r hit; do flag "shell line" "$hit"; done < <(
  grep -rnE --include='*.cpp' --include='*.cppm' 'std::system\(' "${dirs[@]}" \
    | grep -v '^luban/tests/' | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//' || true)

tools='bwrap|proot|pasta|tar|cp|mkfs\.ext4|truncate|mountpoint|wsl|wsl\.exe'
while IFS= read -r hit; do flag "unresolved tool (use xlings.subos.tools)" "$hit"; done < <(
  grep -rnE --include='*.cpp' --include='*.cppm' "\{[[:space:]]*\"($tools)\"[[:space:]]*," "${dirs[@]}" \
    | grep -v '^base/subos/src/sandbox/tools.cpp:' | grep -v 'tool-ok:' \
    | grep -v '^luban/tests/' | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//' || true)

admin='mount|umount|chown|install|apparmor_parser|sudo'
while IFS= read -r hit; do flag "administrator command outside door::elevate" "$hit"; done < <(
  grep -rnE --include='*.cpp' --include='*.cppm' \
       "\{[[:space:]]*\"($admin)\"[[:space:]]*,[[:space:]]*(\"-|[A-Za-z_>.-]+\.string\(\)|[a-z_]+ \+ \")" "${dirs[@]}" \
    | grep -v 'door::elevate' | grep -v 'tool-ok:' \
    | grep -v '^luban/tests/' | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//' || true)

if [ "$bad" -gt 0 ]; then
  echo "tool resolution lint: FAIL ($bad finding(s))"
  exit 1
fi
echo "tool resolution lint: PASS (one table, one elevation path: the host door)"
