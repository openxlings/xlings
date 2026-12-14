#!/usr/bin/env bash
# xlings' functional code names no program of luban (design 2026-12-14 D98): what an instance's owner is
# and what it runs are declared in its owner file and by the packages installed, not spelled here.
# The words of the command a person is told to run live in one table, libxlings/src/core/owner_commands.cpp (and
# the diagnostic codes' rows in libxlings/src/core/diag_codes.cpp), and the code kept for machines of an older release lives under compat/.
set -euo pipefail
cd "$(dirname "$0")/.."

# A program of luban as a name: a quoted "luban", "luban-init" or "xbus", a path through bin/luban,
# or the command words luban's front end answers (new, enter, run, ...) in a string.
pattern='"luban(-init)?"|/ "luban|bin/luban|"xbus"|[ "(]luban (new|enter|run|stop|status|boot|export|rollback|history|upgrade)\b'
allow='^(libxlings/src/core/diag_codes\.cpp|libxlings/src/core/owner_commands\.cpp|libxlings/src/compat/)'

found=$(grep -rnE "$pattern" libxlings src modules apps --include='*.cpp' --include='*.cppm' 2>/dev/null \
    | grep -vE "$allow" | grep -vE '^[^:]+:[0-9]+:\s*//' || true)
if [[ -n "$found" ]]; then
    echo "xlings' code names a program of luban outside the diagnostic table and compat/:" >&2
    echo "$found" >&2
    exit 1
fi
echo "owner names lint: PASS"
