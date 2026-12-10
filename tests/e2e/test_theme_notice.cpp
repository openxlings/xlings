import xlings.test.support;
import std;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

// A configured theme that is not there is said once, not on every command;
// another value asks again; inside an environment (a SubOS view, a Luban
// root) the default is used without a word -- the home's theme files are not
// projected there, and it is not where a theme is configured.
Suite ThemeNotice__AMissingThemeIsSaidOnceAndNeverInsideAnEnvironment{"ThemeNotice.AMissingThemeIsSaidOnceAndNeverInsideAnEnvironment", tag{"area:cli"}, clause{"UX-THEME-ONCE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("theme-once");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto config = home.dir() / ".xlings.json";
    auto set_theme = [&](std::string_view value) {
        auto doc = nlohmann::json::parse(tk::read_file(config));
        doc["theme"] = value;
        tk::write_file(config, doc.dump());
    };
    constexpr std::string_view said = "configured theme file is not there";

    set_theme("solarized");
    auto first = home.xlings({"config"});
    expect(ne(first.transcript().find(said), std::string::npos)) << first.transcript();
    auto second = home.xlings({"config"});
    expect(eq(second.transcript().find(said), std::string::npos)) << second.transcript();

    set_theme("another-missing");
    auto inside = home.xlings({"config"}, {{"XLINGS_SUBOS_MODE", "overlay"}});
    expect(eq(inside.transcript().find(said), std::string::npos)) << inside.transcript();
    auto outside = home.xlings({"config"});
    expect(ne(outside.transcript().find(said), std::string::npos)) << outside.transcript();
}};
