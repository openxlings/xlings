#!/usr/bin/env python3
"""Builds the single-file xlings container (design 2026-12-14 E9, N3).

  build_carried.py --out FILE --image xlings.oke --entry xlings-door
                   --home-template DIR --version <version>

The container is a 64 KiB header followed by three aligned blobs:
  * the ok image of this system's architecture (`xlings.oke`);
  * the initial home files (`.xlings.json`, `config/themes/`, `data/xim-pkgindex/`) in a simple
    `XLINGS_SNAP1` listing the entry writes into a new home;
  * the contentless entry binary, installed as `<home>/bin/xlings` and in the store's ok payload.

Header layout (little-endian):
  0   magic  "XLINGS_CARRIED1\\0" (16 bytes)
  16  u32    format version (1)
  24  u64    image offset, u64 image size
  40  u64    snapshot offset, u64 snapshot size
  56  u64    entry offset, u64 entry size
  80  char[64] version (NUL terminated)
"""
import argparse, os, struct, sys

ALIGN = 65536

def align(n):
    return (n + ALIGN - 1) // ALIGN * ALIGN

def snapshot(template):
    out = bytearray(b"XLINGS_SNAP1\n")
    def add(rel, path):
        data = open(path, "rb").read()
        r = rel.replace(os.sep, "/").encode()
        out.extend(struct.pack("<I", len(r)))
        out.extend(struct.pack("<Q", len(data)))
        out.extend(r)
        out.extend(data)
    def add_tree(root, base):
        for cur, dirs, files in os.walk(root):
            dirs[:] = sorted(d for d in dirs if d != ".git")
            for name in sorted(files):
                if name in (".xlings-index-cache.json",):
                    continue
                p = os.path.join(cur, name)
                if os.path.islink(p) or not os.path.isfile(p):
                    continue
                if name == "xim-indexrepos.json":
                    if open(p, "rb").read().strip() in (b"{}", b""):
                        continue
                add(os.path.join(base, os.path.relpath(p, root)), p)
    root = os.path.abspath(template)
    cfg = os.path.join(root, ".xlings.json")
    if os.path.isfile(cfg):
        add(".xlings.json", cfg)
    config = os.path.join(root, "config")
    if os.path.isdir(config):
        add_tree(config, "config")
    index = os.path.join(root, "data", "xim-pkgindex")
    if os.path.isdir(index):
        add_tree(index, "data/xim-pkgindex")
    subindex = os.path.join(root, "data", "xim-index-repos")
    if os.path.isdir(subindex):
        add_tree(subindex, "data/xim-index-repos")
    out.extend(struct.pack("<I", 0))
    return bytes(out)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--image", required=True)
    ap.add_argument("--entry", required=True)
    ap.add_argument("--home-template", required=True)
    ap.add_argument("--version", required=True)
    a = ap.parse_args()

    image = open(a.image, "rb").read()
    entry = open(a.entry, "rb").read()
    snap = snapshot(a.home_template)
    if len(a.version.encode()) >= 64:
        sys.exit("version too long")
    image_off = ALIGN
    snap_off = align(image_off + len(image))
    entry_off = align(snap_off + len(snap))
    total = align(entry_off + len(entry))
    blob = bytearray(total)
    blob[0:16] = b"XLINGS_CARRIED1\0"
    struct.pack_into("<I", blob, 16, 1)
    struct.pack_into("<QQ", blob, 24, image_off, len(image))
    struct.pack_into("<QQ", blob, 40, snap_off, len(snap))
    struct.pack_into("<QQ", blob, 56, entry_off, len(entry))
    blob[80:80 + len(a.version.encode())] = a.version.encode()
    blob[image_off:image_off + len(image)] = image
    blob[snap_off:snap_off + len(snap)] = snap
    blob[entry_off:entry_off + len(entry)] = entry
    with open(a.out, "wb") as f:
        f.write(blob)
    print(f"carried: {a.out} ({total} bytes: image {len(image)}, snapshot {len(snap)}, entry {len(entry)})")

if __name__ == "__main__":
    main()
