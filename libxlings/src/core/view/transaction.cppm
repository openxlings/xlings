export module xlings.core.view.transaction;

import std;
import nlohmann.json;
import xlings.runtime;

// The postcondition of a command that writes a scope (design 2026-12-11 §5.6, steps 5 and 6; F3,
// F5). What was asked of the scope is checked against the scope as it is after the command --
// in the store, registered in this scope, serving its programs here -- and the answer is the
// `scope_change` record and the command's exit code. A write path does not decide its success
// by itself.
export namespace xlings::view::transaction {

// One identity a command asked for.
struct Want {
    std::string package;              // ns:name, as said
    std::string version;
    std::filesystem::path payload;    // where the store keeps it; empty: not a question of the store
    bool registered { true };         // false: the command removed it from this scope
    // The programs this version is to serve here (install -u, use, a program nothing served before).
    std::vector<std::string> serves;
};

struct Unmet {
    std::string package;
    std::string version;
    std::string what;        // in a reader's words
    std::string pinned;      // when a declaration keeps another version in effect: its version
    std::string program;     // ... of this program
};

struct Outcome {
    nlohmann::json record;            // `scope_change`
    std::vector<Unmet> unmet;
    bool satisfied() const { return unmet.empty(); }
};

// The scope this command acts on as a record: a SubOS by its name, a project by its directory
// and the home environment it stacks on (F1 in the machine interface).
nlohmann::json scope_record();

// The programs a payload registered in the versions database: (program, its registered version).
// A payload is its identity, the store's `<ns>-x-<name>/<version>`: a registration borrowed from
// another layer's store is the same payload.
std::vector<std::pair<std::string, std::string>> programs_of(const std::filesystem::path& payload);

// Whether `version` (a registered version of `program`) is the one in effect here now.
bool in_effect(const std::string& program, const std::string& version);

// The scope as it is now, against what was asked.
Outcome check(std::span<const Want> wants);

// The answer said: the `scope_change` record, then what is not in effect -- a version a declaration
// keeps out as `xvm.pinned_by_declaration`, anything else as an error naming the repair. 0 when
// satisfied, else 1.
int settle(const Outcome& outcome, EventStream& stream);

}  // namespace xlings::view::transaction
