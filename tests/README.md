# xlings tests

Every test is an mcpplibs.mtest program (design `.agents/docs/2026-12-11-ecosystem-unified-design.md`
§16.1, checkpoint X1): a case states in code what it is, where it runs, what it needs of the machine
and which requirement it covers; `mcpp test` builds and runs the programs, and the `mtest` engine
(`xlings install mtest`) runs, divides, stores, reports and gates them by `mtest.toml`.

## Tags that name a gap

A case tagged `gap:<lane>-<what>` runs everywhere but the lane the tag names, which leaves it out
(`--exclude-tag`) until what it waits for exists; the tag is the reference, and the design says what
closes it. `gap:okb-windows-shim`: a shim of an ok package on Windows is a copy of its launcher, which
needs the native entry (design 2026-12-14, N2). `gap:okb-windows-cmdline`: a program started on
Windows is given one command line, and an image starts programs with an argument vector, so the
`cmd.exe /s /c "..."` line of a case that states cmd.exe's own quoting is not the one that arrives.
`gap:okb-machine-etc`: a root is presented in the process that changed it, and laying out a root's `/etc`
writes through directory descriptors anchored at the root (`luban.platform:machine_etc`); an ok image has
no such descriptors yet, so it refuses with that reason and the native xlings presents the root.

## Layout

| Path | What | Runs with |
|---|---|---|
| `tests/unit/test_*.cpp` | unit cases | `mcpp test unit/...` |
| `tests/e2e/test_*.cpp` | end-to-end cases in C++: they drive the built binary through `tests/support` | `mcpp test e2e/...` |
| `tests/e2e/*_test.sh`, `*.ps1` | the shell suite of the release, one program per script (`tests/e2e/run_one.sh`) | `mtest run --set shell` (with `XLINGS_TARBALL`) |
| `tests/support/` | xlings' home contract beside base's `luban.testkit` (the binary under test, isolated homes, runs, capabilities) | linked by the tests |
| `tests/unit/scripts/` | contract scripts (Python) over the repository's files and tools | `mtest.toml` programs |
| `tests/unit/data/` | what unit cases read (the version-resolution vectors) | |
| `tests/ledgers/` | the requirement ledgers (`[ledger.*]` of `mtest.toml`): each line is met by a passing case's `clause{"ID"}` or waived with its reason | `mtest gate --set full` |
| `tests/e2e/install/`, `tests/e2e/fresh-install/`, `tests/e2e/candidate-install/` | install-path suites: the bootstrap scripts, the released and the candidate install | `mtest.toml` programs, their workflows |
| `tests/e2e/host-matrix/` | scenarios on the hosts users have (distributions in containers and VMs) | `xlings-ci-host-matrix.yml` |
| `tests/fixtures/` | the fixture index and payloads the cases share | |

## Writing a case

```cpp
import std;
import mcpplibs.mtest;
import mcpplibs.os;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace tk = luban::testkit;
namespace cap = luban::testkit::cap;

Suite SubosExec__ExitCodeIsTheCommands{"SubosExec.ExitCodeIsTheCommands",
    tag{"area:subos"}, clause{"EXIT-CMD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin,
    cap::sandbox, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("exec");      // temp dir, never under $HOME
    auto r = home.xlings({"subos", "new", "box"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
}};
```

- `Home::isolated()` gives a fresh home; every run starts from an environment the case names
  (`Home::env()` plus what it adds) — nothing is inherited. `Home::isolated(name, true)` uses the
  real mirror (a case that states `cap::network`).
- Places are `only{mcpplibs::mtest::platform::...}` and `except{...}`; what a case needs of the
  machine beyond its place is a capability of `luban::testkit::cap` (`xlings_bin`, `sandbox`, `bwrap`,
  `pty`, `network`, ...). Missing: the case is skipped and says why. A CI job that must run a
  capability's cases promises it (`tools/ci/tests.py run --caps`), so it cannot skip them.
- No preprocessor and no header (design principles 20, 21; `tools/lint_test_tree.sh`): a branch on
  the platform is `if constexpr` over mcpplibs.os' constants (`os::is_windows`, `os::ARCH`), and a
  name only one system has is called inside such a branch. The system calls a test makes below
  mcpplibs.os come from `luban.testkit.sys` (`sys::posix`, `sys::linux`, and what every system
  has: the environment written, a program run on a pseudo-terminal), declared on every system and
  defined per target by the manifest; the C library's macros come from `mcpplibs.mwrap.libc`
  (`libc::errno()`). A file that only one system's tests have is left out of the others by the
  manifest (`[target.<system>.test] discover = ["!..."]`).
- Cases of one program run in several processes at once. Each process has a temporary directory of
  its own (TMPDIR); a case that changes process-wide state (the log level, the environment) sets
  what it needs first rather than counting on the order cases run in.
- A loop over items is a nested case per item (`mcpplibs::mtest::test(name) = [&] { ... };`), so a
  failure names its item.
- `clause{"ID"}` covers a requirement ID; a case that runs a real sandbox also states
  `tag{"proves:isolation"}` and `clause{"isolation:ID"}` (the isolation ledger).
- A failure that unwinds a case (a fatal expectation) keeps its home and copies its
  config, logs and state to `target/xtest-artifacts/<case>/`; `XTEST_KEEP=1` keeps every home.

## Runs

```bash
mcpp test                                  # every program, built and run
mcpp test unit/test_cli_model              # one program
mtest run --set cxx --shard 1/6            # what CI's first unit machine runs (the C++ programs)
mtest run --set shell                      # the release's shell suite (XLINGS_TARBALL=...)
mtest gate --set full                      # failures, budgets and the requirement ledgers
mtest report                               # the last run
```

Sets, ledgers and CI's hosts are `mtest.toml`; CI runs them through `tools/ci/tests.py`, which
holds a job to what it promises (`--caps`, `--pass`, `--count`) and gates a CI run's group (`gate`).
## Local runs

- Run from a clean environment: a shell inside a subos exports `XLINGS_ACTIVE_SUBOS`
  (`mtest run --env XLINGS_ACTIVE_SUBOS=` gives the programs none).
- Inside China set `XLINGS_TEST_MIRROR=CN` (AGENTS.md: an unreachable mirror looks like the command
  under test hanging).
- Network is opt-in: `XLINGS_TEST_NETWORK=1`. Other volumes and bwrap: `XLINGS_TEST_OTHER_VOLUME`,
  `XLINGS_TEST_BWRAP`.
