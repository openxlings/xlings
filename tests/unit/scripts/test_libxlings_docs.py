"""The documents of libxlings say what the code exports (design 2026-12-14 D104, D105).

The interface inventory is generated from the exported module interface units; the explanation is
docs/specs/libxlings.md. Three things must agree: the units, the manifest's `[modules] exports`,
and the documents.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
UMBRELLA = ROOT / "libxlings" / "src" / "libxlings.cppm"
SRC = ROOT / "libxlings" / "src" / "libxlings"
SPEC = (ROOT / "docs/specs/libxlings.md").read_text(encoding="utf-8")


def _exported_modules() -> set[str]:
    return {m.group(1) for p in [UMBRELLA, *SRC.glob("*.cppm")]
            for m in [re.search(r"^export module ([\w.]+);", p.read_text(), re.MULTILINE)] if m}


def test_the_inventory_is_current():
    done = subprocess.run([sys.executable, str(ROOT / "tools/gen_libxlings_interface.py")],
                          capture_output=True, text=True)
    assert done.returncode == 0, done.stderr


def test_the_manifest_asserts_every_public_module():
    manifest = (ROOT / "libxlings/mcpp.toml").read_text(encoding="utf-8")
    block = re.search(r"exports\s*=\s*\[(.*?)\]", manifest, re.DOTALL)
    assert block, "libxlings/mcpp.toml has no [modules] exports"
    listed = set(re.findall(r'"([\w.]+)"', block.group(1)))
    assert listed == _exported_modules(), (
        f"[modules] exports and the units in libxlings/src/libxlings differ: "
        f"only in the manifest {sorted(listed - _exported_modules())}, "
        f"only in the units {sorted(_exported_modules() - listed)}")


def test_the_umbrella_re_exports_every_module():
    umbrella = UMBRELLA.read_text(encoding="utf-8")
    re_exported = set(re.findall(r"^export import ([\w.]+);", umbrella, re.MULTILINE))
    assert re_exported == _exported_modules() - {"libxlings"}


def test_every_module_is_explained():
    for module in _exported_modules() - {"libxlings"}:
        assert f"`{module}`" in SPEC, f"docs/specs/libxlings.md does not mention `{module}`"


def test_every_problem_code_is_documented():
    codes = {c for p in list(SRC.glob("*.cpp")) + list((SRC / "internal").glob("*.cpp"))
             for c in re.findall(r'"(libxlings\.[a-z_]+)"', p.read_text())}
    assert codes, "no problem code found in the sources"
    for code in sorted(codes):
        short = "." + code.removeprefix("libxlings.")
        assert f"`{code}`" in SPEC or f"`{short}`" in SPEC, f"docs/specs/libxlings.md does not document `{code}`"


def test_the_features_are_unique_and_the_level_is_an_integer():
    version = (SRC / "version.cppm").read_text(encoding="utf-8")
    features = re.findall(r'"(\w+)"', version[version.index("features"):version.index("};", version.index("features"))])
    assert len(features) == len(set(features)), "a feature is listed twice"
    declared = int(re.search(r"std::array<std::string_view,\s*(\d+)>", version).group(1))
    assert declared == len(features), f"features says {declared} entries and lists {len(features)}"
    assert re.search(r"api_level\s*=\s*\d+", version)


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
        raise SystemExit(f"{failures} libxlings document contract(s) failed")
    print("libxlings documents: ok")
