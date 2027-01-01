#!/usr/bin/env python3
"""tools/bump_index.py writes a release into the index (part 3, U3).

xim:xlings has one writer of its versions: this release. The entries it writes are the ones written
by hand before it, byte for byte; a missing asset writes nothing; a second run changes nothing.
"""
from pathlib import Path
import hashlib
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools/bump_index.py"
OLD, NEW = "2026.1.1.1", "2026.1.2.1"


def entry(version, digests):
    lines = "".join(f'                    {arch} = "{d}",\n' for arch, d in sorted(digests.items()))
    return (f'            ["{version}"] = {{\n'
            f'                url = {{\n'
            f'                    GLOBAL = "https://github.com/xlings-res/xlings/releases/download/${{version}}/${{name}}-${{version}}.okb",\n'
            f'                    CN = "https://gitcode.com/xlings-res/xlings/releases/download/${{version}}/${{name}}-${{version}}.okb",\n'
            f'                }},\n'
            f'                sha256 = {{\n{lines}                }},\n            }},\n')


def block(platform, version, digests, head=""):
    return (f'        {platform} = {{\n{head}            ["latest"] = {{ ref = "{version}" }},\n'
            f'{entry(version, digests)}        }},\n')


def recipe(blocks):
    return 'package = {\n    name = "x",\n\n    xpm = {\n' + "".join(blocks) + "    },\n}\n"


RECIPES = {
    "pkgs/x/xlings.lua": {"linux": ["x86_64", "aarch64"], "macosx": ["aarch64"], "windows": ["x86_64", "aarch64"]},
}
ASSET = "okb"
# A block may carry what is not a version (deps, a comment) before its latest.
HEAD = {"linux": '            deps = {\n                "xim:glibc",\n            },\n',
        "macosx": "            -- written by xlings' release\n"}


def digest(product, platform, arch, version):
    return hashlib.sha256(f"{product} {platform} {arch} {version}".encode()).hexdigest()


def index_at(work, version):
    for path, platforms in RECIPES.items():
        blocks = [block(p, version, {a: digest("xlings", "okb", "okb", version) for a in arches}, HEAD.get(p, ""))
                  for p, arches in platforms.items()]
        (work / path).parent.mkdir(parents=True, exist_ok=True)
        (work / path).write_text(recipe(blocks))


def sidecars(work, version, skip=None):
    out = work / "sha"
    out.mkdir(exist_ok=True)
    name = f"xlings-{version}.okb"
    if name != skip:
        (out / f"{name}.sha256").write_text(f"{digest('xlings', 'okb', 'okb', version)}  {name}\n")
    return out


def run(work, version, sha):
    return subprocess.run([sys.executable, str(TOOL), version, str(work / "idx"), "--sha256-dir", str(sha)]
                          , capture_output=True, text=True)


def expected(version_old, version_new):
    """What a hand-written bump looks like: latest moved, the new entry above the old one."""
    texts = {}
    for path, platforms in RECIPES.items():
        blocks = []
        for p, arches in platforms.items():
            old = block(p, version_old, {a: digest("xlings", "okb", "okb", version_old) for a in arches}, HEAD.get(p, ""))
            new = entry(version_new, {a: digest("xlings", "okb", "okb", version_new) for a in arches})
            moved = old.replace(f'{{ ref = "{version_old}" }},\n', f'{{ ref = "{version_new}" }},\n' + new)
            blocks.append(moved)
        texts[path] = recipe(blocks)
    return texts


def test_writes_every_platform_of_every_product_as_by_hand():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        index_at(work / "idx", OLD)
        result = run(work, NEW, sidecars(work, NEW))
        assert result.returncode == 0, result.stderr
        for path, text in expected(OLD, NEW).items():
            got = (work / "idx" / path).read_text()
            assert got == text, f"{path}:\n{got}"


def test_a_second_run_changes_nothing():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        index_at(work / "idx", OLD)
        sha = sidecars(work, NEW)
        assert run(work, NEW, sha).returncode == 0
        first = {p: (work / "idx" / p).read_text() for p in RECIPES}
        result = run(work, NEW, sha)
        assert result.returncode == 0, result.stderr
        assert "already there" in result.stdout, result.stdout
        assert first == {p: (work / "idx" / p).read_text() for p in RECIPES}


def test_a_missing_asset_writes_nothing():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        index_at(work / "idx", OLD)
        before = {p: (work / "idx" / p).read_text() for p in RECIPES}
        missing = f"xlings-{NEW}.okb"
        result = run(work, NEW, sidecars(work, NEW, skip=missing))
        assert result.returncode != 0
        assert (missing + ".sha256") in result.stderr, result.stderr
        assert before == {p: (work / "idx" / p).read_text() for p in RECIPES}


def test_macos_arm64_assets_are_the_index_aarch64():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        index_at(work / "idx", OLD)
        assert run(work, NEW, sidecars(work, NEW)).returncode == 0
        text = (work / "idx/pkgs/x/xlings.lua").read_text()
        mac = text[text.index("        macosx = {"):text.index("        windows = {")]
        assert f'aarch64 = "{digest("xlings", "okb", "okb", NEW)}"' in mac, mac


def test_the_images_of_every_system_are_written_once():
    """A recipe with an `openkal` block, which the systems inherit beside their archives of before."""
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        path = work / "idx/pkgs/x/xlings.lua"
        path.parent.mkdir(parents=True)
        digests = {a: digest("xlings", "okb", "okb", OLD) for a in ("x86_64", "aarch64")}
        systems = [f'        {p} = {{\n            inherits = "openkal",\n            ["0.1.0"] = "XLINGS_RES",\n        }},\n'
                   for p in ("linux", "macosx", "windows")]
        path.write_text(recipe([block("openkal", OLD, digests)] + systems))
        before = path.read_text()
        assert run(work, NEW, sidecars(work, NEW)).returncode == 0
        new = entry(NEW, {a: digest("xlings", "okb", "okb", NEW) for a in ("x86_64", "aarch64")})
        assert path.read_text() == before.replace(f'{{ ref = "{OLD}" }},\n', f'{{ ref = "{NEW}" }},\n' + new)


def test_an_older_version_is_added_without_moving_latest():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        index_at(work / "idx", NEW)
        older = "2026.1.1.9"
        assert run(work, older, sidecars(work, older)).returncode == 0
        text = (work / "idx/pkgs/x/xlings.lua").read_text()
        assert f'["latest"] = {{ ref = "{NEW}" }}' in text, text
        assert f'["{older}"] = {{' in text, text


if __name__ == "__main__":
    failures = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print(f"ok   {name}")
            except AssertionError as error:
                print(f"FAIL {name}: {error}", file=sys.stderr)
                failures += 1
    if failures:
        raise SystemExit(f"{failures} bump_index contract(s) failed")
    print("bump_index: ok")
