// The local index is an overlay with provenance, three verbs, and a GC of the
// recipes the synced index has caught up with (E2E-101 of 2026.9.12, once
// local_overlay_test.sh; #592). A real machine had 159 recipes in its overlay,
// 157 byte-identical to what the synced index shipped -- each a bare name
// resolving ambiguously, with no command to list, attribute or clear them.
import std;
import xlings.test.support;
import xlings.test.support.home_contract;
import xlings.libs.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;
namespace hc = home_contract;

namespace {

constexpr std::string_view kMake = R"LUA(package = {
    spec = "1",
    name = "make",
    description = "GNU Make — tool which controls the generation of executables from source files",
    type = "package", archs = {"x86_64", "aarch64"}, status = "stable",
    xpm = {
        linux   = { ["latest"] = { ref = "4.3" }, ["4.3"] = {}, ["4.4"] = {} },
        macosx  = { ["latest"] = { ref = "4.3" }, ["4.3"] = {}, ["4.4"] = {} },
        windows = { ["latest"] = { ref = "4.3" }, ["4.3"] = {}, ["4.4"] = {} },
    },
}
function install() return true end
)LUA";

// A recipe of the overlay only, of type config.
std::string local_only(std::string_view name, std::string_view what) {
    return std::format(R"LUA(package = {{
    spec = "1", name = "{}", description = "an overlay fixture: {}",
    type = "config", archs = {{"x86_64", "aarch64"}}, status = "dev",
    xpm = {{
        linux   = {{ ["latest"] = {{ ref = "1.0.0" }}, ["1.0.0"] = {{}} }},
        macosx  = {{ ["latest"] = {{ ref = "1.0.0" }}, ["1.0.0"] = {{}} }},
        windows = {{ ["latest"] = {{ ref = "1.0.0" }}, ["1.0.0"] = {{}} }},
    }},
}}
function install() return true end
function config() return true end
function uninstall() return true end
)LUA", name, what);
}

std::string replaced(std::string text, std::string_view from, std::string_view to) {
    for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
    return text;
}

// The line of `config --list-xpkg` for a recipe ("<name> ..."), or empty.
std::string row(const tk::RunResult& r, std::string_view name) {
    std::istringstream in(hc::plain(r.transcript()));
    for (std::string line; std::getline(in, line);)
        if (line.starts_with(std::string(name) + " ")) return line;
    return {};
}

}  // namespace

Suite LocalOverlay__ProvenanceVerbsAndTheGcOfWhatTheIndexCaughtUpWith{"LocalOverlay.ProvenanceVerbsAndTheGcOfWhatTheIndexCaughtUpWith", tag{"area:xim"}, clause{"LOCAL-OVERLAY"}, cap::xlings_bin, [] {
    auto home = hc::seeded("local-overlay", {{"make", std::string(kMake)}});
    const auto upstream = hc::recipe_file(hc::index_of(home), "make");
    const auto overlay = home.dir() / "data" / "xim-pkgindex-local" / "pkgs";
    const auto local = home.root() / "local-src";
    const auto run = [&](std::vector<std::string> args) {
        return home.xlings(std::move(args), {{"XLINGS_NON_INTERACTIVE", "1"}});
    };
    expect(fatal(eq(run({"update"}).exit_code, 0)));

    // S1: a byte-identical file is refused, and nothing lands in the overlay.
    auto r = run({"config", "--add-xpkg", upstream.string()});
    expect(static_cast<bool>(hc::has_nocase(r.transcript(), "identical"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(overlay / "m" / "make.lua")));

    // S2: a modified copy (same version, other bytes) is added, and listed
    // as modified.
    tk::write_file(local / "make.lua", replaced(std::string(kMake), "GNU Make —", "GNU Make (local variant) —"));
    r = run({"config", "--add-xpkg", (local / "make.lua").string()});
    expect(static_cast<bool>(hc::has_nocase(r.transcript(), "add xpkg"))) << r.transcript();
    expect(static_cast<bool>(fs::exists(overlay / "m" / "make.lua")));
    r = run({"config", "--list-xpkg"});
    expect(static_cast<bool>(hc::has_nocase(row(r, "make"), "modified"))) << r.transcript();

    // S3: the synced index moving to a newer version makes it behind.
    tk::write_file(upstream, replaced(replaced(std::string(kMake), "ref = \"4.3\"", "ref = \"4.4\""),
                                      "GNU Make —", "GNU Make v4.4 —"));
    expect(fatal(eq(run({"update"}).exit_code, 0)));
    r = run({"config", "--list-xpkg"});
    expect(static_cast<bool>(hc::has_nocase(row(r, "make"), "behind"))) << r.transcript();

    // S4: `--clear-xpkg stale` removes it.
    r = run({"config", "--clear-xpkg", "stale"});
    expect(static_cast<bool>(hc::has(r.transcript(), "make"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(overlay / "m" / "make.lua")));
    expect(static_cast<bool>(row(run({"config", "--list-xpkg"}), "make").empty()));

    // S5: `--remove-xpkg` deletes a unique entry by name; an unknown name
    // fails.
    tk::write_file(local / "zz-uniquepkg.lua", local_only("zz-uniquepkg", "exists only locally"));
    r = run({"config", "--add-xpkg", (local / "zz-uniquepkg.lua").string()});
    expect(static_cast<bool>(hc::has_nocase(r.transcript(), "add xpkg"))) << r.transcript();
    r = run({"config", "--list-xpkg"});
    expect(static_cast<bool>(hc::has_nocase(row(r, "zz-uniquepkg"), "unique"))) << r.transcript();
    r = run({"config", "--remove-xpkg", "zz-uniquepkg"});
    expect(static_cast<bool>(hc::has(r.transcript(), "zz-uniquepkg"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(overlay / "z" / "zz-uniquepkg.lua")));
    expect(ne(run({"config", "--remove-xpkg", "no-such-package"}).exit_code, 0));

    // S5c: a recipe dropped into pkgs/ with no add-xpkg (the shape every
    // build before 2026.9.12 left) is listed as untracked and removed by name.
    tk::write_file(overlay / "z" / "zz-untrackedpkg.lua", local_only("zz-untrackedpkg", "dropped in"));
    r = run({"config", "--list-xpkg"});
    expect(static_cast<bool>(hc::has_nocase(row(r, "zz-untrackedpkg"), "untracked"))) << r.transcript();
    r = run({"config", "--remove-xpkg", "zz-untrackedpkg"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(static_cast<bool>(hc::has(r.transcript(), "zz-untrackedpkg"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(overlay / "z" / "zz-untrackedpkg.lua")));

    // S6: `update` removes, unasked, an entry that has become identical to
    // the synced index.
    const auto synced = tk::read_file(upstream);
    tk::write_file(local / "make.lua", replaced(synced, "GNU Make v4.4 —", "GNU Make v4.4 (about to converge) —"));
    r = run({"config", "--add-xpkg", (local / "make.lua").string()});
    expect(static_cast<bool>(hc::has_nocase(r.transcript(), "add xpkg"))) << r.transcript();
    tk::write_file(overlay / "m" / "make.lua", synced);
    r = run({"update"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(static_cast<bool>(hc::has_nocase(r.transcript(), "identical to the synced index were removed"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(overlay / "m" / "make.lua")));

    // S7: an untracked recipe is collected when identical ...
    tk::write_file(overlay / "m" / "make.lua", synced);
    r = run({"config", "--list-xpkg"});
    expect(static_cast<bool>(hc::has_nocase(row(r, "make"), "untracked"))) << r.transcript();
    r = run({"update"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(static_cast<bool>(hc::has_nocase(r.transcript(), "identical to the synced index were removed"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(overlay / "m" / "make.lua")));
    // ... and survives, listed, when modified.
    tk::write_file(overlay / "m" / "make.lua", replaced(synced, "GNU Make v4.4 —", "GNU Make v4.4 (untracked, hand-edited) —"));
    r = run({"update"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(!static_cast<bool>(hc::has_nocase(r.transcript(), "identical to the synced index were removed"))) << r.transcript();
    expect(static_cast<bool>(fs::exists(overlay / "m" / "make.lua")));
    r = run({"config", "--list-xpkg"});
    expect(static_cast<bool>(hc::has_nocase(row(r, "make"), "modified"))) << r.transcript();
    expect(static_cast<bool>(hc::has_nocase(row(r, "make"), "untracked"))) << r.transcript();

    // I6: a same-version local duplicate does not print "namespace priority".
    run({"config", "--clear-xpkg", "all"});
    tk::write_file(overlay / "m" / "make.lua", replaced(synced, "GNU Make v4.4 —", "GNU Make v4.4 (local, same version) —"));
    r = run({"info", "make"});
    expect(!static_cast<bool>(hc::has_nocase(r.transcript(), "namespace priority"))) << r.transcript();
}};

// A recipe identical to the index's is named by the namespace it declares,
// and the install it suggests is that full name (#754): `config:<name>`, not
// the index's `xim:<name>`.
Suite LocalOverlay__AnIdenticalRecipeIsNamedByTheNamespaceItDeclares{"LocalOverlay.AnIdenticalRecipeIsNamedByTheNamespaceItDeclares", tag{"area:xim"}, clause{"OVERLAY-IDENTICAL-NAME"}, cap::xlings_bin, [] {
    const auto declared = replaced(local_only("cfgprobe", "a namespaced config"), "type = \"config\",",
                                   "type = \"config\", namespace = \"config\",");
    auto home = hc::seeded("overlay-identical-name", {{"make", std::string(kMake)}, {"cfgprobe", declared}});
    const auto run = [&](std::vector<std::string> args) {
        return home.xlings(std::move(args), {{"XLINGS_NON_INTERACTIVE", "1"}});
    };
    expect(fatal(eq(run({"update"}).exit_code, 0)));

    auto r = run({"config", "--add-xpkg", hc::recipe_file(hc::index_of(home), "cfgprobe").string()});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(static_cast<bool>(hc::has(r.transcript(), "identical to config:cfgprobe"))) << r.transcript();
    expect(static_cast<bool>(hc::has(r.transcript(), "xlings install config:cfgprobe"))) << r.transcript();
    expect(!static_cast<bool>(hc::has(r.transcript(), "xim:cfgprobe"))) << r.transcript();

    // Without a declared namespace it is the index's.
    r = run({"config", "--add-xpkg", hc::recipe_file(hc::index_of(home), "make").string()});
    expect(static_cast<bool>(hc::has(r.transcript(), "identical to xim:make"))) << r.transcript();
    expect(static_cast<bool>(hc::has(r.transcript(), "xlings install xim:make"))) << r.transcript();
}};
