export module xlings.core.xim.lua_boundary;
import std;
import xlings.entry.resolve;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.executor;
export namespace xlings::xim::lua_boundary {
std::expected<mcpplibs::xpkg::Package, std::string>
metadata(const std::filesystem::path& package, const mcpplibs::xpkg::LoaderContext& context,
         const std::string& formal_provider = {});
std::expected<mcpplibs::xpkg::PackageIndex, std::string>
build_index(const std::filesystem::path& repo, const std::string& default_namespace,
            const mcpplibs::xpkg::LoaderContext& context,
            const mcpplibs::xpkg::BuildOutput& output);
// What the one who runs a package's hooks is told of how they run.
struct Lent {
    std::string runtime_note;        // what a failed hook's message adds about the runtime at the standard loader path
    std::filesystem::path unpack_in; // where its archive is unpacked: where the hooks write, so that they move what is in it; empty: beside it
};
// The executor of a package's hooks, held to what they are for (hook_hold, design 2026-12-31 D334): in a worker of
// its own; under the policy of a SubOS that has one; in this process where nothing holds them, by the person's
// setting, or for a script. A root that lacks the runtime at its standard loader path gets it in the worker (design
// 2026-11-21-issue-724 §4.1).
std::expected<mcpplibs::xpkg::PackageExecutor, std::string>
create_executor(const std::filesystem::path& package, mcpplibs::xpkg::ExecutionContext& context,
                const std::vector<std::filesystem::path>& hook_logs = {},
                bool readonly_payload = false, Lent* lent = nullptr);
// The first argument of a start that is the Lua worker (libxlings.worker): the program the hook
// runs in is the one that launched it, started again with this word.
// In a home of another system a hook's run of a program of that home is refused; what was refused since the last
// call, for the installer to fail the hook with (a recipe may not look at what its command answered).
std::optional<std::string> take_refused_command();
// The directory a fetch places payloads in while it runs (none: no fetch): a program beneath it is a
// package's, which a hook for another system is refused.
void fetching_into(std::optional<std::filesystem::path> store);
inline constexpr std::string_view kWorkerWord = xlings::entry::resolve::kWorkerWord;
// Whether this start is the worker's; a program that asks it is one whose hooks may run in a worker.
bool claims_worker(int argc, char* argv[]);
int worker_main(int argc, char* argv[]);
} // namespace xlings::xim::lua_boundary
