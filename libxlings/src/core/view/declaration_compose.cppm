export module xlings.core.view.declaration:compose;

import std;
import nlohmann.json;
import :core;
import :lock;
import xlings.core.platforms;

// A project's SubOSes beside one another (design 2026-12-15 D123, D124, the specification
// docs/specs/xlings-toml.md): `xlings.toml` is the default, `xlings.<name>.toml` a variant of it. A
// variant is built on the default unless it names what it is built on (`app = { path = "xlings.toml" }`);
// the SubOS a file builds on contributes its packages, variables, runners, bindings and indexes, and
// every constraint on a package must hold at once. Read here and nowhere else.
export namespace xlings::view {

// The variants beside a project's default: `xlings.<name>.toml`, sorted by name.
std::vector<std::string> variants(const std::filesystem::path& root);

// A file with what it is built on read in.
struct Composed {
    Declaration declaration;                    // the file's own (what a command writes)
    nlohmann::json settings;                    // merged: what the SubOS runs (D124)
    std::vector<std::filesystem::path> files;   // the file, then what it is built on, nearest first
    std::vector<std::string> bases;             // the names of those files' SubOSes ("" is the default)
    bool implicit { false };                    // built on the default without saying so
};

// The file, composed: its bases read (a variant that names none is built on `xlings.toml` when there is
// one), merged in order with the file's own last. A base that cannot be read, a cycle, and constraints
// that cannot hold together (`env.dependency_conflict`) are the error.
std::expected<Composed, ReadError> compose(const std::filesystem::path& file);

// What a merged `[dependencies]` (`Composed::settings["workspace"]`) declares on a machine (`linux-x86_64`):
// each package's key as the table spells it and its constraint there. A package with no constraint on
// the platform's system and no `default` is not declared on it.
std::vector<lock::Declared> declared_on(const nlohmann::json& workspace, const platforms::Here& here);

// Two constraints as one that holds for both (a conjunction of comparators, or the exact version that
// satisfies the other); nothing when no version can satisfy both.
std::optional<std::string> join_constraints(std::string_view a, std::string_view b);

}  // namespace xlings::view
