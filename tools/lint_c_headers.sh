#!/usr/bin/env bash
# C headers are read in a few binding modules and imported everywhere else
# (AGENTS.md "C headers stay in their binding modules"): a header #included
# where a name is used spreads its macros and declarations into every unit
# that includes it; a module exports just the names, macros as constants.
#
# In the binary (src/) and apps/ (libxlings/ and modules/: tools/lint_platform_headers.sh) a C header is read in no unit: the
# libraries' headers are their binding modules', in mcpp-index's packages and base. Tests (any
# tests/ directory) include the test framework's headers.
set -euo pipefail
cd "$(dirname "$0")/.."

hits="$(grep -rnE '^[[:space:]]*#[[:space:]]*(include|import)' apps src --include='*.cpp' --include='*.cppm' --include='*.mm' \
        | grep -v '/tests/' || true)"
if [[ -n "$hits" ]]; then
    echo "C headers outside their binding modules:"
    echo "$hits" | sed 's/^/  /'
    echo "export what is needed from the binding module (or add one) and import it"
    exit 1
fi
echo "C headers lint: PASS (src/ and apps/ read no C header)"
