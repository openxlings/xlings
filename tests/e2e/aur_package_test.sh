#!/usr/bin/env bash
# Deployment S as Arch Linux ships it (design part 2 §5): a package of
# config/aur installed for every user of a machine.
#
#   1. the package holds /usr/bin/xlings and the image it loads, nothing else;
#   2. each user's first install links their home's entry to it, and what
#      they install runs;
#   3. self update names pacman instead of replacing the binary;
#   4. removing the package leaves both homes alone (user data);
#   5. what the package built from source holds is what the release holds,
#      byte for byte.
#
# Given a release bundle, config/aur/xlings-bin is built from it and installed
# with pacman (the `arch-package` job). Given the root that holds an installed
# package, that one is checked (the check of .github/workflows/aur-publish.yml,
# which names it in AUR_PKGNAME and AUR_PKGVER). Both run as root in an
# archlinux container. A root other than / holds a package that no pacman
# installed, as on an architecture without an Arch image: 1 and 5 hold there,
# and of 2 that what a new home installs runs. Such an xlings is no system
# package's, so it links no entry into the home and writes no shim there.
#
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
what="${1:?usage: aur_package_test.sh <release bundle> | <root of the installed package>}"
fail() { echo "FAIL: $*" >&2; exit 1; }
log() { echo "[aur] $*"; }
arch="$(uname -m)"
work="$(mktemp -d)"

if [[ -f "$what" ]]; then
  [[ -f /etc/arch-release ]] || fail "not Arch Linux"
  tarball="$(realpath "$what")"
  pacman -Sy --noconfirm --needed base-devel >/dev/null  # host-dep-ok: the AUR package is the subject
  id builder >/dev/null 2>&1 || useradd -m builder
  # `head` closes the pipe early; tar's SIGPIPE is not a failure of this test.
  ver="$( (tar tzf "$tarball" || true) | head -1 | sed -E 's|^xlings-([^/]*)-openkal-bundle/?.*$|\1|')"
  cp config/aur/xlings-bin/PKGBUILD "$work/"
  sed -i "s/^pkgver=.*/pkgver=$ver/" "$work/PKGBUILD"
  # makepkg takes a source that is already beside the PKGBUILD.
  cp "$tarball" "$work/xlings-$ver-openkal-bundle.tar.gz"
  chown -R builder "$work"
  log "makepkg $ver"
  su builder -c "cd '$work' && makepkg --noconfirm --skipchecksums" >/dev/null
  pacman -U --noconfirm "$work"/xlings-bin-"$ver"-*.pkg.tar.zst >/dev/null  # host-dep-ok: the AUR package is the subject
  root=/
  name=xlings-bin
else
  root="${what%/}/"
  name="${AUR_PKGNAME:?the name of the installed package}"
  ver="${AUR_PKGVER:?the version of the installed package}"
fi
installed=0
[[ "$root" == / ]] && installed=1
bin="${root}usr/bin/xlings"
image="${root}usr/lib/xlings/$arch/xlings.oke"

log "1. the package holds the entry and its image, nothing else"
if ((installed)); then
  files="$(pacman -Qlq "$name" | grep -v '/$' | sort | tr '\n' ' ')"
  [[ "$(stat -c %U "$bin")" == root ]] || fail "$bin is not root's"
else
  files="$(cd "$root" && find . -type f -printf '/%P\n' | sort | tr '\n' ' ')"
fi
[[ "$files" == "/usr/bin/xlings /usr/lib/xlings/$arch/xlings.oke " ]] || fail "unexpected files: $files"

if ((installed)); then
  for u in alice bob; do
    id "$u" >/dev/null 2>&1 || useradd -m "$u"
    log "2. $u installs and runs a package"
    install_log="$work/$u-install.log"
    su "$u" -c 'cd ~ && xlings install -y xz' >"$install_log" 2>&1 \
      || { tail -60 "$install_log"; fail "$u: install failed"; }
    home="$(getent passwd "$u" | cut -d: -f6)/.xlings"
    [[ "$(readlink "$home/bin/xlings")" == /usr/bin/xlings ]] || fail "$u: entry is not a link to /usr/bin/xlings"
    su "$u" -c "'$home/subos/default/bin/xz' --version" | grep -q "XZ Utils" || fail "$u: xz does not run"
    log "3. $u's self update points at pacman"
    out="$(su "$u" -c 'cd ~ && xlings self update' 2>&1 || true)"
    grep -q "pacman -Syu xlings" <<<"$out" || fail "$u: self update did not name pacman: $out"  # host-dep-ok: what it must say
  done
else
  log "2. a new home installs and runs a package"
  home="$work/home"
  mkdir "$home"
  (cd "$home" && env -u XLINGS_HOME HOME="$home" "$bin" install -y xz) >"$work/install.log" 2>&1 \
    || { tail -60 "$work/install.log"; fail "install failed"; }
  xz=("$home"/.xlings/data/xpkgs/xim-x-xz/*/bin/xz)
  (cd "$home" && "${xz[0]}" --version) | grep -q "XZ Utils" || fail "xz does not run"
fi

if [[ "$name" == xlings ]]; then
  log "5. the files built from source are the release's"
  asset="xlings-$ver-openkal-bundle.tar.gz"
  release="https://github.com/openxlings/xlings/releases/download/v$ver"
  (
    cd "$work"
    curl -fsSL --retry 3 -O "$release/$asset" -O "$release/$asset.sha256"
    sha256sum -c "$asset.sha256" >/dev/null
    tar -xzf "$asset"
  )
  bundle="$work/xlings-$ver-openkal-bundle"
  differ=()
  cmp -s "$bin" "$bundle/libexec/xlings/linux-$arch/xlings-door" || differ+=(/usr/bin/xlings)
  cmp -s "$image" "$bundle/lib/$arch/xlings.oke" || differ+=("/usr/lib/xlings/$arch/xlings.oke")
  ((${#differ[@]} == 0)) || fail "not the release's bytes: ${differ[*]}"
fi

if ((installed)); then
  log "4. removing the package leaves the homes"
  pacman -R --noconfirm "$name" >/dev/null
  for u in alice bob; do
    home="$(getent passwd "$u" | cut -d: -f6)/.xlings"
    [[ -d "$home/data/xpkgs" ]] || fail "$u: the home went with the package"
  done
fi
log "PASS: $name is a system package's xlings, per user"
