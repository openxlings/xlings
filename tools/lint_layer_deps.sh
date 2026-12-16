#!/usr/bin/env bash
# Lint: xlings' layers import downward only (SubOS design part 3 §8; design 2026-12-11 supplement
# three D71-D75).
#
#   modules/        xlings' libraries    may import base (luban.*, the specifications), never libxlings/
#   libxlings/      the library          may import modules/ and base, never the binary's src/
#   src/            the binary           may import libxlings, modules/ and base
#
# Luban OS is its own repositories (luban-os/luban, xdesk, hal): xlings links none of it. What xlings
# and Luban both use is base's (luban-os/base, by git): the platform layer, the SubOS subsystem, the
# host door and the shared libraries. An import of Luban's system, its desktop or its devices is a
# dependency that cannot exist (Luban runs xlings, never the other way).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

bad=0
report() { echo "::error file=$1::$2"; bad=$((bad + 1)); }

# `import x;` / `export import x;` at the start of a line, comments excluded.
imports() {
  grep -rnE --include='*.cppm' --include='*.cpp' '^[[:space:]]*(export[[:space:]]+)?import[[:space:]]+[A-Za-z0-9_.:]+' "$@" 2>/dev/null \
    | sed -E 's/^([^:]+):([0-9]+):[[:space:]]*(export[[:space:]]+)?import[[:space:]]+([A-Za-z0-9_.:]+).*/\1:\2 \4/' || true
}

# libxlings' module roots: everything libxlings/ exports. The binary's: everything src/ exports.
frontend_roots=$(grep -rhoE --include='*.cppm' '^export module [A-Za-z_.]+' libxlings 2>/dev/null | awk '{print $3}' | sort -u)
is_frontend() {
  local m="$1"
  case "$m" in xlings.core|xlings.core.*) return 0 ;; esac
  grep -qxF "$m" <<<"$frontend_roots"
}
app_roots=$(grep -rhoE --include='*.cppm' '^export module [A-Za-z_.]+' src 2>/dev/null | awk '{print $3}' | sort -u)
is_app() { grep -qxF "$1" <<<"$app_roots"; }
# Luban OS's own modules: its system, its programs, its desktop, its devices.
is_luban_os() {
  case "$1" in
    luban.os|luban.os.*|luban.service|luban.service.*|luban.vm|luban.vm.*|luban.cli|luban.cli.*|\
    luban.compat|luban.compat.*|luban.stage0|luban.stage0.*|luban.system|luban.system.*|\
    luban.desktop|luban.desktop.*|luban.test|luban.test.*|xdesk|xdesk.*|openwx|openwx.*|\
    openhal|openhal.*|opensal.wlr|opensal.wlr.*|cursorkit|cursorkit.*|imkit|imkit.*|tray|tray.*) return 0 ;;
  esac
  return 1
}

while read -r where module; do
  [ -n "${module:-}" ] || continue
  if is_frontend "$module"; then
    report "${where%%:*}" "modules/ imports the libxlings module $module ($where): pass what is needed through Ports"
  fi
done < <(imports modules)

while read -r where module; do
  [ -n "${module:-}" ] || continue
  if is_app "$module"; then
    report "${where%%:*}" "libxlings imports the binary's module $module ($where): the library knows no command line and no renderer"
  fi
done < <(imports libxlings)

while read -r where module; do
  [ -n "${module:-}" ] || continue
  if is_luban_os "$module"; then
    report "${where%%:*}" "${where%%/*}/ imports $module ($where): xlings never links Luban OS; what both need is base's (luban-os/base)"
  fi
done < <(imports libxlings src modules tests apps)

if [ "$bad" -ne 0 ]; then
  echo "layer dependency lint: FAIL ($bad import(s) across a boundary)"
  exit 1
fi
echo "layer dependency lint: PASS (modules -/-> libxlings -/-> src; nothing of Luban OS, xdesk or hal)"
