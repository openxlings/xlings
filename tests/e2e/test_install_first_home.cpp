// The first install into a home that does not exist yet (M83): it reported success and the command was not there,
// because a home with no entry program was given no commands. The install runs from a bundle, as on a machine
// without a network.
import luban.testkit;
import luban.platform;
import xlings.test.support.home_contract;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace hc = home_contract;
using namespace std::chrono_literals;

namespace {

// Before the cases: started with XTEST_FIRST_HOME_PROBE=<file>, this binary is the command an install made.
[[maybe_unused]] const bool kCommandProbe = [] {
    const char* out = std::getenv("XTEST_FIRST_HOME_PROBE");
    if (!out || !*out) return false;
    tk::write_file(out, "ran");
    std::fflush(nullptr);
    std::_Exit(0);
}();

// The files a shell reads when it starts, as they stand under the user's home.
std::map<std::string, std::string> shell_files_(const fs::path& user) {
    std::map<std::string, std::string> files;
    for (const char* name : {".bashrc", ".bash_profile", ".profile", ".zshrc", ".zprofile",
                             ".config/fish/config.fish", ".config/fish/conf.d/xlings.fish"})
        if (std::error_code ec; fs::exists(user / name, ec)) files.emplace(name, tk::read_file(user / name));
    return files;
}

}  // namespace

E2E InstallFirstHome__TheCommandIsThereAfterTheFirstInstall{"InstallFirstHome.TheCommandIsThereAfterTheFirstInstall", tag{"area:xim"}, tag{"medium"}, clause{"INSTALL-FIRST-HOME"}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    const auto program = self.stem().string();
    // The package is named after its command, as nearly every recipe's is.
    auto source = hc::seeded("first-home", {{program, std::format(R"LUA(
package = {{ spec = "1", name = "{0}", type = "package", archs = {{"x86_64", "aarch64"}},
            programs = {{"{0}"}},
            xpm = {{ linux = {{ ["1.0.0"] = {{}} }}, macosx = {{ ["1.0.0"] = {{}} }}, windows = {{ ["1.0.0"] = {{}} }} }} }}
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install() os.mkdir(pkginfo.install_dir()) return true end
function config() xvm.add("{0}", {{ bindir = "{1}" }}) return true end
)LUA", program, self.parent_path().generic_string())}});
    const auto bundle = source.root() / "bundle";
    const auto made = source.xlings({"download", program, "--to", bundle.string(), "--with-index", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();

    tk::write_file(source.root() / ".bashrc", "# mine\n");
    tk::write_file(source.root() / ".profile", "# mine\n");
    const auto before = shell_files_(source.root());

    // A home whose entry cannot be placed: the install says so, and installs nothing.
    const auto blocked = source.root() / "blocked";
    tk::write_file(blocked / "bin", "a file where the directory belongs\n");
    const auto refused = source.xlings({"install", program, "--from", bundle.string(), "-y"},
                                       {{"XLINGS_HOME", blocked.string()}});
    expect(eq(refused.exit_code, 1)) << refused.transcript();
    expect(hc::has(refused.transcript(), "no command can be made")) << refused.transcript();
    expect(!fs::exists(blocked / "data" / "xpkgs" / ("xim-x-" + program))) << refused.transcript();

    const auto home = source.root() / "not-there-yet";
    expect(fatal(!fs::exists(home)));
    const std::map<std::string, std::string> at{{"XLINGS_HOME", home.string()}};
    const auto installed = source.xlings({"install", program, "--from", bundle.string(), "-y"}, at);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();

    const auto command = home / "subos" / "default" / "bin" / (program + (tk::is_windows ? ".exe" : ""));
    expect(fatal(static_cast<bool>(fs::exists(command)))) << installed.transcript();
    const auto out = source.root() / "ran.txt";
    tk::RunOptions run;
    run.argv = {command.string()};
    run.env = source.env();
    run.env["XLINGS_HOME"] = home.string();
    run.env["XTEST_FIRST_HOME_PROBE"] = out.string();
    run.cwd = source.root();
    run.timeout = 60s;
    const auto ran = tk::run(run);
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    expect(static_cast<bool>(fs::exists(out))) << ran.transcript();

    const auto doctor = source.xlings({"self", "doctor"}, at);
    expect(eq(doctor.exit_code, 0)) << doctor.transcript();
    expect(!hc::has(doctor.transcript(), "[warn]")) << doctor.transcript();
    expect(!hc::has(doctor.transcript(), "[error]")) << doctor.transcript();

    expect(static_cast<bool>(shell_files_(source.root()) == before)) << "an install wrote a shell file";
}};

// `self init` ends with a home that runs what is installed in it: the program that made it is there.
E2E InstallFirstHome__AHomeThatIsMadeHasItsProgram{"InstallFirstHome.AHomeThatIsMadeHasItsProgram", tag{"area:xself"}, clause{"INSTALL-FIRST-HOME"}, cap::xlings_bin, [] {
    const auto from = hc::seeded("first-program", {});
    const auto home = from.root() / "new";
    tk::write_file(home / ".xlings.json", tk::read_file(from.dir() / ".xlings.json"));   // its index is of this machine
    const std::map<std::string, std::string> at{{"XLINGS_HOME", home.string()}};
    const auto made = from.xlings({"self", "init"}, at);
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    const auto program = home / "bin" / (tk::is_windows ? "xlings.exe" : "xlings");
    expect(fatal(static_cast<bool>(fs::exists(program)))) << made.transcript();
    tk::RunOptions run;
    run.argv = {program.string(), "--version"};
    run.env = from.env();
    run.env["XLINGS_HOME"] = home.string();
    run.cwd = from.root();
    run.timeout = 60s;
    const auto ran = tk::run(run);
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    // Made again, it is as it is.
    const auto again = from.xlings({"self", "init"}, at);
    expect(eq(again.exit_code, 0)) << again.transcript();
}};

// A home that is not there yet but for the index it is to use: the index comes in the same command, so a name that is
// not in it is answered from it, and nothing of the new home is told as unreadable.
E2E InstallFirstHome__ANameThatIsNotInTheIndexIsAnsweredAtOnce{"InstallFirstHome.ANameThatIsNotInTheIndexIsAnsweredAtOnce", tag{"area:xim"}, clause{"ANSWER-FIRST"}, cap::xlings_bin, [] {
    auto source = hc::seeded("first-answer", {});
    const auto home = source.root() / "new-home";
    tk::write_file(home / ".xlings.json", tk::read_file(source.dir() / ".xlings.json"));
    const auto r = source.xlings({"install", "xim:no-such-package", "-y"}, {{"XLINGS_HOME", home.string()}});
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(hc::has(r.transcript(), "fetching the package index (first run)")) << r.transcript();
    expect(hc::has(r.transcript(), "'xim:no-such-package' not found")) << r.transcript();
    expect(!hc::has(r.transcript(), "refreshing index")) << r.transcript();
    expect(!hc::has(r.transcript(), "not rebuilt")) << r.transcript();
}};
