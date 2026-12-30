#!/usr/bin/env python3
"""The themes xlings ships are what the image carries: an `.okb` is an image alone, and the homes a package
install upgrades take the files from the literals in it."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]

failures = []
embedded = (ROOT / "libxlings/src/core/xself/theme_resources.cppm").read_text()
shipped = sorted((ROOT / "config" / "themes").glob("*.json"))
for file in shipped:
    literal = re.search(rf'inline constexpr std::string_view {file.stem.replace("-", "_")} = R"THEME\((.*?)\)THEME";', embedded, re.S)
    if not literal:
        failures.append(f"theme_resources.cppm has no literal for {file.name}")
    elif literal.group(1) != file.read_text():
        failures.append(f"theme_resources.cppm differs from config/themes/{file.name}")
if not shipped:
    failures.append("config/themes has no theme")

if failures:
    print("shipped themes: FAILED", *failures, sep="\n  ", file=sys.stderr)
    sys.exit(1)
print(f"shipped themes: ok ({len(shipped)} files)")
