// What a project's SubOS asks of an install, from its files (XT-40 to XT-46, XL-4, XL-5, XL-9): the
// packages its declaration and the files it is built on declare, with the versions their locks keep;
// and what the install takes into the scope's state afterwards (its [envs] and [policy]). Read here;
// the install that acts on it is xim's (xlings.core.xim.declared).
export module xlings.core.view.declared;

import std;

export namespace xlings::view::declared {

struct Ask {
    std::vector<std::string> targets;                         // `key@constraint` on this platform
    std::vector<std::pair<std::string, std::string>> pins;    // the locks' versions, by bare name
};

// The ask of the project's SubOS the configuration has selected, on `platform`. Its own lock, when
// there is one, is checked first (XL-5): a lock that does not satisfy the declaration, or a
// declaration that cannot be used, is said (a diagnostic) and the answer is the exit code 1.
std::expected<Ask, int> ask(std::string_view platform);

// Its [envs] and [policy] taken into the scope's state, as `install` takes them: 0, or 1 said.
int take();

}  // namespace xlings::view::declared
