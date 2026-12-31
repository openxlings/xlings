// What is new in a generation of a system and starts from the next run of it only (design 2026-12-31 D342).
//
// An environment that runs finds the programs of a new generation at once, and reads the list of libraries it was
// started with. A program whose libraries its own search path names starts in it; one that finds a library by the list
// alone does not, and says so only when it fails.
export module xlings.core.view.late;

import std;

export namespace xlings::view::late {

struct Program {
    std::string name;       // as it is typed
    std::string library;    // the first of its libraries that only the list has: `libX11.so.6`
};

// The programs of `next` that `base` does not have so, among them those that find a library by the list alone. Both
// are the `usr` of a generation; its links lead into the system's own `/xlings`, which is `home` here.
std::vector<Program> programs(const std::filesystem::path& home, const std::filesystem::path& base, const std::filesystem::path& next);

// One line for the person: `jq, code find a library by the list of libraries, and start from the next run of <name>`.
std::string said(const std::vector<Program>& programs, std::string_view system);

}  // namespace xlings::view::late
