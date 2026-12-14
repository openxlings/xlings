// A project on another volume than the home (#755): the GitHub Windows
// runner's layout -- the workspace on D:, the home on C: -- and a common one
// on Windows. A file of a package placed in the project's SubOS cannot be a
// hard link to the home's payload there; it is a copy, recorded, and it
// follows the package's version and goes with it like a link does.
import luban.testkit;
import xlings.test.support.home_contract;
import std;
import nlohmann.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;
namespace hc = home_contract;

namespace {

constexpr std::string_view kRecipe = R"LUA(package = {
    spec = "1", name = "probe", description = "a program with shell completion",
    type = "package", archs = {"x86_64", "aarch64"}, status = "stable", programs = {"probe"},
    xpm = {
        linux = { ["1.0.0"] = {}, ["2.0.0"] = {} },
        macosx = { ["1.0.0"] = {}, ["2.0.0"] = {} },
        windows = { ["1.0.0"] = {}, ["2.0.0"] = {} },
    },
}
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install()
    local dir = pkginfo.install_dir()
    local v = pkginfo.version()
    os.tryrm(dir)
    os.mkdir(path.join(dir, "bin"))
    os.mkdir(path.join(dir, "share", "completion"))
    if os.host() == "windows" then
        io.writefile(path.join(dir, "bin", "probe.cmd"), "@echo probe@" .. v .. "\r\n")
    else
        io.writefile(path.join(dir, "bin", "probe"), "#!/bin/sh\necho probe@" .. v .. "\n")
        os.exec("chmod +x " .. path.join(dir, "bin", "probe"))
    end
    io.writefile(path.join(dir, "share", "completion", "probe.bash"), "complete -W 'v" .. v .. "' probe\n")
    io.writefile(path.join(dir, "share", "completion", "probe.ps1"), "$global:ProbeCompletion = 'v" .. v .. "'\n")
    return true
end
function config()
    xvm.add("probe", {
        bindir = path.join(pkginfo.install_dir(), "bin"),
        completion = { bash = "share/completion/probe.bash", pwsh = "share/completion/probe.ps1" },
    })
    return true
end
function uninstall()
    xvm.remove("probe")
    return true
end
)LUA";

std::string read_or_none(const fs::path& file) {
    std::error_code ec;
    return fs::exists(file, ec) ? tk::read_file(file) : std::string("<none>");
}

}  // namespace

E2E CrossVolume__AProjectOnAnotherVolumeGetsCopiesThatFollowThePackage{"CrossVolume.AProjectOnAnotherVolumeGetsCopiesThatFollowThePackage", tag{"area:xvm"}, clause{"PLACE-CROSS-VOLUME"}, cap::xlings_bin, cap::other_volume, [] {
    // Windows: a file is placed as a hard link, which cannot cross volumes.
    // A POSIX symbolic link does, so elsewhere this layout needs nothing.
    if constexpr (!tk::is_windows) skip((std::ostringstream{} << "a symbolic link crosses volumes").str());
    auto home = hc::seeded("cross-volume", {{"probe", std::string(kRecipe)}});
    const char* other = std::getenv("XLINGS_TEST_OTHER_VOLUME");   // the capability says it is there
    expect(fatal(ne(other, nullptr)));
    const auto project = fs::path(other) / std::format("xtest-cross-volume-{}", home.root().filename().string());
    std::error_code ec;
    fs::remove_all(project, ec);
    tk::write_file(project / ".xlings.json", R"({"workspace": {}})");
    const auto in_project = [&](std::vector<std::string> args) {
        return home.xlings(tk::RunOptions{.argv = std::move(args), .cwd = project});
    };
    const auto subos = project / ".xlings" / "subos" / "_";
    const std::vector<fs::path> placed = {
        fs::path("usr/share/bash-completion/completions/probe"),
        fs::path("usr/share/powershell/completions/probe.ps1"),
    };

    // #755: this install stopped with "cannot create derived link".
    const auto install = in_project({"install", "probe@1.0.0", "-y", "--no-declare"});
    expect(fatal(eq(install.exit_code, 0))) << install.transcript();
    const auto record = hc::read_json(subos / ".placed-files.json");
    for (const auto& dst : placed) {
        expect(ne(read_or_none(subos / dst).find("v1.0.0"), std::string::npos)) << dst << install.transcript();
        expect(eq(fs::hard_link_count(subos / dst, ec), 1u)) << dst << ": a copy, not a link";
        expect(static_cast<bool>(record.value("copies", Json::object()).contains(dst.generic_string()))) << record.dump();
    }

    // `self doctor` takes a recorded copy for what xlings placed, not for drift.
    const auto doctor = in_project({"self", "doctor"});
    expect(!static_cast<bool>(hc::has(doctor.transcript(), "not the link xlings placed"))) << doctor.transcript();

    // Another version, then `use` both ways: the copies follow.
    const auto second = in_project({"install", "probe@2.0.0", "-y", "--no-declare"});
    expect(fatal(eq(second.exit_code, 0))) << second.transcript();
    for (const auto* version : {"2.0.0", "1.0.0"}) {
        const auto use = in_project({"use", "probe", version});
        expect(fatal(eq(use.exit_code, 0))) << use.transcript();
        for (const auto& dst : placed)
            expect(ne(read_or_none(subos / dst).find(std::string("v") + version), std::string::npos))
                << dst << " after use " << version << ": " << use.transcript();
    }

    // Removed: no file, no record of it.
    const auto remove = in_project({"remove", "probe", "--all", "-y"});
    expect(eq(remove.exit_code, 0)) << remove.transcript();
    for (const auto& dst : placed) expect(!static_cast<bool>(fs::exists(fs::symlink_status(subos / dst, ec)))) << dst;
    const auto left = fs::exists(subos / ".placed-files.json", ec) ? hc::read_json(subos / ".placed-files.json")
                                                                   : Json::object();
    expect(static_cast<bool>(left.value("copies", Json::object()).empty())) << left.dump();
    fs::remove_all(project, ec);
}};
