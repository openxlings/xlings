import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

namespace {
nlohmann::json fixture_indexes(const fs::path& fixture) {
    const auto primary = fixture.parent_path() / "empty-primary-index";
    fs::create_directories(primary / "pkgs");
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    return {{"mirror", "GLOBAL"},
            {"xim", {{"index-repo", primary.generic_string()}}},
            {"index_repos",
             nlohmann::json::array(
                 {{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
                   {"url", primary.generic_string()},
                   {"source", "git"}},
                  {{"name", "fixture"}, {"url", fixture.generic_string()}, {"source", "git"}}})}};
}

// A base package that fails (or not) and a package on top of it whose install
// hook leaves a marker. Both promise a program, so "registered none of its
// programs" is what the old installer reported for each of them.
void write_pair(const fs::path& repo, std::string_view base, bool baseFails) {
    tk::write_file(repo / "pkgs" / base.substr(0, 1) / std::format("{}.lua", base),
                   std::format(R"LUA(
        package = {{
            spec = '1', name = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
            programs = {{'{0}-prog'}},
            xpm = {{linux = {{['1.0.0'] = {{}}}}, macosx = {{['1.0.0'] = {{}}}},
                   windows = {{['1.0.0'] = {{}}}}}}
        }}
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            {1}
            os.mkdir(pkginfo.install_dir())
            return true
        end
        function config()
            xvm.add('{0}-prog', {{bindir = pkginfo.install_dir()}})
            return true
        end
    )LUA", base, baseFails ? "error('simulated base failure')" : ""));
    const auto top = std::format("on-{}", base);
    tk::write_file(repo / "pkgs" / "o" / std::format("{}.lua", top), std::format(R"LUA(
        package = {{
            spec = '1', name = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
            programs = {{'{0}-prog'}},
            xpm = {{linux = {{deps = {{'fixture:{1}'}}, ['1.0.0'] = {{}}}},
                   macosx = {{deps = {{'fixture:{1}'}}, ['1.0.0'] = {{}}}},
                   windows = {{deps = {{'fixture:{1}'}}, ['1.0.0'] = {{}}}}}}
        }}
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            os.mkdir(pkginfo.install_dir())
            io.writefile(path.join(pkginfo.install_dir(), 'ran'), 'x')
            return true
        end
        function config()
            xvm.add('{0}-prog', {{bindir = pkginfo.install_dir()}})
            return true
        end
    )LUA", top, base));
}
} // namespace

// One failure is reported once. The packages that depend on it are reported
// as not installed BECAUSE of it, and none of their hooks run: a dependent's
// hook running against a payload that is not there produced errors of its
// own, and the program check then reported every package of the closure as
// "installed but registered none of its programs" -- the original cause was
// the first of four error lines, and the last one, the one a user reads,
// blamed the wrong package.
Suite InstallFailure__ADependentOfAFailedPackageIsNotRunAndNotBlamed{"InstallFailure.ADependentOfAFailedPackageIsNotRunAndNotBlamed", tag{"area:xim"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("install-failure-cascade");
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    write_pair(repo, "basebroken", true);
    write_pair(repo, "basegood", false);
    tk::write_file(home.dir() / ".xlings.json", fixture_indexes(repo).dump());
    fs::create_directories(home.dir() / "bin");
    fs::copy_file(tk::xlings_binary(),
                  home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));

    // The control: the same pair with a base that installs. The dependent's
    // hook runs (its marker exists), so the fixture itself is sound.
    const auto good = home.xlings({"install", "fixture:on-basegood@1.0.0", "-y"});
    expect(fatal(eq(good.exit_code, 0))) << good.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "data" / "xpkgs" / "fixture-x-on-basegood" / "1.0.0" / "ran")))
        << good.transcript();

    const auto bad = home.xlings({"install", "fixture:on-basebroken@1.0.0", "-y"});
    const auto out = bad.transcript();
    expect(ne(bad.exit_code, 0)) << out;
    expect(ne(out.find("simulated base failure"), std::string::npos)) << out;
    // Said once, under its cause (2026.10.12.2): not one error per dependent.
    expect(ne(out.find("1 package(s) not installed because fixture:basebroken@1.0.0 failed"), std::string::npos)) << out;
    expect(eq(out.find("registered none"), std::string::npos)) << out;
    // The skipped node is data for an interface client; the terminal said it.
    expect(eq(out.find("no renderer"), std::string::npos)) << out;
    expect(!static_cast<bool>(fs::exists(home.dir() / "data" / "xpkgs" / "fixture-x-on-basebroken" / "1.0.0" / "ran")))
        << out;
}};

// A package whose publish fails -- here the root of the SubOS it is installed
// into cannot take a new generation -- is a failed install. The rollback put
// the registrations back; that is not success: no "installed", no hint to
// switch to a version that is not registered, a nonzero exit (#724 §4.5).
Suite InstallFailure__APublishTheRootRefusesIsAFailedInstall{"InstallFailure.APublishTheRootRefusesIsAFailedInstall", tag{"area:xim"}, clause{"INSTALL-PUBLISH-FAILURE"}, cap::xlings_bin, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("install-publish-failure");
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    write_pair(repo, "basegood", false);
    tk::write_file(home.dir() / ".xlings.json", fixture_indexes(repo).dump());
    fs::create_directories(home.dir() / "bin");
    fs::copy_file(tk::xlings_binary(), home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto created = home.xlings({"subos", "new", "box", "--rootfs"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto box = home.dir() / "subos/box";
    const auto scopeBefore = nlohmann::json::parse(tk::read_file(box / ".xlings.json"));
    // A foreign file where the root keeps its generations: every refresh of
    // this root fails (test_subos_root_refresh does the same for `use`).
    fs::rename(box / "root.gen", box / "saved-generations");
    tk::write_file(box / "root.gen", "foreign file obstructing generation storage");

    const std::map<std::string, std::string> env{{"XLINGS_ACTIVE_SUBOS", "box"}};
    const auto failed = home.xlings({"install", "fixture:basegood@1.0.0", "-y"}, env);
    const auto out = failed.transcript();
    expect(ne(failed.exit_code, 0)) << out;
    expect(ne(out.find("was not updated"), std::string::npos)) << out;
    expect(eq(out.find("package(s) installed"), std::string::npos)) << out;
    expect(eq(out.find("to switch"), std::string::npos)) << out;
    const auto scopeAfter = nlohmann::json::parse(tk::read_file(box / ".xlings.json"));
    expect(eq(scopeAfter.value("workspace", nlohmann::json()), scopeBefore.value("workspace", nlohmann::json())))
        << scopeAfter.dump();

    // The root repaired, the same install publishes.
    fs::remove(box / "root.gen");
    fs::rename(box / "saved-generations", box / "root.gen");
    const auto repaired = home.xlings({"install", "fixture:basegood@1.0.0", "-y"}, env);
    expect(eq(repaired.exit_code, 0)) << repaired.transcript();
}};
