#!/usr/bin/env bash
# Lint: no preprocessor branch and no macro in the product's C++ (design 2026-12-11, principle 20,
# D26; AGENTS.md, "System headers and calls live in base/platform").
#
# Two rules:
#
#   1. No #if / #ifdef / #ifndef / #elif / #define / #undef / #pragma in src, modules, apps and
#      luban. A platform is `if constexpr` over mcpplibs.os' constants; what only one target has
#      is a unit its manifest selects (`[target.<os>.build] sources`, e.g.
#      base/platform/src/os/host/); a flag a library's header asks for is the manifest's
#      `cxxflags`. A binding unit reads its headers with #include, and nothing else.
#
#   2. Inside base/platform, an interface unit (.cppm) includes no system header. The system
#      headers belong to the implementation unit that makes the call, so they are parsed once, by
#      one unit, and a partition's interface reads the same on every platform.
#
#   3. The system a package is for is the home's (xlings.core.system, design 2026-12-25 §12.2), not the
#      program's. A read of the program's own system or architecture is about this machine, and is listed
#      below with the number of lines of its file that make it; a new one is refused.
#
# tests/ and luban/tests/ have no preprocessor at all (lint_test_tree.sh).
set -euo pipefail
cd "$(dirname "$0")/.."

bad=0
reads='platform::(build\(\)\.(os|arch)|build_arch\(\)|os_name\(\))'

directive='^[[:space:]]*#[[:space:]]*(if|ifdef|ifndef|elif|else|endif|define|undef|pragma)\b'
while IFS= read -r hit; do
  [[ -n "$hit" ]] || continue
  echo "::error::a preprocessor branch or macro (if constexpr over mcpplibs.os, a unit the manifest selects, or the manifest's cxxflags): $hit"
  bad=$((bad + 1))
done < <(grep -rnE --include='*.cpp' --include='*.cppm' "$directive" libxlings src modules apps 2>/dev/null || true)

# This machine's: the program's own file names, the machine's loader and images, what runs here.
declare -A own=(
  [libxlings/src/core/system.cppm]=1               # machine_system()
  [libxlings/src/core/config.cpp]=1                # this program's name
  [libxlings/src/core/home_identity.cppm]=1        # this program's name
  [libxlings/src/core/subos/carrier_image.cpp]=3   # images this machine runs
  [libxlings/src/core/subos/sandbox.cpp]=1         # this machine's user variable
  [libxlings/src/core/xvm/shim.cpp]=4              # this machine's loader and program names
  [libxlings/src/core/xim/commands_install.cpp]=1  # emulation of this program
  [libxlings/src/core/xim/commands_remove.cpp]=1   # emulation of this program
  [libxlings/src/core/xim/lua_boundary.cpp]=1      # the standard loader of this root
  [libxlings/src/core/xself/init.cpp]=1            # this program's name
  [src/cli.cpp]=1                                  # what the running program reports of itself
)
while IFS=' ' read -r count file; do
  if [ "$count" -gt "${own[$file]:-0}" ]; then
    echo "::error::$file reads the program's own system or architecture: a package's are Config::system()'s (xlings.core.system)"
    grep -nE "$reads" "$file" | grep -vE '^[0-9]+:[[:space:]]*//' || true
    bad=$((bad + 1))
  fi
done < <(grep -rnE --include='*.cpp' --include='*.cppm' "$reads" libxlings/src src 2>/dev/null \
           | grep -vE '^[^:]+:[0-9]+:[[:space:]]*//' | cut -d: -f1 | sort | uniq -c | sed 's/^ *//')

if [ "$bad" -gt 0 ]; then
  echo "platform branch lint: FAIL ($bad finding(s))"
  exit 1
fi
echo "platform branch lint: PASS (no preprocessor branch or macro; no new read of the program's own system)"
