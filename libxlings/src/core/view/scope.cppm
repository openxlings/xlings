export module xlings.core.view.scope;

import std;
import xlings.core.view.declaration;

// Where a command acts, as one value (design 2026-12-11 §5.2): a home environment or a project, the
// file a person declares it in, the directory commands write, and what it stacks on. Resolved in
// one place from the command line, the environment and the project search; its layers, top down,
// are `chain`. The paths of a project's state are said here and nowhere else
// (tools/lint_scope_paths.sh); a home environment's are luban.subos.home_view's.
export namespace xlings::view {

// A project's places (§5.3). A project has no name: what commands write is <root>/.xlings/.
struct ProjectPlace {
    std::filesystem::path root;
    // Where the project's state is when a program gave it (a project scope of libxlings, design
    // 2026-12-18 §5.1 item 8); empty: the canonical <root>/.xlings.
    std::filesystem::path stateRoot{};

    std::filesystem::path declaration() const { return root / "xlings.toml"; }
    // The .xlings.json a person wrote for an older xlings (XT-26).
    std::filesystem::path legacy_declaration() const { return root / ".xlings.json"; }
    std::filesystem::path state() const { return stateRoot.empty() ? root / ".xlings" : stateRoot; }
    // The project layer's selections and records (XT-13).
    std::filesystem::path state_file() const { return state() / ".xlings.json"; }
    std::filesystem::path environments() const { return state() / "subos"; }
    // The project's own environment: `_`, or the name a person's .xlings.json gave it.
    std::filesystem::path environment(std::string_view name) const { return environments() / name; }
    // Its packages' data (a project's own, beside the home's).
    std::filesystem::path data() const { return state() / "data"; }
};

// A home environment's declaration, <home>/subos/<n>/xlings.toml, and the home's, <home>/xlings.toml
// (both optional, XT-3).
std::filesystem::path environment_declaration(const std::filesystem::path& environment);
std::filesystem::path home_declaration(const std::filesystem::path& home);

// What the project search found: the root, the declaration and what it stacks on.
struct FoundProject {
    std::filesystem::path root;
    std::filesystem::path declares;   // xlings.toml, or a person's .xlings.json
    Base base;
    std::string local { "_" };        // the local environment (a person's .xlings.json may name it)
    std::string variant;              // the project's SubOS selected beside its default (`xlings.<variant>.toml`, D123); empty: the default
    std::filesystem::path state;      // where its state is when a program placed it; empty: <root>/.xlings
};

// What `resolve` reads.
struct Ask {
    std::filesystem::path home;
    std::string subos;                 // --subos <n>, or a command's own (subos new --runtime)
    bool global { false };             // -g: the shell's environment, not the project
    std::optional<FoundProject> project;
    std::string active_env;            // XLINGS_ACTIVE_SUBOS
    std::string root_instance;         // the Luban system this runs in, when it is one
    std::string home_active;           // the home's activeSubos
};

struct Scope {
    enum class Kind { Home, Project };
    Kind kind { Kind::Home };
    std::string name;                  // the environment written: the home's, or the project's local one
    std::filesystem::path dir;         // its directory
    std::filesystem::path project;     // Project: the root
    std::filesystem::path declares;    // its declaration (a home environment's need not exist)
    Base base;                         // Project: what it stacks on
    std::string variant;               // Project: the variant it is (D123); empty for the default
    std::string presenter { "overlay" };

    bool is_project() const { return kind == Kind::Project; }
    // `home:<name>` or `project:<root>`.
    std::string id() const;
};

// The home environment the shell stands in: --subos, XLINGS_ACTIVE_SUBOS, the Luban system this
// runs in, the home's activeSubos -- the first that is set.
std::string shell_environment(const Ask& ask);

// --subos / -g > the project > the shell's environment (§5.2).
Scope resolve(const Ask& ask);

struct Layer {
    enum class Role { Project, Base, Environment };
    Role role { Role::Environment };
    std::string name;                  // the home environment's name; a project's: its local one
    std::filesystem::path dir;
    std::filesystem::path declares;    // the layer's declaration (an environment's need not exist)
    bool written { false };            // commands write only the top layer; a base is read (XT-12)
};

// The layers of a scope, top down: a project's own layer and what it stacks on (none, the shell's
// environment or the named one); a home environment alone. The content table, the variables and
// the version a name runs are laid over this order.
std::vector<Layer> chain(const Scope& scope, const Ask& ask);

}  // namespace xlings::view
