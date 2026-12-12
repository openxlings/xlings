// luban.diag: one user-facing problem as one object (design 2026-12-11 §6.4, X2d) -- the shape every
// note, warning and refusal of xlings and Luban takes, its text and its record. What a program does with
// it (a log line, an event of the machine interface) is the program's.
export module luban.diag;

import std;
import nlohmann.json;

// One user-facing problem, one object, one log line.
//
// THE DEFECT THIS EXISTS TO REMOVE
//
// `log::` has four levels and all four answer the same question: how bad is
// this. None of them answers "is this a new statement, or the continuation of
// the previous one". So a call site with a detail to add had exactly one move
// available -- emit another line at the same level -- and the result is what
// users reported:
//
//     [error] 'llvm' is not installed in current subos
//     [error]   globally available: 20.1.7 22.1.8
//     [error]   hint: xlings install llvm@<version> (or `xlings use llvm --all` ...)
//
// Three red bold markers for one problem, of which only the first line is an
// error at all. Measured across the tree at the time this module was written:
// 313 error/warn literals, 74 of them (24%) were indented continuations of the
// line above, each paying for its own severity marker.
//
// A Diagnostic renders as ONE call into `log::`, with embedded newlines. The
// logger already indents continuation lines to the tag width (see
// `emit_line_` in log.cpp) -- that mechanism existed and had zero users.
//
// WHAT EACH FIELD IS FOR
//
//   summary   the one line that has to stand on its own
//   source    WHERE THE CONSTRAINT CAME FROM. The field this codebase most
//             needed and did not have: a project `.xlings.json` pinning
//             `mcpp 2026.99.9.9` produced "version not found for 'mcpp'" and
//             never named the file, so the user was handed a version string
//             they had never typed and no way to find who asked for it.
//   facts     evidence. Rendered as an aligned two-column block.
//   actions   ways out. Each carries both prose and a runnable command, so
//             the same object serves a terminal (copy the command) and an
//             interactive frontend (offer it as a choice).
//
// `actions` being non-empty is an invariant, not a style rule: a diagnostic
// with no way out is not finished. `xvm::errors.cppm` already said this about
// its own hints ("No hint means the error is not ready to be shown to a
// user"); this generalises it.
export namespace luban::diag {


// Note is the level this codebase was missing.
//
// 123 `log::warn` call sites, 120 of which sit on paths that go on to succeed.
// Amber "warn" was doing double duty for "something is degraded" and "here is
// a report about the thing that just worked", and the second use trained
// people to skip the first. A successful `xlings use` reporting which names
// stayed behind is a Note; a subos ignoring the runtime you asked for is a
// Warn.
enum class Level { Note, Warn, Error };

struct Fact {
    std::string label;
    std::string value;
};

struct Action {
    std::string label;    // imperative prose: "install it here"
    std::string command;  // runnable: "xlings install llvm@22.1.8"
};

struct Diagnostic {
    Level       level { Level::Error };
    std::string code;      // stable, searchable, documented: "xvm.not_in_subos"
    std::string summary;   // one line, lowercase, no trailing period
    std::string source;    // where the constraint came from, when known
    std::vector<Fact>   facts;
    std::vector<Action> actions;
    // A promise, not decoration: set it only where the stored state really
    // was left alone.
    bool nothingChanged { false };
};

// Compose the block. Exposed separately from `emit` so tests can assert the
// shape without capturing a log stream.
//
// Returns a single string with embedded newlines; the caller's logger owns the
// severity marker and the continuation indent.
// The text: the summary, then the source, facts and actions as one aligned two-column block.
[[nodiscard]] std::string render(const Diagnostic& d);

// The record the machine interface carries (`error`, `notice`): level, code, summary, source,
// facts, actions[{label, command}], nothingChanged.
[[nodiscard]] nlohmann::json to_json(const Diagnostic& d);
[[nodiscard]] std::string_view to_string(Level level);

// Why `d` breaks the shape's contract (an empty summary or code, a summary that is not one line,
// a warning or an error with no way out, a label that is not ASCII), or nothing.
[[nodiscard]] std::optional<std::string> validate(const Diagnostic& d);

// ─── A program's code table (design 2026-12-11 §6.4.1) ─────────────────────
//
// Each code a program emits is one row: its level (or levels, where the situation decides), what it
// means, and its ways out. A way is a label and the shape of its command -- the command with
// `{...}` where the emitting site fills in what it knows (`xlings install {package}`). The table is
// the program's; the row type and the check are here, so every program's codes are the same shape.

// Where a way's command runs: where the diagnostic was shown, or where its label says (the
// administrator, the host, a terminal someone answers, a machine with a network).
enum class Reach { Here, Elsewhere };

struct Way {
    std::string_view label;
    std::string_view shape;
    Reach reach { Reach::Here };
};

struct Row {
    std::string_view code;
    std::vector<Level> levels;     // the first is the usual one
    std::string_view meaning;      // one sentence: what happened
    std::vector<Way> ways;
    std::string_view proof;        // the scenario that runs every way; empty for a row with none
};

// Whether `command` has the shape `shape`: the literal parts in order, each `{...}` standing for
// one or more characters.
[[nodiscard]] bool matches(std::string_view shape, std::string_view command);

// The way of `row` that `action` is (its label, and a command of that way's shape; of several, the
// shape with the most literal text), or nothing.
[[nodiscard]] const Way* way_of(const Row& row, const Action& action);

// Why `d` does not fit its row of `table` (no row, another level, a way the row does not have, a
// command with a `<...>` placeholder), or nothing.
[[nodiscard]] std::optional<std::string> check(std::span<const Row> table, const Diagnostic& d);

[[nodiscard]] std::string_view to_string(Reach reach);
[[nodiscard]] nlohmann::json to_json(std::span<const Row> table);

}  // namespace luban::diag
