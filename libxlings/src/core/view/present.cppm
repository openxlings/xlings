export module xlings.core.view.present;

import std;
import nlohmann.json;

// The content owner writes and numbers a generation of a scope's content table, then has it made
// what the scope is. On success the generation is what the scope is; when that fails, the previous
// generation stays in effect and the change is a failure.
//
// A view's scope is presented by this program (`overlay`: it writes the scope's routes). A root's
// is presented in process by the subsystem's own presenter (luban.subos.service.present): no
// program of another product is started for it (design 2026-12-14 D94). Interface B (opensubos
// §6.2, §6.3) is the extension point left: an instance whose owner file names a presenter other
// than `overlay` is presented by the command an installed package declares for that name; a scope
// names a presenter, it never brings a command.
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
// Whether the generation in effect shows its programs what `table` would: the same programs and links, and where the
// store is shown payload by payload (`by_payload`: xlings enters it), the same of those. The scope's record of its
// packages may still differ, by a version that is there and selected by nobody.
bool shows_the_same(const fs::path& scope_dir, const nlohmann::json& table, bool by_payload);

// One change of a scope presented by `command`: generation current()+1 of `table`, the presenter
// run on it. The new generation's number, or why the presenter failed (the previous generation is
// still current).
std::expected<int, std::string> present(const fs::path& scope_dir, const nlohmann::json& table,
                                        const Command& command);

// The same change of a root, presented in process by the subsystem's presenter.
std::expected<int, std::string> present_root(const fs::path& scope_dir, const nlohmann::json& table);

}  // namespace xlings::view::present
