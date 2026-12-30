// xlings.core.xim.git_source -- a git repository xlings reads: the tree of an index, or the source of a package that
// has no archive.
//
// Read in this process (luban.git): no git is needed on the machine, the connection goes where every other download
// goes (the proxy, the trusted roots, the bounds of docs/specs/index-distribution.md §6), its progress is seen, and a
// caller's stop ends it. The machine's git (xlings.compat.git) is turned to for what the library does not serve, and
// reads every repository where a person states one (XLINGS_COMPACT_GIT_BIN).
export module xlings.core.xim.git_source;

import std;
import luban.runtime.cancellation;

export namespace xlings::xim::git_source {

struct Options {
    bool submodules { false };
    std::function<void(double total, double now)> progress;   // bytes; how many there will be is not known (0)
    luban::runtime::CancellationToken* cancel { nullptr };
    std::optional<std::chrono::milliseconds> idle;   // given up sooner than the setting says: another address is asked next
};

using Done = std::expected<void, std::string>;

// `url`'s default branch in `dir`, which does not exist before and, after a failure, does not exist: one commit deep.
Done clone(const std::string& url, const std::filesystem::path& dir, const Options& options = {});

// The clone in `dir`, brought to where the default branch of `url` is now. A file changed there that the new commit
// leaves alone stays; one that is in its way is replaced. Submodules are left where they are.
Done update(const std::filesystem::path& dir, const std::string& url, const Options& options = {});

}  // namespace xlings::xim::git_source
