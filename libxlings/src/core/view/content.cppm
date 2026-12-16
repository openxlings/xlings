export module xlings.core.view.content;

import std;
import nlohmann.json;

// A scope's content table (opensubos content table; convergence design §5.4): what this program,
// the content's owner, hands the scope's presenter with each change.
//
//   programs   each program in effect, its version and payload path
//   links      what a root's /usr holds (luban.subos.rootfs' Inputs)
//   view       what a root sees of this home (luban.subos.root_view's plan), for a root
//   workspace  the packages of this generation, as the scope's state file records them
//
// The presenter turns it into what processes see; it reads nothing of this home's state files.
export namespace xlings::view::content {

namespace fs = std::filesystem;

std::expected<nlohmann::json, std::string> table(const fs::path& home, std::string_view instance,
                                                 const fs::path& scope_dir, std::string_view presenter);

}  // namespace xlings::view::content
