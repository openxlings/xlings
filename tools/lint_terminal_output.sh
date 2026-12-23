#!/usr/bin/env bash
# Lint: what a person sees is written in one place (docs/specs/terminal-output.md §2, §5, §6).
#
#   write    a stream written outside modules/terminal and modules/ui: `log::` or a data event says it
#   escape   a terminal sequence written outside modules/terminal
#   icon     a symbol of the glyph table spelled out
#   layout   the text of a status call that brings its own indentation or line break
#
# A document for a program is not a person's output: a line that writes `.dump(` is let through, and the
# writers of other formats are listed below with their reason. The native programs of apps/ run before any
# of this is there, and are not looked at. An entry that excuses nothing fails too.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

exceptions() {
  cat <<'TABLE'
write	src/interface.cpp	the NDJSON interface: events on stdout, whose own output is told apart from them
write	src/main.cpp	before any front exists, or while it is being taken down
write	src/cli.cpp	completion candidates, generated pages and the version line, each read by a program
write	libxlings/src/core/log.cpp	the plain text's writer
write	libxlings/src/core/subos/cmd.cpp	shell code, evaluated by the shell that asked for it
write	libxlings/src/core/subos/configure.cpp	JSON reports
write	libxlings/src/core/subos/audit.cpp	the broker's lines, in the session's own transcript
write	libxlings/src/core/subos/run.cpp	the exit report of `subos run --json`
write	libxlings/src/core/subos/sandbox.cpp	flushed before another program takes the terminal
write	libxlings/src/core/subos/root/root_shared.cppm	another program's output, passed through
write	libxlings/src/core/subos/domain/domain_producer.cpp	another program's output, passed through
write	libxlings/src/core/clipboard.cpp	wl-copy and wl-paste stand-ins: their errors, as those tools print them
write	libxlings/src/core/xself/update.cpp	another program's output, passed through
write	libxlings/src/core/xself/doctor.cpp	flushed before another program takes the terminal
write	libxlings/src/core/xim/index.cpp	a recipe's stray output, kept out of the protocol
write	libxlings/src/compat/companions.cpp	stage 0, before a home exists
escape	libxlings/src/core/clipboard.cpp	OSC 52 is the copy itself
escape	modules/dots/src/screen.cpp	the sixteen colours a terminal has of its own, for a program without a theme (mcpp)
icon	libxlings/src/core/subos/configure.cpp	the laid out report of `subos check`, read by scripts
icon	libxlings/src/core/xself/oplog.cpp	the laid out trace of `self log`, read by scripts
TABLE
}

# <rule>\t<file>\t<line>\t<text>
found() {
  local scan=(grep -rnE --include='*.cpp' --include='*.cppm')
  local at=(libxlings/src src modules)
  local code='^[^:]+:[0-9]+:[[:space:]]*//'
  emit() { grep -vE "$code" | grep -vE '^(modules/[^:]*/tests/)' | sed -E "s/^([^:]+):([0-9]+):[[:space:]]*(.*)/$1\t\1\t\2\t\3/"; }
  { "${scan[@]}" 'std::(print|println|fputs|fwrite|fputc|puts|fprintf|printf)\(|std::(cout|cerr|clog)\b' "${at[@]}" || true; } \
    | { grep -vE '^modules/(terminal|ui)/|\.dump\(' || true; } | { emit write || true; }
  { "${scan[@]}" '"[^"]*(\\033|\\x1b|\\e)[][]' "${at[@]}" || true; } | { grep -vE '^modules/terminal/' || true; } | { emit escape || true; }
  { "${scan[@]}" '"[^"]*(✓|✗|⚠|▸|▾|◆|⊕|○|›|⠢|⠕|⠼|⠶|⠿)' "${at[@]}" || true; } | { grep -vE '^modules/terminal/' || true; } | { emit icon || true; }
  { "${scan[@]}" 'log::(println|detail|result|done|failed|caution|total|pulse|next|step)\((std::format\()?"( |\\n|\\t)|log::(info|warn|error)\("\\n' "${at[@]}" || true; } | { emit layout || true; }
}

lint() {
  local bad=0 rule file line text reason
  declare -A excused used
  while IFS=$'\t' read -r rule file reason; do excused["$rule $file"]="$reason"; done < <(exceptions)
  while IFS=$'\t' read -r rule file line text; do
    [ -n "${rule:-}" ] || continue
    if [ -n "${excused["$rule $file"]:-}" ]; then used["$rule $file"]=1; continue; fi
    echo "::error file=$file,line=$line::$rule: $text"
    bad=$((bad + 1))
  done < <(found)
  if [ "${1:-}" != samples ]; then
    for rule in "${!excused[@]}"; do
      [ -n "${used[$rule]:-}" ] || { echo "::error::the exception '$rule' excuses nothing"; bad=$((bad + 1)); }
    done
  fi
  return $((bad > 0))
}

# Each rule catches what it is for, and lets through what it is not.
samples() {
  local dir; dir=$(mktemp -d); trap 'rm -rf "$dir"' RETURN
  mkdir -p "$dir/src" "$dir/libxlings/src" "$dir/modules"
  cd "$dir"
  local n=0
  expect() { # <0|1> <name> <line of code>
    printf '%s\n' "$3" > src/sample.cpp
    local rc=0; lint samples > /dev/null || rc=1
    [ "$rc" = "$1" ] || { echo "::error::the sample '$2' is judged $rc"; n=$((n + 1)); }
  }
  expect 1 write  'std::println(std::cerr, "gone");'
  expect 1 write  'std::cout << name;'
  expect 0 json   'std::println(std::cout, "{}", out.dump());'
  expect 0 said   'log::println("{} is here", name);'
  expect 1 escape 'log::println("\033[1mhere");'
  expect 1 icon   'log::println("✓ here");'
  expect 1 layout 'log::println("  here");'
  expect 1 layout 'log::done("\nhere");'
  expect 0 note   '// std::println(std::cerr, "a comment")'
  return $((n > 0))
}

samples
cd "$ROOT"
if lint; then echo "terminal output: ok"; else exit 1; fi
