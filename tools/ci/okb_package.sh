#!/usr/bin/env bash
# xlings as an ok package (convergence design D78-D80; design 2026-12-14 E8): the images of both
# architectures, built once on Linux, and each system's native entry (xlings-door, linking libokrun
# and serving as host door, runner and shim dispatcher) beside them. A lane runs the e2e cases with
# the package's launcher as the program under test; the launcher uses the package's own entry.
#
#   tools/ci/okb_package.sh image <out-dir>     build the images (x86_64, aarch64; OKB_ARCHS names fewer)
#                                               and pack them: <out-dir>/xlings-okb.tar.gz, the package's
#                                               directory
#   tools/ci/okb_package.sh door <package-dir>  build this system's xlings-door (apps/door) and place
#                                               it at libexec/xlings/<os>-<arch>/ (OKB_DOOR_ARCH: cross-built for
#                                               another architecture of Linux)
#   tools/ci/okb_package.sh fetch <out-dir>     another lane: the Linux workflow's package for this
#                                               commit (OKB_COMMIT: a pull request's head, else
#                                               GITHUB_SHA), waiting until it is attached
#
# The launcher `mcpp pack` writes starts the image with the runner and its arguments; xlings
# dispatches a shim by the name it was started as, so the launcher passes that name (`okrun
# --argv0`; mcpp does since 2026.12.24.1, and this adds it for an earlier one, xlings#741) and hands
# the call to the package's own entry where it has one.
set -euo pipefail
cmd="${1:?usage: okb_package.sh image|door|fetch <dir>}"
dir="${2:?usage: okb_package.sh image|door|fetch <dir>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"

case "$cmd" in
image)
  mkdir -p "$dir"
  log="$(mktemp)"
  stamp="$(mktemp)"
  read -r -a archs <<<"${OKB_ARCHS:-x86_64 aarch64}"
  targets=()
  for arch in "${archs[@]}"; do targets+=(--target "$arch-openkal"); done
  if ! mcpp pack "${targets[@]}" --pkg-format okb -o "$dir/" >"$log" 2>&1; then
    cat "$log"; exit 1
  fi
  tail -n 5 "$log"
  pkg="$(find "$root/target/dist" -maxdepth 1 -type d -name 'xlings-*-openkal' -newer "$stamp" | head -1)"
  [[ -n "$pkg" && -f "$pkg/mcpp-package.json" ]] || { echo "okb_package: no package directory under target/dist" >&2; exit 1; }
  launcher="$pkg/bin/xlings"
  python3 - "$launcher" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
# The start line of a launcher: mcpp's since 2026.12.24.1, and before.
known = ['exec "$runner" \'--argv0=\'"$0" "$image" "$@"', 'exec "$runner" "$image" "$@"']
old = next((line for line in known if line in s), None)
if old is None:
    sys.exit("okb_package: the launcher's start line is not one this script knows")
new = """door="$top/libexec/xlings/$os-$arch/xlings-door"
[ -x "$door" ] || door="$door.exe"
if [ -x "$door" ]; then exec "$door" --argv0="$0" -- "$image" "$@"; fi
exec "$runner" --argv0="$0" "$image" "$@" """
new = new.rstrip(" ")
open(p, "w").write(s.replace(old, new, 1))
PY
  for arch in "${archs[@]}"; do
    [[ -f "$pkg/lib/$arch/xlings.oke" ]] || { echo "okb_package: no $arch image in $pkg" >&2; exit 1; }
  done
  rm -rf "$dir/xlings-okb"
  cp -a "$pkg" "$dir/xlings-okb"
  tar -C "$dir" -czf "$dir/xlings-okb.tar.gz" xlings-okb
  echo "okb package: $dir/xlings-okb ($(du -sh "$dir/xlings-okb" | cut -f1))"
  ;;
door)
  [[ -f "$dir/mcpp-package.json" ]] || { echo "okb_package: $dir is not an ok package" >&2; exit 1; }
  case "$(uname -s)" in
    Linux) os=linux ;; Darwin) os=macos ;; MINGW*|MSYS*|CYGWIN*) os=windows ;; *) os="$(uname -s | tr '[:upper:]' '[:lower:]')" ;;
  esac
  case "$(uname -m)" in x86_64|amd64|AMD64) arch=x86_64 ;; aarch64|arm64|ARM64) arch=aarch64 ;; *) arch="$(uname -m)" ;; esac
  # A door cross-built for another architecture (the release builds Linux aarch64 on x86_64, and
  # Windows on ARM64 on x86_64 Windows).
  host_arch="$arch"
  arch="${OKB_DOOR_ARCH:-$arch}"
  args=(--profile dist)
  # Linux: one static program, as the release's xlings is.
  [[ "$os" == linux ]] && args+=(--target "$arch-linux-musl")
  # Windows on ARM64: over the MinGW-w64 base (llvm, UCRT, libc++ static), which every host builds
  # for (mcpp-community/mcpp design 2026-12-18 §11.1).
  [[ "$os" == windows && "$arch" != "$host_arch" ]] && args+=(--target "$arch-windows-gnu")
  # A door is the contentless entry: no carried image in this build.
  ( unset XLINGS_CARRIED_BIN; cd "$root/apps/door" && MCPP_JOBS="${MCPP_JOBS:-24}" mcpp build "${args[@]}" )
  exe=xlings-door; [[ "$os" == windows ]] && exe=xlings-door.exe
  built="$(find "$root/apps/door/target" -type f -name "$exe" -path '*/bin/*' -newer "$root/apps/door/mcpp.toml" | xargs ls -t | head -1)"
  [[ -n "$built" ]] || { echo "okb_package: apps/door built no $exe" >&2; exit 1; }
  # The okrun the file states (xlings reads it there) is the one its loader answers as.
  if [[ "$arch" == "$host_arch" ]]; then
    as="$(mktemp -d)/okrun${exe#xlings-door}"
    cp "$built" "$as"; chmod +x "$as"
    stated="$(grep -ao 'XLINGS_DOOR_OKRUN=[0-9.]*' "$built" | head -1 | cut -d= -f2)"
    said="$("$as" --version | tr -d '\r' | sed -n 's/^okrun //p')"
    [[ -n "$stated" && "$stated" == "$said" ]] \
      || { echo "okb_package: the door states okrun '$stated' and answers '$said'" >&2; exit 1; }
    rm -rf "$(dirname "$as")"
  fi
  # On Windows an image runs on this file's main thread, whose stack is what the file's header reserves
  # (IMAGE_OPTIONAL_HEADER64.SizeOfStackReserve): 8 MiB, as every other thread of an image has.
  if [[ "$os" == windows ]]; then
    pe="$(od -An -tu4 -j60 -N4 "$built" | tr -d ' ')"
    stack="$(od -An -tu8 -j"$((pe + 24 + 72))" -N8 "$built" | tr -d ' ')"
    (( stack >= 8 * 1024 * 1024 )) \
      || { echo "okb_package: the door reserves a stack of $stack bytes for the image it runs" >&2; exit 1; }
  fi
  mkdir -p "$dir/libexec/xlings/$os-$arch"
  cp "$built" "$dir/libexec/xlings/$os-$arch/$exe"
  chmod +x "$dir/libexec/xlings/$os-$arch/$exe"
  # Windows has one launcher: the x86_64 door is also the launcher the package starts (design
  # 2026-12-14 E8: the entry is its own runner and door); on an ARM64 machine it hands the call to
  # libexec/xlings/windows-aarch64/xlings-door.exe (apps/door, hand_to_the_machines_door).
  if [[ "$os" == windows && "$arch" == x86_64 ]]; then
    mkdir -p "$dir/bin"
    cp "$built" "$dir/bin/xlings.exe"
    chmod +x "$dir/bin/xlings.exe"
  fi
  echo "door: $dir/libexec/xlings/$os-$arch/$exe"
  ;;
fetch)
  # A pull request's run is of its merge commit (GITHUB_SHA); the Linux workflow's runs are listed
  # by the head they were made for.
  commit="${OKB_COMMIT:-${GITHUB_SHA:?fetch needs OKB_COMMIT or GITHUB_SHA}}"
  mkdir -p "$dir"
  # The Linux workflow builds the package once; its run for this commit attaches it.
  for attempt in $(seq 1 60); do
    run="$(gh run list --workflow xlings-ci-linux.yml --commit "$commit" --json databaseId -q '.[0].databaseId' 2>/dev/null || true)"
    if [[ -n "$run" ]] && gh run download "$run" -n xlings-okb -D "$dir" 2>/dev/null; then
      tar -C "$dir" -xzf "$dir/xlings-okb.tar.gz"
      echo "okb package from run $run: $dir/xlings-okb"
      exit 0
    fi
    sleep 30
  done
  echo "okb_package: the Linux workflow attached no package for $commit within 30 minutes" >&2
  exit 1
  ;;
*) echo "usage: okb_package.sh image|door|fetch <dir>" >&2; exit 2 ;;
esac
