// A drive's root is a name (design 2026-12-28 D251, D252). `C:` is the root only with the separator after it. A home on
// one drive and a working directory on another lost the drive where a name was put together from its parts, and an
// install that succeeded said its command was not in effect; at the root of a drive the separator was lost, and no
// program was started there. The image of a release is what runs both, so these are the ok package's.
import luban.testkit;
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

// A package whose command is registered at another version than its own, as mingw-w64 registers gcc's.
constexpr std::string_view kRecipe = R"LUA(package = {
    spec = "1", name = "diffver", description = "a command at a version that is not the package's",
    type = "package", archs = {"x86_64", "aarch64"}, status = "stable", programs = {"vd"},
    xpm = { linux = { ["3.0.0"] = {} }, macosx = { ["3.0.0"] = {} }, windows = { ["3.0.0"] = {} } },
}
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install()
    local bin = path.join(pkginfo.install_dir(), "bin")
    os.tryrm(pkginfo.install_dir())
    os.mkdir(bin)
    if os.host() == "windows" then
        io.writefile(path.join(bin, "vd.cmd"), "@echo vd\r\n")
    else
        io.writefile(path.join(bin, "vd"), "#!/bin/sh\necho vd\n")
        os.exec("chmod +x " .. path.join(bin, "vd"))
    end
    return true
end
function config()
    xvm.add("vd", { bindir = path.join(pkginfo.install_dir(), "bin"), version = "9.9.9" })
    return true
end
function uninstall()
    xvm.remove("vd", "9.9.9")
    return true
end
)LUA";

// Installed for the shell, its command run, and removed, all from `cwd'.
void installed_run_and_removed(const tk::Home& home, const fs::path& cwd) {
    const auto at = [&](std::vector<std::string> args) {
        return home.xlings(tk::RunOptions{.argv = std::move(args), .cwd = cwd});
    };
    const auto installed = at({"install", "diffver", "-y", "-g"});
    expect(eq(installed.exit_code, 0)) << cwd.string() << "\n" << installed.transcript();
    expect(!hc::has(installed.transcript(), "not in effect")) << cwd.string() << "\n" << installed.transcript();

    const auto shim = home.dir() / "subos" / "default" / "bin" / "vd.exe";
    tk::RunOptions o{.argv = {shim.string()}, .env = home.env(), .cwd = cwd, .timeout = 60s};
    const auto run = tk::run(o);
    expect(eq(run.exit_code, 0)) << cwd.string() << "\n" << run.transcript();
    expect(static_cast<bool>(hc::has(run.out, "vd"))) << cwd.string() << "\n" << run.transcript();

    const auto removed = at({"remove", "diffver", "-y"});
    expect(eq(removed.exit_code, 0)) << cwd.string() << "\n" << removed.transcript();
    for (const auto& transcript : {installed.transcript(), removed.transcript()})
        expect(!static_cast<bool>(hc::has_nocase(transcript, "warn"))) << cwd.string() << "\n" << transcript;
}

}  // namespace

E2E DriveRoot__AHomeOnOneDriveAndTheWorkOnAnother{"DriveRoot.AHomeOnOneDriveAndTheWorkOnAnother", tag{"area:xvm"}, clause{"DRIVE-ROOT-NAMES"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, cap::other_volume, [] {
    auto home = hc::seeded("drive-other", {{"diffver", std::string(kRecipe)}});
    const char* other = std::getenv("XLINGS_TEST_OTHER_VOLUME");   // the capability says it is there
    expect(fatal(ne(other, nullptr)));
    const auto work = fs::path(other) / std::format("xtest-drive-{}", home.root().filename().string());
    std::error_code ec;
    fs::create_directories(work, ec);
    installed_run_and_removed(home, work);
    fs::remove_all(work, ec);
}};

E2E DriveRoot__TheWorkAtTheRootOfADrive{"DriveRoot.TheWorkAtTheRootOfADrive", tag{"area:xvm"}, clause{"DRIVE-ROOT-NAMES"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = hc::seeded("drive-root", {{"diffver", std::string(kRecipe)}});
    installed_run_and_removed(home, home.root().root_path());
}};
