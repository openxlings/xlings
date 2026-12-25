// What `update` and `remove` do to a declaration, and what `self doctor` and `list` say of one that is not
// met (docs/specs/xlings-toml.md XT-38, XT-48, XT-49; design 2026-12-23 D218 to D220): a person's own SubOS
// follows the command, a project's file is its people's and is left as it is.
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

// A package of 1.0.0 and 2.0.0 whose program (of its name, or `program`) prints that name and the version.
std::string recipe_(std::string_view name, std::string_view program = {}) {
    if (program.empty()) program = name;
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['latest'] = {{ ref = '2.0.0' }}, ['2.0.0'] = {{}}, ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{1}'), '#!/bin/sh\necho {1} ' .. pkginfo.version() .. '\n')
  os.exec('chmod +x ' .. path.join(bin, '{1}'))
  return true
end
function config()
  xvm.add('{1}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", name, program);
}

struct Place {
    tk::Home home;
    fs::path dir;    // where the commands are given

    tk::RunResult operator()(std::vector<std::string> args) const {
        tk::RunOptions o;
        o.argv = std::move(args);
        o.cwd = dir;
        return home.xlings(std::move(o));
    }
    // What the program prints when it is run by its name there.
    std::string prints(std::string_view name) const {
        tk::RunOptions o;
        o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
        o.env = home.env();
        o.cwd = dir;
        return tk::run(o).out;
    }
    std::string declaration() const { return tk::read_file(fs::exists(dir / "xlings.toml") ? dir / "xlings.toml" : home.dir() / "subos" / "default" / "xlings.toml"); }
    bool stored(std::string_view name, std::string_view version) const { return fs::exists(home.dir() / "data" / "xpkgs" / std::format("xim-x-{}", name) / version); }
};

// A home with an index of `demo` and `tool`, and `project` beside it when it is to declare something.
Place place_(std::string_view name, std::string_view project = {}) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", recipe_("demo"));
    tk::write_file(index / "pkgs" / "t" / "tool.lua", recipe_("tool"));
    // Its program has another name, as `powershell` has `pwsh`: nothing is registered under its own.
    tk::write_file(index / "pkgs" / "w" / "wrapper.lua", recipe_("wrapper", "wrapped"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto dir = home.root() / (project.empty() ? "elsewhere" : "project");
    fs::create_directories(dir);
    if (!project.empty()) tk::write_file(dir / "xlings.toml", project);
    return {std::move(home), dir};
}

bool says(const tk::RunResult& r, std::string_view what) { return r.transcript().contains(what); }
tk::RunResult done(tk::RunResult r) { expect(fatal(eq(r.exit_code, 0))) << r.transcript(); return r; }

}  // namespace

E2E DeclarationFollows__AnUpdateMovesAPersonsPinAndTheFileWithIt{"DeclarationFollows.AnUpdateMovesAPersonsPinAndTheFileWithIt", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = place_("update-own");
    done(at({"install", "demo@1.0.0", "tool@^1", "-y"}));
    expect(at.declaration().contains("demo = \"1.0.0\"")) << at.declaration();
    expect(at.declaration().contains("tool = \"^1\"")) << at.declaration();

    const auto moved = done(at({"update", "demo", "-y"}));
    expect(at.declaration().contains("demo = \"2.0.0\"")) << at.declaration();
    expect(eq(at.prints("demo"), std::string("demo 2.0.0\n")));
    expect(says(moved, "1.0.0 -> 2.0.0") && says(moved, "xlings remove demo@1.0.0")) << moved.transcript();
    const auto lock = tk::read_file(at.home.dir() / "subos" / "default" / "xlings.lock");
    expect(lock.contains("id = \"xim:demo\"\nversion = \"2.0.0\"")) << lock;
    expect(says(done(at({"update", "demo", "-y"})), "already the latest"));

    // A range is a decision: the package stays within it, and what is beyond is named.
    const auto within = done(at({"update", "tool", "-y"}));
    expect(at.declaration().contains("tool = \"^1\"")) << at.declaration();
    expect(eq(at.prints("tool"), std::string("tool 1.0.0\n")));
    expect(says(within, "xlings install tool@2.0.0")) << within.transcript();
}};

E2E DeclarationFollows__AnUpdateLeavesAProjectsFileAndNamesTheNewerVersion{"DeclarationFollows.AnUpdateLeavesAProjectsFileAndNamesTheNewerVersion", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    constexpr std::string_view kFile = "# ours\n[dependencies]\ndemo = \"1.0.0\"   # as the release is built with\n";
    const auto at = place_("update-project", kFile);
    done(at({"install", "-y"}));
    const auto told = done(at({"update", "demo", "-y"}));
    expect(eq(at.declaration(), std::string(kFile)));
    expect(eq(at.prints("demo"), std::string("demo 1.0.0\n")));
    expect(says(told, "xlings install demo@2.0.0")) << told.transcript();
    // The command it names is what declares it.
    done(at({"install", "demo@2.0.0", "-y"}));
    expect(at.declaration().contains("demo = \"2.0.0\"")) << at.declaration();
    expect(eq(at.prints("demo"), std::string("demo 2.0.0\n")));
}};

E2E DeclarationFollows__ARemovalTakesAPersonsDeclarationAlongWhenNothingMeetsIt{"DeclarationFollows.ARemovalTakesAPersonsDeclarationAlongWhenNothingMeetsIt", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = place_("remove-own");
    done(at({"install", "demo@1.0.0", "-y"}));
    done(at({"install", "demo@2.0.0", "-y"}));
    // Another version than the declared one: the file is met, and stays.
    done(at({"remove", "demo@1.0.0", "-y"}));
    expect(at.declaration().contains("demo = \"2.0.0\"")) << at.declaration();
    // The declared one: nothing is left that meets it.
    done(at({"remove", "demo@2.0.0", "-y"}));
    expect(!at.declaration().contains("demo")) << at.declaration();
    const auto doctor = at({"self", "doctor"});
    expect(eq(doctor.exit_code, 0)) << doctor.transcript();
}};

E2E DeclarationFollows__ARemovalLeavesAProjectsFileAndDeletesThePayload{"DeclarationFollows.ARemovalLeavesAProjectsFileAndDeletesThePayload", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-DECLARATION-EDIT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    constexpr std::string_view kFile = "[dependencies]\ndemo = \"1.0.0\"\n";
    const auto at = place_("remove-project", kFile);
    done(at({"install", "-y"}));
    expect(fatal(at.stored("demo", "1.0.0")));
    const auto removed = done(at({"remove", "demo@1.0.0", "-y"}));
    expect(eq(at.declaration(), std::string(kFile)));
    expect(says(removed, "still declared in project project")) << removed.transcript();
    // The project's xlings.toml is no record of what is installed: read as one, it kept every payload.
    expect(!says(removed, "could not be read")) << removed.transcript();
    expect(!at.stored("demo", "1.0.0")) << removed.transcript();
}};

E2E DeclarationFollows__ADoctorInAProjectChecksWhatTheProjectSelects{"DeclarationFollows.ADoctorInAProjectChecksWhatTheProjectSelects", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-PIN-PRECEDENCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = place_("doctor-project", "[dependencies]\ndemo = \"1.0.0\"\n");
    // The environment the project is laid on has a package of its own, whose shim is there and not here.
    done(at.home.xlings({"install", "tool@1.0.0", "-y"}));
    done(at({"install", "-y"}));
    expect(eq(at.prints("tool"), std::string("tool 1.0.0\n"))) << "the environment's program runs in the project";
    const auto well = at({"self", "doctor"});
    expect(eq(well.exit_code, 0)) << well.transcript();
    expect(!says(well, "missing")) << well.transcript();

    done(at({"remove", "demo@1.0.0", "-y"}));
    const auto wanting = at({"self", "doctor"});
    expect(eq(wanting.exit_code, 1)) << wanting.transcript();
    expect(says(wanting, "demo 1.0.0 is declared and not installed") && says(wanting, "xlings install")) << wanting.transcript();
    expect(!says(wanting, "--fix")) << "a repair that cannot help is not proposed\n" << wanting.transcript();
    expect(says(at({"list"}), "not installed · declared"));
    done(at({"install", "-y"}));
    expect(eq(at({"self", "doctor"}).exit_code, 0));
}};

E2E DeclarationFollows__ADoctorAsksWhetherTheDeclaredPackageIsInstalled{"DeclarationFollows.ADoctorAsksWhetherTheDeclaredPackageIsInstalled", tag{"area:scope"}, tag{"medium"}, clause{"SCOPE-PIN-PRECEDENCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    for (const auto* asked : {"1.0.0", "^1"}) {
        const auto at = place_("doctor-other-name", std::format("[dependencies]\nwrapper = \"{}\"\n", asked));
        done(at({"install", "-y"}));
        expect(fatal(at.stored("wrapper", "1.0.0")));
        const auto well = at({"self", "doctor"});
        expect(eq(well.exit_code, 0)) << asked << "\n" << well.transcript();
        expect(!says(well, "not installed") && !says(well, "not registered")) << asked << "\n" << well.transcript();

        done(at({"remove", "wrapper@1.0.0", "-y"}));
        const auto wanting = at({"self", "doctor"});
        expect(eq(wanting.exit_code, 1)) << asked << "\n" << wanting.transcript();
        expect(says(wanting, "is declared and not installed")) << asked << "\n" << wanting.transcript();
    }
}};

// What only a project uses is in use wherever a command is given (docs/specs/store-roots.md §1).
E2E DeclarationFollows__APackageAProjectUsesOutlivesACleanAndARemovalElsewhere{"DeclarationFollows.APackageAProjectUsesOutlivesACleanAndARemovalElsewhere", tag{"area:scope"}, tag{"medium"}, clause{"STORE-GC-REFERENCES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto at = place_("used-by-a-project", "[dependencies]\ndemo = \"1.0.0\"\n");
    const auto project = at.dir;
    done(at({"install", "-y"}));
    at.dir = at.home.root();
    done(at({"self", "clean"}));
    expect(fatal(at.stored("demo", "1.0.0"))) << "the project's package went with a clean";

    done(at({"install", "demo@1.0.0", "-y"}));
    const auto removed = done(at({"remove", "demo", "-y"}));
    expect(says(removed, std::format("project {}", project.string()))) << removed.transcript();
    expect(fatal(at.stored("demo", "1.0.0"))) << "the project's package went with a removal in the home";

    at.dir = project;
    done(at({"remove", "demo", "-y"}));
    expect(!at.stored("demo", "1.0.0")) << "its last user removed it";
}};
