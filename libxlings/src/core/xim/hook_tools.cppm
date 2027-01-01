// What the command lines of a recipe's hooks run by (design 2026-12-30, D311): the system's shell and
// programs, and where a Linux has none -- a root just made, a container of one program -- those of the
// `busybox` package in the home, which the plan then holds as a tool of the installation.
export module xlings.core.xim.hook_tools;

import std;

export namespace xlings::xim::hook_tools {

// The package whose programs stand in, as an index names it.
inline constexpr std::string_view kPackage = "xim:busybox";

struct Tools {
    std::filesystem::path shell;      // runs a line as `<shell> -c <line>`; empty: there is none
    std::filesystem::path programs;   // a directory looked through after PATH; empty: PATH is all there is
    std::string from;                 // "system", or the package that gives them: `xim:busybox@1.35.0`
};

// What a hook has now, in this home.
Tools now();

// `kPackage` where a plan has to bring it, else empty: this system has a shell of its own.
std::string wanted();

// Whether the hooks of a recipe may start a shell, by what its text calls: a command line, a pipe, or a library of its
// index, which may. The plan brings `kPackage` for such a recipe alone. A recipe that starts one in a way its text does
// not show is told what is missing when it does (lua_boundary).
bool may_start_a_shell(std::string_view recipe);
// The same of the recipe in a file; one that cannot be read may.
bool may_start_a_shell(const std::filesystem::path& recipe);

}  // namespace xlings::xim::hook_tools

module :private;

import luban.platform;
import luban.subos.home_view;
import luban.subos.tools;
import xlings.core.config;

namespace xlings::xim::hook_tools {

namespace fs = std::filesystem;

namespace {
constexpr std::string_view kSystemShell = "/bin/sh";

// macOS and Windows bring their shell with the system: only a Linux can be without one.
bool system_has_shell_() {
    if (!luban::platform::on_linux()) return true;
    std::error_code ec;
    return fs::exists(fs::path(kSystemShell), ec);
}
}  // namespace

Tools now() {
    if (system_has_shell_()) return {.shell = fs::path(kSystemShell), .programs = {}, .from = "system"};
    const auto shell = luban::subos::tools::payload_file(luban::subos::HomeView{Config::paths().homeDir}, "busybox",
                                                         fs::path("bin") / "sh");
    if (!shell) return {};
    const auto programs = shell->parent_path();
    return {.shell = *shell, .programs = programs,
            .from = std::format("{}@{}", kPackage, programs.parent_path().filename().string())};
}

bool may_start_a_shell(std::string_view recipe) {
    constexpr std::array<std::string_view, 9> calls{"os.exec", "os.run", "os.iorun", "io.popen", "system.exec", "system.run", "system.unix_api",
                                                    "libxpkg.utils", "libxpkg.elfpatch"};
    if (std::ranges::any_of(calls, [&](std::string_view call) { return recipe.contains(call); })) return true;
    // `import("xim.libxpkg.fs")` is the host's; any other one is a file of the index.
    constexpr std::string_view import = "import";
    for (auto at = recipe.find(import); at != recipe.npos; at = recipe.find(import, at + import.size())) {
        const auto name = recipe.find_first_not_of(" \t(", at + import.size());
        if (name == recipe.npos || (recipe[name] != '"' && recipe[name] != '\'')) continue;
        if (!recipe.substr(name + 1).starts_with("xim.libxpkg.")) return true;
    }
    return false;
}

bool may_start_a_shell(const std::filesystem::path& recipe) {
    const auto text = luban::platform::read_file(recipe);
    return !text || may_start_a_shell(std::string_view(*text));
}

std::string wanted() { return system_has_shell_() ? std::string{} : std::string(kPackage); }

}  // namespace xlings::xim::hook_tools
