#!/usr/bin/env bash
# E2E: HTTPS in a root without the system's trust roots (xlings#780).
# 2026.12.18.1 in such a root failed every download, some only after about 18
# minutes of mirrors and retries. Without any roots a transfer now fails at
# once, naming SSL_CERT_FILE and `xlings install ca-certificates`; with the
# home's ca-certificates payload the program takes that bundle and the transfer
# goes on to the network.
#
# The root is the host's with /etc/ssl and /etc/pki hidden (bwrap tmpfs). The
# package's URL is in `.invalid`, so the transfer past the trust check ends at
# name resolution: the test needs no network. The check asks the TLS client's
# own lookup after taking the bundle, so passing it is the proof the bundle was
# taken.

set -euo pipefail

# shellcheck source=./project_test_lib.sh
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

[[ "$(uname -s)" == Linux ]] || { echo "SKIP: the bare root is made with bwrap (Linux)"; exit 77; }
# A bwrap that can mount here: the one `xlings self doctor --isolation --fix` places (CI's
# isolation-fix job, on a runner whose user namespaces are restricted), the system's, or PATH's.
BWRAP=""
for b in /usr/lib/xlings/bwrap /usr/bin/bwrap /usr/local/bin/bwrap "$(command -v bwrap 2>/dev/null || true)"; do
    [[ -n "$b" && -x "$b" ]] && "$b" --dev-bind / / --tmpfs /etc/ssl -- true 2>/dev/null && { BWRAP="$b"; break; }
done
[[ -n "$BWRAP" ]] || { echo "SKIP: no bwrap that can mount here"; exit 77; }
HOST_BUNDLE=""
for f in /etc/ssl/certs/ca-certificates.crt /etc/pki/tls/certs/ca-bundle.crt /etc/ssl/cert.pem; do
    [[ -s "$f" ]] && { HOST_BUNDLE="$f"; break; }
done
[[ -n "$HOST_BUNDLE" ]] || { echo "SKIP: this host has no CA bundle to stand for the payload's"; exit 77; }

require_fixture_index

RUNTIME_DIR="$ROOT_DIR/tests/e2e/runtime/trust_roots_bare_root"
HOME_DIR="$RUNTIME_DIR/home"
LOCAL_INDEX_DIR="$RUNTIME_DIR/xim-pkgindex"

cleanup() { rm -rf "$RUNTIME_DIR"; }
trap cleanup EXIT
cleanup

XLINGS_BIN="$(find_xlings_bin)"
HIDE=(--tmpfs /etc/ssl)
[[ -d /etc/pki ]] && HIDE+=(--tmpfs /etc/pki)

RUN_BARE() {
    xlings_args_ "$@"
    ( cd /tmp && "$BWRAP" --dev-bind / / "${HIDE[@]}" -- \
        env -i HOME="$HOME" PATH=/usr/bin:/bin XLINGS_HOME="$HOME_DIR" XLINGS_NON_INTERACTIVE=1 \
        "$XLINGS_BIN" "${XLINGS_ARGS[@]}" )
}

mkdir -p "$HOME_DIR"
cp -r "$FIXTURE_INDEX_DIR" "$LOCAL_INDEX_DIR"
printf 'xim_indexrepos = {}\n' > "$LOCAL_INDEX_DIR/xim-indexrepos.lua"
rm -f "$LOCAL_INDEX_DIR/.xlings-index-cache.json"
mkdir -p "$LOCAL_INDEX_DIR/pkgs/t"
cat > "$LOCAL_INDEX_DIR/pkgs/t/tlsprobe.lua" <<'LUA'
package = {
    spec = "1",
    name = "tlsprobe",
    description = "Local fixture for tests/e2e/trust_roots_bare_root_test.sh",
    licenses = {"MIT"},
    type = "package",
    archs = {"x86_64", "aarch64"},
    xpm = {
        linux = {
            ["1.0.0"] = {
                url = "https://tlsprobe.invalid/tlsprobe-1.0.0.tar.gz",
                sha256 = "1111111111111111111111111111111111111111111111111111111111111111",
            },
        },
    },
}
LUA
cat > "$HOME_DIR/.xlings.json" <<EOF
{
  "mirror": "GLOBAL",
  "index_repos": [
    { "name": "xim", "url": "$LOCAL_INDEX_DIR" }
  ]
}
EOF
( cd /tmp && env -i HOME="$HOME" PATH=/usr/bin:/bin XLINGS_HOME="$HOME_DIR" "$XLINGS_BIN" self init ) \
    > "$RUNTIME_DIR/init.log" 2>&1 || { cat "$RUNTIME_DIR/init.log"; fail "self init failed"; }
mkdir -p "$HOME_DIR/data/xim-index-repos"
printf '{}\n' > "$HOME_DIR/data/xim-index-repos/xim-indexrepos.json"

# ── No roots anywhere: the transfer fails at once, naming the remedy ────
log "scenario 1: no trust roots"
start=$(date +%s)
set +e
out="$(RUN_BARE install xim:tlsprobe@1.0.0 -y 2>&1)"
rc=$?
set -e
took=$(( $(date +%s) - start ))
[[ "$rc" -ne 0 ]] || { echo "$out"; fail "the install succeeded without trust roots"; }
echo "$out" | grep -qF "no trusted root certificates" \
    || { echo "$out"; fail "the failure does not say the trust roots are missing"; }
echo "$out" | grep -qF "SSL_CERT_FILE" || { echo "$out"; fail "the failure does not name SSL_CERT_FILE"; }
echo "$out" | grep -qF "xlings install ca-certificates" \
    || { echo "$out"; fail "the failure does not name xlings install ca-certificates"; }
[[ "$took" -le 30 ]] || fail "the failure took ${took}s; a missing trust store is not retried"
log "  ok: exit $rc in ${took}s, the remedy named"

# ── The home's ca-certificates payload: the transfer goes on ────────────
log "scenario 2: the home's ca-certificates payload"
mkdir -p "$HOME_DIR/data/xpkgs/xim-x-ca-certificates/2025.12.2"
cp "$HOST_BUNDLE" "$HOME_DIR/data/xpkgs/xim-x-ca-certificates/2025.12.2/cacert.pem"
set +e
out="$(RUN_BARE install xim:tlsprobe@1.0.0 -y 2>&1)"
rc=$?
set -e
[[ "$rc" -ne 0 ]] || { echo "$out"; fail "a download from .invalid succeeded"; }
if echo "$out" | grep -qF "no trusted root certificates"; then
    echo "$out"; fail "the home's ca-certificates bundle was not taken as the trust roots"
fi
echo "$out" | grep -qF "download failed" || { echo "$out"; fail "the transfer did not reach the network step"; }
log "  ok: the bundle taken, the transfer ended at the network (exit $rc)"

log "PASS: trust_roots_bare_root_test"
