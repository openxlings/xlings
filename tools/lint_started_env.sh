#!/usr/bin/env bash
# A start states its environment (design 2026-12-11, D64).
#
# A program's environment is a parameter of its start: openkal records the one a program was
# started with, mcpplibs.os reads that one, and a start that states none passes it on. xlings
# changes what its started programs receive (`platform::set_env_variable`: a trace, the home,
# a search path) and xlings.platform holds that environment, so every start in a program that
# uses xlings.platform states it: through xlings.platform, with `with_live_environment`, or
# with an environment of its own (`clear_env`). A start through mcpplibs.os that states none
# would hand the program the environment xlings was started with, without those changes.
#
# Checked: each `os::process::process::spawn(` / `os::process::run(` in src/, modules/ (but
# modules/platform, which states it itself) and the programs of luban/ that use xlings.platform
# (luban/os, luban/host, luban/env) has `with_live_environment` or `clear_env` in the 60 lines
# before it. A library (base/, luban/hal, luban/adapters, luban/libs, luban/xdesk) changes no environment and is not checked:
# what it starts on its caller's behalf takes the environment as a parameter (hostdoor::start).
set -euo pipefail
cd "$(dirname "$0")/.."

dirs=()
for d in src modules luban/os luban/host luban/env; do [[ -d "$d" ]] && dirs+=("$d"); done
fail=0
while IFS=: read -r file line _; do
    [[ "$file" == modules/platform/* ]] && continue
    from=$(( line > 60 ? line - 60 : 1 ))
    if ! sed -n "${from},${line}p" "$file" | grep -qE 'with_live_environment|clear_env'; then
        echo "  $file:$line: a start that states no environment"
        fail=1
    fi
done < <(grep -rnE 'os::process::process::spawn\(|os::process::run\(' "${dirs[@]}" --include='*.cpp' --include='*.cppm' || true)

if [[ $fail -ne 0 ]]; then
    echo "started-environment lint: FAIL"
    echo "state the environment: platform_impl::with_live_environment(o), or o.clear_env with the env it is given"
    exit 1
fi
echo "started-environment lint: PASS (every start in a program of xlings.platform states its environment)"
