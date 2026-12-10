#!/usr/bin/env python3
"""The requirement IDs a ledger must see covered: one per line, the `required` ones of a
requirement file (tests/requirements.toml, luban/tests/requirements.toml). mtest.toml's
[ledger.*] runs this; a passing case covers an ID with `clause{"ID"}` (design 2026-12-11 §16.1, X1).

Usage: requirement_ids.py <requirements.toml> [--kind flow|isolation] [--prefix P] [--luban]

The gate of one system's CI (XLINGS_GATE_HOST, set by `tools/ci/tests.py gate --host`) leaves out
an ID whose `hosts` does not name that system: another system's CI proves it. Luban's file
(`--luban`) gives nothing while Luban's CI is paused (LUBAN_CI is not `on`, design 2026-12-05 §3.6).
"""
import os
import sys
import tomllib

path = sys.argv[1]
kind = sys.argv[sys.argv.index('--kind') + 1] if '--kind' in sys.argv else None
prefix = sys.argv[sys.argv.index('--prefix') + 1] if '--prefix' in sys.argv else ''
host = os.environ.get('XLINGS_GATE_HOST', '')
if '--luban' in sys.argv and os.environ.get('LUBAN_CI', 'off') != 'on':
    sys.exit(0)
with open(path, 'rb') as f:
    table = tomllib.load(f)
for rid, req in table.items():
    if req.get('status', 'required') != 'required':
        continue
    if kind and req.get('kind', 'flow') != kind:
        continue
    if host and req.get('hosts') and host not in req['hosts']:
        continue
    print(prefix + rid)
