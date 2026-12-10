// A test home's default index and mirror are the tests' own loopback fixture: it initializes,
// installs from it, and a package it does not serve fails fast (TEST-HTTP-FIXTURE).
import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.test.support.index_fixture;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

Suite HttpFixture__DefaultHomeInitializesAndInstallsThroughItsOwnedLoopbackMirror{"HttpFixture.DefaultHomeInitializesAndInstallsThroughItsOwnedLoopbackMirror", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("default-http");
    const auto config = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    const auto base = xlings::test::index_fixture::url();
    expect(fatal(static_cast<bool>(base.starts_with("http://127.0.0.1:"))));
    expect(eq(config["XLINGS_RES"]["GLOBAL"][0], base));
    expect(eq(config["index_repos"][0]["source"], "git"));
    const auto entry = home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings");
    fs::create_directories(entry.parent_path());
    fs::copy_file(tk::xlings_binary(), entry);
    const auto initialized = home.xlings({"self", "init"});
    expect(fatal(eq(initialized.exit_code, 0))) << initialized.transcript();
    const auto installed = home.xlings({"install", "xim:fixture-data@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto payload = home.dir() / "data/xpkgs/xim-x-fixture-data/1.0.0";
    bool found = false;
    for (const auto& file : fs::recursive_directory_iterator(payload)) {
        if (file.path().filename() == "fixture.txt") {
            expect(eq(tk::read_file(file.path()), "xlings HTTP fixture\n"));
            found = true;
        }
    }
    expect(static_cast<bool>(found)) << installed.transcript();
    const auto missing = home.xlings({"install", "xim:no-public-fixture-package@1.0.0", "-y"});
    expect(ne(missing.exit_code, 0)) << missing.transcript();
    expect(lt(missing.elapsed, std::chrono::seconds(10)));
}};
