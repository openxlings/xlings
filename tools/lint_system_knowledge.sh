#!/usr/bin/env bash
# Lint: what the package manager knows of a system's own mechanisms only shrinks (design 2026-12-30 D302).
#
# How a program is held -- bubblewrap, proot, Landlock, a network joined by passt, WSL, a virtual
# machine -- is the back-end table's of luban.subos, and what differs between systems is the platform
# layer's. Two kinds of lines in libxlings/src are counted, comments apart:
#
#   mechanism   it names one of those programs or calls
#   system      it asks which system this is
#
# tools/lint_system_knowledge.tsv has each file that has any, with its number of lines and why they are
# there. More lines than that are refused: ask the back-end table, or the platform layer, for the answer.
# Fewer are an error too: the number is lowered with the change, so that it cannot grow back.
#
# `tools/lint_system_knowledge.sh --list` prints the numbers the sources have now.
set -euo pipefail
cd "$(dirname "$0")/.."

LEDGER=tools/lint_system_knowledge.tsv
declare -A pattern=(
  [mechanism]='\b([Bb]wrap|BWRAP|[Bb]ubblewrap|[Pp]root|PROOT|[Ll]andlock|[Pp]asta|[Pp]asst|[Ww][Ss][Ll]2?|vz)\b'
  [system]='\b(on_linux|on_windows|on_macos|on_posix|os_name|platform_name)\(\)'
)

current=$(for kind in mechanism system; do
  grep -rnE --include='*.cpp' --include='*.cppm' "${pattern[$kind]}" libxlings/src \
    | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//' | cut -d: -f1 | sort | uniq -c \
    | awk -v kind="$kind" '{print kind "\t" $2 "\t" $1}'
done)
if [ "${1:-}" = --list ]; then printf '%s\n' "$current"; exit 0; fi

bad=0
say() { echo "::error::$1"; bad=$((bad + 1)); }
declare -A now=()
while IFS=$'\t' read -r kind file count; do now["$kind $file"]=$count; done <<<"$current"
declare -A stated=()
while IFS=$'\t' read -r kind file count why; do
  [[ -z "$kind" || "$kind" == \#* ]] && continue
  stated["$kind $file"]=$count
  [ -n "$why" ] || say "$LEDGER: $kind $file has no reason"
  has=${now["$kind $file"]:-0}
  if [ "$has" -lt "$count" ]; then say "$LEDGER: $file has $has lines of kind '$kind', not $count: lower the number (or take the row away)"; fi
done < "$LEDGER"
for key in "${!now[@]}"; do
  if [ "${now[$key]}" -gt "${stated[$key]:-0}" ]; then
    say "${key#* }: ${now[$key]} lines of kind '${key%% *}', and ${stated[$key]:-0} are allowed: ask luban.subos' back-end table or the platform layer"
  fi
done

if [ "$bad" -gt 0 ]; then echo "system knowledge lint: FAIL ($bad finding(s))"; exit 1; fi
total() { awk -F'\t' -v kind="$1" '$1 == kind {n += $3} END {print n + 0}' <<<"$current"; }
echo "system knowledge lint: PASS ($(total mechanism) lines name a mechanism, $(total system) ask which system this is)"
