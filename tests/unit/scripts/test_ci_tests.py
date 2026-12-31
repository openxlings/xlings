"""CI's runs of the tests (tools/ci/tests.py) keep what a job promises.

A job states the capabilities it has, the cases that must pass on it, and how many cases must run.
A case skipped for a capability the job promises fails the job instead of passing quietly. The
mtest engine here is a
stand-in that records what it was asked and writes the report a test names, so this checks the
wrapper and not the engine.
"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]

FAKE_MTEST = r'''
import json, os, sys
args = sys.argv[1:]
with open(os.environ["FAKE_ARGS"], "w") as f:
    json.dump(args, f)
out = args[args.index("--report-json") + 1]
with open(out, "w") as f:
    json.dump({"cases": json.loads(os.environ["FAKE_CASES"])}, f)
sys.exit(int(os.environ.get("FAKE_STATUS", "0")))
'''


def run(cases, *wrapper_args, env=None, status=0):
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        bin_dir = tmp / "bin"
        bin_dir.mkdir()
        (tmp / "fake_mtest.py").write_text(FAKE_MTEST)
        if os.name == "nt":
            (bin_dir / "mtest.cmd").write_text(f'@"{sys.executable}" "{tmp / "fake_mtest.py"}" %*\n')
        else:
            launcher = bin_dir / "mtest"
            launcher.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{tmp / "fake_mtest.py"}" "$@"\n')
            launcher.chmod(0o755)
        e = {k: v for k, v in os.environ.items() if k not in ("GITHUB_RUN_ID", "GITHUB_STEP_SUMMARY")}
        e.update({"PATH": str(bin_dir) + os.pathsep + e.get("PATH", ""), "FAKE_ARGS": str(tmp / "args.json"),
                  "FAKE_CASES": json.dumps(cases), "FAKE_STATUS": str(status)})
        e.update(env or {})
        r = subprocess.run([sys.executable, str(ROOT / "tools/ci/tests.py"), "run", "--out", str(tmp / "out"),
                            *wrapper_args], env=e, capture_output=True, text=True)
        return r.returncode, json.loads((tmp / "args.json").read_text()), r.stdout + r.stderr


PASS = {"id": "A.Passes", "status": "pass"}


def test_a_run_joins_the_group_of_its_ci_run():
    _, args, _ = run([PASS], "--", "--set", "cxx", env={"GITHUB_RUN_ID": "42"})
    assert args[args.index("--group") + 1] == "42", args


def test_a_skip_for_a_promised_capability_fails_the_job():
    skipped = {"id": "B.NeedsASandbox", "status": "skip",
               "reason": "missing capability: sandbox (its test does not hold)"}
    code, _, out = run([PASS, skipped], "--caps", "sandbox,network", "--", "--set", "cxx")
    assert code == 1 and "B.NeedsASandbox" in out, out
    code, _, out = run([PASS, skipped], "--caps", "network", "--", "--set", "cxx")
    assert code == 0, out


def test_a_promised_case_must_run_and_pass():
    code, _, out = run([PASS], "--pass", "C.Elsewhere", "--", "--set", "cxx")
    assert code == 1 and "C.Elsewhere" in out, out
    code, _, out = run([PASS], "--pass", "A.Passes", "--", "--set", "cxx")
    assert code == 0, out


def test_the_count_of_cases_that_ran_is_held():
    code, _, out = run([PASS], "--count", "2", "--", "--set", "cxx")
    assert code == 1, out
    code, _, out = run([PASS, {"id": "D.Too", "status": "pass"}], "--count", "2", "--", "--set", "cxx")
    assert code == 0, out


def test_the_engines_own_failure_is_the_jobs():
    code, _, _ = run([PASS], "--", "--set", "cxx", status=1)
    assert code == 1


GATE_MTEST = r'''
import json, os, sys
with open(os.environ["FAKE_CALLS"], "a") as f:
    f.write(json.dumps(sys.argv[1:]) + "\n")
'''


def test_the_gate_judges_the_runs_of_its_group_at_once():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        bin_dir = tmp / "bin"
        bin_dir.mkdir()
        (tmp / "fake_mtest.py").write_text(GATE_MTEST)
        if os.name == "nt":
            (bin_dir / "mtest.cmd").write_text(f'@"{sys.executable}" "{tmp / "fake_mtest.py"}" %*\n')
        else:
            launcher = bin_dir / "mtest"
            launcher.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{tmp / "fake_mtest.py"}" "$@"\n')
            launcher.chmod(0o755)
        (tmp / "runs").mkdir()
        e = {k: v for k, v in os.environ.items() if k not in ("GITHUB_STEP_SUMMARY",)}
        e.update({"PATH": str(bin_dir) + os.pathsep + e.get("PATH", ""), "GITHUB_RUN_ID": "42",
                  "FAKE_CALLS": str(tmp / "calls.ndjson")})
        r = subprocess.run([sys.executable, str(ROOT / "tools/ci/tests.py"), "gate", "--host", "linux",
                            "--in", str(tmp / "runs"), "--set", "full"],
                           env=e, cwd=tmp, capture_output=True, text=True)
        calls = [json.loads(line) for line in (tmp / "calls.ndjson").read_text().splitlines()]
        assert ["gate", "--group", "42", "--set", "full"] in calls, (calls, r.stdout + r.stderr)
        assert not any(c[0] == "gate" and "--run" in c for c in calls), calls


def test_the_report_takes_a_lanes_latest_run_whatever_its_id():
    """Ids do not rise with time: of two runs of one lane the later is taken, and its id is told beside its name."""
    def artifact(number, name, created, expired=False):
        return {"id": number, "name": name, "created_at": created, "expired": expired}
    pages = [{"artifacts": [artifact(1835, "mtest-linux-acceptance", "2026-12-31T13:49:01Z"), artifact(1837, "mtest-linux-report", "2026-12-31T14:12:01Z")]},
             {"artifacts": [artifact(1834, "mtest-linux-acceptance", "2026-12-31T14:11:04Z"), artifact(1836, "mtest-linux-e2e", "2026-12-31T13:58:28Z"),
                            artifact(1840, "mtest-linux-okb", "2026-12-31T13:42:51Z", expired=True)]}]
    told = subprocess.run([sys.executable, str(ROOT / "tools/ci/select_run_artifacts.py"), "mtest-linux-"], input=json.dumps(pages),
                          capture_output=True, text=True, check=True).stdout
    assert told.splitlines() == ["1834 mtest-linux-acceptance", "1836 mtest-linux-e2e"], told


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
        raise SystemExit(f"{failures} CI test-run contract(s) failed")
    print("CI test runs: ok")

