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
import luban.okelf;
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

// Whether this user may make a symbolic link here (on Windows, a right of its own).
bool may_link_(const fs::path& dir) {
    std::error_code ec;
    fs::create_symlink("nothing", dir / "may-link", ec);
    if (ec) return false;
    fs::remove(dir / "may-link", ec);
    return true;
}

// What a package of the fixture has beyond its program and library.
struct Extra {
    bool linked{false};                       // a symbolic link to the library
    std::string dep;                          // a run-time dependency
    std::vector<xim::TarEntry> entries;       // paths relative to the package's directory
    bool windows{false};                      // also a table for Windows, x86_64
};

// `<name>-1.0.0-<arch>.tar.gz` for both architectures and a recipe that lands the one asked for. Each holds a
// program `bin/<name>` that says its architecture, a library and what `extra` adds.
void package_(const fs::path& index, const fs::path& served, const std::string& base, const std::string& name,
              std::string_view config, const Extra& extra = {}) {
    std::map<std::string, std::string> entries;
    for (const std::string arch : {"x86_64", "aarch64"}) {
        const auto top = name + "-1.0.0";
        std::vector<xim::TarEntry> tar{
            {.path = top, .mode = 0755, .directory = true},
            {.path = top + "/bin", .mode = 0755, .directory = true},
            {.path = top + "/bin/" + name, .content = "#!/bin/sh\necho " + name + " " + arch + "\n", .mode = 0755},
            {.path = top + "/lib", .mode = 0755, .directory = true},
            {.path = top + "/lib/lib" + name + ".so.1", .content = arch + "\n", .mode = 0644}};
        if (extra.linked) tar.push_back({.path = top + "/lib/lib" + name + ".so", .link = "lib" + name + ".so.1"});
        for (auto entry : extra.entries) {
            entry.path = top + "/" + entry.path;
            tar.push_back(std::move(entry));
        }
        const auto file = served / std::format("{}-1.0.0-{}.tar.gz", name, arch);
        if (auto written = xim::write_tar_gz_entries(file, tar); !written) throw std::runtime_error(written.error());
        entries[arch] = std::format("{{ url = '{}/{}-1.0.0-{}.tar.gz', sha256 = '{}' }}", base, name, arch,
                                    luban::sha256::hex(tk::read_file(file)));
    }
    std::string windows;
    if (extra.windows) {
        const auto top = name + "-1.0.0";
        const std::vector<xim::TarEntry> tar{
            {.path = top, .mode = 0755, .directory = true},
            {.path = top + "/bin", .mode = 0755, .directory = true},
            {.path = top + "/bin/" + name + ".exe", .content = "MZ " + name + " for windows\n", .mode = 0755}};
        const auto file = served / std::format("{}-1.0.0-windows.tar.gz", name);
        if (auto written = xim::write_tar_gz_entries(file, tar); !written) throw std::runtime_error(written.error());
        windows = std::format("windows = {{ strip = 1, ['1.0.0'] = {{ x86_64 = {{ url = '{}/{}-1.0.0-windows.tar.gz', sha256 = '{}' }} }} }},",
                              base, name, luban::sha256::hex(tk::read_file(file)));
    }
    tk::write_file(index / "pkgs" / name.substr(0, 1) / (name + ".lua"), std::format(R"LUA(
package = {{
    spec = '3', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    xpm = {{ linux = {{ strip = 1, {4}['1.0.0'] = {{ x86_64 = {1}, aarch64 = {2} }} }}, {5} }},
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
)LUA", name, entries["x86_64"], entries["aarch64"], config,
                                       extra.dep.empty() ? std::string() : std::format("deps = {{ '{}' }}, ", extra.dep),
                                       windows));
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

// A home with an index of `probe`, which has a link and writes what its hook was told; `plain`, the same without
// the link; `middle`, which needs `plain`, and `top`, which needs `middle`; `selfrun`, whose hook runs itself;
// and `xlings`.
std::unique_ptr<Fixture> fixture_(std::string_view name) {
    auto home = tk::Home::isolated(std::string(name));
    const auto index = home.root() / "index", served = home.root() / "served";
    fs::create_directories(served);
    auto server = tk::fixture::Server::start(served);
    expect(fatal(static_cast<bool>(server))) << (server ? std::string() : server.error());
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    const std::string_view told =
        "fs.write(path.join(pkginfo.install_dir(), 'facts'), pkginfo.platform() .. ' ' .. pkginfo.arch() .. '\\n')\n"
        "    fs.write(path.join(pkginfo.install_dir(), 'where.sh'), 'ROOT=' .. pkginfo.install_dir() .. '\\n')";
    package_(index, served, server->url(), "probe", told, {.linked = true});
    package_(index, served, server->url(), "plain", told, {.windows = true});
    package_(index, served, server->url(), "middle", told, {.dep = "xim:plain"});
    package_(index, served, server->url(), "top", told, {.dep = "xim:middle"});
    package_(index, served, server->url(), "selfrun",
             "system.exec({ path.join(pkginfo.install_dir(), 'bin', 'selfrun'), '--check' })");
    package_(index, served, server->url(), "xlings", "", {.windows = true});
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
    if (!may_link_(xlings.home.root())) skip("no right to make symbolic links, which the package has one of");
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

    // That system's own xlings, installed in it, is the entry its programs start through: under that system's
    // names and links, whatever this machine's are.
    const auto entry = xlings({"--system", other, "install", "xlings", "-y"});
    expect(eq(entry.exit_code, 0)) << entry.transcript();
    expect(fs::exists(home / "bin" / "xlings")
           && tk::read_file(home / "bin" / "xlings") == "#!/bin/sh\necho xlings " + other_arch() + "\n")
        << entry.transcript();
    expect(!fs::exists(fs::symlink_status(home / "bin" / "xlings.exe")));
    expect(fs::is_symlink(fs::symlink_status(home / "subos" / "default" / "bin" / "probe"))) << entry.transcript();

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

// A home of Windows has Windows' files: its programs' names end in `.exe`, and no name of them is a symbolic link.
E2E SystemHome__AHomeOfWindowsHasTheFilesOfWindows{"SystemHome.AHomeOfWindowsHasTheFilesOfWindows", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-windows");
    const auto& xlings = *at;
    const auto entry = xlings({"--system", "windows-x86_64", "install", "xlings", "-y"});
    expect(fatal(eq(entry.exit_code, 0))) << entry.transcript();
    const auto installed = xlings({"--system", "windows-x86_64", "install", "plain", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto home = xlings.of("windows-x86_64");
    expect(fs::exists(home / "bin" / "xlings.exe")) << installed.transcript();
    // On another machine it is that package's; on this one a home has this xlings, whatever package it installs.
    if (!tk::is_windows) expect(eq(tk::read_file(home / "bin" / "xlings.exe"), std::string("MZ xlings for windows\n"))) << installed.transcript();
    expect(!fs::exists(fs::symlink_status(home / "bin" / "xlings")));
    const auto shim = fs::symlink_status(home / "subos" / "default" / "bin" / "plain.exe");
    expect(fs::is_regular_file(shim)) << installed.transcript();
    expect(!fs::exists(fs::symlink_status(home / "subos" / "default" / "bin" / "plain")));
}};

// The same facts where no link can be made: nothing of this package needs the right.
E2E SystemHome__APackageWithoutALinkIsTakenByAUserWhoMayNotMakeOne{"SystemHome.APackageWithoutALinkIsTakenByAUserWhoMayNotMakeOne", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-plain");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto installed = xlings({"--system", other, "install", "plain", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(payload_(xlings.of(other), "plain", "facts"), "linux " + other_arch() + "\n")) << installed.transcript();
    expect(eq(payload_(xlings.of(other), "plain", "lib/libplain.so.1"), other_arch() + "\n"));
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

// The same holds for a home of this system that is made here to lie elsewhere: what a hook ran there would name
// this machine's paths, and the restated files name that system's.
E2E SystemHome__NothingOfAHomeMadeForAnotherPlaceIsRun{"SystemHome.NothingOfAHomeMadeForAnotherPlaceIsRun", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-elsewhere");
    const auto& xlings = *at;
    const auto own = "linux-" + own_arch();
    const auto refused = xlings({"--system", own, "--at", "/opt/target-home", "install", "selfrun", "-y"});
    const auto said = refused.transcript();
    expect(ne(refused.exit_code, 0)) << said;
    expect(said.contains("--check")) << said;
    const std::string_view why = host_is_linux() ? "lies at /opt/target-home in its system" : "is a program of a package for ";
    expect(said.contains(why)) << said;
}};

E2E SystemHome__WhatIsWrittenStatesWhereTheHomeLiesInItsSystem{"SystemHome.WhatIsWrittenStatesWhereTheHomeLiesInItsSystem", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-place");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto installed = xlings({"--system", other, "--at", "/opt/target-home", "install", "plain", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto where = payload_(xlings.of(other), "plain", "where.sh");
    expect(eq(where, std::string("ROOT=/opt/target-home/data/xpkgs/xim-x-plain/1.0.0\n"))) << where;
    const auto moved = xlings({"--system", other, "--at", "/opt/elsewhere", "list"});
    expect(eq(moved.exit_code, 1)) << moved.transcript();
    expect(moved.transcript().contains("was stated when the home was made")) << moved.transcript();
    const auto alone = xlings({"--at", "/opt/target-home", "list"});
    expect(eq(alone.exit_code, 2)) << alone.transcript();
}};

// The files of a home, but its records of this machine's work, that name `needle`.
std::vector<std::string> naming_(const fs::path& home, std::string_view needle) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(home, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path() == home / "logs" || it->path() == home / "run") {
            it.disable_recursion_pending();
            continue;
        }
        std::error_code fec;
        if (it->is_symlink(fec)) {
            if (fs::read_symlink(it->path(), fec).generic_string().contains(needle)) out.push_back(it->path().generic_string());
        } else if (it->is_regular_file(fec) && tk::read_file(it->path()).contains(needle)) {
            out.push_back(it->path().generic_string());
        }
    }
    return out;
}

E2E SystemHome__AHomeMadeForAnotherPlaceStaysSoThroughLaterCommands{"SystemHome.AHomeMadeForAnotherPlaceStaysSoThroughLaterCommands", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-later");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto home = xlings.of(other);
    const auto none = [&](std::string_view after) {
        const auto named = naming_(home, home.generic_string());
        std::string listed;
        for (const auto& file : named) listed += "\n  " + file;
        expect(named.empty()) << "after " << after << ", these name where the home was made:" << listed;
    };
    const auto first = xlings({"--system", other, "--at", "/opt/target-home", "install", "middle", "-y"});
    expect(fatal(eq(first.exit_code, 0))) << first.transcript();
    none("install middle");
    // The record of `middle` names `plain` as that system has it; a later install reads it back.
    expect(payload_(home, "middle", ".xlings-resolution.json").contains("/opt/target-home/data/xpkgs/xim-x-plain/1.0.0"))
        << payload_(home, "middle", ".xlings-resolution.json");
    const auto second = xlings({"--system", other, "install", "top", "-y"});
    expect(fatal(eq(second.exit_code, 0))) << second.transcript();
    expect(!second.transcript().contains("reinstall")) << second.transcript();
    none("install top");
    const auto used = xlings({"--system", other, "use", "middle", "1.0.0"});
    expect(eq(used.exit_code, 0)) << used.transcript();
    none("use");
    const auto removed = xlings({"--system", other, "remove", "top", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(!fs::exists(home / "data" / "xpkgs" / "xim-x-top" / "1.0.0"));
    none("remove top");
    // What it reports is what that system makes when the home arrives (`self doctor --fix`): the manifest of
    // its SubOS and its shims. No payload, record or link is found wanting.
    const auto doctor = xlings({"--system", other, "--agent", "self", "doctor"});
    std::istringstream found(doctor.out);
    for (std::string line; std::getline(found, line);)
        if (line.contains("✗"))
            expect(line.contains("subos manifest") || line.contains("shim table")) << doctor.transcript();
    none("self doctor");
}};

E2E SystemHome__AFileThatMayNotBeWrittenAndOneNamedRunAreRestated{"SystemHome.AFileThatMayNotBeWrittenAndOneNamedRunAreRestated", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-modes");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto home = xlings.of(other);
    const auto made = (home / "data" / "xpkgs" / "xim-x-modes" / "1.0.0").generic_string();
    const std::string there = "/opt/target-home/data/xpkgs/xim-x-modes/1.0.0";
    Extra extra{.entries = {
        {.path = "share", .mode = 0755, .directory = true},
        {.path = "share/modes.pc", .content = "prefix=" + made + "\n", .mode = 0444},
        {.path = "share/logs", .mode = 0755, .directory = true},
        {.path = "share/logs/place", .content = made + "\n", .mode = 0644},
        {.path = "bin/run", .content = "#!/bin/sh\nROOT=" + made + "\n", .mode = 0555}}};
    // A program whose interpreter and run path lie in the payload: made from one of this machine's.
    const bool elf = host_is_linux() && fs::exists("/bin/true");
    if (elf) {
        const auto program = xlings.home.root() / "program";
        fs::copy_file("/bin/true", program);
        fs::permissions(program, fs::perms::owner_write, fs::perm_options::add);
        luban::okelf::Edits edits;
        edits.interpreter = made + "/lib/ld.so";
        edits.rpath = luban::okelf::RpathEdit{luban::okelf::RpathEdit::Mode::set, made + "/lib", false};
        expect(fatal(static_cast<bool>(luban::okelf::edit(program, edits))));
        extra.entries.push_back({.path = "bin/program", .content = tk::read_file(program), .mode = 0755});
    }
    package_(xlings.home.root() / "index", xlings.home.root() / "served", xlings.server.url(), "modes", "", extra);
    const auto installed = xlings({"--system", other, "--at", "/opt/target-home", "install", "modes", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(payload_(home, "modes", "share/modes.pc"), "prefix=" + there + "\n"));
    expect(eq(payload_(home, "modes", "share/logs/place"), there + "\n")) << "a package's `logs` is the package's";
    expect(eq(payload_(home, "modes", "bin/run"), "#!/bin/sh\nROOT=" + there + "\n")) << "and its `run`";
    // The mode is that of the same file where nothing is restated. An openkal program sets only whether a file may be
    // started (openkal, clause 7), so what an archive states beyond that is this form's to say, and not fixed here.
    const auto own = "linux-" + own_arch();
    const auto plain = xlings({"--system", own, "install", "modes", "-y"});
    expect(fatal(eq(plain.exit_code, 0))) << plain.transcript();
    const auto mode = [&](const fs::path& of, std::string_view file) {
        return static_cast<unsigned>(fs::status(of / "data" / "xpkgs" / "xim-x-modes" / "1.0.0" / file).permissions() & fs::perms::all);
    };
    for (const auto* file : {"share/modes.pc", "bin/run"})
        expect(eq(mode(home, file), mode(xlings.of(own), file))) << file;
    if (elf) {
        const auto facts = luban::okelf::inspect(fs::path(made) / "bin" / "program");
        expect(fatal(static_cast<bool>(facts)));
        expect(eq(facts->interpreter, there + "/lib/ld.so"));
        expect(eq(facts->runpath.value_or(""), there + "/lib"));
    }
}};

E2E SystemHome__ACommandThatOnlyReadsMakesNoHome{"SystemHome.ACommandThatOnlyReadsMakesNoHome", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-reads");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto listed = xlings({"--system", other, "--agent", "list"});
    expect(eq(listed.exit_code, 0)) << listed.transcript();
    expect(!listed.out.contains("@1.0.0")) << listed.transcript();
    expect(!fs::exists(xlings.home.dir() / "systems")) << listed.transcript();
}};

E2E SystemHome__WhatCannotBeRestatedIsSaid{"SystemHome.WhatCannotBeRestatedIsSaid", tag{"area:xim"}, [] {
    auto home = tk::Home::isolated("system-said");
    const auto root = home.root() / "h";
    tk::write_file(root / "logs" / "place", root.generic_string());
    tk::write_file(root / "pkg" / "run" / "place", root.generic_string());
    const std::array roots{root};
    const auto done = xim::relocate_to_logical(roots, root, "/there");
    expect(fatal(static_cast<bool>(done))) << (done ? std::string() : done.error());
    expect(eq(*done, std::size_t{1}));
    expect(eq(tk::read_file(root / "logs" / "place"), root.generic_string())) << "the home's own records";
    expect(eq(tk::read_file(root / "pkg" / "run" / "place"), std::string("/there")));

    const auto held = root / "held";
    tk::write_file(held / "place", root.generic_string());
    fs::permissions(held, fs::perms::owner_read | fs::perms::owner_exec);
    if (std::ofstream(held / "probe")) skip("a directory without the right to write it is written here");
    const auto refused = xim::relocate_to_logical(roots, root, "/there");
    fs::permissions(held, fs::perms::owner_all);
    expect(fatal(!static_cast<bool>(refused)));
    expect(refused.error().contains("cannot restate") && refused.error().contains("place")) << refused.error();
    expect(eq(tk::read_file(held / "place"), root.generic_string())) << "as it was";
}};

// A file system that cannot hold what a package has is none this machine can offer; what it holds is stated.
E2E SystemHome__AFileSystemThatCannotHoldThePackageRefusesIt{"SystemHome.AFileSystemThatCannotHoldThePackageRefusesIt", tag{"area:xim"}, [] {
    auto home = tk::Home::isolated("system-holds");
    const auto archive = home.root() / "package.tar.gz";
    const std::vector<xim::TarEntry> tar{
        {.path = "p", .mode = 0755, .directory = true},
        {.path = "p/Name", .content = "one\n", .mode = 0644},
        {.path = "p/name", .content = "two\n", .mode = 0644},
        {.path = "p/link", .link = "Name"}};
    expect(fatal(static_cast<bool>(xim::write_tar_gz_entries(archive, tar))));
    const auto taken = [&](const char* into, xim::FsHolds holds) {
        xim::ExtractOptions options;
        options.faithful = true;
        options.holds = holds;
        return xim::extract_archive_detailed(archive, home.root() / into, options);
    };
    const auto no_case = taken("no-case", {.symlinks = true, .caseNames = false});
    expect(fatal(!static_cast<bool>(no_case)));
    expect(no_case.error().message.contains("does not tell names that differ in case apart")) << no_case.error().message;
    expect(no_case.error().message.contains("p/Name") && no_case.error().message.contains("p/name"))
        << no_case.error().message;
    const auto no_link = taken("no-link", {.symlinks = false, .caseNames = true});
    expect(fatal(!static_cast<bool>(no_link)));
    expect(no_link.error().message.contains("cannot hold the symbolic link p/link")) << no_link.error().message;
}};

E2E SystemHome__APathIsRestatedOnlyWhereItIsTheHomes{"SystemHome.APathIsRestatedOnlyWhereItIsTheHomes", tag{"area:xim"}, [] {
    expect(eq(xim::as_logical("/h/a/data:/h/ab:/h/a.", "/h/a", "/xlings"), std::string("/xlings/data:/h/ab:/h/a.")));
    expect(eq(xim::as_logical("rpath=/h/a/lib", "/h/a", "/h/a"), std::string("rpath=/h/a/lib")));

    // A home made on Windows for another system: every way a program there writes a path, and what follows the home in
    // that system's own.
    const auto there = [](std::string_view text) { return xim::as_logical(text, R"(C:\Users\U~1\h/sys)", "/opt/t"); };
    expect(eq(there(R"(ROOT=C:\Users\U~1\h\sys\data\x 1)"), std::string("ROOT=/opt/t/data/x 1")));
    expect(eq(there(R"("dir": "C:\\Users\\U~1\\h\\sys/data\\x", "n": "a\\b")"), std::string(R"("dir": "/opt/t/data/x", "n": "a\\b")")));
    expect(eq(there("prefix=c:/users/U~1/h/sys/lib;C:/Users/U~1/h/sys"), std::string("prefix=/opt/t/lib;/opt/t")));
    expect(eq(there(R"(C:\Users\U~1\h\system)"), std::string(R"(C:\Users\U~1\h\system)")));
    // For a place of Windows a path keeps the separators it has.
    expect(eq(xim::as_logical(R"(C:/h\data\x)", R"(C:\h)", "D:/there"), std::string(R"(D:/there\data\x)")));
}};

// `install --system` has a meaning of its own, the system layer of the machine. The word after it tells the two apart,
// so the option is taken where a person writes it.
E2E SystemHome__TheSystemMayBeWrittenAfterTheCommand{"SystemHome.TheSystemMayBeWrittenAfterTheCommand", tag{"area:xim"}, cap::xlings_bin, [] {
    const auto at = fixture_("system-word");
    const auto& xlings = *at;
    const auto other = "linux-" + other_arch();
    const auto installed = xlings({"install", "--system", other, "plain", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(payload_(xlings.of(other), "plain", "facts"), "linux " + other_arch() + "\n")) << installed.transcript();
    const auto listed = xlings({"list", "--agent", "--system", other});
    expect(listed.out.contains("plain@1.0.0")) << listed.transcript();
    const auto none = xlings({"list", "--system", "sparc"});
    expect(eq(none.exit_code, 2)) << none.transcript();
    const auto layer = xlings({"install", "--system", "-y"});
    expect(layer.transcript().contains("install --system needs the packages to install")) << layer.transcript();
}};
