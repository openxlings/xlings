// The upgrade a user does not notice, and the failure that stays small.
//
// docs/specs/upgrade-and-compatibility.md: the first command of a new client
// that changes the home (and succeeds) runs its upgrade steps by itself and
// records them; what it cannot do
// is said once, with its command; an older client says how to go back. And a
// broken piece of state is one failure domain: every command still runs, the
// broken piece is named with its fix, and nothing else is lost.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

tk::Home initialised(std::string_view name) {
    auto home = tk::Home::isolated(name);
    auto made = home.xlings({"self", "init"});
    expect(eq(made.exit_code, 0)) << made.transcript();
    return home;
}

Json config_of(const tk::Home& home) {
    return Json::parse(tk::read_file(home.dir() / ".xlings.json"));
}

void set_upgraded_to(const tk::Home& home, std::string_view version) {
    auto doc = config_of(home);
    doc["upgrade"] = {{"to", version}};
    tk::write_file(home.dir() / ".xlings.json", doc.dump());
}

}  // namespace

E2E Upgrade__TheFirstCommandOfANewClientUpgradesTheHomeByItselfAndSaysNothing{"Upgrade.TheFirstCommandOfANewClientUpgradesTheHomeByItselfAndSaysNothing", tag{"area:self"}, clause{"UPGRADE-LADDER"}, cap::xlings_bin, [] {
    auto home = initialised("upgrade-silent");
    set_upgraded_to(home, "2026.1.1.1");
    // A read-only command leaves the home as it is, the upgrade record too.
    auto looked = home.xlings({"list"});
    expect(eq(looked.exit_code, 0)) << looked.transcript();
    expect(eq(config_of(home)["upgrade"].value("to", ""), "2026.1.1.1"));
    // The first one that changes it upgrades it, after it succeeded.
    auto first = home.xlings({"subos", "new", "probe"});
    expect(eq(first.exit_code, 0)) << first.transcript();
    expect(eq(first.transcript().find("could not fix by itself"), std::string::npos)) << first.transcript();
    expect(eq(first.transcript().find("self.upgrade"), std::string::npos)) << first.transcript();
    const auto record = config_of(home)["upgrade"];
    expect(eq(record.value("from", ""), "2026.1.1.1")) << record.dump();
    expect(ne(record.value("to", ""), "2026.1.1.1")) << record.dump();
    expect(static_cast<bool>(record["pending"].empty())) << record.dump();
    expect(ne(tk::read_file(home.dir() / "logs" / "upgrade.ndjson").find("2026.1.1.1"), std::string::npos));
}};

E2E Upgrade__WhatItCannotDoByItselfIsSaidOnceWithItsCommand{"Upgrade.WhatItCannotDoByItselfIsSaidOnceWithItsCommand", tag{"area:self"}, clause{"UPGRADE-PENDING-ONCE"}, cap::xlings_bin, [] {
    auto home = initialised("upgrade-pending");
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    tk::write_file(home.dir() / "subos" / "other" / ".xlings.json", "{not json");
    set_upgraded_to(home, "2026.1.1.1");
    auto first = home.xlings({"subos", "new", "probe"});
    const auto out = first.transcript();
    expect(eq(first.exit_code, 0)) << "the command asked for still ran\n" << out;
    expect(ne(out.find("1 problem(s) in this home it could not fix by itself"), std::string::npos)) << out;
    expect(ne(out.find("xlings self doctor --fix"), std::string::npos)) << out;
    // The default says how many and the one command; the items are in the
    // log (and in `-v`), not on the screen.
    expect(eq(out.find("subos 'other'"), std::string::npos)) << out;
    expect(ne(out.find("upgrade.ndjson"), std::string::npos)) << out;
    expect(ne(tk::read_file(home.dir() / "logs" / "upgrade.ndjson").find("subos 'other'"), std::string::npos));
    auto second = home.xlings({"subos", "new", "probe2"});
    expect(eq(second.transcript().find("could not fix by itself"), std::string::npos))
        << "said once\n" << second.transcript();
    expect(eq(config_of(home)["upgrade"]["pending"].size(), 1u));
}};

E2E Upgrade__VerboseNamesTheItemsTheDefaultOnlyCounts{"Upgrade.VerboseNamesTheItemsTheDefaultOnlyCounts", tag{"area:self"}, clause{"UPGRADE-PENDING-ONCE"}, cap::xlings_bin, [] {
    auto home = initialised("upgrade-verbose");
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    tk::write_file(home.dir() / "subos" / "other" / ".xlings.json", "{not json");
    set_upgraded_to(home, "2026.1.1.1");
    auto first = home.xlings({"subos", "new", "probe", "-v"});
    expect(eq(first.exit_code, 0)) << first.transcript();
    expect(ne(first.transcript().find("subos 'other'"), std::string::npos)) << first.transcript();
}};

// A home with no upgrade record has never been through the ladder: what it
// finds was already there, and is not said as something this version did.
E2E Upgrade__AHomeWithoutARecordReportsWhatWasAlreadyThere{"Upgrade.AHomeWithoutARecordReportsWhatWasAlreadyThere", tag{"area:self"}, clause{"UPGRADE-FIRST-RECORD"}, cap::xlings_bin, [] {
    auto home = initialised("upgrade-first-record");
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    tk::write_file(home.dir() / "subos" / "other" / ".xlings.json", "{not json");
    auto doc = config_of(home);
    doc.erase("upgrade");
    doc.erase("verifiedBy");
    doc["version"] = "0.4.40";
    tk::write_file(home.dir() / ".xlings.json", doc.dump());
    auto first = home.xlings({"subos", "new", "probe"});
    const auto out = first.transcript();
    expect(eq(first.exit_code, 0)) << out;
    expect(ne(out.find("already there before this version"), std::string::npos)) << out;
    expect(eq(out.find("from 0.4.40"), std::string::npos)) << out;
    expect(eq(out.find("or go back"), std::string::npos)) << out;
    expect(static_cast<bool>(config_of(home)["upgrade"].value("first_record", false)));
}};

E2E Upgrade__AnOlderClientChangesNothingAndSaysHowToGoBack{"Upgrade.AnOlderClientChangesNothingAndSaysHowToGoBack", tag{"area:self"}, clause{"UPGRADE-DOWNGRADE"}, cap::xlings_bin, [] {
    auto home = initialised("upgrade-downgrade");
    set_upgraded_to(home, "2099.1.1.1");
    auto first = home.xlings({"subos", "new", "probe"});
    expect(eq(first.exit_code, 0)) << first.transcript();
    expect(ne(first.transcript().find("last upgraded by xlings 2099.1.1.1"), std::string::npos))
        << first.transcript();
    expect(ne(first.transcript().find("xlings self update"), std::string::npos)) << first.transcript();
    expect(eq(config_of(home)["upgrade"].value("to", ""), "2099.1.1.1")) << "the record is the newer one's";
}};

// One broken file, one failure domain: every command still runs and names
// it with the fix; the fix keeps the file and rebuilds what can be derived.
E2E FaultIsolation__ABrokenHomeConfigIsNamedByEveryCommandAndRebuiltByTheFix{"FaultIsolation.ABrokenHomeConfigIsNamedByEveryCommandAndRebuiltByTheFix", tag{"area:self"}, clause{"FAULT-HOME-CONFIG"}, cap::xlings_bin, [] {
    auto home = initialised("fault-home-config");
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    tk::write_file(home.dir() / ".xlings.json", "{\"mirror\": \"GLOBAL\", oops");
    for (auto args : {std::vector<std::string>{"--version"}, {"list"}, {"config"}, {"subos", "list"}}) {
        auto r = home.xlings(args);
        expect(eq(r.exit_code, 0)) << args[0] << "\n" << r.transcript();
        if (args[0] != "--version") {
            expect(ne(r.transcript().find(".xlings.json is not readable JSON"), std::string::npos))
                << args[0] << "\n" << r.transcript();
            expect(ne(r.transcript().find("xlings self doctor --fix"), std::string::npos)) << r.transcript();
        }
    }
    auto doctor = home.xlings({"self", "doctor"});
    expect(ne(doctor.exit_code, 0)) << doctor.transcript();
    expect(ne(doctor.transcript().find("home config"), std::string::npos)) << doctor.transcript();

    auto fixed = home.xlings({"self", "doctor", "--fix"});
    expect(ne(fixed.transcript().find("rebuilt"), std::string::npos)) << fixed.transcript();
    bool kept = false;
    for (const auto& e : fs::directory_iterator(home.dir()))
        kept = kept || e.path().filename().string().starts_with(".xlings.json.corrupt-");
    expect(static_cast<bool>(kept)) << "the broken file is kept beside the new one";
    const auto doc = config_of(home);
    expect(static_cast<bool>(doc["subos"].contains("other"))) << doc.dump();
    auto after = home.xlings({"list"});
    expect(eq(after.transcript().find("not readable JSON"), std::string::npos)) << after.transcript();
}};

// What `config` says it set is in the file: it said so before, and then could not write it.
E2E FaultIsolation__ASettingIsSaidOnceItIsWritten{"FaultIsolation.ASettingIsSaidOnceItIsWritten", tag{"area:self"}, clause{"FAULT-HOME-CONFIG"}, cap::xlings_bin, [] {
    auto home = initialised("setting-written");
    const auto config = home.dir() / ".xlings.json";
    auto r = home.xlings({"config", "--mirror", "CN"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.transcript().find("mirror = CN"), std::string::npos)) << r.transcript();
    expect(eq(config_of(home).value("mirror", ""), std::string("CN")));
    // One in force is said and not written again.
    const auto written = fs::last_write_time(config);
    expect(eq(home.xlings({"config", "--mirror", "CN"}).exit_code, 0));
    expect(fs::last_write_time(config) == written);

    fs::permissions(home.dir(), fs::perms::owner_read | fs::perms::owner_exec);
    const bool refused = !std::ofstream(home.dir() / "probe");
    r = home.xlings({"config", "--mirror", "GLOBAL"});
    fs::permissions(home.dir(), fs::perms::owner_all);
    if (!refused) skip("this user writes where the permissions refuse it");
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(eq(r.transcript().find("mirror = GLOBAL"), std::string::npos)) << r.transcript();
    expect(eq(config_of(home).value("mirror", ""), std::string("CN")));
}};

E2E FaultIsolation__AFieldOfTheWrongShapeIsOneFindingNotAnEmptyHome{"FaultIsolation.AFieldOfTheWrongShapeIsOneFindingNotAnEmptyHome", tag{"area:self"}, clause{"FAULT-HOME-CONFIG"}, cap::xlings_bin, [] {
    auto home = initialised("fault-home-field");
    auto doc = config_of(home);
    doc["subos"] = Json::array({"default"});
    tk::write_file(home.dir() / ".xlings.json", doc.dump());
    auto r = home.xlings({"list"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.transcript().find("`subos` is an array, not an object"), std::string::npos)) << r.transcript();
    (void)home.xlings({"self", "doctor", "--fix"});
    expect(static_cast<bool>(config_of(home)["subos"].is_object())) << config_of(home).dump();
    expect(eq(config_of(home).value("mirror", ""), doc.value("mirror", ""))) << "the rest of the file stays";
}};

// A SubOS whose state cannot be read is that SubOS's problem: the others,
// and the commands that do not need it, carry on.
E2E FaultIsolation__AnUnreadableSubosStopsNothingElse{"FaultIsolation.AnUnreadableSubosStopsNothingElse", tag{"area:subos"}, clause{"FAULT-ISOLATION"}, cap::xlings_bin, [] {
    auto home = initialised("fault-subos");
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "third"}).exit_code, 0)));
    tk::write_file(home.dir() / "subos" / "other" / ".xlings.json", "{not json");
    for (auto args : {std::vector<std::string>{"list"}, {"list", "--all"}, {"subos", "list"},
                      {"subos", "info", "third"}, {"config"}}) {
        auto r = home.xlings(args);
        expect(eq(r.exit_code, 0)) << args[0] << "\n" << r.transcript();
    }
    auto doctor = home.xlings({"self", "doctor"});
    expect(ne(doctor.transcript().find("subos 'other'"), std::string::npos)) << doctor.transcript();
}};

// An index cache written somewhere else -- shipped inside a release, carried
// along with a moved home -- names recipe files outside this index. It is
// rebuilt, not trusted: trusted, it sent every install to a path that was not
// there (or, on one CI runner, not readable).
E2E FaultIsolation__AnIndexCacheWrittenElsewhereIsRebuiltNotTrusted{"FaultIsolation.AnIndexCacheWrittenElsewhereIsRebuiltNotTrusted", tag{"area:xim"}, clause{"FAULT-ISOLATION"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("fault-index-cache");
    const auto primary = home.root() / "primary";
    const auto repo = home.root() / "index";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(repo / "pkgs/h/hello.lua", R"LUA(
package = { spec = '1', name = 'hello', description = 'hi', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
function install() return true end
)LUA");
    // Keyed like an artifact index (a release ships one), so its cache is trusted.
    tk::write_file(repo / ".xlings-index-version", "fixture-1\n");
    tk::write_file(home.dir() / ".xlings.json", Json{{"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", Json::array({{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
                                     {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}}.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"info", "fixture:hello"}).exit_code, 0)));
    // Elsewhere, and not readable: what the cache of a release names on a
    // machine where its build directory exists and belongs to someone else.
    const auto elsewhere = home.root() / "locked";
    fs::create_directories(elsewhere / "build");
    std::vector<fs::path> caches;
    for (const auto& e : fs::recursive_directory_iterator(home.root()))
        if (e.path().filename() == ".xlings-index-cache.json") caches.push_back(e.path());
    expect(fatal(!static_cast<bool>(caches.empty()))) << "a git index leaves a cache";
    std::string sample = "fixture:hello";
    for (const auto& cache : caches) {
        auto text = tk::read_file(cache);
        const auto repo = cache.parent_path().string();
        for (auto at = text.find(repo); at != std::string::npos; at = text.find(repo, at + 1))
            text.replace(at, repo.size(), (elsewhere / "build" / "index").string());
        tk::write_file(cache, text);
    }
    fs::permissions(elsewhere, fs::perms::none);
    auto r = home.xlings({"info", sample});
    expect(eq(r.exit_code, 0)) << sample << "\n" << r.transcript();
    expect(eq(r.transcript().find("Permission denied"), std::string::npos)) << r.transcript();
    fs::permissions(elsewhere, fs::perms::owner_all);
}};

// A declared runtime that is not installed is linked by nothing here (a
// package that links it pulls it in), so it is a notice -- also once the
// home has packages. 2026.10.12.2 still warned as soon as one was active, on
// every fresh home after its first install, and an upgrade reported it.
E2E Upgrade__ADeclaredRuntimeNothingLinksIsANoticeNotAPendingStep{"Upgrade.ADeclaredRuntimeNothingLinksIsANoticeNotAPendingStep", tag{"area:self"}, clause{"UPGRADE-LADDER"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("upgrade-runtime-notice");
    const auto primary = home.root() / "primary";
    const auto repo = home.root() / "index";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(repo / "pkgs/t/tool.lua", R"LUA(
package = { spec = '1', name = 'tool', archs = {'x86_64', 'aarch64'}, programs = {'tool'},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
    io.writefile(path.join(pkginfo.install_dir(), 'bin', 'tool'), '#!/bin/sh\n')
    return true
end
function config()
    xvm.add('tool', {bindir = path.join(pkginfo.install_dir(), 'bin')})
    return true
end
)LUA");
    tk::write_file(home.dir() / ".xlings.json", Json{{"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", Json::array({{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
                                     {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}}.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    set_upgraded_to(home, "2026.1.1.1");
    auto installed = home.xlings({"install", "fixture:tool@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(installed.transcript().find("could not fix by itself"), std::string::npos))
        << installed.transcript();
    auto doctor = home.xlings({"self", "doctor"});
    expect(eq(doctor.transcript().find("subos runtime"), std::string::npos)) << doctor.transcript();
}};

// A recipe's `xvm.add(package.name)` registers the package's own name at its
// payload's root; its programs are registered under their own names. That is
// not a broken payload: reinstalling changes nothing, and `--fix` once
// "repaired" the same finding on every pass.
E2E Doctor__ThePackagesOwnRegistrationIsNotABrokenProgram{"Doctor.ThePackagesOwnRegistrationIsNotABrokenProgram", tag{"area:self"}, clause{"DOCTOR-REMEDY-CLEARS"}, cap::xlings_bin, [] {
    auto home = initialised("doctor-umbrella");
    const auto payload = home.dir() / "data" / "xpkgs" / "xim-x-umbrella" / "1.0.0";
    fs::create_directories(payload / "bin");
    tk::write_file(payload / "bin" / "umbrella-tool", "#!/bin/sh\nexit 0\n");
    fs::permissions(payload / "bin" / "umbrella-tool", fs::perms::owner_all, fs::perm_options::add);
    auto doc = config_of(home);
    doc["versions"]["umbrella"] = {{"type", "program"}, {"versions", {{"1.0.0", {{"path", payload.string()}}}}}};
    doc["versions"]["umbrella-tool"] = {{"type", "program"},
                                         {"versions", {{"1.0.0", {{"path", (payload / "bin").string()}}}}}};
    tk::write_file(home.dir() / ".xlings.json", doc.dump());
    const auto ws = home.dir() / "subos" / "default" / ".xlings.json";
    auto wsDoc = Json::parse(tk::read_file(ws));
    wsDoc["workspace"]["umbrella"] = "1.0.0";
    wsDoc["workspace"]["umbrella-tool"] = "1.0.0";
    tk::write_file(ws, wsDoc.dump());
    auto checked = home.xlings({"self", "doctor"});
    const auto out = checked.transcript();
    expect(eq(out.find("executable 'umbrella' not found"), std::string::npos)) << out;
}};
