import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

// xlings#727: a configuration generated from a host fact -- links named for
// the driver version the host had loaded at install time -- stayed "installed"
// after the host changed, and nothing checked it where it was used. A recipe
// now states the host files its config() reads (`host_facts`); the install
// records their digests beside the scope's `configured` record, and
// activation, entering the SubOS and `self doctor --fix` configure it again
// when they read differently.

namespace {

struct Fixture {
    tk::Home home = tk::Home::isolated("host-facts");
    fs::path fact = home.root() / "host/driver-version";
    fs::path payload = home.dir() / "data/xpkgs/fixture-x-hostlink/1.0.0";

    Fixture() {
        tk::write_file(fact, "550.144.03");
        const auto repo = home.root() / "index";
        tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        const auto factPath = fact.generic_string();
        tk::write_file(repo / "pkgs/h/hostlink.lua", std::format(R"LUA(
            package = {{
                spec = '1', name = 'hostlink', type = 'package', archs = {{'x86_64', 'aarch64'}},
                programs = {{'hostlink'}},
                host_facts = {{ linux = {{'{0}'}}, macosx = {{'{0}'}}, windows = {{'{0}'}} }},
                xpm = {{linux = {{['1.0.0'] = {{}}}}, macosx = {{['1.0.0'] = {{}}}}, windows = {{['1.0.0'] = {{}}}}}}
            }}
            import('xim.libxpkg.pkginfo')
            import('xim.libxpkg.xvm')
            function install()
                local dir = pkginfo.install_dir()
                os.mkdir(path.join(dir, 'bin'))
                io.writefile(path.join(dir, 'bin', 'hostlink'), '#!/bin/sh\necho hostlink\n')
                return true
            end
            -- What it generates is named for the fact, as the host-driver
            -- link packages name their links for the loaded driver.
            function config()
                local dir = pkginfo.install_dir()
                io.writefile(path.join(dir, 'configured-with'), io.readfile('{0}') or 'absent')
                xvm.add('hostlink', {{bindir = path.join(dir, 'bin')}})
                return true
            end
        )LUA", factPath));
        const auto primary = home.root() / "empty-primary-index";
        fs::create_directories(primary / "pkgs");
        tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        tk::write_file(home.dir() / ".xlings.json", nlohmann::json{
            {"mirror", "GLOBAL"},
            {"xim", {{"index-repo", primary.generic_string()}}},
            {"index_repos", nlohmann::json::array({
                {{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
                 {"url", primary.generic_string()}, {"source", "git"}},
                {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}}.dump());
        fs::create_directories(home.dir() / "bin");
        fs::copy_file(tk::xlings_binary(), home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
        expect(eq(home.xlings({"self", "init"}).exit_code, 0));
    }
    // The fact has no line end: a recipe's text-mode write turns one into
    // CRLF on Windows, and the value is what is compared.
    std::string configured_with() const { return tk::read_file(payload / "configured-with"); }
};

}  // namespace

Suite HostFacts__TheRecordIsKeptAndAChangedFactIsConfiguredAgainWhereItIsUsed{"HostFacts.TheRecordIsKeptAndAChangedFactIsConfiguredAgainWhereItIsUsed", tag{"area:xim"}, tag{"medium"}, clause{"XIM-HOST-FACTS"}, cap::xlings_bin, [] {
    Fixture f;
    auto installed = f.home.xlings({"install", "fixture:hostlink@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(f.configured_with(), "550.144.03"));

    // The scope records each declared file's digest beside `configured`.
    const auto state = nlohmann::json::parse(tk::read_file(f.home.dir() / "subos/default/.xlings.json"));
    expect(fatal(static_cast<bool>(state.contains("host_facts")))) << state.dump(2);
    const auto record = state["host_facts"].value("fixture:hostlink@1.0.0", nlohmann::json::object());
    expect(fatal(static_cast<bool>(record.contains(f.fact.generic_string())))) << state.dump(2);
    expect(static_cast<bool>(record[f.fact.generic_string()].get<std::string>().starts_with("sha256:")));

    // Nothing changed: an install has nothing to do.
    auto again = f.home.xlings({"install", "fixture:hostlink@1.0.0", "-y"});
    expect(fatal(eq(again.exit_code, 0))) << again.transcript();
    expect(eq(f.configured_with(), "550.144.03"));

    // Activation: the host's driver was upgraded.
    tk::write_file(f.fact, "580.178.04");
    auto used = f.home.xlings({"use", "hostlink", "1.0.0"});
    expect(fatal(eq(used.exit_code, 0))) << used.transcript();
    expect(eq(f.configured_with(), "580.178.04")) << used.transcript();

    // The doctor: reported, configured again by --fix, then clean.
    tk::write_file(f.fact, "590.48.01");
    auto found = f.home.xlings({"self", "doctor"});
    expect(ne(found.exit_code, 0)) << found.transcript();
    expect(ne(found.transcript().find("host facts changed"), std::string::npos)) << found.transcript();
    auto fixed = f.home.xlings({"self", "doctor", "--fix", "-y"});
    expect(eq(fixed.exit_code, 0)) << fixed.transcript();
    expect(eq(f.configured_with(), "590.48.01")) << fixed.transcript();
    auto clean = f.home.xlings({"self", "doctor"});
    expect(eq(clean.exit_code, 0)) << clean.transcript();

    // An install is a use site too: the same predicate decides it.
    fs::remove(f.fact);
    auto reinstalled = f.home.xlings({"install", "fixture:hostlink@1.0.0", "-y"});
    expect(fatal(eq(reinstalled.exit_code, 0))) << reinstalled.transcript();
    expect(eq(f.configured_with(), "absent")) << reinstalled.transcript();
}};
