// The files a hook asks for by their digest (`fs.download`, libxpkg 0.0.80): fetched by this client as a package's own
// download is, with its cache, its archives and the other region's address, and never by the hook itself.
export module xlings.core.xim.hook_fetch;

import std;
import mcpplibs.xpkg.executor;

export namespace xlings::xim::hook_fetch {

// Where each of `files` is, in their order, or why one of them is not to be had.
std::expected<std::vector<std::filesystem::path>, std::string> fetch(const std::vector<mcpplibs::xpkg::Download>& files);

// The hook that runs now, for as long as this lives: how far its downloads are is a line of its log, which is what a
// person is shown while it runs.
class Told {
public:
    explicit Told(std::filesystem::path log);
    ~Told();
    Told(const Told&) = delete;
    Told& operator=(const Told&) = delete;
};

}  // namespace xlings::xim::hook_fetch
