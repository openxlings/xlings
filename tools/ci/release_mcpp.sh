#!/usr/bin/env bash
# release_mcpp.sh -- the mcpp .xlings.json pins, from its release, for the later steps of a CI job.
#
# The archive is the one config/aur/xlings builds with, so CI, the release and that package are made by one
# file. The mcpp has a registry of its own in ~/.mcpp, which a job's cache holds whole; left to itself it reuses the
# xlings home (mcpp docs/25 section 5), which is what a job tests and whose packages a cache holds without their
# records. One installed by xlings cannot pack for openkal either in 2026.12.24.1: the entry takes the image it
# starts itself by for a command (mcpp-community/mcpp#1133).
set -euo pipefail

pin="$(sed -n 's/.*"mcpp": *"\([^"]*\)".*/\1/p' .xlings.json | head -1)"
[[ -n "$pin" ]] || { echo "::error::.xlings.json pins no mcpp"; exit 1; }
name="mcpp-$pin-openkal-bundle"
release="https://github.com/mcpp-community/mcpp/releases/download/v$pin"
into="$RUNNER_TEMP/mcpp"
if [[ "${RUNNER_OS:-}" == Windows ]]; then into="$(cygpath -u "$into")"; fi
mkdir -p "$into"
for file in SHA256SUMS "$name.tar.gz"; do
    curl -fsSL --retry 5 --retry-all-errors --retry-delay 10 --connect-timeout 20 -o "$into/$file" "$release/$file"
done
want="$(awk -v f="$name.tar.gz" '$2 == f || $2 == "*" f { print $1 }' "$into/SHA256SUMS")"
if command -v sha256sum > /dev/null; then have="$(sha256sum "$into/$name.tar.gz")"; else have="$(shasum -a 256 "$into/$name.tar.gz")"; fi
[[ -n "$want" && "${have%% *}" == "$want" ]] || { echo "::error::$name.tar.gz is not the file its release lists"; exit 1; }
tar -xzf "$into/$name.tar.gz" -C "$into"
rm "$into/$name.tar.gz"

bin="$into/$name/bin"
export MCPP_HOME="$HOME/.mcpp" MCPP_XLINGS_PROVIDER=builtin
"$bin/mcpp" self version
if [[ "${RUNNER_OS:-}" == Windows ]]; then bin="$(cygpath -w "$bin")" MCPP_HOME="$(cygpath -w "$MCPP_HOME")"; fi
echo "$bin" >> "$GITHUB_PATH"
printf 'MCPP_HOME=%s\nMCPP_XLINGS_PROVIDER=builtin\n' "$MCPP_HOME" >> "$GITHUB_ENV"
