export module xlings.runtime.event;

import std;

namespace xlings {

// ─── LogLevel ───
export enum class LogLevel { debug, info, warn, error };

// ─── Event Types ───

export struct ProgressEvent {
    std::string phase;       // free-form: "resolving", "downloading", etc.
    float percent;           // 0.0 ~ 1.0
    std::string message;
};

export struct LogEvent {
    LogLevel level;
    std::string message;
    bool passing { false };   // of work still going on: a terminal shows the last one, and none afterwards
};

export struct PromptEvent {
    // Which kind of question this is, because the two are gated differently
    // and only the asker knows which it built.
    //
    // Confirm  y/n with a default and a documented escape (`-y`). Asked
    //          whenever there is an input side to answer on: `--yes`
    //          documents that a question exists, and for a long time none
    //          was ever put.
    // Select   pick one of `options`, no default, blocks until a key is
    //          pressed. Opt-in via `xlings config --interactive true`,
    //          because a pty is not evidence that anybody is at it.
    //
    // Derived from the id prefix before this field existed, which made a
    // string convention load-bearing.
    enum class Kind { Confirm, Select };

    std::string id;
    std::string question;
    std::vector<std::string> options;    // empty = free input
    std::string defaultValue;
    Kind kind { Kind::Select };
};

// Stable wire codes for ErrorEvent. Mapped to the canonical "E_*" string in
// interface.cppm; downstream clients should match on the string, not the int.
//
// Internal corresponds to a bug in xlings itself (uncaught exception). All
// other codes describe a recoverable / actionable failure mode.
export enum class ErrorCode {
    InvalidInput,   // E_INVALID_INPUT  — malformed args, missing fields
    NotFound,       // E_NOT_FOUND      — package / capability / subos not found
    Network,        // E_NETWORK        — DNS / TCP / TLS / HTTP failure
    DiskFull,       // E_DISK_FULL      — write failed due to no space
    Permission,     // E_PERMISSION     — fs / config write denied
    Cancelled,      // E_CANCELLED      — caller sent cancel via stdin
    Internal,       // E_INTERNAL       — uncaught exception or invariant bug
    NeedsRoot,      // E_NEEDS_ROOT     — needs the administrator, and nobody can be asked (1.15)
    Unsupported,    // E_UNSUPPORTED    — refused, nothing changed: a recipe of a newer spec, a target with no artifact (1.20)
    ForeignMachine, // E_FOREIGN_MACHINE — a payload whose host-facing files are another machine's (rule M, 1.20)
};

export constexpr std::string_view to_wire_string(ErrorCode c) {
    switch (c) {
        case ErrorCode::InvalidInput: return "E_INVALID_INPUT";
        case ErrorCode::NotFound:     return "E_NOT_FOUND";
        case ErrorCode::Network:      return "E_NETWORK";
        case ErrorCode::DiskFull:     return "E_DISK_FULL";
        case ErrorCode::Permission:   return "E_PERMISSION";
        case ErrorCode::Cancelled:    return "E_CANCELLED";
        case ErrorCode::Internal:     return "E_INTERNAL";
        case ErrorCode::NeedsRoot:    return "E_NEEDS_ROOT";
        case ErrorCode::Unsupported:  return "E_UNSUPPORTED";
        case ErrorCode::ForeignMachine: return "E_FOREIGN_MACHINE";
    }
    return "E_INTERNAL";
}

// The inverse of `to_wire_string`, for values that travelled as text.
//
// An unknown or empty spelling is E_INTERNAL -- the same default a site that
// knows nothing more specific would have picked, so a producer that does not
// set a code and one that sets an unrecognised one land in the same place.
//
// Lives here, beside the forward mapping. A second table somewhere else is how
// a wire spelling comes to mean two different things.
export constexpr ErrorCode error_code_from_wire(std::string_view s) {
    if (s == "E_INVALID_INPUT") return ErrorCode::InvalidInput;
    if (s == "E_NOT_FOUND")     return ErrorCode::NotFound;
    if (s == "E_NETWORK")       return ErrorCode::Network;
    if (s == "E_DISK_FULL")     return ErrorCode::DiskFull;
    if (s == "E_PERMISSION")    return ErrorCode::Permission;
    if (s == "E_CANCELLED")     return ErrorCode::Cancelled;
    if (s == "E_NEEDS_ROOT")    return ErrorCode::NeedsRoot;
    if (s == "E_UNSUPPORTED")   return ErrorCode::Unsupported;
    if (s == "E_FOREIGN_MACHINE") return ErrorCode::ForeignMachine;
    return ErrorCode::Internal;
}

export struct ErrorEvent {
    ErrorCode code;
    std::string message;
    bool recoverable { false };
    std::string hint;     // optional remediation hint, written if non-empty
    // The same statement in parts, for a frontend that lays text out; `message` and `hint` are for a log
    // and a program. Without a summary they are all there is.
    std::string summary;
    std::vector<std::pair<std::string, std::string>> facts;   // a label and its value
    std::vector<std::pair<std::string, std::string>> next;    // a command and what it is for
};

export struct DataEvent {
    std::string kind;        // "search_results" / "package_info" etc.
    std::string json;
};

export struct CompletedEvent {
    bool success;
    std::string summary;
};

// ─── Unified Event ───
export using Event = std::variant<
    ProgressEvent,
    LogEvent,
    PromptEvent,
    ErrorEvent,
    DataEvent,
    CompletedEvent
>;

}  // namespace xlings
