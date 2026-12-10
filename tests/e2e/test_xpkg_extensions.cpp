// A recipe's extensions (xpkg spec, "extensions"; design 2026-10-19 §8):
// namespaced data for other programs, which xlings keeps and hands on as the
// recipe wrote it -- in package_info and in search results -- with the
// recipe's status beside it.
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

nlohmann::json data_of(const tk::RunResult& r, std::string_view kind) {
    for (const auto& j : r.json_lines())
        if (j.value("kind", "") == "data" && j.value("dataKind", "") == kind) return j["payload"];
    return {};
}

}  // namespace

Suite XpkgExtensions__ARecipesExtensionsAndStatusAreHandedOnAsWritten{"XpkgExtensions.ARecipesExtensionsAndStatusAreHandedOnAsWritten", tag{"area:xim"}, clause{"XPKG-EXTENSIONS"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("xpkg-extensions");
    const auto primary = home.root() / "primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(primary / "pkgs/l/labwc.lua", R"LUA(
package = { spec = '1', name = 'labwc', namespace = 'luban', description = 'a desktop', type = 'package',
            status = 'stable', categories = {'luban-desktop'}, archs = {'x86_64', 'aarch64'},
            extensions = { luban = { tier = 2, title = { en = 'labwc', zh = 'labwc' }, highlights = { 'foot' } } },
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
)LUA");
    tk::write_file(primary / "pkgs/p/plain.lua", R"LUA(
package = { spec = '1', name = 'plain', description = 'nothing extra', type = 'package', categories = {'luban-desktop'},
            archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
)LUA");
    const nlohmann::json config{
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array(
            {{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));

    const auto info = home.xlings({"interface", "package_info", "--args", R"({"target":"luban:labwc"})"});
    expect(fatal(eq(info.exit_code, 0))) << info.transcript();
    const auto pkg = data_of(info, "info_panel")["package"];
    expect(eq(pkg.value("status", ""), "stable")) << pkg.dump();
    expect(fatal(static_cast<bool>(pkg.contains("extensions")))) << pkg.dump();
    expect(eq(pkg["extensions"]["luban"]["tier"], 2));
    expect(eq(pkg["extensions"]["luban"]["title"]["zh"], "labwc"));
    expect(eq(pkg["extensions"]["luban"]["highlights"], nlohmann::json::array({"foot"})));

    const auto found = home.xlings({"interface", "search_packages", "--args", R"({"keyword":"","category":"luban-desktop"})"});
    expect(fatal(eq(found.exit_code, 0))) << found.transcript();
    const auto packages = data_of(found, "packages");
    expect(fatal(static_cast<bool>(packages.is_array()))) << found.out;
    bool sawLabwc = false, sawPlain = false;
    for (const auto& p : packages) {
        if (p.value("name", "") == "labwc") {
            sawLabwc = true;
            expect(eq(p.value("status", ""), "stable"));
            expect(eq(p["extensions"]["luban"]["tier"], 2)) << p.dump();
        } else if (p.value("name", "") == "plain") {
            sawPlain = true;
            expect(eq(p.value("status", ""), "dev"));
            expect(!static_cast<bool>(p.contains("extensions"))) << "none written, none handed on: " << p.dump();
        }
    }
    expect(static_cast<bool>(sawLabwc && sawPlain)) << packages.dump();

    // A person's info shows them only with -v, by namespace.
    const auto quiet = home.xlings({"info", "luban:labwc"});
    expect(eq(quiet.out.find("extensions"), std::string::npos)) << quiet.out;
    const auto verbose = home.xlings({"info", "luban:labwc", "-v"});
    expect(ne(verbose.out.find("extensions"), std::string::npos)) << verbose.out;
}};

// A program reads which versions a package has as data (design 2026-10-23
// part 3, U5: the rootfs self-update fixture picks the release before its
// candidate this way, not by reading the recipe's text).
Suite XpkgExtensions__PackageInfoListsThePlatformsVersionsNewestFirst{"XpkgExtensions.PackageInfoListsThePlatformsVersionsNewestFirst", tag{"area:xim"}, clause{"IFACE-PACKAGE-VERSIONS"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("package-versions");
    const auto primary = home.root() / "primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(primary / "pkgs/t/tool.lua", R"LUA(
package = { spec = '1', name = 'tool', description = 'a tool', type = 'package', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['latest'] = { ref = '2026.1.9.1' }, ['2026.1.9.1'] = {}, ['2026.1.10.2'] = {}, ['2026.1.10.1'] = {} },
                    macosx = { ['latest'] = { ref = '2026.1.9.1' }, ['2026.1.9.1'] = {} },
                    windows = { ['latest'] = { ref = '2026.1.9.1' }, ['2026.1.9.1'] = {} } } }
)LUA");
    const nlohmann::json config{
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array(
            {{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));

    const auto info = home.xlings({"interface", "package_info", "--args", R"({"target":"xim:tool","platform":"linux"})"});
    expect(fatal(eq(info.exit_code, 0))) << info.transcript();
    const auto pkg = data_of(info, "info_panel")["package"];
    expect(eq(pkg.value("version", ""), "2026.1.9.1")) << "latest resolves to its ref: " << pkg.dump();
    expect(eq(pkg["versions"], nlohmann::json::array({"2026.1.10.2", "2026.1.10.1", "2026.1.9.1"}))) << pkg.dump();

    const auto mac = home.xlings({"interface", "package_info", "--args", R"({"target":"xim:tool","platform":"macosx"})"});
    expect(fatal(eq(mac.exit_code, 0))) << mac.transcript();
    expect(eq(data_of(mac, "info_panel")["package"]["versions"], nlohmann::json::array({"2026.1.9.1"})));
}};
