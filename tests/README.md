# xlings tests

Every test is an mcpplibs.mtest program (design `.agents/docs/2026-12-11-ecosystem-unified-design.md`
§16.1, checkpoint X1): a case states in code what it is, where it runs, what it needs of the machine
and which requirement it covers; `mcpp test` builds and runs the programs, and the `mtest` engine
(`xlings install mtest`) runs, divides, stores, reports and gates them by `mtest.toml`.

## Layout

| Path | What | Runs with |
|---|---|---|
| `tests/unit/test_*.cpp` | unit cases | `mcpp test unit/...` |
| `tests/e2e/test_*.cpp` | end-to-end cases in C++: they drive the built binary through `tests/support` | `mcpp test e2e/...` |
| `tests/e2e/*_test.sh`, `*.ps1` | the shell suite of the release, one program per script (`tests/e2e/run_one.sh`) | `mtest run --set shell` (with `XLINGS_TARBALL`) |
| `luban/tests/{unit,e2e}/` | Luban's cases, the same kinds; its requirements in `luban/tests/ledgers/` | `mcpp test` |
| `tests/support/` | the support of the cases (`xlings.test.support`): the binary under test, isolated homes, runs, capabilities | linked by the tests |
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
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace tk = xlings::test;
namespace cap = xlings::test::cap;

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
  machine beyond its place is a capability of `xlings::test::cap` (`xlings_bin`, `sandbox`, `bwrap`,
  `pty`, `network`, ...). Missing: the case is skipped and says why. A CI job that must run a
  capability's cases promises it (`tools/ci/tests.py run --caps`), so it cannot skip them.
- No preprocessor and no header (design principles 20, 21; `tools/lint_test_tree.sh`): a branch on
  the platform is `if constexpr` over mcpplibs.os' constants (`os::is_windows`, `os::ARCH`), and a
  name only one system has is called inside such a branch. The system calls a test makes below
  mcpplibs.os come from `xlings.test.support.sys` (`sys::posix`, `sys::linux`, and what every system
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
Luban's tests are paused in CI (design 2026-12-05-fix-release-2026.12.5.3 §3.6): their cases carry
the tag `luban` and a run leaves them out, and their ledger, unless LUBAN_CI is on (the repository
variable `LUBAN_CI=on`, the PR label `ci:luban`, or a dispatch with `luban`).

## A window (the Luban OS app)

A GUI is tested in two halves.

**Automated, headless** (`luban/tests/e2e/test_luban_os.cpp`, xdesk in `test_luban_os_xdesk.cpp`). The app renders for
real under SDL's offscreen driver, and `luban-os --script <file>` drives it
between frames with input injected as SDL delivers a person's:

- `key Down`, `key Ctrl+Alt` (held in order, released in reverse), `type text`
- `click <anchor>`: a named control, clicked once it holds still
- `resize W H`, `close`
- `wait <view>`, `waitfor <path> <value>`, `expect <path> <value>`: the
  state, where every named control was drawn included
- `see [<n>s] <text>`: until the text is shown (a console's lines, a job, a
  notice)
- `commit <text>` (as an input method commits it), `clipboard <text>` (the
  host's clipboard), `drop <file>` (dropped on the window)
- `screenshot <file>` (`.ppm` to read, `.bmp` to look at)

`--desktop-exec <program>` shows a program speaking opensal.wire on its
stdio as a desktop, so a desktop's drawing and input are tested without a
machine; xdesk runs that way with a small Wayland client (Python, the plain
wire) that fills its window with one colour and reports the text and the
clipboard it was given. The tests run under SDL's software renderer, the one
a machine without a GPU has. They check:

- what can be decided: every view reached by keys and pointer;
- the highlight following the choice;
- every control on screen, apart from the others and big enough to hit, at
  three sizes in English and Chinese;
- a desktop's pixels, its input in its own coordinates, and its size;
- what moves changing between frames;
- **a first-time user, for real** (`linux-luban-os-first-use`, the release
  client, network): the quick start makes a system, its console opens and runs
  what is typed; an exported system is imported and has what it carried. On
  macOS and Windows the window's own tests run, and the quick start says what
  that computer can do before anything is tried.

**By eye, key frames.** Proportion, hierarchy, density and finish are judged
by a person. The tests keep every key frame in
`target/xtest-artifacts/luban-os/` (CI: the `luban-os-screenshots` artifact),
and `python3 luban/tools/luban_os_keyframes.py` puts them on one page. Look at it
before a change to the window is merged.

## Luban, as a person meets it (fresh install)

`tests/e2e/fresh-install/luban.sh` holds Luban's suites, run by
`.github/workflows/xlings-ci-luban-fresh.yml` against the RELEASED client after
every release, daily, and on dispatch (`index_ref` to try an unmerged index):

| suite | hosts | what a person does |
|---|---|---|
| `luban-console` | ubuntu-24.04, -arm, 22.04 | nano, tiny and core made; a session typed into, `--temp`, `--persist home`; C++23 with core's gcc; a package in and rolled back; upgrade's plan; `rm` |
| `luban-window` | ubuntu-24.04 | the window installed; the quick start; the desktop editions (sandbox, KVM machine) |
| `luban-archive` | ubuntu-24.04, -arm | `.luban` out and in, a directory root that runs alone, a tar |
| `luban-machine` | ubuntu-24.04 (KVM) | the environment as a machine (following the hint for what it needs), an exported image booted |
| `luban-upgrade` | ubuntu-24.04 | an environment made by the release before, used after `xlings self update` |
| `luban-host` | macOS, Windows | what a computer that cannot run Luban systems says |

Run one locally against a build of your own (a static xlings, luban and
luban-init in a throwaway home's `bin/`): source `lib.sh` and `luban.sh` and
call the suite. They check what is said and what happens, not internals.

## Local runs

- Run from a clean environment: a shell inside a subos exports `XLINGS_ACTIVE_SUBOS`
  (`mtest run --env XLINGS_ACTIVE_SUBOS=` gives the programs none).
- Inside China set `XLINGS_TEST_MIRROR=CN` (AGENTS.md: an unreachable mirror looks like the command
  under test hanging).
- Network is opt-in: `XLINGS_TEST_NETWORK=1`. Other volumes and bwrap: `XLINGS_TEST_OTHER_VOLUME`,
  `XLINGS_TEST_BWRAP`.
