#!/usr/bin/env bash
# System headers are read in base's platform module (luban.platform, luban-os/base) and nowhere in
# xlings: src/, modules/ and apps/ ask it. A header here means a second, private copy of an OS call --
# the shape this rule removes. tests/ has its own rule (tools/lint_test_tree.sh); the C library
# headers that only carry `stdout` / `stderr` / time functions (<cstdio>, <cstdlib>, <ctime>) are
# standard C++, no OS in them.
set -euo pipefail
cd "$(dirname "$0")/.."

pattern='#[[:space:]]*include[[:space:]]*<(unistd|fcntl|poll|sched|signal|csignal|cerrno|cstring|cstddef|dirent|pwd|grp|termios|pty|spawn|crt_externs|io|windows|winsock2|ws2tcpip|sys/[^>]+|linux/[^>]+|mach/[^>]+)(\.h)?>|#[[:space:]]*include[[:space:]]*<time\.h>'
hits="$(grep -rnE "$pattern" libxlings src modules apps --include='*.cpp' --include='*.cppm' || true)"
if [[ -n "$hits" ]]; then
    echo "platform headers in xlings:"
    echo "$hits" | sed 's/^/  /'
    echo "add what is needed to luban.platform (luban-os/base: platform/src/<area>/) and import it"
    exit 1
fi
echo "platform headers lint: PASS (no system header in xlings: the platform is base's)"
