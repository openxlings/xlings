#!/usr/bin/env python3
"""Write a release into the official index: xim:xlings.

    tools/bump_index.py <version> <xim-pkgindex checkout> [--sha256-dir DIR]

Luban OS's packages (luban, luban-os, xdesk) are released from their own repositories
(luban-os/*, design 2026-12-11 supplement three).

Its versions have one writer, this release (xlings design 2026-10-23 part 3, R1;
design 2026-12-16 supplement eight D137). The `.okb` is the images every system starts: where the
recipe has an `openkal` block, which the systems inherit (design 2027-01-01 §5.7), that block gets

    ["latest"] = { ref = "<version>" },
    ["<version>"] = {
        url = {
            GLOBAL = ".../releases/download/${version}/${name}-${version}.okb",
            CN     = ".../releases/download/${version}/${name}-${version}.okb",
        },
        sha256 = { <arch> = "<okb digest>", ... },
    },

from the release's `xlings-<version>.okb.sha256` sidecar (`gh release download`,
or the files in --sha256-dir). The `.okb` is one file for every architecture, so
every arch records the same digest. A recipe without an `openkal` block gets the
entry in the block of each system.
The platform single-file archives are legacy install-script compatibility and
are not written into the index. A missing sidecar writes nothing; a block that
already has the version is left alone, so a second run changes nothing; an older
version than latest's is added without moving latest.
Run it after the CN mirror is complete (`tools/mirror-latest.sh`), then open
the index PR.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

# recipe -> platform block -> the architectures the index lists in that block.
# The `.okb` is one file across all platforms and architectures; each listed arch
# gets the same digest.
IMAGES = {"openkal": ("x86_64", "aarch64")}
XLINGS = {
    "pkgs/x/xlings.lua": {
        "linux": ("x86_64", "aarch64"),
        "macosx": ("aarch64",),
        "windows": ("x86_64", "aarch64"),
    },
}
LATEST = re.compile(r'(\n            \["latest"\] = \{ ref = ")([^"]+)(" \},\n)')
DIGEST = re.compile(r"^[0-9a-f]{64}$")


def number(version):
    return tuple(int(part) for part in version.split("."))


def asset_name(version):
    return f"xlings-{version}.okb"


def read_digest(version, sha256_dir):
    """The release's `.okb` digest, or None when its sidecar is missing/invalid."""
    sidecar = asset_name(version) + ".sha256"
    if sha256_dir:
        path = Path(sha256_dir) / sidecar
        text = path.read_text() if path.is_file() else ""
    else:
        run = subprocess.run(["gh", "release", "download", f"v{version}", "-R", "openxlings/xlings",
                              "-p", sidecar, "-O", "-"], capture_output=True, text=True)
        text = run.stdout if run.returncode == 0 else ""
    digest = text.split()[0] if text.split() else ""
    return digest if DIGEST.match(digest) else None


def block_span(text, platform):
    """The platform block of `xpm`: from its `<platform> = {` to the next platform's."""
    xpm = text.find("\n    xpm = {\n")
    if xpm < 0:
        return None
    start = re.compile(rf"\n        {platform} = \{{\n").search(text, xpm)
    if not start:
        return None
    end = re.compile(r"\n        [a-z]+ = \{\n").search(text, start.end())
    return start.end(), (end.start() if end else len(text))


def okb_entry(version, digest, arches, indent="                "):
    digest_lines = "".join(f'{indent}    {arch} = "{digest}",\n' for arch in sorted(arches))
    return (f'{indent}url = {{\n'
            f'{indent}    GLOBAL = "https://github.com/xlings-res/xlings/releases/download/${{version}}/${{name}}-${{version}}.okb",\n'
            f'{indent}    CN = "https://gitcode.com/xlings-res/xlings/releases/download/${{version}}/${{name}}-${{version}}.okb",\n'
            f'{indent}}},\n'
            f'{indent}sha256 = {{\n{digest_lines}{indent}}},\n')


def with_version(text, recipe, version, digest):
    for platform, arches in (IMAGES if block_span(text, "openkal") else XLINGS[recipe]).items():
        span = block_span(text, platform)
        if not span:
            raise SystemExit(f"{recipe}: no {platform} block under xpm; nothing written")
        begin, end = span
        if f'\n            ["{version}"] = {{\n' in text[begin - 1:end]:
            continue
        latest = LATEST.search(text, begin - 1, end)
        if not latest:
            raise SystemExit(f"{recipe}: no [\"latest\"] in {platform}; nothing written")
        # A version older than the one latest names is added, latest stays.
        moved = number(version) > number(latest.group(2)) if re.fullmatch(r"[\d.]+", latest.group(2)) else True
        entry = (f'{latest.group(1)}{version if moved else latest.group(2)}{latest.group(3)}'
                 f'            ["{version}"] = {{\n'
                 f'{okb_entry(version, digest, arches)}'
                 f'            }},\n')
        text = text[:latest.start()] + entry + text[latest.end():]
    return text


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("version")
    parser.add_argument("index", type=Path)
    parser.add_argument("--sha256-dir", help="read <asset>.sha256 here instead of from the GitHub release")
    args = parser.parse_args(argv)
    if not re.fullmatch(r"\d+\.\d+\.\d+\.\d+", args.version):
        raise SystemExit(f"not a release version: {args.version}")

    digest = read_digest(args.version, args.sha256_dir)
    if digest is None:
        print(f"bump_index: sidecar of {asset_name(args.version)} missing; nothing written:",
              file=sys.stderr)
        print(f"  {asset_name(args.version)}.sha256", file=sys.stderr)
        return 1

    updates = {}
    for recipe in XLINGS:
        path = args.index / recipe
        before = path.read_text(encoding="utf-8")
        after = with_version(before, recipe, args.version, digest)
        if after != before:
            updates[path] = after
    for path, text in updates.items():
        path.write_text(text, encoding="utf-8")
    changed = ", ".join(str(p.relative_to(args.index)) for p in updates) or "nothing (already there)"
    print(f"bump_index: {args.version}: {changed}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
