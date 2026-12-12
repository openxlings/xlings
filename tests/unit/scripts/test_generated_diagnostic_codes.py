#!/usr/bin/env python3
"""The diagnostic codes' reference, rendered from xlings' code table
(`xlings --diagnostic-codes-json`, design 2026-12-11 §6.4.1) and checked for drift; and
every way's command, checked against the command tree of the program it runs (xlings', luban's):
its command path exists and each option it writes is one of that command's.

    test_generated_diagnostic_codes.py --xlings <path> [--luban <path>] [--write]
"""
from pathlib import Path
import argparse
import json
import shlex
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--xlings", required=True)
parser.add_argument("--luban", help="the luban beside the xlings under test, when elsewhere")
parser.add_argument("--write", action="store_true",
                    help="rewrite docs/generated/diagnostic-codes.md in place")
args = parser.parse_args()
root = Path(__file__).resolve().parents[3]
rows = json.loads(subprocess.check_output([args.xlings, "--diagnostic-codes-json"], text=True))


def cell(text):
    return text.replace("|", "\\|")


lines = ["# Diagnostic codes", "",
         "<!-- Generated from `xlings --diagnostic-codes-json` (the code table,",
         "     src/core/diag_codes.cpp); do not edit by hand. Regenerate with:",
         "       python3 tests/unit/scripts/test_generated_diagnostic_codes.py \\",
         "         --xlings <path-to-xlings> --write",
         "-->", "",
         "Every code a diagnostic of xlings carries ([Diagnostics](../specs/diagnostics.md)): its level, "
         "what it means, and its ways out. A way's command is shown with `{...}` where the diagnostic "
         "fills in what it knows. *Here* runs where the diagnostic was shown; *elsewhere* where its "
         "label says (the administrator, the host, a terminal someone answers, a machine with a "
         "network). `XLINGS_TRACE=diag` prints each diagnostic's whole record.", "",
         "| Code | Level | Meaning | Ways out |", "|---|---|---|---|"]
for row in rows:
    ways = "<br>".join(f"{cell(w['label'])}: `{cell(w['shape'])}`"
                       + (" (elsewhere)" if w["reach"] == "elsewhere" else "")
                       for w in row["ways"]) or "—"
    lines.append(f"| `{row['code']}` | {', '.join(row['levels'])} | {cell(row['meaning'])} | {ways} |")
lines.append("")

generated = "\n".join(lines).rstrip() + "\n"
reference = root / "docs/generated/diagnostic-codes.md"
if args.write:
    reference.write_text(generated)
    print(f"wrote {reference.relative_to(root)}")
elif not reference.is_file() or generated != reference.read_text():
    raise SystemExit(
        "the generated diagnostic codes reference is stale. Regenerate with:\n"
        f"  python3 tests/unit/scripts/test_generated_diagnostic_codes.py --xlings {args.xlings} --write")

# Every row with ways names its scenario; a row without ways needs none.
for row in rows:
    if row["ways"] and not row["proof"]:
        raise SystemExit(f"{row['code']}: a row with ways names no scenario (proof)")
    if row["levels"][0] in ("warn", "error") and not row["ways"]:
        raise SystemExit(f"{row['code']}: a warning or an error with no way out")

# The command trees the ways run in.
luban = Path(args.luban) if args.luban else next(
    (c for c in (Path(args.xlings).parent / "luban", Path(args.xlings).parent / "luban-tool" / "luban")
     if c.is_file()), None)
trees = {"xlings": json.loads(subprocess.check_output([args.xlings, "--command-reference-json"], text=True))}
if luban is not None:
    trees["luban"] = json.loads(subprocess.check_output([str(luban), "--command-reference-json"], text=True))


def options_of(node):
    names = set()
    for option in node["options"]:
        for word in option["syntax"].replace(",", " ").split():
            if word.startswith("-"):
                names.add(word)
    return names


def check(code, shape):
    words = shlex.split(shape.replace("{", "X").replace("}", "X"))
    if words and words[0] == "sudo":
        words = words[1:]
    if not words or words[0] not in ("xlings", "luban"):
        return   # not a program of ours (`cd`): nothing to check it against
    if words[0] not in trees:
        raise SystemExit(f"{code}: '{shape}' runs luban, and there is no luban to check it against")
    node = trees[words[0]]
    known = options_of(node)    # the global options
    rest = words[1:]
    if rest and rest[0].startswith("X") and rest[0].endswith("X"):
        return   # `xlings {command}`: the command that was refused, whatever it is
    while rest and not rest[0].startswith("-"):
        child = next((c for c in node["subcommands"] if c["name"] == rest[0]), None)
        if child is None:
            break
        node, rest = child, rest[1:]
        known |= options_of(node)
    if node is trees[words[0]] and rest and not rest[0].startswith("-"):
        raise SystemExit(f"{code}: '{shape}': '{rest[0]}' is not a command of {words[0]}")
    for word in rest:
        if word == "--":
            break
        if word.startswith("-X") or word.startswith("--X"):
            continue   # `--{setting}`: an option the diagnostic names, whichever it is
        if word.startswith("-") and word.split("=")[0] not in known and word not in ("-y", "--yes"):
            raise SystemExit(f"{code}: '{shape}': {word} is not an option of that command")


for row in rows:
    for way in row["ways"]:
        check(row["code"], way["shape"])
