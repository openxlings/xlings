// xlings where a Linux has a kernel and nothing else: no /bin, /etc or /usr, no program on PATH (design
// 2026-12-30-host-independence, D308 and D318). What a distribution brings may be used and is never needed: the
// certificates an HTTPS server is verified by, and the shell the hooks of a recipe run their lines with, are then
// xlings' own and its index's. The root is made with a bwrap of this host, which xlings itself never sees.
import luban.testkit;
import luban.okelf;
import nlohmann.json;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::string outer_bwrap() {
    for (const auto* candidate : {"/usr/lib/xlings/bwrap", "/usr/bin/bwrap", "/usr/local/bin/bwrap"})
        if (fs::exists(candidate) && tk::run({.argv = {candidate, "--unshare-user", "--dev-bind", "/", "/", "--", "/bin/true"}}).exit_code == 0)
            return candidate;
    return {};
}

// The root: the kernel's own names and the home, at its path. A binary under test that is no release loads its
// libraries from the store that built it, which is then shown as well.
struct BareRoot {
    tk::Home home;
    std::vector<std::string> shown;

    explicit BareRoot(std::string_view name) : home(tk::Home::isolated(name)) {
        const auto entry = home.dir() / "bin/xlings";
        tk::place_entry(entry);
        const auto elf = luban::okelf::read(tk::xlings_binary());
        expect(fatal(static_cast<bool>(elf)));
        std::set<std::string> from(elf->searchPaths.begin(), elf->searchPaths.end());
        if (!elf->interpreter.empty()) from.insert(fs::path(elf->interpreter).parent_path().string());
        for (const auto& directory : from)
            if (fs::is_directory(directory)) shown.insert(shown.end(), {"--ro-bind", directory, directory});
    }

    // `sets`: variables beside the home's own; `more`: further words for the root.
    tk::RunResult xlings(std::vector<std::string> words, const std::map<std::string, std::string>& sets = {},
                         std::vector<std::string> more = {}) const {
        std::vector<std::string> argv{outer_bwrap(), "--die-with-parent", "--unshare-user", "--unshare-pid", "--unshare-net", "--clearenv",
                                      "--tmpfs", "/", "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp",
                                      "--bind", home.root().string(), home.root().string()};
        argv.insert(argv.end(), shown.begin(), shown.end());
        argv.insert(argv.end(), more.begin(), more.end());
        std::map<std::string, std::string> environment{{"HOME", home.root().string()}, {"XLINGS_HOME", home.dir().string()},
                                                       {"PATH", "/nothing"}, {"XLINGS_NON_INTERACTIVE", "1"}, {"NO_COLOR", "1"}};
        for (const auto& [name, value] : sets) environment[name] = value;
        for (const auto& [name, value] : environment) argv.insert(argv.end(), {"--setenv", name, value});
        argv.insert(argv.end(), {"--chdir", home.root().string(), "--", (home.dir() / "bin/xlings").string()});
        argv.insert(argv.end(), words.begin(), words.end());
        return tk::run({.argv = argv, .timeout = std::chrono::minutes(3)});
    }

    fs::path carried() const { return home.dir() / "data/trust/cacert.pem"; }

    void index(const std::map<std::string, std::string>& recipes) const {
        const auto dir = home.root() / "index";
        tk::write_file(dir / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        for (const auto& [name, text] : recipes) tk::write_file(dir / "pkgs" / name.substr(0, 1) / (name + ".lua"), text);
        tk::write_file(home.dir() / ".xlings.json", Json{{"mirror", "GLOBAL"}, {"index_repos", {{{"name", "xim"}, {"url", dir.string()}}}}}.dump());
        expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    }
};

void needs_bwrap() {
    if (outer_bwrap().empty()) skip("no bwrap on this host that can make a root");
}

// A package at an address no resolver answers: a transfer that gets there has its certificates.
constexpr std::string_view kUnreachable = R"LUA(
package = {
    spec = "3", name = "tlsprobe", type = "package", archs = {"x86_64", "aarch64"}, licenses = {"MIT"},
    xpm = { linux = { ["1.0.0"] = { url = "https://tlsprobe.invalid/tlsprobe-1.0.0.tar.gz",
        sha256 = "1111111111111111111111111111111111111111111111111111111111111111" } } },
}
)LUA";

}  // namespace

E2E BareRoot__TheRootsXlingsBringsAreTheLastThatAreTaken{"BareRoot.TheRootsXlingsBringsAreTheLastThatAreTaken", tag{"area:xim"}, tag{"medium"}, clause{"TRUST-ROOTS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    needs_bwrap();
    BareRoot root("bare-trust");
    root.index({{"tlsprobe", std::string(kUnreachable)}});
    const std::vector<std::string> install{"install", "xim:tlsprobe@1.0.0", "-y"};

    // Nothing else is there: its own are written into the home, and the transfer goes on to the network.
    auto own = root.xlings(install);
    expect(own.exit_code != 0) << own.transcript();
    expect(!own.transcript().contains("no trusted root certificates")) << own.transcript();
    expect(own.transcript().contains("download failed")) << own.transcript();
    const auto bundle = tk::read_file(root.carried());
    expect(fatal(bundle.contains("-----BEGIN CERTIFICATE-----")));
    auto told = root.xlings({"self", "doctor"});
    expect(told.transcript().contains("those xlings brings")) << told.transcript();

    // The home's package is taken before them, and the system's roots before that: neither writes the file again.
    fs::remove(root.carried());
    tk::write_file(root.home.dir() / "data/xpkgs/xim-x-ca-certificates/2025.12.2/cacert.pem", bundle);
    auto packaged = root.xlings(install);
    expect(packaged.transcript().contains("download failed")) << packaged.transcript();
    expect(!fs::exists(root.carried()));
    told = root.xlings({"self", "doctor"});
    expect(told.transcript().contains("xim:ca-certificates, of 2025.12.2")) << told.transcript();
    fs::remove_all(root.home.dir() / "data/xpkgs/xim-x-ca-certificates");

    const auto systems = root.home.root() / "system.pem";
    tk::write_file(systems, bundle);
    auto system = root.xlings(install, {}, {"--ro-bind", systems.string(), "/etc/ssl/certs/ca-certificates.crt"});
    expect(system.transcript().contains("download failed")) << system.transcript();
    expect(!fs::exists(root.carried()));
    auto named = root.xlings(install, {{"SSL_CERT_FILE", systems.string()}});
    expect(named.transcript().contains("download failed")) << named.transcript();
    expect(!fs::exists(root.carried()));
}};

E2E BareRoot__AHookRunsItsLinesByTheIndexsShellWhereTheSystemHasNone{"BareRoot.AHookRunsItsLinesByTheIndexsShellWhereTheSystemHasNone", tag{"area:xim"}, tag{"slow"}, clause{"HOOK-TOOLS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, cap::network, [] {
    needs_bwrap();
    // The one program that is not made here: the index's own static busybox.
    auto tools = tk::Home::isolated("bare-tools", true);
    auto fetched = tools.xlings({"install", "-y", "xim:busybox"}, {}, std::chrono::minutes(10));
    expect(fatal(eq(fetched.exit_code, 0))) << fetched.transcript();
    fs::path busybox;
    for (const auto& entry : fs::recursive_directory_iterator(tools.dir() / "data/xpkgs"))
        if (entry.path().filename() == "busybox" && entry.is_regular_file() && !entry.is_symlink()) busybox = entry.path();
    expect(fatal(!busybox.empty()));

    BareRoot root("bare-hooks");
    const auto given = root.home.root() / "given-busybox";
    fs::copy_file(busybox, given);
    root.index({
        {"busybox", std::format(R"LUA(
package = {{
    spec = "3", name = "busybox", type = "package", archs = {{"x86_64", "aarch64"}}, licenses = {{"GPL-2.0-only"}},
    programs = {{"busybox"}}, xvm_enable = true, xpm = {{ linux = {{ ["1.35.0"] = {{}} }} }},
}}
import("xim.libxpkg.fs")
import("xim.libxpkg.path")
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.system")
import("xim.libxpkg.xvm")
function install()
    local bin = path.join(pkginfo.install_dir(), "bin")
    fs.mkdir(bin)
    fs.copy("{}", path.join(bin, "busybox"))
    for applet in system.exec({{ path.join(bin, "busybox"), "--list" }}, {{ capture = true }}):gmatch("[^\r\n]+") do
        if applet ~= "busybox" then fs.symlink("busybox", path.join(bin, applet)) end
    end
    return true
end
function config() xvm.add("busybox", {{ bindir = path.join(pkginfo.install_dir(), "bin") }}) end
)LUA", given.string())},
        // A line with a pipe, and a program by its name: what recipes of every age do.
        {"lines", R"LUA(
package = {
    spec = "1", name = "lines", type = "package", archs = {"x86_64", "aarch64"}, licenses = {"MIT"},
    xpm = { linux = { ["1.0.0"] = {} } },
}
import("xim.libxpkg.pkginfo")
function install()
    os.mkdir(pkginfo.install_dir())
    local file = path.join(pkginfo.install_dir(), "made")
    os.exec("echo one two | tr ' ' '\n' > " .. file .. " && chmod 755 " .. file)
    return os.isfile(file)
end
)LUA"},
        {"plain", R"LUA(
package = {
    spec = "3", name = "plain", type = "package", archs = {"x86_64", "aarch64"}, licenses = {"MIT"},
    xpm = { linux = { ["1.0.0"] = {} } },
}
import("xim.libxpkg.fs")
import("xim.libxpkg.path")
import("xim.libxpkg.pkginfo")
function install() fs.write(path.join(pkginfo.install_dir(), "made"), "x") return true end
)LUA"},
    });

    auto installed = root.xlings({"install", "xim:lines", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto store = root.home.dir() / "data/xpkgs";
    expect(eq(tk::read_file(store / "xim-x-lines/1.0.0/made"), std::string("one\ntwo\n")));
    expect((fs::status(store / "xim-x-lines/1.0.0/made").permissions() & fs::perms::owner_exec) != fs::perms::none);
    // It is a tool of the installation: said in the plan, first in it, and no command of the SubOS.
    expect(installed.transcript().contains("runs the hooks: this system has no /bin/sh")) << installed.transcript();
    expect(installed.transcript().find("xim:busybox@1.35.0") < installed.transcript().find("xim:lines@1.0.0")) << installed.transcript();
    expect(!fs::exists(fs::symlink_status(root.home.dir() / "subos/default/bin/busybox")));
    // Each hook's record says whose shell it was.
    std::set<std::string> shells;
    for (const auto& entry : fs::recursive_directory_iterator(root.home.dir() / "logs/ops")) {
        if (!entry.is_regular_file()) continue;
        std::istringstream lines(tk::read_file(entry.path()));
        for (std::string text; std::getline(lines, text);)
            if (auto line = Json::parse(text, nullptr, false); line.is_object() && line.value("line", "") == "environment" && line.value("subject", "") == "lines")
                shells.insert(line.value("shell", ""));
    }
    expect(eq(shells, std::set<std::string>{"xim:busybox@1.35.0"}));

    // The same package on a system that has a shell: neither planned nor used.
    auto ordinary = tk::Home::isolated("bare-hooks-with-shell");
    tk::place_entry(ordinary.dir() / "bin/xlings");
    tk::write_file(ordinary.dir() / ".xlings.json", tk::read_file(root.home.dir() / ".xlings.json").empty() ? "{}" :
        Json{{"mirror", "GLOBAL"}, {"index_repos", {{{"name", "xim"}, {"url", (root.home.root() / "index").string()}}}}}.dump());
    expect(fatal(eq(ordinary.xlings({"self", "init"}).exit_code, 0)));
    auto usual = ordinary.xlings({"install", "xim:lines", "-y"});
    expect(eq(usual.exit_code, 0)) << usual.transcript();
    expect(!usual.transcript().contains("busybox")) << usual.transcript();
}};

E2E BareRoot__WithoutAShellAnywhereOnlyTheHooksThatNeedOneFail{"BareRoot.WithoutAShellAnywhereOnlyTheHooksThatNeedOneFail", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-TOOLS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    needs_bwrap();
    BareRoot root("bare-no-shell");
    root.index({
        {"lines", R"LUA(
package = { spec = "1", name = "lines", type = "package", archs = {"x86_64", "aarch64"}, licenses = {"MIT"}, xpm = { linux = { ["1.0.0"] = {} } } }
import("xim.libxpkg.pkginfo")
function install() os.mkdir(pkginfo.install_dir()) os.exec("echo x > " .. path.join(pkginfo.install_dir(), "made")) return true end
)LUA"},
        {"plain", R"LUA(
package = { spec = "3", name = "plain", type = "package", archs = {"x86_64", "aarch64"}, licenses = {"MIT"}, xpm = { linux = { ["1.0.0"] = {} } } }
import("xim.libxpkg.fs")
import("xim.libxpkg.path")
import("xim.libxpkg.pkginfo")
function install() fs.write(path.join(pkginfo.install_dir(), "made"), "x") return true end
)LUA"},
    });
    auto plain = root.xlings({"install", "xim:plain", "-y"});
    expect(eq(plain.exit_code, 0)) << plain.transcript();
    auto refused = root.xlings({"install", "xim:lines", "-y"});
    expect(refused.exit_code != 0) << refused.transcript();
    expect(refused.transcript().contains("no /bin/sh")) << refused.transcript();
    expect(refused.transcript().contains("xlings install busybox")) << refused.transcript();
}};
