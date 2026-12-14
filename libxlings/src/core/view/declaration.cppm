export module xlings.core.view.declaration;

import std;
import nlohmann.json;

// A scope's declaration: the `xlings.toml` a person writes (design 2026-12-11 §5.3, the
// specification docs/specs/xlings-toml.md). Read here and nowhere else; what commands write stays
// in `.xlings.json`.
export namespace xlings::view {

// What a project stacks on (XT-9 to XT-11).
struct Base {
    enum class Kind { Shell, None, Named };
    Kind kind { Kind::Shell };   // not written: the home environment the shell is in
    std::string name;            // Named: the home environment's name
    bool operator==(const Base&) const = default;
};

struct Declaration {
    std::filesystem::path file;   // the xlings.toml it was read from
    Base base;
    bool project { true };        // `project = false`: a list of dependencies, not a project root
    // xlings' own keys, in the shape `.xlings.json` gives them (the loader reads one shape):
    // workspace, mirror, lang, uiMode, theme, tui, index_repos, XLINGS_RES, xim.
    nlohmann::json settings = nlohmann::json::object();
};

// Whose declaration a file is (XT-3): a project's (every key), a home environment's
// (<home>/subos/<n>/xlings.toml: the tools, `[workspace]`), or the home's (<home>/xlings.toml: the
// settings every environment and project of the home reads).
enum class Declares { Project, Environment, Home };

// The file, read; or why it cannot be (its line, a key or section this client does not know, does
// not apply yet, or that belongs to another layer, named with what to do -- never read as empty,
// XT-23, XT-24).
std::expected<Declaration, std::string> read(const std::filesystem::path& file, Declares of = Declares::Project);

// A person's `.xlings.json` as the `xlings.toml` that says the same (XT-27, the mapping of the
// specification); or the key the mapping does not have (XT-28: nothing is converted).
std::expected<std::string, std::string> from_legacy(const nlohmann::json& legacy);

// The legacy file's `subos`/`projectSubos`: the project's own local environment (XT-26).
std::string legacy_local_name(const nlohmann::json& legacy);

}  // namespace xlings::view
