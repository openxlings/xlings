// What the public modules of libxlings share and do not export: running one of xlings' operations
// as a library call. The operations are written over a stream of events (they are the command
// line's and the machine interface's too); a call here gives each one a stream of its own, keeps
// what it says as values, and keeps it off the terminal.
export module xlings.libapi;

import std;
import luban.diag;
import xlings.runtime;
import libxlings.home;
import libxlings.events;

export namespace xlings::libapi {

// What one operation did: its exit status, the facts it reported (one per kind and moment), the
// problems it raised and the error event that ended it, if any.
struct Outcome {
    int exit{0};
    std::vector<DataEvent> data;
    std::vector<luban::diag::Diagnostic> problems;
    std::optional<ErrorEvent> error;

    // The first fact of a kind, parsed; null JSON when the operation reported none.
    [[nodiscard]] std::string first(std::string_view kind) const;
};

// The environment the home itself records as current (what `xlings subos use` set), not the one a
// process's environment variable or directory would pick.
std::string current_environment();

using Body = std::function<int(EventStream&)>;

// Runs `body` in the environment named (empty: the home's current one), one operation at a time in
// the process: the core keeps its state in process-wide singletons (§5.14), so two calls at once
// would read each other's. The call's observer hears every event as it happens; its variables are
// stated for the programs the operation starts, and taken back after it.
Outcome run(std::string_view environment, const libxlings::Call& call, const Body& body);

// `run` in a scope of the library: a project scope's declaration and state are the core's project for
// the call (Config::use_project), and the working directory's again after it.
Outcome run(const libxlings::Scope& scope, const libxlings::Call& call, const Body& body);

// What `body` says is heard by the call's observer and runs under its variables, as in `run`: for what is
// done before the process holds a home.
void hear(const libxlings::Call& call, const std::function<void()>& body);

// An operation that reads nothing of the home, writes no line and starts no program (a network
// probe): run at once, beside any other, its events to the call's observer. Several run together
// where `run` would take them one after another.
Outcome run_apart(const libxlings::Call& call, const Body& body);

// A problem built by the library itself: a stable code, one line, what to run next.
luban::diag::Diagnostic make_problem(std::string code, std::string summary,
                                     std::vector<luban::diag::Action> actions = {},
                                     std::vector<luban::diag::Fact> facts = {});

// One active home per process (§5.14): the first `claim_home` fixes it; the same home again is
// the same claim, another is `libxlings.home_busy`. Returns the home the core resolved (after the
// home's locator), which is what every later call is checked against.
// `create`: the path need not hold a home yet (Home::create makes one there).
std::expected<std::filesystem::path, luban::diag::Diagnostic> claim_home(const std::filesystem::path& root,
                                                                         bool create = false);

// Whether a path holds an xlings home (its configuration, its locator, its environments or its data).
bool holds_home(const std::filesystem::path& root);

// The problem when `home` is not the one this process holds, else nothing.
std::optional<luban::diag::Diagnostic> check_home(const std::filesystem::path& home);

// The problem that keeps an operation from starting in this scope, else nothing: the home is not
// the one open in this process, or it has no environment of that name (empty: the current one).
std::optional<luban::diag::Diagnostic> enter(const std::filesystem::path& home, std::string_view environment);

// The problem when the home has no environment of that name (empty names the current one).
std::optional<luban::diag::Diagnostic> check_environment(std::string_view environment);

// The failure of an outcome as one problem: the last problem the operation raised, else its error
// event, else a statement that it failed with no word on why.
luban::diag::Diagnostic problem_of(const Outcome& outcome, std::string_view what);

}  // namespace xlings::libapi
