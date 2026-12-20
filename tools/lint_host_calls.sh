#!/usr/bin/env bash
# Lint: xlings' calls on the host go through mcpplibs.os (mcpp design 2026-12-21 D4).
#
# An ok image's C library answers some POSIX calls differently from a native build's: it keeps no
# mode on a copy and refuses most mode changes, and xlings runs as one (its release, and libxlings
# inside mcpp's). A call whose answer differs is made through the primitive with one definition in
# both forms. tools/host-calls.tsv states the calls and their primitives, tools/host-calls-allowed.tsv
# the direct calls admitted and why; a call that matches the first and not the second is an error,
# and so is an admission whose file makes no such call. luban-os/base and mcpp check the same table
# shape.
set -euo pipefail
cd "$(dirname "$0")/.."

rows() { grep -v '^#' "$1" | grep -v '^[[:space:]]*$' || true; }

bad=0
while IFS=$'\t' read -r pattern replacement reason; do
  found=$(grep -rnE --include='*.cpp' --include='*.cppm' "$pattern" libxlings src modules apps 2>/dev/null \
            | grep -v '/tests/' || true)
  while IFS=$'\t' read -r file allowed _; do
    [[ "$allowed" == "$pattern" ]] || continue
    found=$(printf '%s\n' "$found" | grep -v "^$file:" || true)
  done < <(rows tools/host-calls-allowed.tsv)
  while IFS= read -r hit; do
    [[ -n "$hit" ]] || continue
    echo "::error::a host call made directly, where $replacement is the primitive ($reason): $hit"
    bad=$((bad + 1))
  done <<< "$found"
done < <(rows tools/host-calls.tsv)

while IFS=$'\t' read -r file pattern _; do
  if ! grep -qE "$pattern" "$file" 2>/dev/null; then
    echo "::error file=$file::tools/host-calls-allowed.tsv admits '$pattern' here, and the file makes no such call"
    bad=$((bad + 1))
  fi
done < <(rows tools/host-calls-allowed.tsv)

if (( bad )); then
  echo "lint_host_calls: $bad finding(s)"
  exit 1
fi
echo "lint_host_calls: the host calls are made through their primitives"
