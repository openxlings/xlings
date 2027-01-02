#!/usr/bin/env bash
# net=nat: a network of the sandbox's own, joined by pasta. A machine may have a pasta of its distribution's, which the
# distribution's policy holds (Fedora's SELinux: pasta_t, xlings#837); the package's is the one that joins.
source "$(dirname "$0")/../lib.sh"
[[ -e /dev/net/tun ]] || skip "no /dev/net/tun"
require_isolation
X subos new hmn >/dev/null 2>&1
step "config: private, a network of its own" ok -- X subos config hmn --sandbox private --net nat
step "two interfaces inside: the loopback and the one pasta made" ok '^interfaces=2$' -- X subos exec hmn -- \
    /bin/sh -c 'echo interfaces=$(tail -n +3 /proc/net/dev | wc -l)'
step "the doctor names the package's pasta" ok 'xim-x-passt' -- X self doctor --isolation
done_
