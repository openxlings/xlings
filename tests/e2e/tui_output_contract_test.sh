#!/usr/bin/env bash
# E2E: the terminal output contract (docs/specs/terminal-output.md).
#
#   S1. No row a command writes for a terminal is wider than it, at any width; a
#       name, a version or a command that is wider stands alone on its row.
#   S2. A package coordinate is whole on one row at every width; a description
#       gives way.
#   S3. A pipe gets no NUL, no CR, no trailing spaces and no ANSI, and so does an
#       agent that runs the command on a terminal: byte for byte what a pipe gets.
#   S4. NO_COLOR takes the colour away on a terminal, and nothing else.
#   S5. The active version is marked by a symbol, not by colour alone, and the
#       command says what to do next.
#   S6. The symbols come from the one table in modules/terminal/src/glyph.cppm.
#   S7. TERM=linux and `--icons ascii` show nothing a console's font lacks.
#   S8. Output of more than one row is set off from the prompts by one blank line
#       before it and one after it; a single row has none; text begins at column 4.
#   S9. The window's width is the only limit a row has.
#
# Widths are measured in display columns, never bytes. The checkers are files
# rather than heredocs: `python3 - <<'PY'` feeds the heredoc to python as its
# program, so a piped-in payload never arrives, and a check written that way
# passes on every input.

set -euo pipefail

# shellcheck source=./project_test_lib.sh
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

require_fixture_index
command -v python3 >/dev/null 2>&1 || { log "SKIP: python3 not available"; exit 0; }

RUNTIME_DIR="$ROOT_DIR/tests/e2e/runtime/tui_output_contract"
HOME_DIR="$RUNTIME_DIR/home"
LOCAL_INDEX_DIR="$RUNTIME_DIR/xim-pkgindex"
BIN_DIR="$RUNTIME_DIR/checkers"
STATE="$HOME_DIR/.xlings.json"

cleanup() { rm -rf "$RUNTIME_DIR"; }
trap cleanup EXIT
cleanup

XLINGS_BIN="$(find_xlings_bin)"
# RUN cds to /tmp, so a relative XLINGS_BIN would resolve to nothing there.
XLINGS_BIN="$(cd "$(dirname "$XLINGS_BIN")" && pwd)/$(basename "$XLINGS_BIN")"

# A deliberately long name: at 40 columns it is wider than the whole terminal,
# which is exactly the case where the old renderer started cutting into it.
PKG="widthfixture-with-a-deliberately-long-name"

RUN() {
  local width="$1"; shift
  xlings_args_ "$@"
  ( cd /tmp && env -i HOME="$HOME" PATH=/usr/bin:/bin \
      XLINGS_HOME="$HOME_DIR" XLINGS_TERM_WIDTH="$width" \
      "$XLINGS_BIN" "${XLINGS_ARGS[@]}" )
}

# What the command writes for a terminal of $1 columns, before a terminal breaks a row that is too long.
ON_TERMINAL() {
  local width="$1"; shift
  xlings_args_ "$@"
  ( cd /tmp && env -i HOME="$HOME" PATH=/usr/bin:/bin LANG=C.UTF-8 TERM="${TERMINAL:-xterm-256color}" ${NO_COLOR:+NO_COLOR=1} \
      XLINGS_HOME="$HOME_DIR" XLINGS_TERM_WIDTH="$width" \
      python3 "$ROOT_DIR/tests/e2e/terminal.py" --size 400x50 ${RAW:+--raw "$RAW"} --screen -- "$XLINGS_BIN" "${XLINGS_ARGS[@]}" )
}

mkdir -p "$BIN_DIR"

# ── checkers ────────────────────────────────────────────────────────

cat > "$BIN_DIR/common.py" <<'PY'
import re, sys, unicodedata

# Sequences: colours and cursor control, and the question for the terminal's background.
SGR = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)")

def plain(text):
    return SGR.sub("", text)

def cols(s):
    n = 0
    for ch in s:
        if unicodedata.combining(ch):
            continue
        n += 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
    return n

def read_stdin():
    data = sys.stdin.buffer.read()
    if not data:
        # An empty payload would make every check below pass. Say so instead.
        print("no input reached the checker")
        sys.exit(2)
    return data
PY

# Fails if a row of stdin is wider than $1 display columns. One word that is too wide by itself stands alone and whole, and so does a command to run.
cat > "$BIN_DIR/check_width.py" <<'PY'
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import plain, cols, read_stdin

limit = int(sys.argv[1])
text = plain(read_stdin().decode("utf-8", "replace"))
words = lambda l: [w for w in l.split() if len(w) > 1 or w.isalnum()]
bad = [(cols(l), l) for l in text.split("\n") if cols(l) > limit and len(words(l)) != 1 and not l.removeprefix(" ⠕  ").lstrip().startswith("xlings ")]
if bad:
    w, l = bad[0]
    print(f"{len(bad)} line(s) exceed {limit} columns; first is {w}: {l!r}")
    sys.exit(1)
PY

# Fails if stdin holds anything a pipe should never receive.
cat > "$BIN_DIR/check_pipe.py" <<'PY'
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import read_stdin

data = read_stdin()
problems = []
if b"\x00" in data: problems.append("NUL byte")
if b"\r" in data:   problems.append("carriage return")
if b"\x1b" in data: problems.append("ANSI escape")
for line in data.split(b"\n"):
    if line != line.rstrip(b" "):
        problems.append("trailing spaces")
        break
if problems:
    print("piped output contains: " + ", ".join(sorted(set(problems))))
    sys.exit(1)
PY

# Fails if the SUBCOMMANDS rows of `--help` do not share a description column.
cat > "$BIN_DIR/check_help_align.py" <<'PY'
import sys, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import plain, read_stdin

lines = plain(read_stdin().decode("utf-8", "replace")).split("\n")
try:
    start = lines.index("    SUBCOMMANDS") + 1
except ValueError:
    print("no SUBCOMMANDS section found")
    sys.exit(1)

starts, rows = set(), 0
for l in lines[start:]:
    if not l.strip():
        break
    m = re.match(r"^(\s{4}\S+\s{2,})\S", l)
    if m:
        rows += 1
        starts.add(len(m.group(1)))
if rows < 2:
    print(f"expected several two-column rows, saw {rows}")
    sys.exit(1)
if len(starts) > 1:
    print(f"description starts at differing columns: {sorted(starts)}")
    sys.exit(1)
PY

# Fails unless exactly one version row carries the active marker glyph.
cat > "$BIN_DIR/check_active_marker.py" <<'PY'
import sys, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import plain, read_stdin

lines = plain(read_stdin().decode("utf-8", "replace")).split("\n")
rows = [l for l in lines if re.search(r"\b[12]\.0\.0\b", l) and "hint" not in l]
marked = [l for l in rows if l.lstrip().startswith("▸")]
if len(rows) < 2:
    print(f"expected two version rows, got {len(rows)}: {rows}")
    sys.exit(1)
if len(marked) != 1:
    print(f"expected exactly one glyph-marked row, got {len(marked)}: {rows}")
    sys.exit(1)
PY

check_width()    { python3 "$BIN_DIR/check_width.py" "$@"; }
check_pipe()     { python3 "$BIN_DIR/check_pipe.py"; }

# The checkers refuse an empty payload, so prove the plumbing before relying
# on it: a deliberately over-wide line must be reported.
printf "%s %s\n" "$(printf "x%.0s" $(seq 1 25))" "$(printf "x%.0s" $(seq 1 25))" | check_width 40 >/dev/null 2>&1 \
  && fail "S0: the width checker accepted a 50-column line at limit 40"
log "S0: checkers are wired to their input"

# ── fixture index with a two-version package ────────────────────────
mkdir -p "$HOME_DIR"
cp -r "$FIXTURE_INDEX_DIR" "$LOCAL_INDEX_DIR"
printf 'xim_indexrepos = {}\n' > "$LOCAL_INDEX_DIR/xim-indexrepos.lua"
rm -f "$LOCAL_INDEX_DIR/.xlings-index-cache.json"
mkdir -p "$LOCAL_INDEX_DIR/pkgs/w"

cat > "$LOCAL_INDEX_DIR/pkgs/w/$PKG.lua" <<LUA
package = {
    spec = "1",
    name = "$PKG",
    description = "A fixture whose description is long enough that a narrow terminal has to shorten it, while the name above must survive intact",
    authors = {"xlings-ci"},
    licenses = {"MIT"},
    type = "package",
    archs = {"x86_64"},
    status = "stable",
    categories = {"test-fixture"},

    xpm = {
        linux   = { ["1.0.0"] = {}, ["2.0.0"] = {} },
        macosx  = { ["1.0.0"] = {}, ["2.0.0"] = {} },
        windows = { ["1.0.0"] = {}, ["2.0.0"] = {} },
    },
}

import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")

function install()
    local dir = pkginfo.install_dir()
    os.tryrm(dir)
    os.mkdir(path.join(dir, "bin"))
    io.writefile(path.join(dir, "bin", "widthfixture"), "#!/bin/sh\necho widthfixture\n")
    os.exec("chmod +x " .. path.join(dir, "bin", "widthfixture"))
    return true
end

function config()
    xvm.add("widthfixture", { bindir = path.join(pkginfo.install_dir(), "bin") })
    return true
end

function uninstall() return true end
LUA

mkdir -p "$HOME_DIR/subos/default/bin"
cp "$XLINGS_BIN" "$HOME_DIR/xlings"
cat > "$STATE" <<EOF
{
  "mirror": "GLOBAL",
  "index_repos": [
    { "name": "xim", "url": "$LOCAL_INDEX_DIR" }
  ]
}
EOF

log "Initializing sandbox XLINGS_HOME at $HOME_DIR"
RUN 100 self init >/dev/null 2>&1 || fail "self init failed"
mkdir -p "$HOME_DIR/data/xim-index-repos"
printf '{}\n' > "$HOME_DIR/data/xim-index-repos/xim-indexrepos.json"

RUN 100 install "$PKG@1.0.0" -y >/dev/null 2>&1 || fail "fixture install 1.0.0 failed"
RUN 100 install "$PKG@2.0.0" -y >/dev/null 2>&1 || fail "fixture install 2.0.0 failed"

# The commands that render something. `use widthfixture` lists versions rather
# than prompting, because stdin here is not a terminal.
COMMANDS=(
  "--help"
  "list --all"
  "search widthfixture"
  "info $PKG"
  "config"
  "use widthfixture"
  "self doctor"
)

# ── S1: nothing exceeds the terminal width ──────────────────────────
log "S1: no row is wider than the terminal"
for width in 24 40 60 100 200; do
  for cmd in "${COMMANDS[@]}"; do
    # shellcheck disable=SC2086
    out="$(ON_TERMINAL "$width" $cmd || true)"
    msg="$(printf '%s\n' "$out" | check_width "$width")" \
      || fail "S1: \`xlings $cmd\` at $width cols: $msg"
  done
done

# ── S2: identifiers survive, descriptions give way ──────────────────
log "S2: the package name is never cut or broken"
for width in 24 40 60 100; do
  out="$(ON_TERMINAL "$width" list --all || true)"
  grep -qF "$PKG@2.0.0" <<<"$out" || fail "S2: at $width cols the coordinate is not whole:
$out"
done

# S1 already proved the row fits, so the remaining risk is that it fits
# because the *name* gave way and the description survived whole.
out="$(ON_TERMINAL 60 list --all || true)"
if grep -qF "while the name above must survive intact" <<<"$out"; then
  fail "S2: the full description fit at 60 cols — the fixture is not exercising the case"
fi

log "S2: the name column stays a column (help rows align)"
out="$(ON_TERMINAL 60 --help || true)"
msg="$(printf '%s\n' "$out" | python3 "$BIN_DIR/check_help_align.py")" \
  || fail "S2: $msg
$out"

# ── S3: a pipe is a pipe, and so is an agent's terminal ─────────────
log "S3: piped output carries no NUL / CR / trailing space / ANSI"
for cmd in "${COMMANDS[@]}"; do
  # shellcheck disable=SC2086
  RUN 0 $cmd > "$RUNTIME_DIR/out.bin" 2>/dev/null || true
  msg="$(check_pipe < "$RUNTIME_DIR/out.bin")" || fail "S3: \`xlings $cmd\`: $msg"
done
log "S3: an agent on a terminal of 40 columns gets what a pipe gets"
agent_env() { env -i HOME="$HOME" PATH=/usr/bin:/bin LANG=C.UTF-8 TERM=xterm-256color XLINGS_HOME="$HOME_DIR" "$@"; }
for cmd in "list --all" "info $PKG" "search widthfixture"; do
  for how in "XLINGS_AGENT_MODE=1" "CLAUDE_CODE_CHILD_SESSION=1" "GEMINI_CLI=1"; do
    # shellcheck disable=SC2086
    ( cd /tmp && agent_env "$how" "$XLINGS_BIN" $cmd ) > "$RUNTIME_DIR/pipe.txt" 2>/dev/null || true
    # shellcheck disable=SC2086
    ( cd /tmp && agent_env "$how" python3 "$ROOT_DIR/tests/e2e/terminal.py" --size 40x24 --raw "$RUNTIME_DIR/agent.raw" --screen \
        -- "$XLINGS_BIN" $cmd ) >/dev/null || true
    [[ -s "$RUNTIME_DIR/pipe.txt" ]] || fail "S3: \`xlings $cmd\` with $how wrote nothing — the check would prove nothing"
    tr -d '\r' < "$RUNTIME_DIR/agent.raw" > "$RUNTIME_DIR/agent.txt"
    diff "$RUNTIME_DIR/pipe.txt" "$RUNTIME_DIR/agent.txt" || fail "S3: \`xlings $cmd\` with $how on a terminal is not what a pipe gets"
  done
done

# ── S4: NO_COLOR is honored on a real terminal ──────────────────────
log "S4: NO_COLOR takes the colour away on a terminal, and nothing else"
has_color() { grep -qE $'\033\\[[0-9;]*m' "$1"; }
RAW="$RUNTIME_DIR/colour.raw" ON_TERMINAL 80 config > "$RUNTIME_DIR/colour.txt" || true
has_color "$RUNTIME_DIR/colour.raw" || fail "S4: a terminal got no colour at all — the check would prove nothing"
NO_COLOR=1 RAW="$RUNTIME_DIR/plain.raw" ON_TERMINAL 80 config > "$RUNTIME_DIR/plain.txt" || true
! has_color "$RUNTIME_DIR/plain.raw" || fail "S4: NO_COLOR=1 still emitted colour"
diff "$RUNTIME_DIR/colour.txt" "$RUNTIME_DIR/plain.txt" || fail "S4: NO_COLOR changed more than the colour"

# ── S7: a terminal that lacks the patterns ──────────────────────────
log "S7: TERM=linux and --icons ascii show no dot pattern"
SHOWN=(use widthfixture)   # the version in effect has an icon
dots() { python3 -c 'import sys; sys.exit(0 if any(0x2800 <= ord(c) <= 0x28ff for c in open(sys.argv[1], encoding="utf-8").read()) else 1)' "$1"; }
ON_TERMINAL 80 "${SHOWN[@]}" > "$RUNTIME_DIR/dots.txt" || true
dots "$RUNTIME_DIR/dots.txt" || fail "S7: a terminal shows no icon at all — the check would prove nothing"
TERMINAL=linux ON_TERMINAL 80 "${SHOWN[@]}" > "$RUNTIME_DIR/console.txt" || true
! dots "$RUNTIME_DIR/console.txt" || fail "S7: TERM=linux got a dot pattern"
RUN 0 config --icons ascii >/dev/null 2>&1 || fail "S7: --icons ascii was refused"
ON_TERMINAL 80 "${SHOWN[@]}" > "$RUNTIME_DIR/ascii.txt" || true
! dots "$RUNTIME_DIR/ascii.txt" || fail "S7: icons = ascii still shows a dot pattern"
RUN 0 config --icons auto >/dev/null 2>&1 || fail "S7: --icons auto was refused"

# ── S8, S9: the space around, and the width ─────────────────────────
log "S8: one blank line before and after what has more than one row, and none around a single one"
cat > "$BIN_DIR/check_space.py" <<'PY'
import sys, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import plain, read_stdin

many = sys.argv[1] == "many"
text = plain(read_stdin().decode("utf-8", "replace")).replace("\r", "")
if not text.endswith("\n"):
    sys.exit("the last row is not ended")
rows = text[:-1].split("\n")
said = [r for r in rows if r]
if (len(said) > 1) != many:
    sys.exit(f"{len(said)} row(s): not the case this is about")
ends = [rows[0] == "", rows[-1] == ""]
if ends != [many, many]:
    sys.exit(f"blank before and after: {ends}, of {len(said)} row(s)")
if "\n\n\n" in text:
    sys.exit("two blank lines in a row")
left = {len(re.match(r"^( [^ ]{1,2} {1,2}| *)", r).group(0)) for r in said}
if min(left) != 4:
    sys.exit(f"text begins at columns {sorted(left)}")
PY
for cmd in "info $PKG" "list --all" "config" "use widthfixture" "--help"; do
  # shellcheck disable=SC2086
  RAW="$RUNTIME_DIR/space.raw" ON_TERMINAL 100 $cmd >/dev/null || true
  msg="$(python3 "$BIN_DIR/check_space.py" many < "$RUNTIME_DIR/space.raw" 2>&1)" || fail "S8: \`xlings $cmd\`: $msg"
done
RAW="$RUNTIME_DIR/space.raw" ON_TERMINAL 100 use widthfixture 2.0.0 >/dev/null || true
msg="$(python3 "$BIN_DIR/check_space.py" one < "$RUNTIME_DIR/space.raw" 2>&1)" || fail "S8: a switch: $msg
$(cat "$RUNTIME_DIR/space.raw")"
RUN 0 use widthfixture 1.0.0 >/dev/null 2>&1 || fail "S8: the switch back failed"

log "S9: a wide window is used"
out="$(ON_TERMINAL 200 info "$PKG" || true)"
grep -qE '^    A fixture whose description .* must survive intact$' <<<"$out" || fail "S9: a sentence of 118 columns is broken in a window of 200:
$out"

# ── S5: active version is a glyph, and the next step is stated ──────
log "S5: the active version is marked without colour, and a hint follows"
out="$(RUN 100 use widthfixture 2>&1 || true)"
grep -q 'xlings use widthfixture <version>' <<<"$out" \
  || fail "S5: no next-step hint:
$out"
msg="$(printf '%s\n' "$out" | python3 "$BIN_DIR/check_active_marker.py")" \
  || fail "S5: $msg
$out"

# ── S6: one glyph table ─────────────────────────────────────────────
log "S6: glyphs come only from modules/terminal/src/glyph.cppm"
# Two glyphs stand for the rule, in both spellings (literal and \x-escaped):
#
#   U+24D8 ⓘ — the coverage bet the table explicitly refuses, and what
#               `self doctor` used to spell inline;
#   U+26A0 ⚠ — the other label glyph doctor owned, and the one a second,
#               dead icon table in src/platform/ also carried.
#
# Neither appears in ordinary prose, so a hit outside the table is a real
# regression rather than a comment. The other marks (→, ·) are left out on
# purpose: they are common in comments and checking them is all noise.
GOVERNED='ⓘ|\\xe2\\x93\\x98|⚠|\\xe2\\x9a\\xa0'
GLYPH_TABLE='modules/terminal/src/glyph.cppm'
SOURCES=("$ROOT_DIR/src" "$ROOT_DIR/libxlings" "$ROOT_DIR/modules" "$ROOT_DIR/apps")
if grep -rnE "$GOVERNED" "${SOURCES[@]}" --include='*.cppm' --include='*.cpp' 2>/dev/null \
     | grep -v "$GLYPH_TABLE" | grep -q .; then
  grep -rnE "$GOVERNED" "${SOURCES[@]}" --include='*.cppm' --include='*.cpp' 2>/dev/null \
    | grep -v "$GLYPH_TABLE"
  fail "S6: a governed glyph was spelled outside $GLYPH_TABLE"
fi

log "PASS: terminal output contract holds"
