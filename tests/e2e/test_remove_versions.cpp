import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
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

// A package with the given versions. `withLib` gives it a lib/ directory: a
// consumer's record then carries libdirs (it links it).
void write_pkg(const fs::path& repo, std::string_view name,
               std::vector<std::string> versions, bool withLib,
               std::string_view dep = {}) {
    std::string keys;
    for (const auto& v : versions) keys += std::format("['{}'] = {{}}, ", v);
    const auto deps = dep.empty() ? std::string{} : std::format("deps = {{'{}'}}, ", dep);
    tk::write_file(repo / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name),
                   std::format(R"LUA(
        package = {{
            spec = '1', name = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
            programs = {{'{0}'}},
            xpm = {{linux = {{{1}{2}}}, macosx = {{{1}{2}}}, windows = {{{1}{2}}}}}
        }}
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            local dir = pkginfo.install_dir()
            os.mkdir(path.join(dir, 'bin'))
            io.writefile(path.join(dir, 'bin', '{0}'), '#!/bin/sh\necho {0}\n')
            {3}
            return true
        end
        function config()
            xvm.add('{0}', {{bindir = path.join(pkginfo.install_dir(), 'bin')}})
            return true
        end
        function uninstall()
            xvm.remove('{0}')
            return true
        end
    )LUA", name, deps, keys,
           withLib ? "os.mkdir(path.join(dir, 'lib')); io.writefile(path.join(dir, 'lib', 'lib.so'), 'x')"
                   : ""));
}

tk::Home seeded_home(std::string_view name, const std::function<void(const fs::path&)>& recipes) {
    auto home = tk::Home::isolated(name);
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    recipes(repo);
    tk::write_file(home.dir() / ".xlings.json", fixture_indexes(repo).dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(eq(home.xlings({"self", "init"}).exit_code, 0));
    return home;
}

fs::path payload(const tk::Home& home, std::string_view name, std::string_view version) {
    return home.dir() / "data" / "xpkgs" / std::format("fixture-x-{}", name) / version;
}

}  // namespace

// The remove guard asks about the VERSION being removed. A dependent that
// resolved another version is not affected; one that is bound to this version
// (the default) runs on exactly it and blocks (design 2026-12-14 D103); one that
// follows the scope's version is satisfied by another installed version in its
// range; one that links the payload blocks.
E2E RemoveVersions__OnlyARemovalThatBreaksADependentIsRefused{"RemoveVersions.OnlyARemovalThatBreaksADependentIsRefused", tag{"area:xim"}, clause{"XIM-REMOVE-GUARD-VERSION"}, cap::xlings_bin, [] {
    auto home = seeded_home("remove-guard-version", [](const fs::path& repo) {
        write_pkg(repo, "tool", {"1.0.0", "2.0.0"}, false);
        write_pkg(repo, "runner", {"1.0.0"}, false, "fixture:tool");
        write_pkg(repo, "libz", {"1.0.0", "2.0.0"}, true);
        write_pkg(repo, "linker", {"1.0.0"}, false, "fixture:libz@1.0.0");
    });
    for (const auto* t : {"fixture:tool@1.0.0", "fixture:tool@2.0.0", "fixture:runner@1.0.0",
                          "fixture:libz@2.0.0", "fixture:linker@1.0.0"}) {
        auto r = home.xlings({"install", t, "-y"});
        expect(fatal(eq(r.exit_code, 0))) << t << "\n" << r.transcript();
    }

    // runner resolved one version of `tool`; the other is not its business.
    const auto ranOn = nlohmann::json::parse(
        tk::read_file(payload(home, "runner", "1.0.0") / ".xlings-resolution.json"));
    const auto recorded = ranOn["deps"][0]["version"].get<std::string>();
    const auto other = recorded == "1.0.0" ? "2.0.0" : "1.0.0";
    auto ok = home.xlings({"remove", std::format("fixture:tool@{}", other), "-y"});
    expect(eq(ok.exit_code, 0)) << ok.transcript();
    expect(!static_cast<bool>(fs::exists(payload(home, "tool", other)))) << ok.transcript();

    // The one it is bound to: refused, and by whom.
    auto bound = home.xlings({"remove", std::format("fixture:tool@{}", recorded), "-y"});
    expect(eq(bound.exit_code, 2)) << bound.transcript();
    expect(ne(bound.transcript().find("is bound to it"), std::string::npos)) << bound.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "tool", recorded)))) << bound.transcript();

    // The scope says runner follows: the last version leaves it with none, refused, and why.
    tk::write_file(home.dir() / "xlings.toml", "[bindings.runner]\ntool = \"follow\"\n");
    auto last = home.xlings({"remove", std::format("fixture:tool@{}", recorded), "-y"});
    expect(eq(last.exit_code, 2)) << last.transcript();
    expect(ne(last.transcript().find("no other installed version"), std::string::npos))
        << last.transcript();
    tk::write_file(home.dir() / "xlings.toml", "");

    // linker links libz 1.0.0: removing 2.0.0 is not its business ...
    auto unrelated = home.xlings({"remove", "fixture:libz@2.0.0", "-y"});
    expect(eq(unrelated.exit_code, 0)) << unrelated.transcript();
    // ... removing 1.0.0 is, and the event says it is a link.
    auto linked = home.xlings({"--agent", "remove", "fixture:libz@1.0.0", "-y"});
    expect(eq(linked.exit_code, 2)) << linked.transcript();
    expect(ne(linked.transcript().find("links it"), std::string::npos)) << linked.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "libz", "1.0.0"))));
}};

// `remove <name> --older-than V` removes what is older and unused, and keeps
// -- saying why -- what is active somewhere. --dry-run and an agent without -y
// change nothing.
E2E RemoveVersions__OlderThanRemovesWhatNothingUsesAndSaysWhatStays{"RemoveVersions.OlderThanRemovesWhatNothingUsesAndSaysWhatStays", tag{"area:xim"}, clause{"XIM-REMOVE-OLDER-THAN"}, cap::xlings_bin, [] {
    auto home = seeded_home("remove-older-than", [](const fs::path& repo) {
        write_pkg(repo, "tool", {"1.0.0", "1.1.0", "1.2.0", "2.0.0"}, false);
    });
    for (const auto* v : {"1.0.0", "1.1.0", "1.2.0", "2.0.0"}) {
        auto r = home.xlings({"install", std::format("fixture:tool@{}", v), "-y", "--no-declare"});
        expect(fatal(eq(r.exit_code, 0))) << v << "\n" << r.transcript();
    }
    expect(fatal(eq(home.xlings({"use", "tool", "1.1.0"}).exit_code, 0)));
    auto made = home.xlings({"subos", "new", "other", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    auto there = home.xlings({"install", "fixture:tool@1.0.0", "--subos", "other", "-y"});
    expect(fatal(eq(there.exit_code, 0))) << there.transcript();
    auto usedThere = home.xlings({"use", "tool", "1.0.0"}, {{"XLINGS_ACTIVE_SUBOS", "other"}});
    expect(fatal(eq(usedThere.exit_code, 0))) << usedThere.transcript();

    auto dry = home.xlings({"remove", "tool", "--older-than", "2.0.0", "--dry-run"});
    expect(eq(dry.exit_code, 0)) << dry.transcript();
    const auto plan = dry.transcript();
    expect(ne(plan.find("remove  1.2.0"), std::string::npos)) << plan;
    expect(ne(plan.find("active in subos 'other'"), std::string::npos)) << plan;
    expect(ne(plan.find("active in subos 'default'"), std::string::npos)) << plan;
    expect(static_cast<bool>(fs::exists(payload(home, "tool", "1.2.0")))) << plan;

    auto agent = home.xlings({"--agent", "remove", "tool", "--older-than", "2.0.0"});
    expect(eq(agent.exit_code, 2)) << agent.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "tool", "1.2.0")))) << agent.transcript();

    auto done = home.xlings({"remove", "tool", "--older-than", "2.0.0", "-y"});
    expect(eq(done.exit_code, 0)) << done.transcript();
    expect(!static_cast<bool>(fs::exists(payload(home, "tool", "1.2.0")))) << done.transcript();
    for (const auto* v : {"1.0.0", "1.1.0", "2.0.0"}) {
        expect(static_cast<bool>(fs::exists(payload(home, "tool", v)))) << v << "\n" << done.transcript();
    }
    const auto log = tk::read_file(home.dir() / "logs" / "destructive.ndjson");
    expect(ne(log.find("--older-than 2.0.0"), std::string::npos)) << log;
}};

// `remove <name> --unused` is the same without the bound: every version nothing uses, whatever its age,
// and what is active in a subos stays with the reason said. --dry-run and an agent without -y change
// nothing.
E2E RemoveVersions__UnusedRemovesEveryVersionNothingUses{"RemoveVersions.UnusedRemovesEveryVersionNothingUses", tag{"area:xim"}, clause{"XIM-REMOVE-UNUSED"}, cap::xlings_bin, [] {
    auto home = seeded_home("remove-unused", [](const fs::path& repo) {
        write_pkg(repo, "tool", {"1.0.0", "1.1.0", "1.2.0", "2.0.0"}, false);
    });
    for (const auto* v : {"1.0.0", "1.1.0", "1.2.0", "2.0.0"}) {
        auto r = home.xlings({"install", std::format("fixture:tool@{}", v), "-y", "--no-declare"});
        expect(fatal(eq(r.exit_code, 0))) << v << "\n" << r.transcript();
    }
    expect(fatal(eq(home.xlings({"use", "tool", "1.1.0"}).exit_code, 0)));
    auto made = home.xlings({"subos", "new", "other", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    auto there = home.xlings({"install", "fixture:tool@1.0.0", "--subos", "other", "-y"});
    expect(fatal(eq(there.exit_code, 0))) << there.transcript();
    auto usedThere = home.xlings({"use", "tool", "1.0.0"}, {{"XLINGS_ACTIVE_SUBOS", "other"}});
    expect(fatal(eq(usedThere.exit_code, 0))) << usedThere.transcript();

    auto dry = home.xlings({"remove", "tool", "--unused", "--dry-run"});
    expect(eq(dry.exit_code, 0)) << dry.transcript();
    const auto plan = dry.transcript();
    expect(ne(plan.find("remove  2.0.0"), std::string::npos)) << plan;
    expect(ne(plan.find("remove  1.2.0"), std::string::npos)) << plan;
    expect(ne(plan.find("active in subos 'other'"), std::string::npos)) << plan;
    expect(ne(plan.find("active in subos 'default'"), std::string::npos)) << plan;
    expect(static_cast<bool>(fs::exists(payload(home, "tool", "2.0.0")))) << plan;

    auto agent = home.xlings({"--agent", "remove", "tool", "--unused"});
    expect(eq(agent.exit_code, 2)) << agent.transcript();
    expect(ne(agent.transcript().find("--unused -y"), std::string::npos)) << agent.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "tool", "2.0.0")))) << agent.transcript();

    auto done = home.xlings({"remove", "tool", "--unused", "-y"});
    expect(eq(done.exit_code, 0)) << done.transcript();
    for (const auto* v : {"1.2.0", "2.0.0"})
        expect(!static_cast<bool>(fs::exists(payload(home, "tool", v)))) << v << "\n" << done.transcript();
    for (const auto* v : {"1.0.0", "1.1.0"})
        expect(static_cast<bool>(fs::exists(payload(home, "tool", v)))) << v << "\n" << done.transcript();
    const auto log = tk::read_file(home.dir() / "logs" / "destructive.ndjson");
    expect(ne(log.find("--unused"), std::string::npos)) << log;

    // Nothing left that nothing uses: said, and exit 0.
    auto again = home.xlings({"remove", "tool", "--unused", "-y"});
    expect(eq(again.exit_code, 0)) << again.transcript();
    expect(ne(again.transcript().find("0 version(s) nothing uses"), std::string::npos)) << again.transcript();
}};

// #708: a known project whose directory is gone uses nothing -- its entry is
// forgotten and the removal goes on; one whose state cannot be read stops the
// command before anything is removed, naming the file (design 2026-11-27 §6.2).
E2E RemoveVersions__OlderThanForgetsAGoneProjectAndStopsOnAnUnreadableOne{"RemoveVersions.OlderThanForgetsAGoneProjectAndStopsOnAnUnreadableOne", tag{"area:xim"}, clause{"REMOVE-OLDER-THAN-STATE"}, cap::xlings_bin, [] {
    auto home = seeded_home("remove-older-than-projects", [](const fs::path& repo) {
        write_pkg(repo, "tool", {"1.0.0", "2.0.0"}, false);
    });
    for (const auto* v : {"1.0.0", "2.0.0"}) {
        auto r = home.xlings({"install", std::format("fixture:tool@{}", v), "-y", "--no-declare"});
        expect(fatal(eq(r.exit_code, 0))) << v << "\n" << r.transcript();
    }
    expect(fatal(eq(home.xlings({"use", "tool", "2.0.0"}).exit_code, 0)));
    const auto gone = (home.root() / "gone-project").generic_string();
    const auto broken = home.root() / "broken-project";
    tk::write_file(broken / ".xlings" / ".xlings.json", "{ not json");
    const auto config = home.dir() / ".xlings.json";
    auto json = nlohmann::json::parse(tk::read_file(config));
    json["knownProjects"] = {{gone, {{"lastSeen", "2026-01-01T00:00:00Z"}}},
                             {broken.generic_string(), {{"lastSeen", "2026-01-01T00:00:00Z"}}}};
    tk::write_file(config, json.dump(2));

    auto stopped = home.xlings({"remove", "tool", "--older-than", "2.0.0", "-y"});
    const auto out = stopped.transcript();
    expect(ne(stopped.exit_code, 0)) << out;
    expect(ne(out.find("cannot be read"), std::string::npos)) << out;
    expect(ne(out.find("broken-project"), std::string::npos)) << out;
    expect(eq(out.find("internal error"), std::string::npos)) << out;
    expect(static_cast<bool>(fs::exists(payload(home, "tool", "1.0.0")))) << out;

    fs::remove_all(broken);
    auto done = home.xlings({"remove", "tool", "--older-than", "2.0.0", "-y"});
    const auto doneOut = done.transcript();
    expect(eq(done.exit_code, 0)) << doneOut;
    expect(ne(doneOut.find("no longer exist and were forgotten"), std::string::npos)) << doneOut;
    expect(!static_cast<bool>(fs::exists(payload(home, "tool", "1.0.0")))) << doneOut;
    const auto after = nlohmann::json::parse(tk::read_file(config));
    expect(!static_cast<bool>(after.contains("knownProjects") && after["knownProjects"].contains(gone))) << after.dump(2);
}};

// `remove` takes one package (#754). A second word that is an installed
// package and not a version of the first is a second package: a usage error,
// exit 2, naming both ways to say it -- it used to remove "ripgrep@gh" and
// answer that it was not found, the plan line saying `ripgrep@gh@gh`.
E2E RemoveVersions__ASecondPackageIsAUsageErrorAndAVersionIsSaidOnce{"RemoveVersions.ASecondPackageIsAUsageErrorAndAVersionIsSaidOnce", tag{"area:xim"}, clause{"REMOVE-ONE-PACKAGE"}, cap::xlings_bin, [] {
    auto home = seeded_home("remove-one-package", [](const fs::path& repo) {
        write_pkg(repo, "ripgrep", {"1.0.0"}, false);
        write_pkg(repo, "gh", {"1.0.0"}, false);
    });
    for (const auto* t : {"fixture:ripgrep@1.0.0", "fixture:gh@1.0.0"}) {
        auto r = home.xlings({"install", t, "-y"});
        expect(fatal(eq(r.exit_code, 0))) << t << "\n" << r.transcript();
    }
    auto two = home.xlings({"remove", "ripgrep", "gh", "-y"});
    expect(eq(two.exit_code, 2)) << two.transcript();
    expect(ne(two.transcript().find("`xlings remove ripgrep` and `xlings remove gh`"), std::string::npos))
        << two.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "ripgrep", "1.0.0"))));
    expect(static_cast<bool>(fs::exists(payload(home, "gh", "1.0.0"))));

    // A version that is not there: the plan line names it once.
    auto missing = home.xlings({"remove", "ripgrep", "9.9.9", "-y"});
    expect(eq(missing.transcript().find("@9.9.9@9.9.9"), std::string::npos)) << missing.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "ripgrep", "1.0.0"))));

    // The positional version still removes that version.
    auto version = home.xlings({"remove", "ripgrep", "1.0.0", "-y"});
    expect(eq(version.exit_code, 0)) << version.transcript();
    expect(!static_cast<bool>(fs::exists(payload(home, "ripgrep", "1.0.0")))) << version.transcript();
}};

// An aggregate entry (xim:gcc on Windows): it declares a program and registers nothing; the package
// its deps choose registers that program, the entry's own name, at the same version. Its removal
// removes it, and the chosen package's registration stays -- it was refused as "selected version is
// owned by provider 'fixture:ccimpl', not 'fixture:cc'".
E2E RemoveVersions__AnAggregateEntryIsRemovedAndItsChoiceStays{"RemoveVersions.AnAggregateEntryIsRemovedAndItsChoiceStays", tag{"area:xim"}, clause{"REMOVE-AGGREGATE-ENTRY"}, cap::xlings_bin, [] {
    auto home = seeded_home("remove-aggregate", [](const fs::path& repo) {
        tk::write_file(repo / "pkgs" / "c" / "ccimpl.lua", R"LUA(
        package = {
            spec = '1', name = 'ccimpl', type = 'package', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } }
        }
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
            io.writefile(path.join(pkginfo.install_dir(), 'bin', 'cc'), '#!/bin/sh\necho cc\n')
            return true
        end
        function config()
            xvm.add('cc', { bindir = path.join(pkginfo.install_dir(), 'bin') })
            return true
        end
        function uninstall() xvm.remove('cc'); return true end
    )LUA");
        tk::write_file(repo / "pkgs" / "c" / "cc.lua", R"LUA(
        package = {
            spec = '1', name = 'cc', type = 'package', archs = {'x86_64', 'aarch64'},
            programs = {'cc'},
            xpm = {
                linux   = { ['1.0.0'] = { deps = { runtime = { 'fixture:ccimpl@1.0.0' } } } },
                macosx  = { ['1.0.0'] = { deps = { runtime = { 'fixture:ccimpl@1.0.0' } } } },
                windows = { ['1.0.0'] = { deps = { runtime = { 'fixture:ccimpl@1.0.0' } } } },
            }
        }
        function install() return true end
        function config() return true end
        function uninstall() return true end
    )LUA");
    });
    auto installed = home.xlings({"install", "fixture:cc@1.0.0", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = home.dir() / "subos" / "default" / "bin" / (tk::is_windows ? "cc.exe" : "cc");
    expect(fatal(static_cast<bool>(fs::exists(shim)))) << installed.transcript();

    auto removed = home.xlings({"remove", "fixture:cc@1.0.0", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(eq(removed.transcript().find("owned by provider"), std::string::npos)) << removed.transcript();
    expect(static_cast<bool>(fs::exists(shim))) << "the chosen package's program went with the aggregate\n"
                                                << removed.transcript();
    expect(static_cast<bool>(fs::exists(payload(home, "ccimpl", "1.0.0"))));
}};
