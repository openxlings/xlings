#!/usr/bin/env python3
"""Builds the single-file xlings entry (design 2026-12-14 E9, N3).

  build_single_file.py --template DIR --out FILE --arch ARCH [--target TRIPLE]
                       [--version VERSION] [--image PATH] [--entry PATH]

The entry is the native `xlings-door` built with the carried section generated from:
  * this architecture's ok image (`<arch>-openkal` package);
  * the initial home files of the release template (`.xlings.json`, `config/`, the index snapshot);
  * the contentless entry itself, written into the home's store on first run.
"""
import argparse, os, shutil, subprocess, sys, tempfile
from pathlib import Path


def run(cmd, cwd, env=None, what="command"):
    print(f"[single-file] {what}: {' '.join(str(c) for c in cmd)}", flush=True)
    proc = subprocess.run(cmd, cwd=str(cwd), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if proc.returncode != 0:
        print(proc.stdout[-6000:], file=sys.stderr)
        raise SystemExit(f"single-file: {what} failed ({proc.returncode})")
    return proc.stdout


def version_of(root):
    text = (root / "libxlings" / "src" / "core" / "config.cppm").read_text()
    for line in text.splitlines():
        if 'VERSION = "' in line:
            return line.split('VERSION = "', 1)[1].split('"', 1)[0]
    raise SystemExit("single-file: VERSION not found")


def newest_entry(root, exe):
    base = root / "apps" / "door" / "target"
    found = []
    for p in base.rglob(exe):
        if p.parent.name == "bin" and p.is_file():
            found.append(p)
    if not found:
        raise SystemExit(f"single-file: no built {exe} under {base}")
    found.sort(key=lambda p: p.stat().st_mtime, reverse=True)
    return found[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--project-dir", default=Path(__file__).resolve().parents[2])
    ap.add_argument("--template", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--arch", required=True)
    ap.add_argument("--target", default=os.environ.get("MCPP_TARGET", ""))
    ap.add_argument("--version", default="")
    ap.add_argument("--image", default=os.environ.get("XLINGS_SINGLE_FILE_IMAGE", ""))
    ap.add_argument("--entry", default="")
    ap.add_argument("--work", default="")
    a = ap.parse_args()

    root = Path(a.project_dir).resolve()
    template = Path(a.template).resolve()
    out = Path(a.out).resolve()
    version = a.version or version_of(root)
    mcpp_arch = {"arm64": "aarch64", "amd64": "x86_64"}.get(a.arch, a.arch)
    mcpp = os.environ.get("MCPP_BIN", "mcpp")
    work = Path(a.work).resolve() if a.work else Path(tempfile.mkdtemp(prefix="xlings-single-"))
    work.mkdir(parents=True, exist_ok=True)
    jobs = os.environ.get("MCPP_JOBS", "24")
    base_env = os.environ.copy()
    base_env["MCPP_JOBS"] = jobs

    image = Path(a.image).resolve() if a.image else None
    if image is None:
        dist = root / "target" / "dist"
        before = {p: p.stat().st_mtime_ns for p in dist.iterdir()} if dist.is_dir() else {}
        env = base_env.copy()
        env.pop("XLINGS_CARRIED_BIN", None)
        run([mcpp, "pack", "--profile", "dist", "--target", f"{mcpp_arch}-openkal",
             "--pkg-format", "okb", "-o", str(work / "okb") + "/"],
            root, env, f"pack {mcpp_arch}-openkal")
        expected = dist / f"xlings-{version}-{mcpp_arch}-openkal" / "lib" / mcpp_arch / "xlings.oke"
        candidates = []
        if dist.is_dir():
            for p in dist.iterdir():
                if p.is_dir() and "openkal" in p.name:
                    img = p / "lib" / mcpp_arch / "xlings.oke"
                    if img.is_file() and (before.get(p, -1) != p.stat().st_mtime_ns or p.name == expected.parent.parent.name):
                        candidates.append(img)
        if expected.is_file():
            candidates.append(expected)
        if not candidates:
            raise SystemExit(f"single-file: no {mcpp_arch} ok image after pack")
        candidates.sort(key=lambda p: p.stat().st_mtime, reverse=True)
        image = candidates[0]
    if not image.is_file():
        raise SystemExit(f"single-file: image not found: {image}")
    print(f"[single-file] image: {image} ({image.stat().st_size} bytes)", flush=True)

    door_dir = root / "apps" / "door"
    target_args = ["--target", a.target] if a.target else []
    env = base_env.copy()
    env.pop("XLINGS_CARRIED_BIN", None)
    entry_exe = "xlings-door.exe" if ("windows" in a.target or os.name == "nt") else "xlings-door"
    entry = Path(a.entry).resolve() if a.entry else None
    if entry is None:
        run([mcpp, "build", "--profile", "dist", *target_args], door_dir, env, "build contentless entry")
        entry = newest_entry(root, entry_exe)
    if not entry.is_file():
        raise SystemExit(f"single-file: entry not found: {entry}")
    print(f"[single-file] contentless entry: {entry} ({entry.stat().st_size} bytes)", flush=True)

    carried = work / "carried.bin"
    run([sys.executable, str(root / "tools" / "ci" / "build_carried.py"),
         "--out", str(carried), "--image", str(image), "--entry", str(entry),
         "--home-template", str(template), "--version", version],
        root, base_env, "carried container")

    env = base_env.copy()
    env["XLINGS_CARRIED_BIN"] = str(carried)
    run([mcpp, "build", "--profile", "dist", *target_args], door_dir, env, "build single-file entry")
    built = newest_entry(root, entry_exe)
    out.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built, out)
    os.chmod(out, 0o755)
    print(f"[single-file] entry: {out} ({out.stat().st_size} bytes)", flush=True)
    if not a.work:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
