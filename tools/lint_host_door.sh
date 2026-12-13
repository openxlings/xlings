#!/usr/bin/env bash
# What the host system answers about who a program runs as, owners and administrator rights is
# the host door's (design 2026-12-12-host-door-design.md, HD5): its provider on a host is
# base/hostdoor/host, and xlings asks it through xlings.subos.door. Nothing else reads the
# effective identity, the user database or sudo's variables, or asks for rights itself. The
# sandbox's own units in base/platform (a started process's identity, a root's ownership:
# the SubOS environment's, X3d) are the one other place.
set -euo pipefail
cd "$(dirname "$0")/.."
# (getuid names a per-user directory, a convention of the runtime directory, not an identity question.)
pattern='\b(geteuid|getpwnam|getpwuid|SUDO_UID|SUDO_GID|SUDO_USER|ShellExecuteExW|TokenElevation)\b'
allowed='^(base/hostdoor/host/|base/platform/src/os/host/(process_posix|isolation_linux)\.cpp|base/libs/testkit/src/sys/)'
bad=$(grep -rnE "$pattern" --include='*.cpp' --include='*.cppm' src modules luban apps base 2>/dev/null \
      | grep -vE '^[^:]+:[0-9]+:\s*//' | grep -vE "$allowed" || true)
if [ -n "$bad" ]; then
  echo "host door lint: these lines ask the system who runs or for rights outside the host door:"
  echo "$bad"
  exit 1
fi
echo "host door lint: PASS (identity, owners and rights only in base/hostdoor/host)"
