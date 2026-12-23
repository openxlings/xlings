// The home config's health: what `<home>/.xlings.json` says when there is a slip in it, and how it is mended.
//
// A person edits this file, and a slip must cost no more than the member it is in. Three rules:
//
//   READ PAST IT       What can be read is in force (xlings.entry.loose_json). The version records and the SubOS
//                      registry, which the home holds elsewhere too, stand in for a copy that cannot be read. A
//                      command that only reads says so in one line and leaves the file as it is.
//   MEND, THEN CHANGE  Every writer of the file begins at `for_change`. It writes what reading gave, keeps the
//                      file as it was beside it and says that in one line; nobody has a command to run. `self
//                      doctor --fix` is the same repair, asked for.
//   NEVER GUESS        A file the system does not let xlings read, and version records that nothing else holds,
//                      are unknown, not empty. The change stops before it begins, in one line that names the log.
//
// Before, such a file read as an empty one, and the next command that wrote it wrote an empty one: the mirror, the
// indexes, the SubOS registry and the version records were gone, and no copy was kept (#797).
export module xlings.core.home_health;

import std;
import nlohmann.json;

export namespace xlings::home_health {

struct Problem {
    std::string field;        // "" = the whole file
    std::string what;         // what is wrong
    std::string consequence;  // what stands in for it
};

struct Reading {
    nlohmann::json doc = nlohmann::json::object();   // what is in force, and what a change begins from
    std::vector<Problem> found;                      // empty: the file is healthy, or there is none
    std::string without;                             // what a default stands in for: "without `mirror`", "with the defaults"
    std::string unknown;                             // why nothing is written over it unasked; empty: a change mends it
    bool given { true };                             // false: the system did not give the file's bytes
    bool records { true };                           // false: the version records are unknown, which is not none
};

Reading read(const std::filesystem::path& home);

// Whether `read` would find nothing, from the parse every command makes anyway: asked by every command, and so
// without the `versions` field, which `read` alone looks at.
bool healthy(const std::filesystem::path& home);

// What the config says, for who makes another document from it (a SubOS's view of the home): `read`, or why it is unknown.
std::expected<nlohmann::json, std::string> known(const std::filesystem::path& home);

// What a command that only read says of a file with a slip in it: one line. None for a healthy one.
std::optional<std::string> notice(const std::filesystem::path& home);

// THE DOCUMENT A CHANGE OF THE HOME CONFIG BEGINS FROM, mended when it has to be: the one place where a writer of the
// file starts, before it changes anything else. An empty document where there is no file.
std::expected<nlohmann::json, std::string> for_change(const std::filesystem::path& home);

// The same for a change that begins elsewhere than in this file.
std::expected<void, std::string> make_whole(const std::filesystem::path& home);

struct Repaired {
    std::filesystem::path kept;        // the copy of the file as it was; empty: there was nothing to repair
    std::vector<std::string> notes;    // what was wrong, and what stands in for it
};

// The repair a person asks for. It also begins the version records anew where nothing holds them.
std::expected<Repaired, std::string> repair(const std::filesystem::path& home);

}  // namespace xlings::home_health
