import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

// xlings#711: a payload carrying the sweep fingerprint that the version
// database does not know -- the shape homes migrated from 0.4.x are left in.
// `self doctor --fix` reported it repaired and the disk did not change: the
// removal ran the recipe's uninstall hook, whose `xvm.remove` reclaims nothing
// without a record, and the reinstall then found the directory non-empty and
// called it installed. Every run repeated the cycle and exited 1. The existing
// test (doctor_swept_payload_test.sh) seeds the fingerprint into a REGISTERED
// install, which the xvm path does empty; this one builds the unregistered
// payload directly.

namespace {

void write_recipe(const fs::path& repo) {
    tk::write_file(repo / "pkgs/s/swept.lua", R"LUA(
        package = {
            spec = '1', name = 'swept', type = 'package', archs = {'x86_64', 'aarch64'},
            programs = {'swept'},
            xpm = {linux = {['1.0.0'] = {}}, macosx = {['1.0.0'] = {}}, windows = {['1.0.0'] = {}}}
        }
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            local dir = pkginfo.install_dir()
            os.mkdir(path.join(dir, 'bin'))
            io.writefile(path.join(dir, 'bin', 'swept'), '#!/bin/sh\necho swept\n')
            return true
        end
        function config()
            xvm.add('swept', {bindir = path.join(pkginfo.install_dir(), 'bin')})
            return true
        end
        -- The shape of pkgs/z/zlib.lua: the hook reclaims through xvm, which
        -- has no record of this payload.
        function uninstall()
            xvm.remove('swept')
            return true
        end
    )LUA");
}

tk::Home seeded_home() {
    auto home = tk::Home::isolated("doctor-swept-unregistered");
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    write_recipe(repo);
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
    return home;
}

// The lines that say why, ahead of the whole transcript: a CI report keeps
// the first lines of a failure's message.
std::string why(const tk::RunResult& r) {
    std::string lines;
    std::istringstream in(r.transcript());
    for (std::string line; std::getline(in, line);) {
        for (const auto* needle : {"error", "failed", "cannot", "could not", "refus", "left the swept"}) {
            if (line.find(needle) == std::string::npos) continue;
            lines += line + "\n";
            break;
        }
    }
    return lines + "--- transcript\n" + r.transcript();
}

}  // namespace

Suite DoctorSweptUnregistered__OneFixConvergesAndTheDirectoryIsAFreshInstall{"DoctorSweptUnregistered.OneFixConvergesAndTheDirectoryIsAFreshInstall", tag{"area:self"}, tag{"medium"}, clause{"DOCTOR-SWEPT-UNREGISTERED"}, clause{"DOCTOR-LADDER"}, cap::xlings_bin, [] {
    auto home = seeded_home();
    const auto payload = home.dir() / "data/xpkgs/fixture-x-swept/1.0.0";
    // The payload as the sweep left it, never installed through this home: no
    // version record, a foreign archive and its download lock at the top.
    tk::write_file(payload / "bin/swept", "stale\n");
    tk::write_file(payload / "zlib-1.3.2.tar.gz", "foreign archive");
    tk::write_file(payload / "zlib-1.3.2.tar.gz.lock", "");

    const auto found = home.xlings({"self", "doctor"});
    expect(fatal(ne(found.exit_code, 0))) << found.transcript();
    expect(fatal(ne(found.transcript().find("swept payload"), std::string::npos))) << found.transcript();

    const auto fixed = home.xlings({"self", "doctor", "--fix", "-y"});
    expect(eq(fixed.exit_code, 0)) << why(fixed);
    // The directory is a fresh install's: the sweep's files are gone, the
    // package's own is back.
    expect(!static_cast<bool>(fs::exists(payload / "zlib-1.3.2.tar.gz"))) << fixed.transcript();
    expect(!static_cast<bool>(fs::exists(payload / "zlib-1.3.2.tar.gz.lock"))) << fixed.transcript();
    expect(fatal(static_cast<bool>(fs::exists(payload / "bin/swept")))) << fixed.transcript();
    expect(ne(tk::read_file(payload / "bin/swept").find("echo swept"), std::string::npos));

    const auto again = home.xlings({"self", "doctor"});
    expect(eq(again.exit_code, 0)) << again.transcript();
    expect(eq(again.transcript().find("swept payload"), std::string::npos)) << again.transcript();
}};

// The installer, not the recipe, deletes the directory a removal takes out:
// after the hook, whatever the hook did. A recipe whose hook reclaims nothing
// leaves nothing behind.
Suite DoctorSweptUnregistered__RemovalDeletesTheDirectoryAfterTheHook{"DoctorSweptUnregistered.RemovalDeletesTheDirectoryAfterTheHook", tag{"area:xim"}, clause{"DOCTOR-SWEPT-UNREGISTERED"}, cap::xlings_bin, [] {
    auto home = seeded_home();
    const auto payload = home.dir() / "data/xpkgs/fixture-x-swept/1.0.0";
    tk::write_file(payload / "bin/swept", "stale\n");
    tk::write_file(payload / "leftover.txt", "x");
    const auto removed = home.xlings({"remove", "fixture:swept@1.0.0", "--force", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(!static_cast<bool>(fs::exists(payload))) << removed.transcript();
}};
