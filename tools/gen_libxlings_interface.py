#!/usr/bin/env python3
"""The interface inventory of libxlings, read from its exported module interface units.

What is public is what `libxlings/src/libxlings/*.cppm` export (`libxlings/mcpp.toml` `[modules] exports` asserts the
list). This reads those units and writes docs/generated/libxlings-interface.md: the contract's level and
features, each module's purpose, and each exported name with its declaration and the first sentence of
its comment. Nothing is written by hand there; the explanation is docs/specs/libxlings.md.

  python3 tools/gen_libxlings_interface.py            # check: exit 1 when the file is stale
  python3 tools/gen_libxlings_interface.py --write    # rewrite it
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "libxlings" / "src" / "libxlings"
OUT = ROOT / "docs" / "generated" / "libxlings-interface.md"


def first_sentence(lines: list[str]) -> str:
    text = " ".join(l.strip() for l in lines).strip()
    m = re.search(r"(?<=\.)\s", text)
    return (text[: m.start()] if m else text).strip()


def squash(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def depth_delta(line: str) -> int:
    code = re.sub(r'"(\\.|[^"\\])*"', '""', line.split("//")[0])
    return code.count("{") - code.count("}")


class Entry:
    def __init__(self, name: str, kind: str, decl: str, doc: str):
        self.name, self.kind, self.decl, self.doc = name, kind, decl, doc


def classify(decl: str) -> tuple[str, str]:
    d = decl.strip()
    m = re.match(r"(struct|class)\s+(\w+)", d)
    if m:
        return m.group(1), m.group(2)
    m = re.match(r"enum(?:\s+class)?\s+(\w+)", d)
    if m:
        return "enum", m.group(1)
    m = re.match(r"using\s+(\w+)\s*=", d)
    if m:
        return "alias", m.group(1)
    m = re.match(r"template\s*<[^>]*>\s*using\s+(\w+)\s*=", d)
    if m:
        return "alias", m.group(1)
    m = re.search(r"inline constexpr\s+[^=]*?\s(\w+)\s*(?:\{|=)", d)
    if m:
        return "constant", m.group(1)
    plain = re.sub(r"\[\[[^\]]*\]\]", "", d)
    m = re.match(r"[^=({]*?(operator\S+|\w+)\s*\(", plain)
    if m:
        return "function", m.group(1)
    m = re.match(r"[^=;{]*?(\w+)\s*(?:[={;]|$)", plain)
    if m:
        return "member", m.group(1)
    return "declaration", squash(d)[:40]


def signature(decl: str) -> str:
    """A function's declaration without its body: to the parenthesis that closes its parameters, then its qualifiers."""
    start = decl.index("(")
    depth = 0
    for k in range(start, len(decl)):
        depth += decl[k] == "("
        depth -= decl[k] == ")"
        if depth == 0:
            rest = re.match(r"\s*((?:const|noexcept|override|final|&&|&)\s*)*", decl[k + 1:])
            return squash(decl[: k + 1 + rest.end()])
    return squash(decl)


def read_scope(lines: list[str], i: int, in_class: bool) -> tuple[list[Entry], int]:
    """Entries of the declarations from line i to the brace that closes the scope."""
    entries: list[Entry] = []
    comment: list[str] = []
    private = False
    while i < len(lines):
        raw = lines[i]
        line = raw.strip()
        if not line:
            comment = []
            i += 1
            continue
        if line.startswith("//"):
            comment.append(line[2:].strip())
            i += 1
            continue
        if line.startswith("}"):
            return entries, i
        if in_class and re.match(r"(public|private|protected):", line):
            private = not line.startswith("public")
            comment = []
            i += 1
            continue
        # one declaration: until a `;` at brace depth 0, or the `}` that closes a body followed by `;`/nothing
        start, buf, depth = i, [], 0
        trailing = ""
        while i < len(lines):
            code = lines[i]
            trailing = ""
            if "//" in code and not re.search(r'"[^"]*//[^"]*"', code):
                code, _, tail = code.partition("//")
                trailing = tail.strip()
            buf.append(code.rstrip())
            depth += depth_delta(code)
            stripped = code.strip()
            i += 1
            if depth == 0 and (stripped.endswith(";") or stripped.endswith("}")):
                break
            if depth == 0 and stripped.endswith("{}"):
                break
        decl = "\n".join(buf)
        head = decl.split("{")[0] if re.match(r"\s*(struct|class|enum)", decl) else decl
        kind, name = classify(decl)
        if kind in ("struct", "class", "enum"):
            trailing = ""
        doc = first_sentence(comment) or trailing
        if not private:
            if kind in ("struct", "class"):
                entries.append(Entry(name, kind, squash(head), doc))
                body_start = start
                while "{" not in lines[body_start]:
                    body_start += 1
                inner, _ = read_scope(lines, body_start + 1, kind == "class")
                for e in inner:
                    e.name = f"{name}::{e.name}"
                    entries.append(e)
            elif kind == "enum":
                body = squash(decl)
                entries.append(Entry(name, kind, body if len(body) < 140 else squash(head), doc))
            elif kind == "function":
                entries.append(Entry(name, kind, signature(decl), doc))
            else:
                entries.append(Entry(name, kind, squash(decl).rstrip(";"), doc))
        comment = []
    return entries, i


def module_of(path: Path) -> tuple[str, str, list[Entry]]:
    lines = path.read_text().splitlines()
    purpose: list[str] = []
    for l in lines:
        if l.startswith("//"):
            purpose.append(l[2:].strip())
        else:
            break
    name = next(re.match(r"export module ([\w.]+);", l).group(1) for l in lines if l.startswith("export module"))
    entries: list[Entry] = []
    i = 0
    while i < len(lines):
        m = re.match(r"export namespace ([\w:]+) \{", lines[i])
        if m:
            inner, i = read_scope(lines, i + 1, False)
            ns = m.group(1)
            for e in inner:
                e.name = e.name if ns == "libxlings" else f"{ns.removeprefix('libxlings::')}::{e.name}"
                entries.append(e)
        i += 1
    para = " ".join(p for p in purpose if p).strip()
    return name, para, entries


def render() -> str:
    version = (SRC / "version.cppm").read_text()
    level = re.search(r"api_level\s*=\s*(\d+)", version).group(1)
    features = re.findall(r'"(\w+)"', version[version.index("features"):version.index("};", version.index("features"))])
    units = sorted(SRC.glob("*.cppm"), key=lambda p: (p.stem != "libxlings", p.stem != "version", p.stem))
    modules = [module_of(p) for p in units if p.stem != "libxlings"]
    codes = sorted({c for p in list(SRC.glob("*.cpp")) + list((SRC / "internal").glob("*.cpp"))
                    for c in re.findall(r'"(libxlings\.[a-z_]+)"', p.read_text())})

    out = [
        "# libxlings interface inventory", "",
        "<!-- Generated from the exported module interface units of libxlings/src/libxlings; do not edit by hand.",
        "     Regenerate with: python3 tools/gen_libxlings_interface.py --write -->", "",
        f"`api_level` {level}. Features: " + ", ".join(f"`{f}`" for f in features) + ".", "",
        "The explanation of the interface, its rules and its errors is [libxlings](../specs/libxlings.md). "
        "This inventory lists what each public module exports; a name that is not here is not public.", "",
        "| Module | What it is for |", "|---|---|",
    ]
    for name, para, _ in modules:
        out.append(f"| `{name}` | {first_sentence([para])} |")
    out.append("| `libxlings` | the whole surface: re-exports every module above |")
    out.append("")
    for name, para, entries in modules:
        out += [f"## `{name}`", "", para, ""]
        if entries:
            out += ["| Name | Kind | Declaration | |", "|---|---|---|---|"]
            for e in entries:
                decl = e.decl.replace("|", "\\|")
                out.append(f"| `{e.name}` | {e.kind} | `{decl}` | {e.doc.replace('|', chr(92) + '|')} |")
            out.append("")
    out += ["## Problem codes", "",
            "A `Problem`'s `code` is stable. These are the codes libxlings raises itself; an operation that fails "
            "inside the core carries the core's own code (`docs/generated/diagnostic-codes.md`), and one that "
            "ended with an error and no problem carries `libxlings.<kind>` for the error's kind.", ""]
    out += [f"- `{c}`" for c in codes]
    out.append("")
    return "\n".join(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    text = render()
    if args.write:
        OUT.write_text(text)
        print(f"wrote {OUT.relative_to(ROOT)}")
        return 0
    if not OUT.is_file() or OUT.read_text() != text:
        print("docs/generated/libxlings-interface.md is stale. Regenerate with:\n"
              "  python3 tools/gen_libxlings_interface.py --write", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
