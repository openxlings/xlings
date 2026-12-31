// What the hooks of a package write and reach (design 2026-12-31 D334, D343).
//
// A hook finds the machine as it is and has its network; it writes the directories its work is for and reaches no
// program outside. openkal holds that, so it is one request on every system, and one that any environment around
// this program can still give: it asks to write nothing but what this program may write itself.
export module xlings.core.xim.hook_hold;

import std;
import luban.subos.confine;
import luban.subos.spec;

export namespace xlings::xim::hook_hold {

namespace fs = std::filesystem;

// The setting `hook_boundary` and the word of XLINGS_HOOK_BOUNDARY, which holds for one command.
inline constexpr std::string_view kHeld = "held", kOff = "off", kVariable = "XLINGS_HOOK_BOUNDARY";

// Whether the person wants hooks held: the variable's word, else the home's setting. A project and a recipe have no
// say in it. A word that is neither is an error, said before anything is done.
std::expected<bool, std::string> wanted();

struct Hooks {
    // The package's directory in its store, which each of its versions is in; empty: it has no payload.
    fs::path package;
    fs::path scope;               // the SubOS the hooks configure (`system.subos_sysrootdir()`)
    fs::path logs;                // the hooks' logs
    fs::path scratch;             // this start's own, there already
    std::vector<fs::path> finds;  // what a hook finds though it lies beneath a directory that is its own here (/tmp)
    std::vector<fs::path> person; // with `hook_access = { "user" }`: what of the person's it writes
    std::vector<luban::subos::spec::MountOp> runtime;   // the runtime at the standard loader path, where the root has none
};

// Whether the root has a place for each of them: a start covers what is there, and makes no name in a root it reads.
// Names beside those of a directory of the machine's are such names (a glibc where /lib is another library's).
bool has_room_for(const std::vector<luban::subos::spec::MountOp>& mounts);

// What was downloaded, put where it is a hook's own: one file, or the tree of a repository.
std::expected<void, std::string> give(const fs::path& download, const fs::path& to);

// The places of such a start; `own`: an empty directory in none of them that may be written, gone with it.
std::expected<luban::subos::confine::Within, std::string> within(const Hooks& hooks, const fs::path& own);

// Its variables. Without `person` the home directory is one of the start's own, which has the person's files (a
// configuration a tool reads) and keeps nothing that is added to it.
std::map<std::string, std::string> environment(const Hooks& hooks, std::map<std::string, std::string> inherited);

// What was added to that home directory, by name: what a hook meant to leave there is not there.
std::set<std::string> added_at_home(const fs::path& scratch);

// The line of a hook's output that says the boundary refused a write; empty: there is none. A boundary of mounts says
// that the place is read-only, one of rules that permission is denied; a place this process, which is held by neither,
// may not write itself was not refused by the boundary.
std::string refused_write(std::string_view output);

}  // namespace xlings::xim::hook_hold
