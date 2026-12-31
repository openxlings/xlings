// The program that links libxlings is also the worker a package's hooks run in, held to what they are for (design
// 2026-12-31 D334), or to an environment's policy. The library starts this program again with the worker's arguments;
// the first line of `main` hands such a start to `run` when `claims` says so. In a program that never asks `claims`
// hooks run in the program itself, held by nothing, and the record of their start says so.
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
