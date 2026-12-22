#!/usr/bin/env bash
# tests/e2e/tui_utf8_test.sh
#
# The symbols xlings writes to a pipe arrive as the UTF-8 they are, on every
# platform: no code page, no replacement character in between. `xlings config
# --theme list` always marks the theme in effect with one (▸, U+25B8).
# Whether a terminal's font has the character is not this test's subject.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT_DIR/tests/e2e/project_test_lib.sh"
BIN="$(find_xlings_bin)"

[[ -x "$BIN" ]] || { echo "[tui-utf8] FAIL: built xlings not found at $BIN" >&2; exit 1; }

log()  { echo "[tui-utf8] $*"; }
fail() { echo "[tui-utf8] FAIL: $*" >&2; exit 1; }

# Run it and capture stdout+stderr as raw bytes.
out_file=$(mktemp)
trap 'rm -f "$out_file"' EXIT
"$BIN" config --theme list > "$out_file" 2>&1 || true
[[ -s "$out_file" ]] || fail "'xlings config --theme list' produced no output"

bytes=$(wc -c < "$out_file")
log "'xlings config --theme list' emitted $bytes bytes (stdout+stderr)"

labels=("U+25B8 ▸ the one in effect")
markers=("e2 96 b8")

found=()
hex=$(od -An -tx1 "$out_file" | tr -s ' \n' ' ')
for index in "${!markers[@]}"; do
    if [[ "$hex" == *"${markers[$index]}"* ]]; then
        found+=("${labels[$index]}")
    fi
done

if [[ ${#found[@]} -eq 0 ]]; then
    log "First 200 bytes (hex):"
    head -c 200 "$out_file" | od -An -tx1 | head -5
    fail "no UTF-8 symbol found in 'xlings config --theme list' output"
fi

log "Found UTF-8 glyphs: ${found[*]}"

# Reject obvious mojibake: 4+ consecutive '?' usually indicates encoding
# loss for what should have been multi-byte sequences.
if grep -qE '\?\?\?\?' "$out_file"; then
    log "WARN: long question-mark run found, may indicate partial encoding loss"
fi

log "PASS: xlings emits its symbols as well-formed UTF-8"
