#!/usr/bin/env python3
"""CI's runs of the tests, through the mtest engine (design 2026-12-11 §16.1, X1).

  tests.py run --out DIR [--caps a,b,...] [--pass CASE ...] [--count N] [--no-host | --host-args "..."]
               -- <mtest run arguments>
  tests.py gate --host SYSTEM --in DIR [--in DIR ...] [--set full]   (each DIR a job's attached store)

`run` runs `mtest run <arguments>` with its report written into DIR (report.json, report.md,
junit.xml), leaves Luban's cases out unless LUBAN_CI is on (`--exclude-tag luban`), and then holds
the run to what the job promised:

  --caps   capabilities this job has: a case skipped for a missing capability named here fails
           the job (a job must not silently skip its own subject)
  --pass   cases that must have run and passed (identifiers)
  --count  the number of cases that must have run, all passing
  --no-host  the job has no build of the C++ tests and runs only programs mtest.toml names (the
           scripts): mtest is not to ask mcpp for its programs. mtest 0.11.3 always asks its host
           when mtest.toml names one, so the run reads a copy of mtest.toml without `[host]` (the
           gap U2 of design 2026-12-11 asks mtest for `run --no-host`; this goes with it)
  --host-args  what mcpp is given for the programs (`--profile asan`): `[host] args` for this run

The step summary gets mtest's markdown. The exit status is mtest's, or 1 when a promise fails.

Every run joins the group of this CI run (`--group $GITHUB_RUN_ID`). `gate` takes each job's store
in (`mtest ci collect`), writes the group's report (`mtest ci report`), and judges the group:
failures, budgets and the requirement ledgers (`mtest gate` on each run of the group; a ledger is
met by any passing case of the group), and every program of mtest.toml against
the hosts that ran it (`mtest ci coverage`; Luban's left out while paused; a case that runs only on
another system is that system's gate's; the scripts run_all.sh says another program runs are left out). It reads mtest.toml
without `[host]`: the gate's job has no build, and what it judges are the runs. `--host` names the system whose CI the group is: an ID
another system proves (`hosts` in tests/requirements.toml) is left to that system's gate.
"""
import argparse
import contextlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path


def summary(text):
    path = os.environ.get('GITHUB_STEP_SUMMARY')
    if path:
        with open(path, 'a', encoding='utf-8') as f:
            f.write(text + '\n')


def without_host(text):
    """mtest.toml without its `[host]` table."""
    out, skipping = [], False
    for line in text.splitlines(keepends=True):
        stripped = line.strip()
        if stripped.startswith('['):
            skipping = stripped == '[host]'
        if not skipping:
            out.append(line)
    return ''.join(out)


def with_host_args(text, host_args):
    """mtest.toml whose `[host]` gives mcpp these arguments too (`[host] args`)."""
    items = ', '.join(json.dumps(a) for a in host_args)
    return text.replace('[host]\n', f'[host]\nargs = [{items}]\n', 1)


@contextlib.contextmanager
def config_for(leave_host_out=False, host_args=()):
    """mtest.toml as this job reads it while the block runs: without `[host]`, or with the
    arguments mcpp is given for its programs (`--profile asan`)."""
    config = Path('mtest.toml')
    if not (leave_host_out or host_args) or not config.exists():
        yield
        return
    original = config.read_text(encoding='utf-8')
    text = without_host(original) if leave_host_out else with_host_args(original, host_args)
    config.write_text(text, encoding='utf-8')
    try:
        yield
    finally:
        config.write_text(original, encoding='utf-8')


def luban_left_out():
    return os.environ.get('LUBAN_CI', 'off') != 'on'


def run(args, rest):
    with config_for(args.no_host, args.host_args.split() if args.host_args else ()):
        return run_engine(args, rest)


def run_engine(args, rest):
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    cmd = ['mtest', 'run', *rest, '--report-json', str(out / 'report.json'),
           '--md', str(out / 'report.md'), '--junit', str(out / 'junit.xml')]
    if luban_left_out() and '--tag' not in rest:
        cmd += ['--exclude-tag', 'luban']
    if os.environ.get('GITHUB_RUN_ID') and '--group' not in rest:
        cmd += ['--group', os.environ['GITHUB_RUN_ID']]
    print('+', ' '.join(cmd), flush=True)
    status = subprocess.call(cmd)
    report = out / 'report.json'
    if (out / 'report.md').exists():
        summary((out / 'report.md').read_text(encoding='utf-8', errors='replace'))
    if not report.exists():
        print(f'::error::mtest wrote no report ({report})')
        return status or 1
    cases = json.loads(report.read_text(encoding='utf-8')).get('cases', [])
    problems = []
    caps = [c for c in (args.caps or '').split(',') if c]
    for c in cases:
        reason = c.get('reason') or c.get('message') or ''
        if c.get('status') == 'skip':
            for cap in caps:
                if f'missing capability: {cap}' in reason or f'requires {cap}' in reason:
                    problems.append(f"{c['id']}: skipped for {cap}, which this job promises ({reason})")
    for want in args.passes or []:
        hit = [c for c in cases if c.get('id') == want]
        if len(hit) != 1 or hit[0].get('status') != 'pass':
            problems.append(f'{want}: must run and pass here ({hit[0].get("status") if hit else "not run"})')
    if args.count is not None:
        ran = [c for c in cases if c.get('status') != 'skip']
        if len(ran) != args.count or any(c.get('status') != 'pass' for c in ran):
            problems.append(f'{args.count} case(s) must run and pass; {len(ran)} ran: '
                            + ', '.join(f"{c['id']}={c.get('status')}" for c in ran))
    for p in problems:
        print(f'::error::{p}')
    if problems:
        summary('### Promises this job did not keep\n\n' + '\n'.join(f'- {p}' for p in problems))
    return status if status else (1 if problems else 0)


def gate(args):
    group = os.environ.get('GITHUB_RUN_ID', '')
    if args.host:
        os.environ['XLINGS_GATE_HOST'] = args.host
    status = 0
    for d in args.ins or []:
        for store in sorted(Path(d).rglob('.mtest')) or [Path(d)]:
            cmd = ['mtest', 'ci', 'collect', '--from', str(store)]
            print('+', ' '.join(cmd), flush=True)
            status |= subprocess.call(cmd)
    grp = ['--group', group] if group else []
    luban = ['--exclude-tag', 'luban'] if luban_left_out() else []
    # The shell suite's scripts that another program or job runs (run_all.sh's ORPHAN_EXEMPT: a
    # distro program, a root job, a parent script): their discovered program only skips here.
    others = [a for name in run_elsewhere() for a in ('--exclude-program', f'tests/e2e/{name}')]
    # The gate runs where no test was built: the programs it judges are the runs' own.
    with config_for(leave_host_out=True):
        cmd = ['mtest', 'ci', 'report', *grp]
        print('+', ' '.join(cmd), flush=True)
        status |= subprocess.call(cmd)
        # mtest gate judges one run: its failures and budgets, and the ledgers by every passing case
        # of the run's group. Each run of the group is gated (`mtest gate` has no --group).
        runs = runs_of_group(group)
        if not runs:
            print(f'::error::the store holds no run of group {group or "(none)"}', flush=True)
            status |= 1
        for run in runs:
            cmd = ['mtest', 'gate', '--run', run, '--set', args.set or 'full']
            print('+', ' '.join(cmd), flush=True)
            status |= subprocess.call(cmd)
        cmd = ['mtest', 'ci', 'coverage', *grp, *luban, *others]
        print('+', ' '.join(cmd), flush=True)
        status |= coverage_here(cmd, args.host)
    return 1 if status else 0


def runs_of_group(group):
    """The runs of a group in this directory's store (`.mtest/index.ndjson`, one run per line)."""
    index = Path('.mtest') / 'index.ndjson'
    if not index.exists():
        return []
    runs = []
    for line in index.read_text(encoding='utf-8').splitlines():
        try:
            run = json.loads(line)
        except ValueError:
            continue
        if run.get('id') and run.get('group', '') == group:
            runs.append(run['id'])
    return runs


def run_elsewhere():
    """The scripts run_all.sh names in ORPHAN_EXEMPT: run by another program or job."""
    text = (Path(__file__).resolve().parents[2] / 'tests/e2e/run_all.sh').read_text(encoding='utf-8')
    block = text.split('ORPHAN_EXEMPT=(', 1)[1].split('\n)', 1)[0]
    return re.findall(r'"([\w.-]+_test\.sh)"', block)


def coverage_here(cmd, host):
    """`mtest ci coverage` over this CI run's group, which holds one system's runs: a case that runs
    only on another system is that system's gate's to judge (gap U2: coverage has no host of its own).
    Every other problem stands."""
    out = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
    sys.stdout.write(out.stdout)
    sys.stderr.write(out.stderr)
    if out.returncode == 0:
        return 0
    elsewhere = re.compile(r'^\s*PROBLEM \S+ runs only on (\w+) and no run was there\s*$')
    standing = [line for line in out.stdout.splitlines()
                if line.lstrip().startswith(('PROBLEM', 'UNCOVERED'))
                and not (host and (m := elsewhere.match(line)) and m.group(1) != host)]
    if standing:
        return 1
    print('coverage: what is left is another system\'s', flush=True)
    return 0


def main():
    argv = sys.argv[1:]
    rest = []
    if '--' in argv:
        i = argv.index('--')
        argv, rest = argv[:i], argv[i + 1:]
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('run')
    r.add_argument('--out', required=True)
    r.add_argument('--caps')
    r.add_argument('--pass', dest='passes', action='append')
    r.add_argument('--count', type=int)
    r.add_argument('--no-host', action='store_true')
    r.add_argument('--host-args')
    g = sub.add_parser('gate')
    g.add_argument('--in', dest='ins', action='append')
    g.add_argument('--set')
    g.add_argument('--host')
    a = p.parse_args(argv)
    sys.exit(run(a, rest) if a.cmd == 'run' else gate(a))


if __name__ == '__main__':
    main()
