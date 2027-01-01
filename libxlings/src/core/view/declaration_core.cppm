export module xlings.core.view.declaration:core;

import std;
import nlohmann.json;
import xlings.core.diag;

// A scope's declaration: the `xlings.toml` a person writes (design 2026-12-15, the specification
// docs/specs/xlings-toml.md). One file describes one environment; every top-level key is a table of
// a closed vocabulary. Read here and nowhere else; what commands write about the state stays in
// `.xlings.json`, what `install` and `remove` write into the declaration goes through `declaration_edit`.
export namespace xlings::view {

// What the project resolves a program from when its declaration does not name it (D121): the
// environment the shell is in (Shell: the program is `ambient`, marked), or nothing beyond the project
// (None: closed). The declaration does not choose; the scope's closedness does.
struct Base {
    enum class Kind { Shell, None };
    Kind kind { Kind::Shell };
    bool operator==(const Base&) const = default;
};

// `[subos]`: an environment's identity (D114).
struct Identity {
    std::string name;
    std::string version;
    std::string description;
    std::string license;
    std::vector<std::string> authors;
    std::string kind { "view" };   // `view`, or `rootfs` (a system whose base is `from`)
    std::string from;
    bool standalone { false };     // a variant built on nothing, not even xlings.toml (D123)
    std::vector<std::string> platforms;   // what packages are taken from, in order; none: the machine's own, then openkal
    bool operator==(const Identity&) const = default;
};

// `name = { path = "xlings.toml" }` in `[dependencies]` (D123): a SubOS this one is built on, a file beside
// this one. The reader names it; `compose` reads it in.
struct Basis {
    std::string key;    // the name as written
    std::string file;   // `xlings.toml` or `xlings.<name>.toml`
    int line { 0 };
    bool operator==(const Basis&) const = default;
};

struct Declaration {
    std::filesystem::path file;   // the xlings.toml it was read from
    std::optional<Identity> subos;
    // The SubOSes it names as dependencies, in the order written (they are not packages: `settings` has none of them).
    std::vector<Basis> bases;
    // xlings' own keys, in the shape `.xlings.json` gives them (the loader reads one shape):
    // workspace (`[dependencies]`), envs, runners, bindings (`<package>.<dependency>` to a kind),
    // policy, platforms (of `[subos]`), index_repos (`[[index]]`), and the home's settings (`[xlings]`): mirror, lang, uiMode,
    // theme, tui, XLINGS_RES, xim.
    nlohmann::json settings = nlohmann::json::object();
    // `[extensions.<owner>]`: kept, never interpreted.
    nlohmann::json extensions = nlohmann::json::object();
};

// Whose declaration a file is (D113): a project's (every table but `[xlings]`), a home environment's
// (<home>/subos/<n>/xlings.toml: `[subos]`, `[dependencies]`, `[policy]`, `[[index]]`), or the home's
// (<home>/xlings.toml: `[xlings]` and `[[index]]`, the settings every environment and project of the
// home reads).
enum class Declares { Project, Environment, Home };

// A file that cannot be read, said once: the line a person reads, and the parts a diagnostic carries.
struct ReadError {
    std::string code { "scope.declaration_unreadable" };   // `env.grant_not_allowed` for a grant over the preset's limit
    std::string message;        // `<file>:<line>: <what is wrong>; <what to do>`
    std::string text;           // the message without its place
    std::string file;
    int line { 0 };             // 0: the file as a whole
    std::string key;            // the table or key at fault
    std::string did_you_mean;   // the vocabulary's nearest name, when one is close
};

// The file, read; or why it cannot be (its line, a table or key this client does not know, one that
// does not apply yet, or that belongs to another layer, named with what to do -- never read as
// empty, XT-23, XT-24).
std::expected<Declaration, ReadError> read(const std::filesystem::path& file, Declares of = Declares::Project);

// What a file that cannot be read says (design 2026-12-15 D128): one diagnostic whose code is the reader's
// (`scope.declaration_unreadable`, or `env.grant_not_allowed` for a grant over the preset's limit), whose source
// is the file and line, whose facts are the reason and the nearest name, and whose ways out are the caller's.
// The same record the person and the agent read.
diag::Diagnostic unreadable(const ReadError& error, std::string summary, std::string source,
                            std::vector<diag::Action> actions = {});

// The exit code of the refusal: 13 for the policy's (a grant the preset does not allow), else 1.
int refusal_exit_code(const ReadError& error);

// The tables of the vocabulary, for a message and for the nearest-name search.
std::span<const std::string_view> tables();

// The vocabulary's nearest name to `word` among `names` (edit distance at most 2); empty when none.
std::string nearest(std::string_view word, std::span<const std::string_view> names);

// The file a project's SubOS of that name is declared in: `xlings.toml` for none, else `xlings.<name>.toml` (D123).
std::filesystem::path declaration_file(const std::filesystem::path& root, std::string_view variant = {});

// The lock beside a declaration: `xlings.lock` for `xlings.toml`, `xlings.<name>.lock` for a variant (D123).
std::filesystem::path lock_file(const std::filesystem::path& declaration);

// A name a variant may have, and the file name that says one: `xlings.<name>.toml` is the variant `<name>`.
bool valid_variant_name(std::string_view name);
std::optional<std::string> variant_of(std::string_view file_name);

// A package key of `[dependencies]` as the install target it names: `gcc` is `gcc`, `"ns:name"` is
// `ns:name`.
bool valid_dependency_key(std::string_view key);

// A version constraint as `[dependencies]` and `install <package>@<constraint>` write it: the xpkg
// grammar (exact, prefix, `^`, `~`, comparisons, space-joined), or a version the index keys by name.
bool valid_constraint(std::string_view text);

// A person's `.xlings.json` as the `xlings.toml` that says the same (XT-27, the mapping of the
// specification); or the key the mapping does not have (XT-28: nothing is converted).
std::expected<std::string, std::string> from_legacy(const nlohmann::json& legacy);

// The legacy file's `subos`/`projectSubos`: the project's own local environment (XT-26).
std::string legacy_local_name(const nlohmann::json& legacy);

}  // namespace xlings::view
