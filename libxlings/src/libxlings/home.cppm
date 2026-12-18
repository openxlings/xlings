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
    // A project scope (Home::project): the declaration (`xlings.toml`, or a variant
    // `xlings.<name>.toml`) whose SubOS the scope is, and its state directory (empty: the canonical
    // `.xlings` beside the declaration). Empty `project`: a scope of the home's environments.
    std::filesystem::path project;
    std::filesystem::path state;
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

// One index a home reads: its name, its URL (a git URL, an artifact base, or a directory), and where
// its data and the payloads it serves live (empty: the home's own).
struct IndexSource {
    std::string name;
    std::string url;
    std::filesystem::path dir;
    std::filesystem::path store;
    std::string source;                                          // "", "auto", "artifact" or "git"
    std::vector<std::pair<std::string, std::string>> artifact;  // region ("GLOBAL", "CN") -> the published index's base
};

// What a home is made with, as values.
struct CreateOptions {
    std::vector<IndexSource> indexes;       // the indexes the home reads, in order; empty: its own default
    std::string mirror;                     // the region it downloads from; empty: its default
    std::optional<std::filesystem::path> door;   // as OpenOptions::door
    // The home's entry is this runner (an okrun): each program an environment provides is a link to
    // it with a launch record beside it, and the home has no xlings program among its names. A
    // name only the xlings program can start (an alias, an environment with a policy) is left
    // out and said so. Empty: the xlings program is the entry. Feature `home_runner_entry`.
    std::filesystem::path runner;
    // A directory `store::download` wrote: the home is made from its index snapshots and archives,
    // as an install given it is (Options::bundle). What the creation asks of an index -- the
    // runtime the default environment binds to -- is answered by the snapshot that will be adopted,
    // not guessed when there is no network. Empty: none. Feature `home_create_bundle`.
    std::filesystem::path bundle;
};

// A finding of the binding state `xlings self doctor` inspects.
struct Finding {
    std::string code;
    bool broken{false};                     // false: a notice
    std::string environment;
    std::string target;
    std::string version;
    std::string summary;
    std::string hint;                       // the command that repairs it, when there is one
};

// An opened home: its facts and the scopes in it. Cheap to copy; opening is what claims the process.
class Home {
public:
    // Opens the home at `root` (the raw home: its locator is followed). A path that is no home is
    // `libxlings.no_home` and the action that makes one; a different home already open in this
    // process is `libxlings.home_busy`. Opening the same home again is the same home.
    [[nodiscard]] static Result<Home> open(const std::filesystem::path& root, const OpenOptions& options = {});

    // Makes a home at `root` and opens it; a home that is there already is brought to the current
    // format (what `xlings self init` does to an older one) and keeps its packages. The indexes and
    // the mirror given become the home's. Claims the process as `open` does. Features `home_create`,
    // `home_upgrade`. Fetching the indexes is an operation like any other: `call` hears it, may stop
    // it and states the variables it runs under (an unreachable network among them).
    [[nodiscard]] static Result<Home> create(const std::filesystem::path& root, const CreateOptions& options = {},
                                             const Call& call = {});

    [[nodiscard]] const Layout& layout() const { return layout_; }
    [[nodiscard]] const std::filesystem::path& root() const { return layout_.root; }

    // The environments of this home, by name.
    [[nodiscard]] Result<std::vector<std::string>> environments() const;
    // The one the home has current.
    [[nodiscard]] std::string current_environment() const;

    // A scope in this home. `environment` empty is the current one; a name the home has no
    // environment of is `libxlings.no_environment`.
    [[nodiscard]] Result<Scope> scope(std::string environment = {}) const;

    // The scope of a project: the SubOS `declaration` declares, its state in `state` (empty: the
    // canonical `.xlings` beside the declaration; a program that keeps it elsewhere names it). The
    // working directory never chooses it. A declaration that is no file is
    // `libxlings.invalid_input`. Feature `scope_project`.
    [[nodiscard]] Result<Scope> project(const std::filesystem::path& declaration,
                                        const std::filesystem::path& state = {}) const;

    // The binding state of the scope's environment and of the home's other environments, as
    // `xlings self doctor` inspects it: read-only. Feature `home_status`.
    [[nodiscard]] Result<std::vector<Finding>> status(const Scope& scope, const Call& call = {}) const;

private:
    Layout layout_;
    std::string current_;
};

}  // namespace libxlings
