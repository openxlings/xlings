#!/usr/bin/env bash
# A process of a CI run that ends by a signal leaves its core and the stack of each of its
# threads in the run's report (xlings#780: a SubOS performance case ended with 139 once in
# acceptance, and nothing of it was kept).
#
#   tools/ci/core_capture.sh arm <dir>              before the run: every core of the machine goes to <dir>
#   tools/ci/core_capture.sh stacks <dir> <report>  after it: <report>/<core>.txt, each thread's stack
#
# The kernel hands a core to a program (`|` in core_pattern) in the machine's own namespaces, so
# a process that crashed inside a sandbox's mount and user namespaces is caught as well; a core
# file written by name would land inside the sandbox, where the report never looks.
set -euo pipefail

cmd="${1:?arm|stacks}"
dir="${2:?directory}"

case "$cmd" in
arm)
    mkdir -p "$dir"
    chmod 0777 "$dir"
    handler=/usr/local/bin/xlings-ci-core
    sudo tee "$handler" > /dev/null <<EOF
#!/bin/sh
# %P %e %s: the pid in the machine's namespace, the program's name, the signal.
exec cat > "$dir/core.\$2.\$1.sig\$3"
EOF
    sudo chmod 0755 "$handler"
    echo "|$handler %P %e %s" | sudo tee /proc/sys/kernel/core_pattern > /dev/null
    # The run's own processes and what they start inherit the limit.
    echo "core_pattern: $(cat /proc/sys/kernel/core_pattern)"
    ;;
stacks)
    report="${3:?report directory}"
    shopt -s nullglob
    cores=("$dir"/core.*)
    if (( ${#cores[@]} == 0 )); then
        echo "no core was written"
        exit 0
    fi
    command -v gdb > /dev/null || sudo apt-get install -y gdb > /dev/null  # host-dep-ok: the debugger that reads a CI run's cores
    mkdir -p "$report"
    for core in "${cores[@]}"; do
        # The program's path, as the core records it (`execfn`).
        exe="$(file -b "$core" | sed -n "s/.*execfn: '\([^']*\)'.*/\1/p")"
        out="$report/$(basename "$core").txt"
        {
            echo "core: $core"
            echo "program: ${exe:-unknown}"
            if [[ -n "$exe" && -f "$exe" ]]; then
                gdb -batch -nx -ex "set pagination off" -ex "info threads" -ex "thread apply all bt full" "$exe" "$core" 2>&1
            else
                gdb -batch -nx -ex "set pagination off" -ex "info threads" -ex "thread apply all bt" -c "$core" 2>&1
            fi
        } > "$out"
        echo "::warning::a process ended by a signal: $(basename "$core"); its threads' stacks are in $out"
    done
    ;;
*)
    echo "usage: core_capture.sh arm <dir> | stacks <dir> <report>" >&2
    exit 2
    ;;
esac
