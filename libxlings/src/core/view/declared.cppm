// What a project's SubOS asks of an install, from its files (XT-40 to XT-46, XL-4, XL-5, XL-9): the
// packages its declaration and the files it is built on declare, with the versions their locks keep;
// and what the install takes into the scope's state afterwards (its [envs] and [policy]). Read here;
// the install that acts on it is xim's (xlings.core.xim.declared).
export module xlings.core.view.declared;

import std;
import nlohmann.json;
import xlings.core.platforms;

export namespace xlings::view::declared {

struct Ask {
    std::vector<std::string> targets;                         // `package@constraint` on this platform
    std::vector<std::pair<std::string, std::string>> pins;    // the locks' versions, by package
};

// What an install of a declaration asks for: every package its `[dependencies]` (`workspace`) declares `here`,
// one a bare name led to as its lock beside `file` names it. Two packages with a command of one name are two targets;
// the one that serves it now, else the default index's, comes after the other, as an install of a declaration lets
// the last serve (design 2026-12-27 §9.2, §9.3: D246, D248).
std::vector<std::string> targets(const nlohmann::json& workspace, const std::filesystem::path& file, const platforms::Here& here);

// The ask of the project's SubOS the configuration has selected, `here`. Its own lock, when
// there is one, is checked first (XL-5): a lock that does not satisfy the declaration, or a
// declaration that cannot be used, is said (a diagnostic) and the answer is the exit code 1.
std::expected<Ask, int> ask(const platforms::Here& here);

// Its [envs] and [policy] taken into the scope's state, as `install` takes them: 0, or 1 said.
int take();

}  // namespace xlings::view::declared
