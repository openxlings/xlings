// One scope for the whole of `install -g`, and one payload for every scope that uses it (design 2026-12-27, D232 to
// D235; #813). The payload is the home's and the registration a scope's, so what a project installed is complete for
// the next scope that asks for it; a hook that does run again runs with the payload there was set aside; and what a
// hook starts acts in the scope of the command.
import luban.testkit;
import luban.testkit.fixture;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.config;
import xlings.core.xim.extract;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xim = xlings::xim;
using Json = nlohmann::json;

namespace {

struct Fixture {
    tk::Home            home;
    fs::path            index, served;
    tk::fixture::Server server;

    fs::path payload(std::string_view name, std::string_view version) const {
        return home.dir() / "data" / "xpkgs" / std::format("fixture-x-{}", name) / version;
    }
    fs::path project(std::string_view name, std::string_view declaration) const {
        const auto dir = home.root() / name;
        tk::write_file(dir / "xlings.toml", std::string(declaration));
        return dir;
    }
    tk::RunResult in(const fs::path& dir, std::vector<std::string> args, std::map<std::string, std::string> env = {}) const {
        return home.xlings(tk::RunOptions{.argv = std::move(args), .env = std::move(env), .cwd = dir});
    }
    // A program of the home by its shim, as a shell in `dir` starts it.
    std::string runs(std::string_view name, const fs::path& dir) const {
        const auto ran = tk::run(tk::RunOptions{.argv = {shim(name).string()}, .env = home.env(), .cwd = dir});
        return ran.exit_code == 0 ? ran.out : ran.transcript();
    }
    fs::path shim(std::string_view name) const {
        return home.dir() / "subos" / "default" / "bin" / (std::string(name) + (tk::is_windows ? ".exe" : ""));
    }
    // The version the shell's scope serves of a program; empty: it has none.
    std::string shell_has(std::string_view name) const {
        const auto state = Json::parse(tk::read_file(home.dir() / "subos" / "default" / ".xlings.json"), nullptr, false);
        const auto active = state["workspace"].value(std::string(name), Json::object()).value("active", std::string{});
        return active.substr(active.find(':') + 1);
    }
};

constexpr std::string_view kMoveIn = R"LUA(
    os.tryrm(pkginfo.install_dir())
    os.mv(package.name .. '-' .. pkginfo.version(), pkginfo.install_dir())
    return true
)LUA";

// <name>-<version>.tar.gz of one directory, whose program prints its name and version.
std::string archive_(const Fixture& f, std::string_view name, std::string_view version) {
    const auto top = std::format("{}-{}", name, version);
    const std::vector<xim::TarEntry> entries{
        {.path = top, .mode = 0755, .directory = true},
        {.path = top + "/bin", .mode = 0755, .directory = true},
        {.path = top + "/bin/" + std::string(name), .content = std::format("#!/bin/sh\necho {} {}\n", name, version), .mode = 0755}};
    const auto file = f.served / (top + ".tar.gz");
    if (auto written = xim::write_tar_gz_entries(file, entries); !written) throw std::runtime_error(written.error());
    return luban::sha256::hex(tk::read_file(file));
}

// A recipe in the form most of the index has: its hook empties its directory, then moves the extracted one there.
void recipe_(const Fixture& f, std::string_view name, const std::vector<std::string>& versions, std::string_view install = kMoveIn) {
    std::string entries;
    for (const auto& v : versions)
        entries += std::format("['{0}'] = {{ url = '{1}/{2}-{0}.tar.gz', sha256 = '{3}' }}, ", v, f.server.url(), name, archive_(f, name, v));
    tk::write_file(f.index / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name), std::format(R"LUA(
package = {{ spec = '1', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }}, programs = {{ '{0}' }},
    xpm = {{ linux = {{ {1} }}, macosx = {{ {1} }}, windows = {{ {1} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install(){2}end
function config()
    xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
    return true
end
)LUA", name, entries, install));
}

std::unique_ptr<Fixture> fixture_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto root = home.root() / "fixture";
    fs::create_directories(root / "served");
    auto server = tk::fixture::Server::start(root / "served");
    if (!server) throw std::runtime_error(server.error());
    auto f = std::make_unique<Fixture>(Fixture{std::move(home), root / "index", root / "served", std::move(*server)});
    const auto primary = root / "primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    tk::write_file(f->index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    recipe_(*f, "tool", {"1.0.0", "2.0.0"});
    recipe_(*f, "helper", {"1.0.0", "2.0.0"});
    // Its hook runs a program of the home by name, and keeps what that program said.
    recipe_(*f, "uses", {"1.0.0"}, R"LUA(
    os.tryrm(pkginfo.install_dir())
    os.mv(package.name .. '-' .. pkginfo.version(), pkginfo.install_dir())
    os.exec('helper > "' .. path.join(pkginfo.install_dir(), 'helper.txt') .. '"')
    return true
)LUA");
    const Json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", Json::array({
            {{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}},
            {{"name", "fixture"}, {"url", f->index.generic_string()}, {"source", "git"}}})}};
    tk::write_file(f->home.dir() / ".xlings.json", config.dump());
    fs::create_directories(f->home.dir() / "bin");
    tk::place_entry(f->home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(fatal(eq(f->home.xlings({"self", "init"}).exit_code, 0)));
    return f;
}

constexpr std::string_view kTool1 = "[dependencies]\n\"fixture:tool\" = \"1.0.0\"\n";

void ok_(const tk::RunResult& run) { expect(fatal(eq(run.exit_code, 0))) << run.transcript(); }

bool says_(const tk::RunResult& run, std::string_view text) { return run.transcript().find(text) != std::string::npos; }

// A file of the test's in the payload: it is there for as long as the payload is not made again.
void mark_(const fs::path& payload) { tk::write_file(payload / "kept", "the same payload"); }

}  // namespace

// #813: the project's install registered the package in the project, and `-g` read that as an install that had not
// finished: it ran the hook with nothing downloaded, and the payload both scopes use was emptied.
E2E InstallScope__AGlobalInstallAfterAProjectsUsesThePayloadThereIs{"InstallScope.AGlobalInstallAfterAProjectsUsesThePayloadThereIs", tag{"area:xim"}, clause{"SCOPE-PAYLOAD-SHARED"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-project-global");
    const auto project = f->project("project", kTool1);
    ok_(f->in(project, {"install", "-y"}));
    mark_(f->payload("tool", "1.0.0"));

    const auto global = f->in(project, {"install", "-g", "fixture:tool@1.0.0", "-y"});
    ok_(global);
    expect(!says_(global, "incomplete")) << global.transcript();
    expect(static_cast<bool>(fs::exists(f->payload("tool", "1.0.0") / "kept"))) << "the payload was made again\n" << global.transcript();
    expect(static_cast<bool>(fs::exists(f->payload("tool", "1.0.0") / "bin" / "tool"))) << global.transcript();
    expect(eq(f->shell_has("tool"), "1.0.0")) << global.transcript();
    expect(static_cast<bool>(fs::exists(f->shim("tool")))) << global.transcript();
    if constexpr (!tk::is_windows) {   // the program is a shell script
        expect(eq(f->runs("tool", f->home.root()), "tool 1.0.0\n"));
        expect(eq(f->runs("tool", project), "tool 1.0.0\n"));
    }
}};

// Each scope that asks for a package configures it for itself and leaves the files the others run.
E2E InstallScope__TwoProjectsAndTheShellShareOnePayload{"InstallScope.TwoProjectsAndTheShellShareOnePayload", tag{"area:xim"}, clause{"SCOPE-PAYLOAD-SHARED"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-two-projects");
    const auto first = f->project("first", kTool1), second = f->project("second", kTool1);
    ok_(f->in(first, {"install", "-y"}));
    mark_(f->payload("tool", "1.0.0"));
    for (const auto& install : {f->in(second, {"install", "-y"}), f->in(f->home.root(), {"install", "fixture:tool@1.0.0", "-y"})}) {
        ok_(install);
        expect(!says_(install, "incomplete")) << install.transcript();
        expect(static_cast<bool>(fs::exists(f->payload("tool", "1.0.0") / "kept"))) << "the payload was made again\n" << install.transcript();
    }
    if constexpr (!tk::is_windows)
        for (const auto& dir : {first, second, f->home.root()}) expect(eq(f->runs("tool", dir), "tool 1.0.0\n")) << dir;
}};

// The payload goes with its last user, and what the home registers of it goes with the payload.
E2E InstallScope__TheHomeForgetsAPayloadAProjectRemovedLast{"InstallScope.TheHomeForgetsAPayloadAProjectRemovedLast", tag{"area:xim"}, clause{"SCOPE-PAYLOAD-SHARED"}, cap::xlings_bin, [] {
    const auto f = fixture_("install-scope-last");
    const auto registers = [&] { return tk::read_file(f->home.dir() / ".xlings.json").contains("fixture-x-tool"); };
    auto ran = f->in(f->home.root(), {"install", "tool@1.0.0", "-g", "-y"});
    expect(fatal(eq(ran.exit_code, 0))) << ran.transcript();
    const auto project = f->project("p", "[dependencies]\n\"fixture:tool\" = \"1.0.0\"\n");
    ran = f->in(project, {"install", "-y"});
    expect(fatal(eq(ran.exit_code, 0))) << ran.transcript();
    expect(registers());
    ran = f->in(f->home.root(), {"remove", "tool", "-y"});
    expect(fatal(eq(ran.exit_code, 0))) << ran.transcript();
    expect(fs::exists(f->payload("tool", "1.0.0"))) << "the project still uses it";
    ran = f->in(project, {"remove", "tool", "-y"});
    expect(fatal(eq(ran.exit_code, 0))) << ran.transcript();
    expect(!fs::exists(f->payload("tool", "1.0.0")));
    expect(!registers()) << "the home names a payload that is gone";
    ran = f->in(f->home.root(), {"self", "doctor"});
    expect(!static_cast<bool>(ran.transcript().contains("broken payload"))) << ran.transcript();
}};

// A command the shell had first is registered by the home, and the project that uses it too has it still when the
// shell removes its own: the project's commands are found in the home's records as in the project's.
E2E InstallScope__AProjectKeepsACommandTheShellHadFirst{"InstallScope.AProjectKeepsACommandTheShellHadFirst", tag{"area:xim"}, clause{"SCOPE-PAYLOAD-SHARED"}, cap::xlings_bin, [] {
    const auto f = fixture_("install-scope-first");
    ok_(f->in(f->home.root(), {"install", "tool@1.0.0", "-g", "-y"}));
    const auto project = f->project("p", kTool1);
    ok_(f->in(project, {"install", "-y"}));
    const auto there = [&] { return static_cast<bool>(fs::exists(fs::symlink_status(f->shim("tool")))); };
    expect(fatal(there()));
    ok_(f->in(f->home.root(), {"remove", "tool", "-y"}));
    expect(there()) << "the project's command is gone with the shell's";
    if constexpr (!tk::is_windows)   // the program is a shell script
        expect(eq(f->runs("tool", project), "tool 1.0.0\n"));
    ok_(f->in(project, {"remove", "tool", "-y"}));
    expect(!there());
}};

// The version of a name without one is the scope's: with -g the shell's, as the same command outside the project.
E2E InstallScope__AGlobalInstallTakesTheShellsVersionAndNotTheProjects{"InstallScope.AGlobalInstallTakesTheShellsVersionAndNotTheProjects", tag{"area:xim"}, clause{"SCOPE-GLOBAL-WHOLE"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-global-version");
    const auto project = f->project("project", kTool1);
    ok_(f->in(project, {"install", "-y"}));
    // The shell has none: the newest of the index.
    ok_(f->in(project, {"install", "-g", "fixture:tool", "-y"}));
    expect(eq(f->shell_has("tool"), "2.0.0"));
    // The project goes on with its own, and its state holds nothing of the other version.
    const auto state = tk::read_file(project / ".xlings" / ".xlings.json");
    expect(eq(state.find("2.0.0"), std::string::npos)) << state;
    // The shell has one: that one, and nothing is installed.
    const auto again = f->in(project, {"install", "-g", "fixture:tool", "-y"});
    ok_(again);
    expect(says_(again, "2.0.0") && !says_(again, "1.0.0")) << again.transcript();
}};

// A payload whose install did not finish is installed again, over what is there; when that fails, what was there comes
// back, and the error says so.
E2E InstallScope__AHookThatFailsAgainLeavesThePayloadThereWas{"InstallScope.AHookThatFailsAgainLeavesThePayloadThereWas", tag{"area:xim"}, clause{"PAYLOAD-RERUN-ASIDE"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-rerun-fails");
    ok_(f->home.xlings({"install", "fixture:tool@1.0.0", "-y"}));
    const auto payload = f->payload("tool", "1.0.0");
    mark_(payload);
    tk::write_file(payload / ".xpkg-install.json", "{\n  \"os\": \"any\",\n  \"version\": \"1.0.0\",\n  \"incomplete\": true,\n  \"reason\": \"stopped\"\n}\n");
    recipe_(*f, "tool", {"1.0.0"}, "\n    os.tryrm(pkginfo.install_dir())\n    raise('the hook stops here')\n");
    const auto failed = f->home.xlings({"install", "fixture:tool@1.0.0", "-y"});
    expect(ne(failed.exit_code, 0)) << failed.transcript();
    expect(says_(failed, "the hook stops here")) << failed.transcript();
    expect(static_cast<bool>(fs::exists(payload / "kept"))) << "the payload there was is gone\n" << failed.transcript();
    expect(static_cast<bool>(fs::exists(payload / "bin" / "tool"))) << failed.transcript();
    // And once the hook works, the package is made again.
    recipe_(*f, "tool", {"1.0.0"});
    ok_(f->home.xlings({"install", "fixture:tool@1.0.0", "-y"}));
    expect(!static_cast<bool>(fs::exists(payload / "kept")));
    expect(static_cast<bool>(fs::exists(payload / "bin" / "tool")));
}};

// A project whose state cannot be read may be the one that has it: that is not evidence of an install that failed.
E2E InstallScope__AProjectThatCannotBeReadIsNotEvidence{"InstallScope.AProjectThatCannotBeReadIsNotEvidence", tag{"area:xim"}, clause{"SCOPE-PAYLOAD-SHARED"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-unreadable");
    const auto project = f->project("project", kTool1);
    ok_(f->in(project, {"install", "-y"}));
    mark_(f->payload("tool", "1.0.0"));
    tk::write_file(project / ".xlings" / ".xlings.json", "{ not json");
    const auto global = f->in(f->home.root(), {"install", "fixture:tool@1.0.0", "-y"});
    ok_(global);
    expect(static_cast<bool>(fs::exists(f->payload("tool", "1.0.0") / "kept"))) << global.transcript();
}};

// What a hook starts by name is the shell's under -g: with the project's declaration unusable -- where the error names
// this very command -- and with a project that has another version of the program.
E2E InstallScope__AGlobalInstallsHookRunsTheShellsPrograms{"InstallScope.AGlobalInstallsHookRunsTheShellsPrograms", tag{"area:xim"}, clause{"SCOPE-GLOBAL-WHOLE"}, cap::xlings_bin, [] {
    if constexpr (tk::is_windows) skip("the fixture's program is a shell script");
    const auto f = fixture_("scope-hook-programs");
    ok_(f->home.xlings({"install", "fixture:helper@1.0.0", "-y"}));
    auto path = f->home.env()["PATH"];
    const std::map<std::string, std::string> shell{{"PATH", f->shim("helper").parent_path().string() + (path.empty() ? "/usr/bin:/bin" : path.insert(0, ":"))}};
    const auto said = [&] { return tk::read_file(f->payload("uses", "1.0.0") / "helper.txt"); };

    const auto broken = f->project("broken", "[dependencies\n");
    const auto there = f->in(broken, {"install", "-g", "fixture:uses", "-y"}, shell);
    ok_(there);
    expect(eq(said(), "helper 1.0.0\n")) << there.transcript();
    ok_(f->home.xlings({"remove", "fixture:uses", "-y"}));

    const auto other = f->project("other", "[dependencies]\n\"fixture:helper\" = \"2.0.0\"\n");
    ok_(f->in(other, {"install", "-y"}));
    expect(eq(f->runs("helper", other), "helper 2.0.0\n"));
    const auto beside = f->in(other, {"install", "-g", "fixture:uses", "-y"}, shell);
    ok_(beside);
    expect(eq(said(), "helper 1.0.0\n")) << beside.transcript();
}};

// Unchanged: a package only the project's index has is installed in the project, and -g is said not to apply.
E2E InstallScope__APackageOfTheProjectsIndexStaysInTheProject{"InstallScope.APackageOfTheProjectsIndexStaysInTheProject", tag{"area:xim"}, clause{"SCOPE-GLOBAL-WHOLE"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-project-index");
    const auto own = f->home.root() / "own-index";
    tk::write_file(own / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(own / "pkgs" / "t");
    recipe_(*f, "local", {"1.0.0"});
    fs::create_directories(own / "pkgs" / "l");
    fs::rename(f->index / "pkgs" / "l" / "local.lua", own / "pkgs" / "l" / "local.lua");
    const auto project = f->home.root() / "project";
    tk::write_file(project / ".xlings.json", Json{{"workspace", Json::object()},
        {"index_repos", Json::array({{{"name", "own"}, {"url", own.generic_string()}, {"source", "git"}}})}}.dump());
    const auto installed = f->in(project, {"install", "-g", "own:local", "-y"});
    ok_(installed);
    expect(says_(installed, "only exists in project-local index")) << installed.transcript();
    expect(static_cast<bool>(tk::read_file(project / ".xlings" / ".xlings.json").find("\"local\"") != std::string::npos)) << installed.transcript();
    expect(eq(f->shell_has("local"), ""));
}};

// A package that downloads nothing has nothing to be without: its hook runs again as before.
E2E InstallScope__AHookWithoutADownloadRunsAgain{"InstallScope.AHookWithoutADownloadRunsAgain", tag{"area:xim"}, clause{"PAYLOAD-RERUN-ASIDE"}, cap::xlings_bin, [] {
    const auto f = fixture_("scope-rerun-made");
    tk::write_file(f->index / "pkgs" / "m" / "made.lua", R"LUA(
package = { spec = '1', name = 'made', type = 'package', archs = { 'x86_64', 'aarch64' },
    xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
    io.writefile(path.join(pkginfo.install_dir(), 'bin', 'made'), '#!/bin/sh\necho made\n')
    return true
end
function config()
    xvm.add('made', { bindir = path.join(pkginfo.install_dir(), 'bin') })
    return true
end
)LUA");
    ok_(f->home.xlings({"install", "fixture:made", "-y"}));
    const auto payload = f->payload("made", "1.0.0");
    tk::write_file(payload / ".xpkg-install.json", "{\n  \"os\": \"any\",\n  \"version\": \"1.0.0\",\n  \"incomplete\": true,\n  \"reason\": \"stopped\"\n}\n");
    ok_(f->home.xlings({"install", "fixture:made", "-y"}));
    expect(static_cast<bool>(fs::exists(payload / "bin" / "made")));
    const auto record = tk::read_file(payload / ".xpkg-install.json");
    expect(eq(record.find("incomplete"), std::string::npos)) << record;
}};
