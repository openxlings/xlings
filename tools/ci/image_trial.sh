#!/usr/bin/env bash
# X0 (design 2026-12-11 §25.2): build xlings as an openkal image and list what does
# not build yet. Until X5c the image line may fail; its gap list is the output.
#
#   tools/ci/image_trial.sh [<target>]      (default x86_64-openkal)
#
# Writes the gap list to $GITHUB_STEP_SUMMARY when it is set, and exits with the
# build's status.
set -uo pipefail
target="${1:-x86_64-openkal}"
log="$(mktemp)"
mcpp build --target "$target" >"$log" 2>&1
rc=$?
{
  echo "### Image line: \`$target\` (X0)"
  echo
  if [[ $rc -eq 0 ]]; then
    echo "Built."
  else
    echo "Did not build (exit $rc). The packages it stopped in, and their first errors:"
    echo
    echo '```'
    found="$( { grep -E '^error: build failed in' "$log" | sort -u
                grep -E ' error: ' "$log" | sed -E 's#^.*/(modules|src|apps|luban)/#\1/#' | sort -u | head -40; } )"
    imports="$(grep -oE "okld: imports '[^']+'" "$log" | sed -E "s/okld: imports '([^']+)'/\1/" | sort -u)"
    if [[ -n "$imports" ]]; then
      # Everything compiled; the link refused names no openkal interface declares and no
      # image exports (SPEC 12.2): what the image line still has to move (design §9.1).
      echo "$found"
      echo
      echo "(compiled; the link stopped at $(wc -l <<<"$imports") name(s) the image imports and nothing provides)"
      if command -v c++filt >/dev/null; then c++filt <<<"$imports"; else echo "$imports"; fi \
        | sed -E 's/@[A-Za-z0-9_.]+//g; s/std::__1:://g' | cut -c1-160 | head -60
    elif [[ -n "$found" ]]; then
      echo "$found"
    else
      # It stopped before compiling anything of ours (resolving, fetching, a
      # usage error): mcpp's own last words, never an empty list.
      echo "(no package stopped compiling; the end of mcpp's output)"
      tail -n 30 "$log"
    fi
    echo '```'
  fi
  echo
  echo "Third-party packages compiled:"
  echo
  grep -E '^\s*Compiling ' "$log" | grep -v '(' | sed -E 's/^\s*Compiling /- /' | sort -u
} > "$log.summary"
cat "$log.summary"
[[ -n "${GITHUB_STEP_SUMMARY:-}" ]] && cat "$log.summary" >> "$GITHUB_STEP_SUMMARY"
exit $rc
