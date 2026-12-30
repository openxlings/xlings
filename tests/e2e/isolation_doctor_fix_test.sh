#!/usr/bin/env bash
# self doctor --isolation --fix on a stock Ubuntu 24.04 (#640's comment).
#
# CI-only, on a throwaway runner: it installs /usr/local/libexec/openkal-start and /usr/lib/xlings/bwrap,
# each with an AppArmor rule, with sudo. The kernel's user-namespace restriction is left exactly as the
# image ships it -- the whole point is that the repair works WITHOUT turning it off.
#
#   a. a home with no bwrap: openkal is told no, the doctor says so and offers the setup; --fix -y installs
#      openkal's helper alone, and a sandbox is entered with no bwrap anywhere;
#   0. a bwrap the home has beside it (made setuid here) cannot forbid nested user namespaces: the doctor is
#      not satisfied, and a policy that needs it refuses before the entry, with the fix;
#   1. an ordinary one cannot make a sandbox: it is unconfined, and AppArmor denies it user namespaces; the
#      doctor says so, names the restriction, and does not advise sysctl;
#   1c. nobody to ask (the interface): exit 2 with the setup's command as an error event;
#   2. --fix -y installs the root-owned copy and its profile;
#   3. what openkal does not give enters through /usr/lib/xlings/bwrap.
set -euo pipefail
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

[[ "$(cat /proc/sys/kernel/apparmor_restrict_unprivileged_userns 2>/dev/null)" == 1 ]] \
  || fail "this CI-only test needs AppArmor-restricted user namespaces"
sudo -n true || fail "needs non-interactive sudo"

BIN="$(find_xlings_bin)"
RUNTIME_DIR="$(runtime_home_dir isolation_doctor_fix)"
export XLINGS_HOME="$RUNTIME_DIR/home"
rm -rf "$RUNTIME_DIR"; mkdir -p "$XLINGS_HOME"
X() { ( cd /tmp && "$BIN" "$@" ); }

X self init >/dev/null
X subos new box >/dev/null

log "a. with no bwrap: openkal is refused by the restriction, and the setup lets it"
[[ ! -e /usr/bin/bwrap ]] || sudo mv /usr/bin/bwrap /usr/bin/bwrap.kept
set +e
none="$(X self doctor --isolation 2>&1)"; rc=$?
set -e
printf '%s\n' "$none" | sed 's/^/      | /'
[[ $rc -ne 0 ]] || fail "the doctor was satisfied where nothing can make a sandbox"
grep -q 'self doctor --isolation --fix' <<<"$none" || fail "the fix was not offered"
X self doctor --isolation --fix -y
[[ "$(stat -c '%u' /usr/local/libexec/openkal-start)" == 0 ]] || fail "the helper is not root's"
[[ ! -e /usr/lib/xlings/bwrap ]] || fail "a bwrap was installed where none was asked for"
[[ -z "$(find "$XLINGS_HOME/data/xpkgs" -maxdepth 1 -name 'xim-x-bwrap')" ]] || fail "a bwrap was brought unasked"
X self doctor --isolation --json | grep -q '"backend":{"name":"openkal"}' || fail "openkal does not hold a program after the setup"
out="$(X subos exec box --sandbox -- /bin/sh -c 'echo inside=$(ls /proc | grep -c "^[0-9]*$") home=$(test -w '"$XLINGS_HOME"' && echo written || echo read)')"
printf '%s\n' "$out" | sed 's/^/      | /'
grep -q 'inside=[1-9] home=read' <<<"$out" || fail "the sandbox openkal holds shows other programs, or its home is written: $out"
[[ "$(cat /proc/sys/kernel/apparmor_restrict_unprivileged_userns)" == 1 ]] || fail "the restriction was turned off"

X install -y bwrap >/dev/null
payload="$(find "$XLINGS_HOME/data/xpkgs/xim-x-bwrap" -path '*/bin/bwrap' -type f | head -1)"
[[ -n "$payload" ]] || fail "no payload bwrap"
# The recipe makes its bwrap setuid when sudo answers without a password --
# true on a CI runner (and what xim-pkgindex #945's acceptance met).
if [[ "$(stat -c '%u %a' "$payload")" == 0\ 4* ]]; then
    log "0. a setuid bwrap: it enters, but a private policy's nested-namespace ban is refused up front"
    set +e
    doctor="$(X self doctor --isolation 2>&1)"; rc=$?
    entry="$(X subos exec box --sandbox=locked --no-degrade -- true 2>&1)"; erc=$?
    set -e
    printf '%s\n%s\n' "$doctor" "$entry" | sed 's/^/      | /'
    [[ $rc -ne 0 ]] || fail "the doctor was satisfied by a bwrap that cannot forbid nested user namespaces"
    grep -q 'cannot forbid nested user namespaces' <<<"$doctor" || fail "the doctor did not say why"
    [[ $erc -ne 0 ]] || fail "a policy that forbids nested user namespaces entered a setuid bwrap"
    grep -q 'self doctor --isolation --fix' <<<"$entry" || fail "the refusal did not give the fix"
    ! grep -q 'namespace descriptors' <<<"$entry" || fail "refused after the entry, not before"
fi
# Leave it as a user has it.
sudo chown "$(id -u):$(id -g)" "$payload"
chmod 0755 "$payload"

log "1. an ordinary bwrap beside it: the doctor reports the restriction and what the bwrap lacks"
set +e
before="$(X self doctor --isolation 2>&1)"; rc=$?
set -e
printf '%s\n' "$before" | sed 's/^/      | /'
[[ $rc -ne 0 ]] || fail "the doctor reported a usable bwrap before the fix"
grep -q 'apparmor_restrict_unprivileged_userns *1' <<<"$before" || fail "restriction not named"
grep -q 'self doctor --isolation --fix' <<<"$before" || fail "the fix was not offered"
! grep -q 'sysctl -w' <<<"$before" || fail "a global sysctl was advised"

log "1b. --sandbox bwrap: bwrap's own words, and the fix"
set +e
entry="$(X subos exec box --sandbox bwrap -- true 2>&1)"; rc=$?
set -e
printf '%s\n' "$entry" | sed 's/^/      | /'
[[ $rc -ne 0 ]] || fail "a bwrap the restriction refuses entered"
grep -q 'uid map' <<<"$entry" || fail "bwrap's own words were not quoted"
grep -q 'self doctor --isolation --fix' <<<"$entry" || fail "the fix was not offered"
! grep -q 'sysctl -w' <<<"$entry" || fail "a global sysctl was advised"

log "1c. nobody to ask (the interface, as luban and a carrier's guest call it): exit 2, the setup and its command as an event"
set +e
asked="$(X interface subos_command --args '{"argv":["new","rbox","--rootfs","--owner","{\"kind\":\"rootfs\",\"presenter\":\"luban\"}"]}' 2>&1)"; rc=$?
set -e
printf '%s\n' "$asked" | sed 's/^/      | /'
[[ $rc -eq 2 ]] || fail "a setup nobody could confirm was not exit 2 (rc=$rc)"
grep '"kind":"error"' <<<"$asked" | grep -q 'self doctor --isolation --fix -y' || fail "the error event did not spell the setup's command"
! grep -q 'no error detail' <<<"$asked" || fail "the interface had nothing but its backstop to say"
[[ ! -e /usr/lib/xlings/bwrap ]] || fail "the setup ran without a confirmation"

log "2. --fix -y"
X self doctor --isolation --fix -y

log "3. after: a sandbox asked of bwrap enters through the root-owned one"
[[ "$(stat -c '%u %a' /usr/lib/xlings/bwrap)" == "0 755" ]] || fail "not root-owned 0755"
out="$(X subos exec box --sandbox bwrap -- /bin/sh -c 'echo inside=$(ls /proc | grep -c "^[0-9]*$")')"
grep -q 'inside=' <<<"$out" || fail "no sandbox: $out"
X self doctor --isolation --json | grep -q '"source":"root-owned","usable":true' || fail "not the root-owned bwrap"
log "4. after: net=proxy enters too -- bwrap makes its network namespace, never this client"
# The restriction stays on: a namespace xlings made itself would get no
# capabilities in it (an agent workspace's network is a proxy).
X subos config box --sandbox=private --net proxy --proxy socks5h://127.0.0.1:9 >/dev/null
out="$(X subos exec box -- /bin/sh -c 'echo ifaces=$(tail -n +3 /proc/net/dev | cut -d: -f1 | tr -d " " | tr "\n" ,)' 2>&1)" \
  || fail "net=proxy did not enter with the restriction on: $out"
grep -q 'ifaces=lo,' <<<"$out" || fail "net=proxy: not lo only: $out"
log "5. after: a policy that forbids nested user namespaces enters, and they are forbidden"
X subos config box --sandbox=dev >/dev/null
out="$(X subos exec box --sandbox=locked --no-degrade -- /bin/sh -c 'command -v unshare >/dev/null || { echo nested=untested; exit 0; }; if unshare -U true 2>/dev/null; then echo nested=yes; else echo nested=no; fi' 2>&1)" \
  || fail "a locked policy did not enter through the root-owned bwrap: $out"
grep -q 'nested=no' <<<"$out" || fail "nested user namespaces were not forbidden: $out"
log "PASS: self doctor --isolation --fix makes sandboxes (and a proxy-only network) work with the restriction left on"
