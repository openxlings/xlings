// What a payload keeps of the recipe it was installed with (design 2026-11-27
// §20.1, #743): the recipe as an index of one, and the closure of the index
// libs it imports -- a lib's own imports included, each once, a name that is
// not a lib of the index left out.
import xlings.test.support;
import std;
import xlings.platform;
import xlings.subos.door;
import xlings.core.xim.payload;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace xim = xlings::xim;

namespace {

fs::path scratch(std::string_view name) {
    const auto dir = fs::temp_directory_path() / std::format("xlings-kept-{}-{}", name,
        std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(dir);
    return dir;
}

}  // namespace

UTest KeptRecipe__TheLibsAreTheClosureOfWhatTheRecipeImports{"KeptRecipe.TheLibsAreTheClosureOfWhatTheRecipeImports", tag{"area:xim"}, clause{"XPKG-SNAPSHOT-LIBS"}, [] {
    const auto dir = scratch("closure");
    const auto libs = dir / "libs";
    tk::write_file(libs / "a.lua", "import(\"xim.pkgindex.b\")\nreturn {}\n");
    tk::write_file(libs / "b.lua", "import(\"xim.pkgindex.a\")\nimport(\"xim.pkgindex.c.d\")\nreturn {}\n");
    tk::write_file(libs / "c.d.lua", "return {}\n");
    tk::write_file(libs / "unused.lua", "return {}\n");
    const auto recipe = "import(\"xim.libxpkg.pkginfo\")\nimport(\"xim.pkgindex.a\")\n"
                        "-- xim.pkgindex.gone is not a lib of this index\n";
    expect(eq(xim::imported_libs(recipe, libs), (std::vector<std::string>{"a", "b", "c.d"})));
    expect(static_cast<bool>(xim::imported_libs(recipe, {}).empty()));
    fs::remove_all(dir);
}};

UTest KeptRecipe__KeepingReplacesEitherLayoutWithTheIndexOfOne{"KeptRecipe.KeepingReplacesEitherLayoutWithTheIndexOfOne", tag{"area:xim"}, clause{"XPKG-SNAPSHOT-LIBS"}, [] {
    const auto dir = scratch("layout");
    const auto payload = dir / "payload";
    const auto libs = dir / "libs";
    tk::write_file(libs / "a.lua", "return {}\n");
    tk::write_file(payload / ".xpkg.lua", "-- an older client's copy\n");
    expect(eq(xim::kept_recipe(payload).value(), payload / ".xpkg.lua"));

    const std::string text = "import(\"xim.pkgindex.a\")\n";
    expect(fatal(static_cast<bool>(xim::keep_recipe(payload, text, fs::path("p") / "probe.lua", libs))));
    const auto kept = payload / ".xpkg" / "pkgs" / "p" / "probe.lua";
    expect(eq(xim::kept_recipe(payload).value(), kept));
    expect(eq(tk::read_file(kept), text));
    expect(static_cast<bool>(fs::is_regular_file(payload / ".xpkg" / "libs" / "a.lua")));
    expect(!static_cast<bool>(fs::exists(payload / ".xpkg.lua")));

    // What else .xpkg/ holds (a completion adapter) stays the same file: a
    // hard link placed from it (Windows) still names it, so removal finds it.
    const auto adapter = payload / ".xpkg" / "completion" / "bash" / "probe";
    tk::write_file(adapter, "complete -F _probe probe\n");
    const auto placed = dir / "placed-probe";
    fs::create_hard_link(adapter, placed);

    // Kept again (a reinstall): the previous copy is replaced, not merged.
    expect(fatal(static_cast<bool>(xim::keep_recipe(payload, "-- no imports\n", fs::path("p") / "probe.lua", libs))));
    expect(!static_cast<bool>(fs::exists(payload / ".xpkg" / "libs" / "a.lua")));
    expect(static_cast<bool>(fs::equivalent(placed, adapter))) << "the adapter was copied, not carried";
    for (const auto& e : fs::directory_iterator(payload)) {
        expect(!static_cast<bool>(e.path().filename().string().starts_with(".xpkg.new-"))) << e.path();
        expect(!static_cast<bool>(e.path().filename().string().starts_with(".xpkg.old-"))) << e.path();
    }
    fs::remove_all(dir);
}};

UTest KeptRecipe__AKeptRecipeThatCannotBeReadIsAnErrorNotNone{"KeptRecipe.AKeptRecipeThatCannotBeReadIsAnErrorNotNone", tag{"area:xim"}, clause{"XPKG-SNAPSHOT-LIBS"}, only{mcpplibs::mtest::platform::linux}, [] {
    const auto dir = scratch("unreadable");
    const auto payload = dir / "payload";
    expect(!static_cast<bool>(xim::kept_recipe(payload).value().has_value()));   // kept none
    tk::write_file(payload / ".xpkg" / "pkgs" / "p" / "probe.lua", "-- the recipe\n");
    tk::write_file(payload / ".xpkg" / "pkgs" / "q" / "other.lua", "-- another\n");
    const auto two = xim::kept_recipe(payload);
    expect(fatal(!static_cast<bool>(two)));
    expect(ne(two.error().find("not one"), std::string::npos)) << two.error();
    fs::remove_all(payload / ".xpkg" / "pkgs" / "q");
    fs::permissions(payload / ".xpkg" / "pkgs", fs::perms::none);
    const auto unreadable = xim::kept_recipe(payload);
    fs::permissions(payload / ".xpkg" / "pkgs", fs::perms::owner_all);
    if (xlings::subos::door::is_admin()) skip((std::ostringstream{} << "root reads any directory").str());
    expect(fatal(!static_cast<bool>(unreadable)));
    expect(ne(unreadable.error().find("cannot read the kept recipe"), std::string::npos)) << unreadable.error();

    // A lib that cannot be read fails the keeping; the copy in place stays whole.
    const auto libs = dir / "libs";
    tk::write_file(libs / "b.lua", "import(\"xim.pkgindex.c\")\nreturn {}\n");
    tk::write_file(libs / "c.lua", "return {}\n");
    fs::permissions(libs / "c.lua", fs::perms::none);
    const auto kept = xim::keep_recipe(payload, "import(\"xim.pkgindex.b\")\n", fs::path("p") / "probe.lua", libs);
    fs::permissions(libs / "c.lua", fs::perms::owner_all);
    expect(!static_cast<bool>(kept));
    expect(eq(tk::read_file(payload / ".xpkg" / "pkgs" / "p" / "probe.lua"), "-- the recipe\n"));
    fs::remove_all(dir);
}};
