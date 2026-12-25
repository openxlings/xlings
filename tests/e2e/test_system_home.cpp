// Packages of another system (design 2026-12-25 §12.2). One home belongs to one system: `--system <os>-<arch>`
// acts on a home of its own beneath this one, which reads the downloads and indices of this one and takes every
// package fact -- `pkginfo.platform()`, `pkginfo.arch()`, the entry of a recipe -- from the system it states. A hook that
// would run a program of the package is refused; what is written states where the home lies in its system.
// The cases ask for Linux, so that they hold on a machine of any system.
import luban.testkit;
import luban.testkit.fixture;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.config;
import xlings.core.xim.extract;
import xlings.core.xim.logical_home;
import luban.platform.target;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xim = xlings::xim;

namespace {

bool host_is_x86_64() { return std::string_view(luban::platform::build_arch()) == "x86_64"; }
std::string own_arch() { return host_is_x86_64() ? "x86_64" : "aarch64"; }
std::string other_arch() { return host_is_x86_64() ? "aarch64" : "x86_64"; }
bool host_is_linux() { return luban::platform::build().os == std::string_view("linux"); }

// `<name>-1.0.0-<arch>.tar.gz` for both architectures and a recipe that lands the one asked for. Each holds a
// program `bin/<name>` that says its architecture, a library and a symbolic link to it.
void package_(const fs::path& index, const fs::path& served, const std::string& base, const std::string& name,
              std::string_view config) {
    std::map<std::string, std::string> entries;
    for (const std::string arch : {"x86_64", "aarch64"}) {
        const auto top = name + "-1.0.0";
        const std::vector<xim::TarEntry> tar{
            {.path = top, .mode = 0755, .directory = true},
            {.path = top + "/bin", .mode = 0755, .directory = true},
            {.path = top + "/bin/" + name, .content = "#!/bin/sh\necho " + name + " " + arch + "\n", .mode = 0755},
            {.path = top + "/lib", .mode = 0755, .directory = true},
            {.path = top + "/lib/lib" + name + ".so", .link = "lib" + name + ".so.1"},
            {.path = top + "/lib/lib" + name + ".so.1", .content = arch + "\n", .mode = 0644}};
        const auto file = served / std::format("{}-1.0.0-{}.tar.gz", name, arch);
        if (auto written = xim::write_tar_gz_entries(file, tar); !written) throw std::runtime_error(written.error());
        entries[arch] = std::format("{{ url = '{}/{}-1.0.0-{}.tar.gz', sha256 = '{}' }}", base, name, arch,
                                    luban::sha256::hex(tk::read_file(file)));
    }
    tk::write_file(index / "pkgs" / name.substr(0, 1) / (name + ".lua"), std::format(R"LUA(
package = {{
    spec = '3', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    xpm = {{ linux = {{ strip = 1, ['1.0.0'] = {{ x86_64 = {1}, aarch64 = {2} }} }} }},
}}
import('xim.libxpkg.path')
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
import('xim.libxpkg.fs')
import('xim.libxpkg.system')
function config()
    {3}
    xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
    return true
end
)LUA", name, entries["x86_64"], entries["aarch64"], config));
}

struct Fixture {
    tk::Home home;
    tk::fixture::Server server;

    tk::RunResult operator()(std::vector<std::string> args, const fs::path& xlingsHome = {}) const {
        std::map<std::string, std::string> extra;
        if (!xlingsHome.empty()) extra["XLINGS_HOME"] = xlingsHome.string();
        return home.xlings(std::move(args), std::move(extra));
    }
    fs::path of(const std::string& system) const { return home.dir() / "systems" / system; }
};

// A home with an index of `probe`, which writes what its hook was told, and `selfrun`, whose hook runs itself.
std::unique_ptr<Fixture> fixture_(std::string_view name) {
    auto home = tk::Home::isolated(std::string(name));
    const auto index = home.root() / "index", served = home.root() / "served";
    fs::create_directories(served);
    auto server = tk::fixture::Server::start(served);
    expect(fatal(static_cast<bool>(server))) << (server ? std::string() : server.error());
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    package_(index, served, server->url(), "probe",
             "fs.write(path.join(pkginfo.install_dir(), 'facts'), pkginfo.platform() .. ' ' .. pkginfo.arch() .. '\\n')\n"
             "    fs.write(path.join(pkginfo.install_dir(), 'where.sh'), 'ROOT=' .. pkginfo.install_dir() .. '\\n')");
    package_(index, served, server->url(), "selfrun",
             "system.exec({ path.join(pkginfo.install_dir(), 'bin', 'selfrun'), '--check' })");
    package_(index, served, server->url(), "xlings", "");
    const nlohmann::json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", index.generic_string()}}},
        {"index_repos", nlohmann::json::array({{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
                                                {"url", index.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return std::make_unique<Fixture>(Fixture{std::move(home), std::move(*server)});
}

std::string payload_(const fs::path& home, std::string_view name, std::string_view file) {
    return tk::read_file(home / "data" / "xpkgs" / std::format("xim-x-{}", name) / "1.0.0" / file);
}

}  // namespace

E2E SystemHome__AnotherSystemHasAHomeOfItsOwnBeneathThisOne{"SystemHome.AnotherSystemHasAHomeOfItsOwnBeneathThisOne", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-home");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch(), own = "linux-" + own_arch();
    const auto installed = xlings({"--system", other, "install", "probe", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto home = xlings.of(other);
    expect(eq(payload_(home, "probe", "facts"), "linux " + other_arch() + "\n")) << installed.transcript();
    expect(eq(payload_(home, "probe", "lib/libprobe.so.1"), other_arch() + "\n"));
    const auto link = home / "data" / "xpkgs" / "xim-x-probe" / "1.0.0" / "lib" / "libprobe.so";
    expect(fs::is_symlink(fs::symlink_status(link))) << "the package's link is a link";
    const auto state = nlohmann::json::parse(tk::read_file(home / ".xlings.json"));
    expect(eq(state.value("system", std::string()), other));
    // The download is this home's, which the other shares; nothing of the package is registered here.
    bool shared = false;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(xlings.home.dir() / "data" / "runtimedir", ec), end; !ec && it != end; it.increment(ec))
        shared = shared || it->path().filename().string().starts_with("probe-1.0.0-" + other_arch());
    expect(shared) << "the archive is in the shared downloads";
    expect(!fs::exists(home / "data" / "runtimedir" / ("probe-1.0.0-" + other_arch() + ".tar.gz")));
    expect(!fs::exists(xlings.home.dir() / "data" / "xpkgs" / "xim-x-probe"));
    expect(!xlings({"--agent", "list"}).out.contains("probe"));
    // No program of this machine is placed in it.
    expect(!fs::exists(fs::symlink_status(home / "bin" / "xlings"))) << "this machine's xlings does not run there";

    // That system's own xlings, installed in it, is the entry its programs start through.
    if (!tk::is_windows) {
        const auto entry = xlings({"--system", other, "install", "xlings", "-y"});
        expect(eq(entry.exit_code, 0)) << entry.transcript();
        expect(fs::exists(home / "bin" / "xlings")
               && tk::read_file(home / "bin" / "xlings") == "#!/bin/sh\necho xlings " + other_arch() + "\n")
            << entry.transcript();
    }

    // The home states its system: named by XLINGS_HOME it is the same, and it is no other system's.
    const auto named = xlings({"--agent", "list"}, home);
    expect(eq(named.exit_code, 0)) << named.transcript();
    expect(named.out.contains("probe@1.0.0")) << named.transcript();
    const auto wrong = xlings({"--system", own, "list"}, home);
    expect(eq(wrong.exit_code, 1)) << wrong.transcript();
    expect(wrong.transcript().contains("a home belongs to one system")) << wrong.transcript();

    // A system of this machine's architecture is another home too, with that architecture's files.
    const auto native = xlings({"--system", own, "install", "probe", "-y"});
    expect(eq(native.exit_code, 0)) << native.transcript();
    expect(eq(payload_(xlings.of(own), "probe", "facts"), "linux " + own_arch() + "\n")) << native.transcript();
}};

E2E SystemHome__AHookThatWouldRunAProgramOfThePackageIsRefused{"SystemHome.AHookThatWouldRunAProgramOfThePackageIsRefused", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-hooks");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch(), own = "linux-" + own_arch();
    const auto refused = xlings({"--system", other, "install", "selfrun", "-y"});
    const auto said = refused.transcript();
    expect(ne(refused.exit_code, 0)) << said;
    expect(said.contains("selfrun")) << said;
    expect(said.contains("--check")) << "the command is named\n" << said;
    expect(said.contains("is a program of a package for " + other)) << said;
    // Where the home's system is this machine's, the hook runs as it always does.
    const auto here = xlings({"--system", own, "install", "selfrun", "-y"});
    if (host_is_linux()) expect(eq(here.exit_code, 0)) << here.transcript();
    else expect(here.transcript().contains("is a program of a package for " + own)) << here.transcript();
}};

E2E SystemHome__WhatIsWrittenStatesWhereTheHomeLiesInItsSystem{"SystemHome.WhatIsWrittenStatesWhereTheHomeLiesInItsSystem", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-place");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto installed = xlings({"--system", other, "--at", "/opt/target-home", "install", "probe", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto where = payload_(xlings.of(other), "probe", "where.sh");
    expect(eq(where, std::string("ROOT=/opt/target-home/data/xpkgs/xim-x-probe/1.0.0\n"))) << where;
    const auto moved = xlings({"--system", other, "--at", "/opt/elsewhere", "list"});
    expect(eq(moved.exit_code, 1)) << moved.transcript();
    expect(moved.transcript().contains("was stated when the home was made")) << moved.transcript();
    const auto alone = xlings({"--at", "/opt/target-home", "list"});
    expect(eq(alone.exit_code, 2)) << alone.transcript();
}};

E2E SystemHome__APathIsRestatedOnlyWhereItIsTheHomes{"SystemHome.APathIsRestatedOnlyWhereItIsTheHomes", tag{"area:xim"}, [] {
    expect(eq(xim::as_logical("/h/a/data:/h/ab:/h/a.", "/h/a", "/xlings"), std::string("/xlings/data:/h/ab:/h/a.")));
    expect(eq(xim::as_logical("rpath=/h/a/lib", "/h/a", "/h/a"), std::string("rpath=/h/a/lib")));
}};
