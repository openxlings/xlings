// The program that links libxlings is also the worker a package's hook runs in when the hook is
// fenced: an environment with a policy, a borrowed payload, or a root without the runtime its
// loader names (design 2026-11-21-issue-724 §4.1). The library starts this program again with the
// worker's arguments; the first line of `main` hands such a start to `run` when `claims` says so.
export module libxlings.worker;

import std;

export namespace libxlings::worker {

// Whether this start is the worker's: its first argument is the worker's word, which no command
// line of a program begins with. Reads nothing else.
[[nodiscard]] bool claims(int argc, char* argv[]);

// Runs the hook this start was made for and returns the status `main` returns. Called only when
// `claims` is true.
int run(int argc, char* argv[]);

}  // namespace libxlings::worker
