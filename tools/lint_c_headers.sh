#!/usr/bin/env bash
# C headers are read in a few binding modules and imported everywhere else
# (AGENTS.md "C headers stay in their binding modules"): a header #included
# where a name is used spreads its macros and declarations into every unit
# that includes it; a module exports just the names, macros as constants.
#
# In base/, luban/ and apps/, an #include is allowed only in:
#   base/{subos,hostdoor,libs}/*/src/{posix,linux,macos,windows}.cpp  a base library's unit for one target, which the
#                                              manifest selects (luban.hostdoor.host)
#   base/platform/src/                         the platform module: system headers and calls
#   base/subos/src/host/                       the SubOS' units for one target (the confined worker's start)
#   base/libs/testkit/src/sys/                 the test kit's system binding (luban.testkit.sys)
#                                              (tools/lint_platform_branches.sh, lint_platform_headers.sh)
#   luban/xdesk/*/src/native/                  xdesk.native.wayland / .text (xkbcommon,
#                                              pixman, FreeType, HarfBuzz, wlroots' missing two)
#   luban/{hal,adapters,libs}/*/src/native/   a library's binding to its platform (openhal-host)
#   base/services/*/src/backend/              a service's backends, the only place it meets a platform (xbus)
#                                              or C library (imkit.imgui: Dear ImGui)
#   luban/os/window/src/                       SDL and Dear ImGui's backends
#   luban/os/vm/src/native/                    a hypervisor's binding (Virtualization.framework)
# Tests (any tests/ directory) include the test framework's headers.
# (src/ and modules/: tools/lint_platform_headers.sh.)
set -euo pipefail
cd "$(dirname "$0")/.."

hits="$(grep -rnE '^[[:space:]]*#[[:space:]]*(include|import)' base luban apps --include='*.cpp' --include='*.cppm' --include='*.mm' \
        | grep -v '/tests/' \
        | grep -vE '^base/(subos|hostdoor|libs)/[^/]+/src/(posix|linux|macos|windows)\.cpp:' \
        | grep -v '^base/platform/src/' | grep -v '^base/subos/src/host/' | grep -v '^base/libs/testkit/src/sys/' \
        | grep -vE '^luban/(hal|adapters|libs)/[^/]+/src/native/' | grep -vE '^base/services/[^/]+/src/backend/' \
        | grep -vE '^luban/xdesk/[^/]+/src/native/' \
        | grep -v '^luban/os/window/src/' \
        | grep -v '^luban/os/vm/src/native/' || true)"
if [[ -n "$hits" ]]; then
    echo "C headers outside their binding modules:"
    echo "$hits" | sed 's/^/  /'
    echo "export what is needed from the binding module (or add one) and import it"
    exit 1
fi
echo "C headers lint: PASS (luban/ and apps/ include only in binding modules)"
