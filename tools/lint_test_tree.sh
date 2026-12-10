#!/usr/bin/env bash
# Lint: the test tree is modules without the preprocessor (design 2026-12-11, principle 20, D25,
# D26, §16.1).
#
#   - No file of tests/ or luban/tests/ reads a header, branches with #if / #ifdef or defines a
#     macro. A test branches on the platform with `if constexpr` over mcpplibs.os' constants or
#     states it as mtest's `only{}` / `except{}`; it imports what it uses.
#   - The system calls a test makes below mcpplibs.os come from xlings.test.support.sys, whose
#     implementation units (tests/support/src/sys/<system>.cpp, chosen by the manifest per target)
#     are the only files here that read a system header.
#
# Not C++ of the tests: the fixtures (tests/fixtures, tests/e2e/fixtures) and the programs the
# runtime tests build (tests/e2e/runtime).
set -euo pipefail
cd "$(dirname "$0")/.."

# A header-only library that has no module yet: allowed in the one file that reads it until its
# mwrap module exists, with the task that removes the line.
allowed=(
    'tests/unit/test_ui_layout.cpp:#include "ftxui/dom/elements.hpp"'   # U7: mcpplibs.mwrap.ftxui
)

hits="$(grep -rnE '^[[:space:]]*#[[:space:]]*(include|if|ifdef|ifndef|elif|else|endif|define|undef|pragma)\b' \
          tests luban/tests --include='*.cpp' --include='*.cppm' \
        | grep -v '^tests/fixtures/' | grep -v '^tests/e2e/fixtures/' | grep -v '^tests/e2e/runtime/' \
        | grep -vE '^tests/support/src/sys/[a-z]+\.cpp:' || true)"
bad=0
while IFS= read -r hit; do
    [[ -n "$hit" ]] || continue
    file="${hit%%:*}"; rest="${hit#*:}"; text="${rest#*:}"
    ok=0
    for a in "${allowed[@]}"; do [[ "$file:$text" == "$a" ]] && ok=1; done
    [[ "$ok" == 1 ]] && continue
    echo "::error file=$file::the test tree has no preprocessor (if constexpr over mcpplibs.os, mtest's only{}/except{}, an import): $hit"
    bad=$((bad + 1))
done <<< "$hits"
if [[ "$bad" -gt 0 ]]; then
    echo "test tree lint: FAIL ($bad line(s))"
    exit 1
fi
echo "test tree lint: PASS (modules, no preprocessor; system headers only in xlings.test.support.sys)"
