// Namespaces an index reserves (design 2026-10-18 §4.2): a package another
// index publishes in one is not taken, and is named with its recipe; packages
// in the index's own namespaces, and anyone's elsewhere, are as before.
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

std::string recipe(std::string_view name, std::string_view ns, std::string_view description) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{}', namespace = '{}', description = '{}', type = 'package',
            archs = {{'x86_64', 'aarch64'}},
            xpm = {{ linux = {{ ['1.0.0'] = {{}} }}, macosx = {{ ['1.0.0'] = {{}} }}, windows = {{ ['1.0.0'] = {{}} }} }} }}
)LUA", name, ns, description);
}

}  // namespace

Suite IndexNamespaces__AReservedNamespaceIsTakenFromItsOwnIndexOnly{"IndexNamespaces.AReservedNamespaceIsTakenFromItsOwnIndexOnly", tag{"area:xim"}, clause{"LUBAN-NAMESPACE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("index-namespaces");
    const auto primary = home.root() / "primary", other = home.root() / "other";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(primary / "index-compat.json", R"({"namespaces": {"reserved": ["luban"]}})");
    tk::write_file(primary / "pkgs/luban/core.lua", recipe("core", "luban", "the official one"));
    tk::write_file(other / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(other / "pkgs/luban/desktop.lua", recipe("desktop", "luban", "a squatter"));
    tk::write_file(other / "pkgs/m/myos.lua", recipe("myos", "other", "its own"));
    const nlohmann::json config{
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array(
            {{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}},
             {{"name", "other"}, {"url", other.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));

    auto own = home.xlings({"info", "luban:core"});
    expect(eq(own.exit_code, 0)) << own.transcript();
    expect(ne(own.out.find("the official one"), std::string::npos)) << own.transcript();

    auto squat = home.xlings({"info", "luban:desktop"});
    expect(ne(squat.exit_code, 0)) << "another index's package in a reserved namespace\n" << squat.transcript();
    const auto said = squat.transcript();
    expect(ne(said.find("luban:desktop"), std::string::npos)) << said;
    expect(ne(said.find("desktop.lua"), std::string::npos)) << "the recipe is named\n" << said;
    expect(ne(said.find("namespace 'luban'"), std::string::npos)) << said;

    auto theirs = home.xlings({"info", "other:myos"});
    expect(eq(theirs.exit_code, 0)) << theirs.transcript();
    expect(ne(theirs.out.find("its own"), std::string::npos)) << theirs.transcript();
}};

// What a coordinate is, as data (design 2026-10-18 §5.3): package_info says
// its namespace, index, type and categories; a search by category finds what
// a recipe lists (Luban's desktops: luban-desktop), for a person and a program.
Suite IndexNamespaces__APackageIsDescribedAsDataAndFoundByCategory{"IndexNamespaces.APackageIsDescribedAsDataAndFoundByCategory", tag{"area:xim"}, clause{"LUBAN-DIST-XPKG"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("index-categories");
    const auto primary = home.root() / "primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    auto with = [](std::string_view name, std::string_view type, std::string_view categories) {
        return std::format(R"LUA(
package = {{ spec = '1', name = '{}', namespace = 'luban', description = 'the {}', type = '{}',
            categories = {{ {} }}, archs = {{'x86_64', 'aarch64'}},
            xpm = {{ linux = {{ ['1.0.0'] = {{}} }}, macosx = {{ ['1.0.0'] = {{}} }}, windows = {{ ['1.0.0'] = {{}} }} }} }}
)LUA", name, name, type, categories);
    };
    tk::write_file(primary / "pkgs/luban/labwc.lua", with("labwc", "package", "'desktop', 'luban-desktop'"));
    tk::write_file(primary / "pkgs/luban/kde.lua", with("kde", "package", "'luban-desktop'"));
    tk::write_file(primary / "pkgs/luban/foot.lua", with("foot", "package", "'terminal'"));
    tk::write_file(primary / "pkgs/luban/core.lua", with("core", "subos", "'subos'"));
    tk::write_file(primary / "pkgs/luban/tiny.lua", R"LUA(
package = { spec = '1', name = 'tiny', namespace = 'luban', description = 'the tiny', type = 'subos',
            categories = { 'subos' }, xpm = { linux = { ['2.0.0'] = {} } } }
)LUA");
    const nlohmann::json config{
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array(
            {{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));

    auto desktops = home.xlings({"search", "--category", "luban-desktop"});
    expect(fatal(eq(desktops.exit_code, 0))) << desktops.transcript();
    expect(ne(desktops.out.find("luban:labwc"), std::string::npos)) << desktops.out;
    expect(ne(desktops.out.find("luban:kde"), std::string::npos)) << desktops.out;
    expect(eq(desktops.out.find("luban:foot"), std::string::npos)) << desktops.out;
    expect(ne(home.xlings({"search"}).exit_code, 0)) << "neither a keyword nor a category";

    // The same through the interface, as data.
    auto found = home.xlings({"interface", "search_packages", "--args", R"({"keyword":"","category":"luban-desktop"})"});
    expect(fatal(eq(found.exit_code, 0))) << found.transcript();
    expect(ne(found.out.find("\"dataKind\":\"packages\""), std::string::npos)) << found.out;
    auto info = home.xlings({"interface", "package_info", "--args", R"({"target":"luban:core"})"});
    expect(fatal(eq(info.exit_code, 0))) << info.transcript();
    nlohmann::json described;
    std::istringstream in(info.out);
    for (std::string line; std::getline(in, line);) {
        auto j = nlohmann::json::parse(line, nullptr, false);
        if (j.is_object() && j.value("dataKind", "") == "info_panel") {
            auto payload = j["payload"].is_string() ? nlohmann::json::parse(j["payload"].get<std::string>()) : j["payload"];
            described = payload["package"];
        }
    }
    expect(fatal(static_cast<bool>(described.is_object()))) << info.out;
    expect(eq(described["namespace"], "luban"));
    expect(eq(described["type"], "subos"));
    expect(eq(described["index"], std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)));
    expect(eq(described["categories"], nlohmann::json::array({"subos"})));
    expect(eq(described["version"], "1.0.0"));

    // Another platform's build, described from any host (luban on a PC or a
    // Mac asks about a Linux system its carrier makes).
    auto linux_build = home.xlings({"interface", "package_info", "--args", R"({"target":"luban:tiny","platform":"linux"})"});
    expect(eq(linux_build.exit_code, 0)) << linux_build.transcript();
    expect(ne(linux_build.out.find("\"version\":\"2.0.0\""), std::string::npos)) << linux_build.out;
    auto windows_build = home.xlings({"interface", "package_info", "--args", R"({"target":"luban:tiny","platform":"windows"})"});
    expect(ne(windows_build.exit_code, 0)) << windows_build.transcript();
    expect(ne(windows_build.out.find("no build for windows"), std::string::npos)) << windows_build.out;
}};

// A package of a namespace other than the default is kept under a version key
// that names the namespace ("luban:1.0.0"); removing it by its name, or its
// bare one, removes that package (it once asked for luban:luban:tool).
Suite IndexNamespaces__APackageOfAnotherNamespaceIsRemovedByItsName{"IndexNamespaces.APackageOfAnotherNamespaceIsRemovedByItsName", tag{"area:xim"}, clause{"LUBAN-NAMESPACE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("index-namespace-remove");
    const auto primary = home.root() / "primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(primary / "pkgs/luban/tool.lua", R"LUA(
package = { spec = '1', name = 'tool', namespace = 'luban', description = 'a tool', type = 'package',
            archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install() os.mkdir(pkginfo.install_dir()); return true end
function config() xvm.add('tool'); return true end
function uninstall() xvm.remove('tool'); return true end
)LUA");
    const nlohmann::json config{
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array(
            {{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    for (const auto* name : {"luban:tool", "tool"}) {
        auto installed = home.xlings({"install", "luban:tool", "-y"});
        expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
        auto removed = home.xlings({"remove", name, "-y"});
        expect(eq(removed.exit_code, 0)) << name << "\n" << removed.transcript();
        expect(eq(removed.transcript().find("luban:luban"), std::string::npos)) << removed.transcript();
    }
}};

