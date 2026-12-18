#!/usr/bin/env bash
# The website's one-line installers are this repository's two install scripts, byte for byte
# (xlings#780: the hosted copies were an older edition that knew only per-platform archives, so
# after a release that publishes the bundle and the okb alone every one-line install failed).
#
#   tools/ci/hosted_installers.sh [<ref>]    compare the hosted copies with <ref>'s (default HEAD)
#
# Exits 1 naming each file to sync: the website's copy and the script it must equal.
set -euo pipefail

ref="${1:-HEAD}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

failed=0
while read -r hosted script; do
    git -C "$root" show "$ref:$script" > "$work/want"
    if ! curl -fsSL --retry 3 --max-time 60 -o "$work/have" "$hosted"; then
        echo "::error::$hosted cannot be read"
        failed=1
        continue
    fi
    if cmp -s "$work/want" "$work/have"; then
        echo "ok    $hosted = $script ($ref)"
    else
        echo "::error::$hosted differs from $script at $ref: sync the website's copy (d2learn/d2learn, home/src/.vuepress/public and dist) with it, then deploy the site"
        failed=1
    fi
done <<'LIST'
https://d2learn.org/xlings-install.sh tools/other/quick_install.sh
https://d2learn.org/xlings-install.ps1.txt tools/other/quick_install.ps1
LIST
exit "$failed"
