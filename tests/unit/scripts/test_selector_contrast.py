#!/usr/bin/env python3
"""The picker draws every style a theme can ask for, in colours meant for text; the shipped themes are
what the image carries.

The picker's frame, its separators and its key hints were once drawn with the theme's `border`, a
divider's colour, at 1.6:1 against the background: the whole widget sat in it. That every colour of
text in a shipped theme stands at 4.5:1 is measured by tests/unit/test_theme.cpp.
"""
import re
import sys
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[3]


failures = []

# The picker must not be painting text with `border`.
# Code only. A comment explaining why `border` was removed must not count as
# still using it -- an assertion that a file does not CONTAIN a string is
# almost always too coarse, and here it would forbid recording the reason.
sel_lines = [
    l for l in (ROOT / "modules" / "ui" / "src" / "prompt.cpp").read_text().splitlines()
    if not l.lstrip().startswith("//")
]
if any("theme::border()" in l for l in sel_lines):
    failures.append("prompt.cpp paints with theme::border(), a divider's colour")

# Each shipped theme states which picker it wants, and the value must be one
# the binary knows. A theme asking for a style that does not exist would render
# the default and look like the setting does nothing.
import json
KNOWN = {"inline", "plain", "framed"}
expected = {"mono": "plain", "high-contrast": "framed"}
for name, want in expected.items():
    f = ROOT / "config" / "themes" / f"{name}.json"
    if not f.is_file():
        failures.append(f"config/themes/{name}.json is missing")
        continue
    got = json.loads(f.read_text()).get("selector")
    if got not in KNOWN:
        failures.append(f"{name}.json asks for selector {got!r}, not one of {sorted(KNOWN)}")
    elif got != want:
        failures.append(f"{name}.json selector is {got!r}, expected {want!r}")

# And the three styles must all be reachable from the code, or a theme could
# name one that silently falls through to the default.
sel_src = (ROOT / "modules" / "ui" / "src" / "prompt.cpp").read_text()
for style in ("Plain", "Framed", "Inline"):
    if f"SelectorStyle::{style}" not in sel_src:
        failures.append(f"prompt.cpp does not render SelectorStyle::{style}")

# The image carries the shipped themes for the homes a package install upgrades without a payload
# tree: the embedded literals must stay byte-identical to the repository's files.
embedded_src = (ROOT / "libxlings/src/core/xself/theme_resources.cppm").read_text()
for name in ("mono", "high-contrast", "indigo"):
    ident = name.replace("-", "_")
    m = re.search(rf'inline constexpr std::string_view {ident} = R"THEME\((.*?)\)THEME";', embedded_src, re.S)
    if not m:
        failures.append(f"theme_resources.cppm has no literal for {name}")
        continue
    disk = (ROOT / "config" / "themes" / f"{name}.json").read_text()
    if m.group(1) != disk:
        failures.append(f"theme_resources.cppm {name} differs from config/themes/{name}.json")

if failures:
    print("selector contrast: FAILED", file=sys.stderr)
    for f in failures:
        print(f"  {f}", file=sys.stderr)
    sys.exit(1)

print("selector contrast: ok (three styles reachable; the embedded themes are the files)")
