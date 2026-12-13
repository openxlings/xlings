#!/usr/bin/env bash
# System headers live in base/platform (AGENTS.md "Platform code lives in
# luban.platform"). Everything else asks it: a header here means a second,
# private copy of an OS call -- the shape this rule removes.
#
# Allowed outside it:
#   - tests/, luban/tests/ and the test kit's binding (base/libs/testkit/src/sys): the test tree has its own rule
#     (tools/lint_test_tree.sh: its one binding module, luban.testkit.sys);
#   - the C library headers that only carry `stdout` / `stderr` / time
#     functions (<cstdio>, <cstdlib>, <ctime>) -- standard C++, no OS in them.
set -euo pipefail
cd "$(dirname "$0")/.."

pattern='#[[:space:]]*include[[:space:]]*<(unistd|fcntl|poll|sched|signal|csignal|cerrno|cstring|cstddef|dirent|pwd|grp|termios|pty|spawn|crt_externs|io|windows|winsock2|ws2tcpip|sys/[^>]+|linux/[^>]+|mach/[^>]+)(\.h)?>|#[[:space:]]*include[[:space:]]*<time\.h>'
# base/ and luban/ too; a base library's unit for one target (base/{subos,hostdoor,libs}/*/src/{posix,linux,macos,windows}.cpp:
# luban.hostdoor.host; base/subos/src/host/: the confined worker's start) is the library's,
# since base is used without luban.platform, and so is a library's binding to
# its platform (luban/{hal,adapters,libs}/*/src/native/, a service's base/services/*/src/backend/), a hypervisor's binding
# (luban/os/vm/src/native/) and the desktop's Wayland binding (luban/xdesk/*/src/native/: the descriptors
# libwayland and wlroots take, design 2026-12-12 D63).
hits="$(grep -rnE "$pattern" src modules apps base luban --include='*.cpp' --include='*.cppm' \
        | grep -v '^base/platform/' | grep -v '^luban/tests/' | grep -v '^base/libs/testkit/src/sys/' \
        | grep -vE '^base/(subos|hostdoor|libs)/[^/]+/src/(posix|linux|macos|windows)\.cpp:' \
        | grep -v '^base/subos/src/host/' \
        | grep -vE '^luban/(hal|adapters|libs)/[^/]+/src/native/' | grep -vE '^base/services/[^/]+/src/backend/' \
        | grep -vE '^luban/xdesk/[^/]+/src/native/' \
        | grep -v '^luban/os/vm/src/native/' || true)"
if [[ -n "$hits" ]]; then
    echo "platform headers outside base/platform:"
    echo "$hits" | sed 's/^/  /'
    echo "add what is needed to luban.platform (a partition under base/platform/src/<area>/)"
    exit 1
fi
echo "platform headers lint: PASS (system headers only in base/platform)"
