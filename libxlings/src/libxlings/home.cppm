// The place xlings keeps its state: a home, the environments in it, and the scope an operation
// acts on. A home is opened once; every operation then takes the scope it works in.
//
// One process holds one home (the core keeps its paths and its version database per process): a
// second `Home::open` of another path is `libxlings.home_busy`, never a silent mix.
export module libxlings.home;

import std;
import libxlings.events;
import libxlings.package;

export namespace libxlings {

// Where things are, as absolute paths. Facts of the home's format (docs/specs/home-format.md),
// read here so a program does not rebuild them.
struct Layout {
    std::filesystem::path root;           // the home
    std::filesystem::path data;           // shared by every environment
    std::filesystem::path store;          // the default payload store: <data>/xpkgs
    std::vector<std::filesystem::path> stores;       // every store this home reads, `store` included
    std::vector<std::filesystem::path> index_dirs;   // each configured index's checkout
    std::filesystem::path environments;   // <root>/subos: one directory per environment
};

// Where an operation acts: a home and one of its environments (a SubOS). An empty `environment`
// is the one the home has current. A value; it opens nothing.
struct Scope {
    std::filesystem::path home;           // the home's root, as `Home::open` returned it
    std::string environment;              // the environment's name; empty: the one the home records as current
};

// What a write of a scope reports: for each package asked, whether it is in the store, whether
// the scope has it, and whether the scope as a whole is as asked.
struct Change {
    struct Target {
        PackageRef package;
        std::optional<bool> in_store;
        std::optional<bool> registered;
    };
    bool satisfied{false};
    std::vector<Target> targets;
};

// What opening a home is told, as values: the library reads nothing of the process to fill them.
struct OpenOptions {
    // The host door of a program that runs as an image: the native program that answers the host's
    // questions and starts a fenced hook's worker (libxlings.worker) inside its fence. None: an
    // image answers both "unavailable", and such a hook does not run. A native build answers them
    // in this process and does not use it. A path that is no file is `libxlings.invalid_input`.
    std::optional<std::filesystem::path> door;
};

// An opened home: its facts and the scopes in it. Cheap to copy; opening is what claims the process.
class Home {
public:
    // Opens the home at `root` (the raw home: its locator is followed). A path that is no home is
    // `libxlings.no_home` and the action that makes one; a different home already open in this
    // process is `libxlings.home_busy`. Opening the same home again is the same home.
    [[nodiscard]] static Result<Home> open(const std::filesystem::path& root, const OpenOptions& options = {});

    [[nodiscard]] const Layout& layout() const { return layout_; }
    [[nodiscard]] const std::filesystem::path& root() const { return layout_.root; }

    // The environments of this home, by name.
    [[nodiscard]] Result<std::vector<std::string>> environments() const;
    // The one the home has current.
    [[nodiscard]] std::string current_environment() const;

    // A scope in this home. `environment` empty is the current one; a name the home has no
    // environment of is `libxlings.no_environment`.
    [[nodiscard]] Result<Scope> scope(std::string environment = {}) const;

private:
    Layout layout_;
    std::string current_;
};

}  // namespace libxlings
