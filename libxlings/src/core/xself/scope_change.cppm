// One change of a scope: an install's registration, a switch, a removal (design 2026-12-29 §6).
//
// What is registered and what is selected of it are written first; the files placed and the commands made follow from
// the two. A command that ends in between leaves work the next one can do again, and never a file nothing accounts for:
// `<home>/state/pending.json` names the targets the change had to do with, as they were before it.
//
// A change that fails puts back what was registered and selected, and what follows from it.
export module xlings.core.xself.scope_change;

import std;

import xlings.core.xvm.types;
import xlings.core.xvm.materialize;

export namespace xlings::xself {

namespace fs = std::filesystem;

struct ScopeChange {
    std::string name;                       // of what is changed, `xim:glib@2.88.3`
    std::set<std::string> targets;          // every target it can alter; what is said of others below is not read
    xvm::VersionDB versions;                // as they will be
    xvm::Workspace active;
    xvm::WorkspaceInstalled installed;
    std::set<std::string> placed;           // of a release registered or used again: its files are placed again
    std::vector<fs::path> released;         // source trees a removal gives up by path
    bool removes { false };                 // the selection leaves before the records do
    struct Other {
        fs::path root;
        xvm::Workspace active;
        xvm::WorkspaceInstalled installed;
    };
    std::function<void(std::size_t done, std::size_t of)> placing;   // told of the files as they are placed
    std::vector<Other> others;              // the SubOSes that use the same release, their selection unchanged
};

class ScopeTransaction {
public:
    // Reads only: a change that cannot be made is refused here, with nothing changed.
    static std::expected<ScopeTransaction, std::string> prepare(ScopeChange change);

    ScopeTransaction(ScopeTransaction&&) noexcept;
    ScopeTransaction& operator=(ScopeTransaction&&) noexcept;
    ~ScopeTransaction();

    std::expected<void, std::string> publish();
    // Puts back what `publish` changed; `why` with what of it could not be put back.
    std::string undo(std::string why);
    std::expected<void, std::string> commit();

private:
    struct State;
    explicit ScopeTransaction(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

// The changes of one command in one scope (design 2026-12-29 D280): each makes the commands of its own package, and the
// scope's whole table, and a root's generation, are made once, by `finish`.
//
// Where the root refuses the generation, the changes are taken back and made again one by one, each presented: the one
// the root refuses, and those `relies` says need it, stay out, and the others are kept.
class RoutesTogether {
public:
    RoutesTogether();
    ~RoutesTogether();
    RoutesTogether(const RoutesTogether&) = delete;
    RoutesTogether& operator=(const RoutesTogether&) = delete;

    struct Refused {
        std::string name;
        std::string why;
        std::string because;   // the refused change it relies on; empty where it is the one the root refuses
    };
    using Relies = std::function<bool(const std::string& name, const std::string& on)>;
    std::vector<Refused> finish(const Relies& relies = {});

private:
    void end_();
    fs::path scope_;
    bool open_ { true };
};

// The targets a change from one state to another alters.
std::set<std::string> altered(const xvm::VersionDB& before, const xvm::VersionDB& after);

// Completes what a command that ended before its end left to do in this home: said when there is any, and an error of it
// is not the command's that finds it.
void finish_pending();
// The routes and a root's generation are made: nothing is left to do.
void nothing_pending(const fs::path& home);

}  // namespace xlings::xself
