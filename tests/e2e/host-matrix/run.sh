#!/usr/bin/env bash
# The host matrix on THIS machine (Luban OS design part 2 §5).
#
#   tests/e2e/host-matrix/run.sh --tarball <xlings release .tar.gz> --evidence <dir>
#                            [--index <xim-pkgindex checkout>] [--scenarios "a b"] [--mirror GLOBAL|CN]
#                            [--suite <dir of scenarios> --luban <luban binary>]
#
# xlings' scenarios are here; another project adds its own (--suite: its scenarios/*.sh, sourcing
# ../lib.sh as these do) and its program beside xlings in the user's home (--luban: luban-os/luban's
# integration runs its scenarios this way).
#
# Runs as the machine's administrator (root, or a user sudo lets through).
# It makes an ORDINARY user -- no sudo at all, which is what a user's
# machine and an agent have -- installs the build under test for that user
# the way quick_install does (`self install` from the release tarball), and
# runs each scenario as that user. A scenario that needs the one-time
# isolation setup exits 3 having recorded the command it was told; the
# administrator runs it here and the scenario runs again. The evidence (one
# NDJSON per scenario, host.json, summary.md) goes to --evidence.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
tarball="" evidence="" index="" mirror="${HM_MIRROR:-GLOBAL}"
scenarios="install doctor presets proxy nat clipboard hookrt"
suite="" luban=""
user="${HM_USER:-hm}"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --tarball) tarball="$(realpath "$2")"; shift 2 ;;
        --evidence) evidence="$2"; shift 2 ;;
        --index) index="$(realpath "$2")"; shift 2 ;;
        --scenarios) scenarios="$2"; shift 2 ;;
        --mirror) mirror="$2"; shift 2 ;;
        --suite) suite="$(realpath "$2")"; shift 2 ;;
        --luban) luban="$(realpath "$2")"; shift 2 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[[ -f "$tarball" && -n "$evidence" ]] || { echo "usage: run.sh --tarball <file> --evidence <dir> [--index <dir>]" >&2; exit 2; }
mkdir -p "$evidence"; evidence="$(realpath "$evidence")"

as_root() { if [[ $EUID -eq 0 ]]; then "$@"; else sudo "$@"; fi; }
# From nowhere in particular: a directory with a .xlings.json (this checkout)
# would make every command a project's.
cd /
userhome="/home/$user"
work="$userhome/hm"
as_user() {   # env assignments, then the command
    as_root runuser -u "$user" -- env -i HOME="$userhome" USER="$user" LOGNAME="$user" LANG=C.UTF-8 TERM=dumb \
        PATH="$userhome/.xlings/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin" "$@"
}

echo "== host matrix: $(. /etc/os-release; echo "$PRETTY_NAME"), kernel $(uname -r), user $user (no sudo)"
id "$user" >/dev/null 2>&1 || as_root useradd -m -s /bin/bash "$user"
for g in sudo wheel admin; do as_root gpasswd -d "$user" "$g" >/dev/null 2>&1 || true; done
as_root rm -rf "$work"
as_root mkdir -p "$work/state" "$work/evidence" "$work/xlings"
as_root cp -r "$here" "$work/suite"
if [[ -n "$suite" ]]; then
    for f in "$suite"/*.sh; do   # a suite adds scenarios; it never replaces one of xlings'
        [[ ! -e "$work/suite/scenarios/$(basename "$f")" ]] || { echo "--suite: $(basename "$f") is an xlings scenario's name" >&2; exit 2; }
        as_root cp "$f" "$work/suite/scenarios/"
    done
fi
as_root cp "$tarball" "$work/xlings.tar.gz"
[[ -n "$index" ]] && as_root cp -r "$index" "$work/index"
as_root chown -R "$user:" "$work"
if as_user sudo -n true >/dev/null 2>&1; then echo "$user can sudo: not a user's machine" >&2; exit 2; fi

# The build under test, as quick_install installs it.
as_user bash -c "cd '$work/xlings' && tar -xzf ../xlings.tar.gz && cd */ && ./bin/xlings self install </dev/null" \
    > "$evidence/install.log" 2>&1 || { tail -30 "$evidence/install.log"; echo "self install failed" >&2; exit 1; }
if [[ -n "$luban" ]]; then
    as_root install -m 0755 -o "$user" "$luban" "$userhome/.xlings/bin/luban"
    as_root install -m 0755 -o "$user" "$luban" "$userhome/.xlings/bin/luban-init"
fi
as_user "$userhome/.xlings/bin/xlings" config --mirror "$mirror" >/dev/null
# What the scenarios' fixtures run on (a SOCKS proxy, a JSON edit): python,
# from xlings -- a home of its own, not the user's -- never the machine's
# package manager (bare.sh installed nothing of it).
as_user env XLINGS_HOME="$work/tools" XLINGS_NON_INTERACTIVE=1 "$userhome/.xlings/bin/xlings" install -y xim:python \
    </dev/null > "$evidence/python.log" 2>&1 || { tail -20 "$evidence/python.log"; echo "xlings install python failed" >&2; exit 1; }
py="$(ls "$work"/tools/data/xpkgs/xim-x-python/*/bin/python3 | head -1)"
[[ -x "$py" ]] || { echo "no python3 in the tools home" >&2; exit 1; }
if [[ -n "$index" ]]; then
    # The index under test (a PR's checkout) instead of the published one.
    as_user "$py" -c '
import json, sys
p = sys.argv[1]
cfg = json.load(open(p))
cfg["index_repos"] = [{"name": "xim", "url": sys.argv[2]}]
json.dump(cfg, open(p, "w"), indent=2)
' "$userhome/.xlings/.xlings.json" "$work/index"
fi
as_user env HM_EVIDENCE="$work/evidence" HM_STATE="$work/state" bash -c "source '$work/suite/lib.sh'; host_facts"

declare -A result
setup_done=""
for s in $scenarios; do
    echo "== $s"
    attempt() {
        as_user env HM_EVIDENCE="$work/evidence" HM_STATE="$work/state" HM_PYTHON="$py" HM_MIRROR="$mirror" ${setup_done:+HM_SETUP_DONE=1} \
            bash "$work/suite/scenarios/$s.sh"
    }
    set +e; attempt; rc=$?; set -e
    if [[ $rc -eq 3 ]]; then
        request="$(cat "$work/state/admin-request" 2>/dev/null || true)"
        echo "   one-time setup it asked for: $request"
        # As on a user's machine: the user runs the command, and it asks for
        # administrator rights through sudo (xlings.subos.elevation). The
        # user may use sudo for this step only -- the AppArmor restriction
        # does not apply to root, so the administrator running it would fix
        # nothing.
        as_root sh -c "echo '$user ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/hm-setup && chmod 440 /etc/sudoers.d/hm-setup"
        set +e
        as_user XLINGS_NON_INTERACTIVE=1 "$userhome/.xlings/bin/xlings" self doctor --isolation --fix -y \
            > "$evidence/setup.log" 2>&1
        setup_rc=$?
        set -e
        as_root rm -f /etc/sudoers.d/hm-setup "$work/state/admin-request"
        [[ $setup_rc -eq 0 ]] || { cat "$evidence/setup.log"; result[$s]=fail; continue; }
        setup_done=1
        set +e; attempt; rc=$?; set -e
    fi
    case $rc in
        0) result[$s]=pass ;;
        4) result[$s]=skip ;;
        *) result[$s]=fail ;;
    esac
done

as_root cp -r "$work/evidence/." "$evidence/"
as_root chown -R "$(id -u):$(id -g)" "$evidence"
{
    echo "| scenario | result |"
    echo "|---|---|"
    for s in $scenarios; do echo "| $s | ${result[$s]} |"; done
    echo
    echo "host: \`$(cat "$evidence/host.json")\`"
    [[ -n "$setup_done" ]] && echo "the one-time isolation setup was needed and done"
} > "$evidence/summary.md"
cat "$evidence/summary.md"
for s in $scenarios; do [[ "${result[$s]}" != fail ]] || exit 1; done
