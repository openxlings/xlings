// The words every operation of libxlings speaks in: how it answers, what it says while it runs,
// how it is asked to stop. An operation returns a value or a `Problem`; it prints nothing, asks
// nothing and exits nothing.
export module libxlings.events;

import std;
import luban.diag;
import luban.runtime.cancellation;
import xlings.runtime;

export namespace libxlings {

// One problem, one object: a stable code, one line, the facts, and what to run next. The same
// object the command line prints and the machine interface carries (`luban.diag`).
using Problem = luban::diag::Diagnostic;

template <class T>
using Result = std::expected<T, Problem>;

// What an operation says while it runs: progress, log lines, facts, problems, the end. The
// vocabulary is the machine interface's (docs/specs/interface-ndjson-v1.md); the NDJSON stream
// is one observer of it.
using Event = xlings::Event;
using ProgressEvent = xlings::ProgressEvent;     // a phase and how far it is (0.0 to 1.0)
using LogEvent = xlings::LogEvent;               // a line the operation would have printed
using LogLevel = xlings::LogLevel;
using DataEvent = xlings::DataEvent;             // a fact, by kind, as JSON text (the records of the machine interface)
using ErrorEvent = xlings::ErrorEvent;           // the error that ended the operation, as the interface carries it
using PromptEvent = xlings::PromptEvent;         // a question; never asked here: an operation takes the answer it needs as a parameter
using CompletedEvent = xlings::CompletedEvent;
using ErrorCode = xlings::ErrorCode;
// An error's code as the machine interface writes it (`E_NOT_FOUND`, ...): a program that reads
// both transports compares one spelling.
using xlings::to_wire_string;
// Called for each event as it happens, one at a time (an event of work on a thread of the operation's own is
// heard on that thread); an empty observer hears nothing.
using Observer = std::function<void(const Event&)>;

// A request to stop, asked between steps; an operation that stops returns `libxlings.cancelled`.
using Cancel = luban::runtime::CancellationToken;

// What every operation takes last: who hears it and who may stop it. Both optional.
struct Call {
    Observer observer;
    Cancel* cancel{nullptr};
};

}  // namespace libxlings
