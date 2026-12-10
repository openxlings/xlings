#!/usr/bin/env python3
"""Every module that includes <windows.h> must define NOMINMAX first.

windows.h defines `min` and `max` as function-like macros. A module that
includes it without NOMINMAX compiles fine until someone writes
`std::min({a, b, c})` in it, and then clang reports:

    error: too many arguments provided to function-like macro invocation
    note: macro 'min' defined here

The error names the call site and says nothing about the include four hundred
lines above it, so it reads as a problem with the algorithm rather than with
the header. It also cannot fail on Linux or macOS, which is how
src/core/subos.cppm went four consecutive Windows runs red while every local
gate stayed green.

Three of the four modules that include windows.h already had NOMINMAX. This
check exists so the fourth cannot happen again from a machine that has no way
to observe it.

The project's C++ has no preprocessor directive of its own
(tools/lint_platform_branches.sh): NOMINMAX comes from the package's manifest,
`-DNOMINMAX` in the Windows target's cxxflags (`[target.windows.build]`), and
a `#define NOMINMAX` above the include is accepted as well.
"""
from pathlib import Path
import re
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
# Every tree that holds this project's own C++ -- NOT just `src`.
#
# `platform` moved to `modules/platform` and it is the main place <windows.h>
# is included. A scanner rooted at `src` alone would have gone on printing
# "ok (N modules)" while checking none of them: fewer files found reads
# exactly like fewer violations. Roots that do not exist are skipped, so this
# list can name trees before they are created.
SRC_ROOTS = [ROOT / "src", ROOT / "modules", ROOT / "apps", ROOT / "luban"]

INCLUDE = re.compile(r'^\s*#\s*include\s*<windows\.h>', re.IGNORECASE)
DEFINE = re.compile(r'^\s*#\s*define\s+NOMINMAX\b')

failures = []
checked = 0
_manifests = {}


def manifest_defines_nominmax(path):
    """The nearest mcpp.toml above `path` gives its Windows target -DNOMINMAX."""
    for parent in path.parents:
        manifest = parent / "mcpp.toml"
        if manifest.is_file():
            if manifest not in _manifests:
                doc = tomllib.loads(manifest.read_text(encoding="utf-8"))
                build = doc.get("target", {}).get("windows", {}).get("build", {})
                _manifests[manifest] = "-DNOMINMAX" in build.get("cxxflags", [])
            return _manifests[manifest]
        if parent == ROOT:
            return False
    return False


sources = []
for root_dir in SRC_ROOTS:
    if not root_dir.is_dir():
        continue
    sources += sorted(root_dir.rglob("*.cppm")) + sorted(root_dir.rglob("*.cpp"))
if not sources:
    print("windows header hygiene: FAILED — no sources found under "
          + ", ".join(str(r.relative_to(ROOT)) for r in SRC_ROOTS), file=sys.stderr)
    sys.exit(1)

for path in sources:
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    include_at = next((i for i, l in enumerate(lines) if INCLUDE.match(l)), None)
    if include_at is None:
        continue
    checked += 1
    # NOMINMAX has to come BEFORE the include to have any effect.
    if not any(DEFINE.match(l) for l in lines[:include_at]) and not manifest_defines_nominmax(path):
        rel = path.relative_to(ROOT)
        failures.append(f"{rel}:{include_at + 1}: includes <windows.h> "
                        f"without NOMINMAX (its manifest's Windows cxxflags)")

if failures:
    print("windows header hygiene: FAILED", file=sys.stderr)
    for f in failures:
        print(f"  {f}", file=sys.stderr)
    print("\n  Add \"-DNOMINMAX\" to the package's [target.windows.build] cxxflags, as "
          "modules/platform/mcpp.toml does.", file=sys.stderr)
    sys.exit(1)

print(f"windows header hygiene: ok ({checked} module(s) include <windows.h>, "
      f"all with NOMINMAX)")
