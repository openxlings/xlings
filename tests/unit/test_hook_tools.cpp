// Whether the hooks of a recipe may start a shell is read from what its text calls: the package that stands in for the
// system's shell is brought for such a recipe alone (design 2026-12-30, D311; design 2027-01-01 §5.5).
import luban.testkit;
import std;
import xlings.core.xim.hook_tools;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tools = xlings::xim::hook_tools;

UTest HookTools__ARecipeThatRunsNoLineNeedsNoShell{"HookTools.ARecipeThatRunsNoLineNeedsNoShell", tag{"area:xim"}, clause{"HOOK-TOOLS"}, [] {
    using std::string_view;
    // Files, archives, downloads and registrations are the host's own functions.
    expect(!tools::may_start_a_shell(string_view(R"(import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
import('xim.libxpkg.fs')
function install()
  os.tryrm(pkginfo.install_dir())
  os.mv("tool-1.0", pkginfo.install_dir())
  return os.isdir(pkginfo.install_dir())
end)")));
    for (const string_view line : {"os.exec('make')", "os.execute('make')", "local v = os.iorun(\"uname\")", "io.popen('ls')", "system.exec(\"ldconfig\")",
                                   "import(\"xim.libxpkg.elfpatch\")", "import('xim.libxpkg.utils')", "local build = import(\"scode.build\")"})
        expect(tools::may_start_a_shell(line)) << line;
    expect(tools::may_start_a_shell(std::filesystem::path("/nowhere/recipe.lua"))) << "one that cannot be read may";
}};
