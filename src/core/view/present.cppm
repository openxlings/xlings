export module xlings.core.view.present;

import std;
import nlohmann.json;

// Interface B (opensubos §6.2, §6.3): the content owner writes and numbers a generation of a
// scope's content table, then runs the scope's presenter and waits. On success the generation is
// what the scope is; when the presenter fails, the previous generation stays in effect and the
// change is a failure.
//
// A scope's presenter is `overlay` (built in: this program writes the scope's routes) or the name
// an instance's owner gave it; a project's scope is always `overlay`. The command of a named
// presenter comes only from an installed package's `presents` declaration -- a scope names a
// presenter, it never brings a command.
//
// Layout, in the scope's directory: content/next.json while the presenter runs, then
// content/<N>.json, and content/current naming N. A presenter reads content/next.json.
export namespace xlings::view::present {

namespace fs = std::filesystem;

inline constexpr std::string_view kOverlay = "overlay";

// The presenter an instance's owner named in its owner file (`presenter` in
// config/subos/<n>/instance.json); `overlay` when it names none. An owner file that cannot be read
// is an error, never "overlay".
std::expected<std::string, std::string> presenter_of(const fs::path& home, std::string_view instance);

// A named presenter's command: the `presents` entry of an installed package, its words with
// `${program}` and `${scope}` filled in.
struct Command {
    std::string package;              // ns:name@version that declares it
    std::vector<std::string> argv;
};
std::expected<Command, std::string> command_of(const fs::path& home, std::string_view presenter,
                                               const fs::path& scope_dir);

// The generation in effect (0: none yet).
int current(const fs::path& scope_dir);

// One change of a scope presented by `command`: generation current()+1 of `table`, the presenter
// run on it. The new generation's number, or why the presenter failed (the previous generation is
// still current).
std::expected<int, std::string> present(const fs::path& scope_dir, const nlohmann::json& table,
                                        const Command& command);

}  // namespace xlings::view::present
