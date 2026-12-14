export module xlings.core.view.vars;

import std;
import nlohmann.json;
import luban.subos.manifest;

// A scope's variables are content (design 2026-12-11 §5.7, #763): what a person gives the scope
// (`vars`) and what its packages declare (`envs`) are one table, which the presenter applies -- the
// dispatch of a program through its shim and `subos use` read the same table. Precedence: a
// person's vars (a project's before its base's) > the value already in the process > a package's
// `set`; a `prepend` joins in front.
//
// Where a person's vars are kept: a home environment's in its content file
// (subos/<n>/.xlings.json, `vars`), written by `xlings config --var`; a project's in its
// declaration (xlings.toml `[vars]`), taken into the project's state by `xlings install` only --
// the dispatch reads what the last install took, and says once when the declaration has moved on.
export namespace xlings::view::vars {

namespace fs = std::filesystem;

struct Var {
    std::string name;
    std::string op;           // "set" | "prepend"
    std::string value;        // expanded
    std::string source;       // "user" | "package"
    std::vector<std::string> providers;   // a package's: the bindings that declared it
    bool unresolved { false };
    bool conflicted { false };
};

// A person's vars as written: NAME = "value" or NAME = { prepend = "value" }. A malformed entry is
// an error naming it.
std::expected<std::vector<Var>, std::string> parse(const nlohmann::json& vars, std::string_view where);

// A home environment's vars, from its content file.
std::expected<nlohmann::json, std::string> read_env(const fs::path& subosDir);
// Set one (`value`: a string, or {"prepend": string}), or unset one (null).
std::expected<void, std::string> write_env(const fs::path& subosDir, std::string_view name, const nlohmann::json& value);

// The packages' declared variables of an environment, resolved (their `${pkgdir}`, the subos's
// placeholders), the libc-holding directories dropped from the loader's variables.
std::vector<luban::subos::manifest::Resolved> package_vars(const fs::path& subosDir);

// The table of a home environment: its person's vars, then its packages'.
std::vector<Var> table_of_env(const fs::path& subosDir);

// The table of the scope this command acts on: in a project, what its last install took (then its
// base environment's vars), else the environment's.
std::vector<Var> table();

// Put a table into this process's environment, what the program started next receives.
void apply(const std::vector<Var>& table);

// A project's install takes its declaration's [vars] into the project's state.
std::expected<void, std::string> take_project_vars(const fs::path& projectRoot, const nlohmann::json& declared);

// When the project's declaration names other vars than its last install took: the line said once
// (empty otherwise, and after it was said).
std::string project_vars_moved_on(const fs::path& projectRoot, const nlohmann::json& declared);

}  // namespace xlings::view::vars
