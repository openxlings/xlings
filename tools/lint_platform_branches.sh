#!/usr/bin/env bash
# Lint: no preprocessor branch and no macro in the product's C++ (design 2026-12-11, principle 20,
# D26; AGENTS.md, "System headers and calls live in modules/platform").
#
# Two rules:
#
#   1. No #if / #ifdef / #ifndef / #elif / #define / #undef / #pragma in src, modules, apps and
#      luban. A platform is `if constexpr` over mcpplibs.os' constants; what only one target has
#      is a unit its manifest selects (`[target.<os>.build] sources`, e.g.
#      modules/platform/src/os/host/); a flag a library's header asks for is the manifest's
#      `cxxflags`. A binding unit reads its headers with #include, and nothing else.
#
#   2. Inside modules/platform, an interface unit (.cppm) includes no system header. The system
#      headers belong to the implementation unit that makes the call, so they are parsed once, by
#      one unit, and a partition's interface reads the same on every platform.
#
# tests/ and luban/tests/ have no preprocessor at all (lint_test_tree.sh).
set -euo pipefail
cd "$(dirname "$0")/.."

bad=0

directive='^[[:space:]]*#[[:space:]]*(if|ifdef|ifndef|elif|else|endif|define|undef|pragma)\b'
while IFS= read -r hit; do
  [[ -n "$hit" ]] || continue
  echo "::error::a preprocessor branch or macro (if constexpr over mcpplibs.os, a unit the manifest selects, or the manifest's cxxflags): $hit"
  bad=$((bad + 1))
done < <(grep -rnE --include='*.cpp' --include='*.cppm' "$directive" src modules apps luban 2>/dev/null \
           | grep -v '^luban/tests/' || true)

while IFS= read -r hit; do
  echo "::error::system header in a platform interface unit (move it to the .cpp that calls it): $hit"
  bad=$((bad + 1))
done < <(grep -rnE --include='*.cppm' '^[[:space:]]*#[[:space:]]*include[[:space:]]*<' modules/platform/src 2>/dev/null \
           | grep -vE '#[[:space:]]*include[[:space:]]*<c[a-z]+>' || true)

if [ "$bad" -gt 0 ]; then
  echo "platform branch lint: FAIL ($bad finding(s))"
  exit 1
fi
echo "platform branch lint: PASS (no preprocessor branch or macro in the product's C++)"
