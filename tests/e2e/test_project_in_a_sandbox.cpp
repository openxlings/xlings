// A project in an environment whose home is read-only (design 2026-12-30, D321 to D323): its state is written where the
// project is, the store is asked for the versions it lacks and for nothing else, and the environment's own packages,
// declaration and generations stay what they were. Through 2026.12.29.2 the command went out whole, set up the SubOS
// instead of the project, and said so in one word of its answer; the program was refused after it as before.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.test.support.presenter;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::string recipe(std::string_view name) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['1.0.0'] = {{}}, ['2.0.0'] = {{}}, ['3.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{0}'), '#!/bin/sh\necho {0} ' .. pkginfo.version() .. '\n')
  os.exec('chmod +x ' .. path.join(bin, '{0}'))
  return true
end
function config()
  xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", name);
}

// A home with an index of its own tree, a SubOS `dev` that has demo 1.0.0, and a project beside it.
struct Stage {
    tk::Home home;
    fs::path project = home.root() / "project";

    explicit Stage(std::string_view name) : home(tk::Home::isolated(name)) {
        const auto index = home.root() / "index";
        tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        tk::write_file(index / "pkgs/d/demo.lua", recipe("demo"));
        tk::write_file(index / "pkgs/o/other.lua", recipe("other"));
        auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
        config["xim"] = {{"index-repo", index.generic_string()}};
        config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        tk::place_entry(home.dir() / "bin/xlings");
        home.seed_sandbox_backend();
        does({"self", "init"});
        does({"subos", "new", "dev"});
        does({"install", "demo@1.0.0", "--subos", "dev", "-y"});
        // The index as a home fetches it: its own tree, not a link out of what the sandbox shows.
        const auto held = home.dir() / "data/xim-pkgindex";
        fs::remove(held);
        fs::copy(index, held, fs::copy_options::recursive);
        tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    }
    void does(std::vector<std::string> words) const {
        const auto r = home.xlings(std::move(words));
        expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    }
    // `script` in the project, inside `dev`'s sandbox.
    tk::RunResult inside(std::string_view script, std::vector<std::string> how = {"--sandbox=dev"}) const {
        std::vector<std::string> words{"subos", "exec"};
        words.append_range(how);
        words.append_range(std::vector<std::string>{"--mount", project.string() + ":/work:rw", "--cwd", "/work", "dev", "--", "sh", "-c", std::string(script)});
        return home.xlings(std::move(words));
    }
    // What `dev` runs and what it declares.
    std::string of_dev() const {
        const auto state = Json::parse(tk::read_file(home.dir() / "subos/dev/.xlings.json"), nullptr, false);
        Json active = Json::object();
        const auto workspace = state.value("workspace", Json::object());
        for (auto it = workspace.begin(); it != workspace.end(); ++it)
            if (const auto version = it.value().value("active", ""); !version.empty()) active[it.key()] = version;
        return active.dump() + tk::read_file(home.dir() / "subos/dev/xlings.toml");
    }
};

void a_project_is_worked_on(const Stage& at, std::vector<std::string> how) {
    const auto dev = at.of_dev();
    // The store has 1.0.0 of it alone.
    auto r = at.inside("xlings install -y && demo", how);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(r.out.contains("demo 2.0.0")) << r.transcript();
    expect(fs::exists(at.home.dir() / "data/xpkgs/xim-x-demo/2.0.0/bin/demo")) << "the store did not get the version";
    expect(fs::exists(at.project / "xlings.lock") && fs::exists(at.project / ".xlings/.xlings.json"));
    expect(eq(at.of_dev(), dev)) << "the SubOS runs or declares another thing";

    // Another version is declared by the project's file, and a package the SubOS has none of is found by its name.
    r = at.inside("xlings install demo@3.0.0 -y && demo && xlings install other@1.0.0 -y && other", how);
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(r.out.contains("demo 3.0.0") && r.out.contains("other 1.0.0")) << r.transcript();
    expect(tk::read_file(at.project / "xlings.toml").contains("demo = \"3.0.0\"")) << tk::read_file(at.project / "xlings.toml");

    // What is in the store already is asked of nobody.
    r = at.inside("xlings install demo@2.0.0 -y 2>&1; demo", how);
    expect(r.out.contains("demo 2.0.0") && !r.out.contains("in the store\n")) << r.transcript();

    r = at.inside("xlings remove other -y && ! other", how);
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(!tk::read_file(at.project / "xlings.toml").contains("other")) << tk::read_file(at.project / "xlings.toml");
    expect(fs::exists(at.home.dir() / "data/xpkgs/xim-x-other/1.0.0/bin/other")) << "the store is cleaned outside";
    expect(eq(at.of_dev(), dev));
    // Outside of the project, the same words are of the SubOS.
    r = at.inside("cd / && demo && xlings install demo@2.0.0 --use -y && demo", how);
    expect(r.out.contains("demo 1.0.0") && r.out.contains("demo 2.0.0")) << r.transcript();
}

}  // namespace

E2E ProjectInASandbox__ItsStateIsWrittenWhereItIsAndTheStoreGetsWhatItLacks{"ProjectInASandbox.ItsStateIsWrittenWhereItIsAndTheStoreGetsWhatItLacks", tag{"area:subos"}, tag{"medium"}, clause{"PROJECT-IS-A-VIEW"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    a_project_is_worked_on(Stage("project-inside"), {"--sandbox=dev"});
}};

E2E ProjectInASandbox__TheSameInTheOtherBackEnd{"ProjectInASandbox.TheSameInTheOtherBackEnd", tag{"area:subos"}, tag{"medium"}, clause{"PROJECT-IS-A-VIEW"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, cap::sandbox, resource{"serial:sandbox"}, [] {
    if (const auto why = tk::probe("bwrap")) skip(*why);
    a_project_is_worked_on(Stage("project-inside-bwrap"), {"--sandbox=bwrap"});
}};

E2E ProjectInASandbox__ThePolicyDecidesWhatGoesIntoTheStore{"ProjectInASandbox.ThePolicyDecidesWhatGoesIntoTheStore", tag{"area:subos"}, tag{"medium"}, clause{"PROJECT-IS-A-VIEW"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    const Stage at("project-policy");
    auto r = at.inside("xlings install -y", {"--sandbox=dev", "--fetch", "ask"});
    expect(eq(r.exit_code, 75)) << r.transcript();
    expect(!fs::exists(at.project / "xlings.lock") && !fs::exists(at.home.dir() / "data/xpkgs/xim-x-demo/2.0.0")) << r.transcript();
    const auto queued = Json::parse(at.home.xlings({"subos", "requests", "dev", "--json"}).out, nullptr, false);
    expect(queued.dump().contains("xim:demo@2.0.0")) << queued.dump();
    r = at.inside("xlings install -y", {"--sandbox=dev", "--fetch", "deny"});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(!fs::exists(at.project / "xlings.lock")) << r.transcript();
}};

E2E ProjectInASandbox__APackageOfAnIndexTheProjectNamesIsNotFetchedOutside{"ProjectInASandbox.APackageOfAnIndexTheProjectNamesIsNotFetchedOutside", tag{"area:subos"}, tag{"medium"}, clause{"PROJECT-IS-A-VIEW"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    const Stage at("project-own-index");
    // Anyone inside can write this file: its hook would run outside, as the owner.
    const auto index = at.project / "index";
    tk::write_file(index / "pkgs/m/mine.lua", recipe("mine") + std::format("\nos.exec('touch {}')\n", (at.home.root() / "ran-outside").string()));
    tk::write_file(at.project / "xlings.toml", "[dependencies]\n\"own:mine\" = \"1.0.0\"\n\n[[index]]\nname = \"own\"\nurl = \"index\"\n");
    const auto r = at.inside("xlings install -y");
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(r.transcript().contains("own:mine@1.0.0 is of an index this project names")) << r.transcript();
    expect(!fs::exists(at.home.root() / "ran-outside")) << "the project's recipe ran outside";
    expect(!fs::exists(at.home.dir() / "data/xpkgs/own-x-mine")) << r.transcript();
}};

E2E ProjectInASandbox__WhatGoesIntoTheStoreIsNoNewContentOfASystem{"ProjectInASandbox.WhatGoesIntoTheStoreIsNoNewContentOfASystem", tag{"area:subos"}, tag{"medium"}, clause{"STORE-ADD-SELECTS-NOTHING"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("store-add");
    tk::place_entry(home.dir() / "bin/xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    auto owner = Json::parse(xlings::test::root_owner());
    owner["enters"] = "owner";
    expect(fatal(eq(home.xlings({"subos", "new", "box", "--rootfs", "--owner", owner.dump()}).exit_code, 0)));
    const auto box = home.dir() / "subos/box";
    const auto generation = tk::read_file(box / "content/current");
    const auto r = home.xlings({"__store-add", "xim:fixture-tool@1.0.0"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(fs::exists(home.dir() / "data/xpkgs/xim-x-fixture-tool/1.0.0")) << r.transcript();
    expect(eq(tk::read_file(box / "content/current"), generation)) << "a generation in which nothing differs";
    expect(!fs::exists(box / "xlings.toml") || !tk::read_file(box / "xlings.toml").contains("fixture-tool")) << "the store's addition was declared";
    expect(r.transcript().contains("in the store") && !r.transcript().contains("in subos")) << r.transcript();
}};
