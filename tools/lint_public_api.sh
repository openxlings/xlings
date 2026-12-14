#!/usr/bin/env bash
# Lint: the xlings binary reaches libxlings through its public modules (design 2026-12-14 D105).
#
# A module of libxlings/ that its interface root (libxlings/src/libxlings.cppm) and the units beside it
# (libxlings/src/libxlings/) do not export is internal. The binary's sources (src/) import an internal
# module only where tools/lint_public_api.allow names that file and
# that module: the command families that are not yet on the public surface. The list only shrinks --
#
#   - an import of an internal module that is not in it is an error (a new one needs the public
#     operation instead, or a reason in the design);
#   - an entry no source imports any more is an error (delete it: the migration made progress).
#
# `tools/lint_public_api.sh --list` prints the pairs the sources have now, the form the file takes.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
ALLOW=tools/lint_public_api.allow

# The modules libxlings/ exports, and those of them that are public (libxlings/src/libxlings.cppm and
# libxlings/src/libxlings/<name>.cppm, not internal/).
all_src=$(grep -rhoE --include='*.cppm' '^export module [A-Za-z_.]+' libxlings | awk '{print $3}' | sort -u)
public=$(grep -hoE '^export module [A-Za-z_.]+' libxlings/src/libxlings.cppm libxlings/src/libxlings/*.cppm | awk '{print $3}' | sort -u)
internal=$(comm -23 <(printf '%s\n' "$all_src") <(printf '%s\n' "$public"))

current=$(grep -rnE --include='*.cppm' --include='*.cpp' '^[[:space:]]*(export[[:space:]]+)?import[[:space:]]+[A-Za-z0-9_.:]+' src \
  | sed -E 's/^([^:]+):[0-9]+:[[:space:]]*(export[[:space:]]+)?import[[:space:]]+([A-Za-z0-9_.:]+).*/\1 \3/' \
  | sort -u \
  | while read -r file module; do
      grep -qxF "$module" <<<"$internal" && echo "$file $module"
    done || true)

if [ "${1:-}" = "--list" ]; then printf '%s\n' "$current"; exit 0; fi

allowed=$(grep -vE '^[[:space:]]*(#|$)' "$ALLOW" | sort -u)
bad=0
while read -r file module; do
  [ -n "${module:-}" ] || continue
  echo "::error file=$file::imports the internal module $module: use the public operation (libxlings.*), or, for a command family not yet moved, add the pair to $ALLOW with its reason in the design"
  bad=$((bad + 1))
done < <(comm -23 <(printf '%s\n' "$current") <(printf '%s\n' "$allowed"))
while read -r file module; do
  [ -n "${module:-}" ] || continue
  echo "::error file=$ALLOW::'$file $module' is no longer imported: delete the entry"
  bad=$((bad + 1))
done < <(comm -13 <(printf '%s\n' "$current") <(printf '%s\n' "$allowed"))

if [ "$bad" -ne 0 ]; then echo "lint_public_api: $bad finding(s)"; exit 1; fi
echo "lint_public_api: ok ($(printf '%s\n' "$allowed" | grep -c .) allowed imports of internal modules)"
