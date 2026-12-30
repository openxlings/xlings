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

std::string wanted() { return system_has_shell_() ? std::string{} : std::string(kPackage); }

}  // namespace xlings::xim::hook_tools
