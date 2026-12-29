// The themes xlings ships can be read by mcpplibs.cliui, whose format and colours are its own to test.
import std;
import mcpplibs.cliui.theme.json;
import xlings.core.xself.theme_resources;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace theme = mcpplibs::cliui::theme;

// What xlings ships under a name the library has built in is the same theme: `mono` is one thing in every
// program that is drawn by it.
UTest Theme__AShippedThemeIsTheOneOfItsName{"Theme.AShippedThemeIsTheOneOfItsName", [] {
    std::set<std::string> names;
    for (const auto& [name, text] : xlings::xself::theme_resources::files) {
        const auto read = theme::load_from_json(text, theme::builtin_default());
        expect(read.issues.empty()) << name;
        const auto* built = theme::find(read.theme.name);
        expect(fatal(built != nullptr)) << name;
        expect(read.theme.dark == built->dark) << name;
        expect(read.theme.light == built->light) << name;
        expect(read.theme.icons == built->icons) << name;
        names.insert(read.theme.name);
    }
    expect(eq(names, std::set<std::string>{"high-contrast", "indigo", "mono"}));
}};
