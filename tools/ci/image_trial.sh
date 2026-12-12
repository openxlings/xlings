#!/usr/bin/env bash
# The image line (design 2026-12-11 §8, X0; session family design S6): build xlings as
# an openkal image, pack it (the packing checks every name the image imports: okld
# check) and run it through the platform's runner. It is required; when it fails, the
# summary lists what does not build or link and where it stopped.
#
#   tools/ci/image_trial.sh [<target>]      (default x86_64-openkal)
#
# Writes the summary to $GITHUB_STEP_SUMMARY when it is set, and exits with the first
# failing step's status.
set -uo pipefail
target="${1:-x86_64-openkal}"
log="$(mktemp)"
mcpp build --target "$target" >"$log" 2>&1
rc=$?
packed=""
ran=""
if [[ $rc -eq 0 ]]; then
  # The bundle a release ships: packing refuses an image whose imports nothing provides.
  out="$(mktemp -d)"
  if mcpp pack --target "$target" --pkg-format okb -o "$out/" >>"$log" 2>&1; then
    packed="$(ls "$out"/*.okb 2>/dev/null | head -1)"
  else
    rc=$?
  fi
fi
if [[ $rc -eq 0 ]]; then
  # The image starts and answers on the platform's runner.
  if ran="$(mcpp run --target "$target" -- --version 2>>"$log" | tail -1)" && [[ "$ran" == xlings* ]]; then
    :
  else
    rc=1
    echo "the image did not answer --version (it said: ${ran:-nothing})" >>"$log"
  fi
fi
{
  echo "### Image line: \`$target\` (X0)"
  echo
  if [[ $rc -eq 0 ]]; then
    echo "Built, packed ($(basename "$packed"), okld check passed) and run: $ran"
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
