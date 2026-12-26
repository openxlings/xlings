#!/usr/bin/env bash
# E2E: download progress is data, and the renderer owns its frames
# (interface protocol 1.3).
#
# Before 1.3 the index download of `xlings update` emitted one
# `download_progress` event per received chunk with `prevLines = 0`, so the CLI
# appended a new frame for every chunk: dozens of blocks for one index on a
# terminal, and one block per chunk in a CI log. The install path kept a frame
# count itself and drew at the downloader's cadence.
#
# Assertions, for `xlings update` (an index artifact over HTTP) and for
# `xlings install` (a package payload over HTTP):
#   P1  off a terminal, each download prints exactly two lines: one when it
#       starts and one when it finishes;
#   P2  on a pseudo-terminal the downloads are one region at the bottom, drawn at
#       most once in 100 ms, which leaves nothing behind: the results stay, one for
#       each package. An index artifact has no region, and `--ui-mode cli` writes
#       what a pipe gets;
#   P3  on the NDJSON interface, one stream's events number at most its elapsed
#       time over 100 ms plus two, and every event names its stream;
#   P4  twenty packages in a window that changes its size meanwhile: never two
#       copies of the region, never more rows than the window has room for, no row
#       wider than the window, no row written again with the text it has (a
#       terminal drops a selection whose cells are written), and one line for all
#       packages at the end;
#   P5  Ctrl-C while downloads run: the command ends, the region is gone, the
#       cursor was never hidden and the terminal's modes are what they were.
#
# Hermetic: both files are served by a local HTTPS server on 127.0.0.1 with a
# certificate made for the run (the downloader speaks HTTPS only, and reads the
# trust anchor from SSL_CERT_FILE), and each file is several megabytes of
# incompressible bytes, so a transfer arrives in many chunks; what is asked for
# under /slow/ takes about three seconds. What a person sees is the text that
# tests/e2e/terminal.py has left on its screen.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=./project_test_lib.sh
source "$SCRIPT_DIR/project_test_lib.sh"

XLINGS_BIN="$(find_xlings_bin)"
command -v python3 >/dev/null 2>&1 || fail "python3 is required to serve the fixtures"
command -v openssl >/dev/null 2>&1 || fail "openssl is required to make the fixture certificate"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/xlings-progress-frames.XXXXXX")"
SERVER_PID=""
cleanup() {
  [[ -n "$SERVER_PID" ]] && kill "$SERVER_PID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT

SERVE="$WORK/serve"
mkdir -p "$SERVE"

# ── the HTTPS server, on a port the kernel picks ────────────────────
# A config of its own: `req` reads one, and an openssl whose compiled-in path
# does not exist (a relocated payload) fails before making anything.
printf '[req]\ndistinguished_name = dn\n[dn]\n' > "$WORK/openssl.cnf"
openssl req -config "$WORK/openssl.cnf" -x509 -newkey rsa:2048 -nodes -days 1 \
  -subj "/CN=127.0.0.1" -addext "subjectAltName=IP:127.0.0.1" \
  -keyout "$WORK/key.pem" -out "$WORK/cert.pem" >"$WORK/openssl.log" 2>&1 \
  || fail "openssl could not make the fixture certificate: $(tail -2 "$WORK/openssl.log")"
export SSL_CERT_FILE="$WORK/cert.pem"
python3 - "$SERVE" "$WORK/cert.pem" "$WORK/key.pem" > "$WORK/port" 2> "$WORK/server.log" <<'PY' &
import functools, http.server, socketserver, ssl, sys, time
class Handler(http.server.SimpleHTTPRequestHandler):
    def translate_path(self, path):
        return super().translate_path("/region.tar.gz" if path.startswith("/slow/") else path)
    def copyfile(self, source, target):
        if not self.path.startswith("/slow/"):
            return super().copyfile(source, target)
        while chunk := source.read(16384):
            target.write(chunk)
            target.flush()
            time.sleep(0.045)
handler = functools.partial(Handler, directory=sys.argv[1])
class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
with Server(("127.0.0.1", 0), handler) as srv:
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(sys.argv[2], sys.argv[3])
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    print(srv.server_address[1], flush=True)
    srv.serve_forever()
PY
SERVER_PID=$!
for _ in $(seq 1 50); do [[ -s "$WORK/port" ]] && break; sleep 0.1; done
PORT="$(head -1 "$WORK/port")"
[[ -n "$PORT" ]] || fail "the fixture HTTPS server did not start: $(cat "$WORK/server.log")"
BASE="https://127.0.0.1:$PORT"

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | awk '{print $1}'
  else shasum -a 256 "$1" | awk '{print $1}'; fi
}

# ── the package payload: 6 MiB of random bytes ──────────────────────
mkdir -p "$WORK/payload/progress-fixture/bin"
head -c 6291456 /dev/urandom > "$WORK/payload/progress-fixture/bin/blob.bin"
tar -czf "$SERVE/progress-fixture-1.0.0.tar.gz" -C "$WORK/payload" progress-fixture
PAYLOAD_SHA="$(sha256_of "$SERVE/progress-fixture-1.0.0.tar.gz")"

# The packages of P4 and P5: 1 MiB each, the same archive under twenty names.
mkdir -p "$WORK/region"
head -c 1048576 /dev/urandom > "$WORK/region/blob.bin"
tar -czf "$SERVE/region.tar.gz" -C "$WORK" region
REGION_SHA="$(sha256_of "$SERVE/region.tar.gz")"

# ── the index: one package, plus 6 MiB that makes the artifact large ──
SRC="$WORK/index-src"
mkdir -p "$SRC/pkgs/p" "$SRC/assets"
head -c 6291456 /dev/urandom > "$SRC/assets/blob.bin"
cat > "$SRC/pkgs/p/progress-fixture.lua" <<LUA
package = {
    spec = "1",
    name = "progress-fixture",
    description = "Fixture for tests/e2e/download_progress_frames_test.sh",
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    xpm = {
        linux   = { ["1.0.0"] = { url = "$BASE/progress-fixture-1.0.0.tar.gz", sha256 = "$PAYLOAD_SHA" } },
        macosx  = { ["1.0.0"] = { url = "$BASE/progress-fixture-1.0.0.tar.gz", sha256 = "$PAYLOAD_SHA" } },
        windows = { ["1.0.0"] = { url = "$BASE/progress-fixture-1.0.0.tar.gz", sha256 = "$PAYLOAD_SHA" } },
    },
}
function install() return true end
LUA
REGION_PACKAGES=()
for n in $(seq -w 1 20); do
  name="region-fixture-$n"
  REGION_PACKAGES+=("$name@1.0.0")
  resource="{ [\"1.0.0\"] = { url = \"$BASE/slow/$name-1.0.0.tar.gz\", sha256 = \"$REGION_SHA\" } }"
  cat > "$SRC/pkgs/p/$name.lua" <<LUA
package = {
    spec = "1",
    name = "$name",
    description = "Fixture for tests/e2e/download_progress_frames_test.sh",
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    xpm = { linux = $resource, macosx = $resource, windows = $resource },
}
function install() return true end
LUA
done
bash "$ROOT_DIR/tools/build_xim_index_artifact.sh" --version 9.9.9 --out "$SERVE" --src "$SRC" >/dev/null
python3 - "$SERVE"/xim-index-9.9.9.manifest.json "$SERVE/xim-index-pointers.json" <<'PY'
import sys, json
m = json.load(open(sys.argv[1]))
json.dump({"format_version": 1, "indexes": {"xim": m}}, open(sys.argv[2], "w"))
PY

# A fresh home per leg, so every leg downloads both files.
fresh_home() {
  local home="$WORK/home-$1"
  rm -rf "$home"
  mkdir -p "$home"
  XLINGS_HOME="$home" XLINGS_INDEX_BASE_URL="$BASE" "$XLINGS_BIN" self init >/dev/null 2>&1 \
    || fail "self init failed ($1)"
  printf '{"mirror":"GLOBAL","index_repos":[]}\n' > "$home/.xlings.json"
  # No sub-indexes: the only downloads are the two this test serves.
  mkdir -p "$home/data/xim-index-repos"
  printf '{}\n' > "$home/data/xim-index-repos/xim-indexrepos.json"
  echo "$home"
}

# `self init` leaves the index of the fixture in the home, and an `update` that finds the snapshot it
# would take already there downloads nothing (design 2026-12-14 D101): XLINGS_INDEX_REFETCH makes the
# legs that watch the download download it again.
run_in() {  # $1=home, rest=command; stdout+stderr to the caller
  local home="$1"; shift
  XLINGS_HOME="$home" XLINGS_INDEX_BASE_URL="$BASE" XLINGS_NON_INTERACTIVE=1 XLINGS_INDEX_REFETCH=1 \
    "$XLINGS_BIN" "$@"
}

now_ms() { python3 -c 'import time; print(int(time.monotonic() * 1000))'; }

# Milestone lines: four spaces, the downloading, done or failed glyph (U+2193,
# U+2713, U+2717), a space, the item's name, and optionally two spaces and the
# size or time. The install plan's own listing uses another glyph and does not
# count.
count_milestones() {  # $1=file $2=item name, as an extended regular expression
  LC_ALL=C grep -cE "^    ($(printf '\xe2\x86\x93')|$(printf '\xe2\x9c\x93')|$(printf '\xe2\x9c\x97')) $2(  .*)?\$" "$1" || true
}

# ── P1: off a terminal, two lines per download ──────────────────────
log "P1: update and install off a terminal print one start and one finish line"
H="$(fresh_home p1)"
# The snapshot the home has is the one the publisher names: nothing is downloaded, and the line says so.
XLINGS_HOME="$H" XLINGS_INDEX_BASE_URL="$BASE" XLINGS_NON_INTERACTIVE=1 "$XLINGS_BIN" update > "$WORK/p1-current.log" 2>&1 \
  || { cat "$WORK/p1-current.log"; fail "P1: update failed (current)"; }
grep -q 'up to date' "$WORK/p1-current.log" && [[ "$(count_milestones "$WORK/p1-current.log" xim)" -eq 0 ]] \
  || { cat "$WORK/p1-current.log"; fail "P1: an update of the snapshot already here must say 'up to date' and download nothing"; }
run_in "$H" update > "$WORK/p1-update.log" 2>&1 || { cat "$WORK/p1-update.log"; fail "P1: update failed"; }
n="$(count_milestones "$WORK/p1-update.log" xim)"
[[ "$n" -eq 2 ]] || { cat "$WORK/p1-update.log"; fail "P1: the index download printed $n progress lines off a terminal, expected 2"; }
if LC_ALL=C grep -q $'\033\\[' "$WORK/p1-update.log"; then
  fail "P1: an escape sequence reached a destination that is not a terminal"
fi
run_in "$H" install progress-fixture@1.0.0 -y > "$WORK/p1-install.log" 2>&1 \
  || { cat "$WORK/p1-install.log"; fail "P1: install failed"; }
n="$(count_milestones "$WORK/p1-install.log" 'xim:progress-fixture@1\.0\.0')"
[[ "$n" -eq 2 ]] || { cat "$WORK/p1-install.log"; fail "P1: the package download printed $n progress lines off a terminal, expected 2"; }
log "  ok: two lines per download, for update and for install"

# ── P2: on a terminal, one region, and its results ──────────────────
on_terminal() {  # $1=report $2=home, then terminal.py's options, `--` and the command's words
  local report="$1" home="$2"; shift 2
  local options=()
  while [[ "$1" != "--" ]]; do options+=("$1"); shift; done
  shift
  python3 "$SCRIPT_DIR/terminal.py" ${options[@]+"${options[@]}"} -- env -u AI_AGENT -u CLAUDE_CODE_CHILD_SESSION -u CODEX_SANDBOX_NETWORK_DISABLED \
    -u CURSOR_AGENT -u GEMINI_CLI XLINGS_HOME="$home" XLINGS_INDEX_BASE_URL="$BASE" XLINGS_INDEX_REFETCH=1 XLINGS_NON_INTERACTIVE=1 \
    TERM=xterm-256color LANG=C.UTF-8 "$XLINGS_BIN" "$@" > "$report" || fail "terminal.py did not run: $*"
}
seen() {  # $1=report $2=label, then conditions over the report's names, each a Python expression
  python3 - "$@" <<'PY' || fail "$2: see above"
import json, sys
report = json.load(open(sys.argv[1]))
names = dict(report, text="\n".join(report["screen"]))
wrong = [c for c in sys.argv[3:] if not eval(c, {}, names)]
if wrong:
    print(names.pop("text")[-2000:])
    del names["screen"]
    sys.exit(f"{names}\nnot so: " + "; ".join(wrong))
PY
}
log "P2: on a terminal the downloads are one region, which leaves its results"
H="$(fresh_home p2)"
on_terminal "$WORK/p2-update.json" "$H" -- update
seen "$WORK/p2-update.json" "P2 (update)" "exit == 0" "frames == 0" "'%' not in text" "not cursor"
on_terminal "$WORK/p2-install.json" "$H" -- install progress-fixture@1.0.0 region-fixture-01@1.0.0 -y
seen "$WORK/p2-install.json" "P2 (install)" "exit == 0" "1 <= frames <= ms // 100 + 2" "regions == 1" "'%' not in text" "over == 0" "not cursor" \
  "text.count('xim:progress-fixture@1.0.0') == 1" "text.count('xim:region-fixture-01@1.0.0') == 1" "'2 packages installed' in text"
log "  ok: one region while they ran, one result for each package"
# `--ui-mode cli` is plain text: the same download, no region (`self update`
# runs its child installs this way).
H="$(fresh_home p2cli)"
run_in "$H" update >/dev/null 2>&1 || fail "P2: update failed (p2cli)"
on_terminal "$WORK/p2-cli.json" "$H" --size 200x24 -- --ui-mode cli install progress-fixture@1.0.0 -y
seen "$WORK/p2-cli.json" "P2 (--ui-mode cli)" "exit == 0" "frames == 0" "text.count('    \u2193 xim:progress-fixture@1.0.0') == 1" \
  "text.count('    \u2713 xim:progress-fixture@1.0.0') == 1"
log "  ok: --ui-mode cli drew no region, and said when the download started and finished"

# ── P3: the interface stream is bounded and names its streams ───────
log "P3: interface update_packages sends a bounded, named stream"
H="$(fresh_home p3)"
t0="$(now_ms)"
run_in "$H" interface update_packages --args '{}' > "$WORK/p3.ndjson" 2> "$WORK/p3.err" \
  || { cat "$WORK/p3.err"; fail "P3: update_packages failed"; }
t1="$(now_ms)"
python3 - "$WORK/p3.ndjson" $(( t1 - t0 )) <<'PY' || fail "P3: see above"
import json, sys
path, elapsed = sys.argv[1], int(sys.argv[2])
events = []
for line in open(path):
    line = line.strip()
    if not line:
        continue
    obj = json.loads(line)
    if obj.get("kind") == "data" and obj.get("dataKind") == "download_progress":
        events.append(obj["payload"])
if not events:
    sys.exit("P3: no download_progress event on the wire")
streams = {}
for p in events:
    if "stream" not in p:
        sys.exit("P3: a download_progress event names no stream")
    streams.setdefault(p["stream"], []).append(p)
bound = elapsed // 100 + 2
for name, evs in streams.items():
    if len(evs) > bound:
        sys.exit(f"P3: stream {name} sent {len(evs)} events in {elapsed} ms; at most {bound}")
    if not all(f["finished"] for f in evs[-1]["files"]):
        sys.exit(f"P3: the last event of stream {name} is not final")
print(f"[project-e2e]   ok: {len(events)} event(s) in {len(streams)} stream(s) within {elapsed} ms")
PY

# ── P4: many packages, a window that changes ────────────────────────
log "P4: twenty packages, the window changing its size while they come"
H="$(fresh_home p4)"
run_in "$H" update >/dev/null 2>&1 || fail "P4: update failed"
on_terminal "$WORK/p4.json" "$H" --size 120x24 --at 1.5:100x12 --at 2.5:110x9 -- install "${REGION_PACKAGES[@]}" -y
seen "$WORK/p4.json" "P4" "exit == 0" "frames >= 10" "frames <= ms // 100 + 2" "regions == 1" "4 <= rows <= 10" "over == 0" "inplace >= 10" "same == 0" "'%' not in text" "not cursor" \
  "'20 packages installed' in text" "'region-fixture-07' not in text"
log "  ok: one region of at most ten rows, and one line for the twenty"

# ── P5: Ctrl-C ──────────────────────────────────────────────────────
log "P5: Ctrl-C while the downloads run leaves nothing behind"
H="$(fresh_home p5)"
run_in "$H" update >/dev/null 2>&1 || fail "P5: update failed"
on_terminal "$WORK/p5.json" "$H" --at "1.5:^C" -- install "${REGION_PACKAGES[@]}" -y
seen "$WORK/p5.json" "P5" "exit != 0" "frames >= 1" "'%' not in text" "not cursor" "modes"
log "  ok: the region is gone, the cursor stands, the modes are unchanged"

log "PASS: download progress (P1 to P5)"
