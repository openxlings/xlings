// The version graph through the client (design 2026-12-14, E5, E6): a package's entry names its
// own dependencies, a dependency written as a table is bound, and `use` refuses to leave a version
// that follows a program outside the range it requires, or says once what a bound one is left with.
import luban.testkit;
import luban.testkit.fixture;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.config;
import xlings.core.xim.extract;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xim = xlings::xim;

namespace {

struct Served {
    tk::Home home;
    fs::path primary, index, served;
    tk::fixture::Server server;
};

// <name>-<version>.tar.gz: one directory with bin/<name>.
std::string archive_(const fs::path& served, std::string_view name, std::string_view version) {
    const auto top = std::format("{}-{}", name, version);
    const std::vector<xim::TarEntry> entries{
        {.path = top, .mode = 0755, .directory = true},
        {.path = top + "/bin", .mode = 0755, .directory = true},
        {.path = top + "/bin/" + std::string(name),
         // `caller` runs the program `dep` by its name, as a program that depends on another does.
         .content = name == "caller" ? std::string("#!/bin/sh\nexec dep\n") : std::format("#!/bin/sh\necho {} {}\n", name, version),
         .mode = 0755}};
    const auto file = served / (top + ".tar.gz");
    fs::create_directories(served);
    auto written = xim::write_tar_gz_entries(file, entries);
    if (!written) throw std::runtime_error(written.error());
    return luban::sha256::hex(tk::read_file(file));
}

// A recipe of spec 3 with `versions`, each an archive; `extra` is written in each platform's
// table (its deps), `entry(version)` inside that version's entry.
void recipe_(const Served& s, std::string_view name, const std::vector<std::string>& versions, std::string_view platformDeps,
             const std::function<std::string(const std::string&)>& entry = {}) {
    std::string entries;
    for (const auto& v : versions) {
        const auto sha = archive_(s.served, name, v);
        entries += std::format("['{0}'] = {{ url = '{1}/{2}-{0}.tar.gz', sha256 = {{ x86_64 = '{3}', aarch64 = '{3}' }}{4} }},\n",
                               v, s.server.url(), name, sha, entry ? entry(v) : std::string());
    }
    const auto table = std::format("{{ strip = 1, {} {} }}", platformDeps, entries);
    tk::write_file(s.index / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name), std::format(R"LUA(
package = {{
    spec = '3', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }}, programs = {{ '{0}' }},
    xpm = {{ linux = {1}, macosx = {1}, windows = {1} }},
}}
import('xim.libxpkg.xvm')
function config() xvm.add('{0}') end
)LUA", name, table));
}

std::unique_ptr<Served> serve_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto root = home.root() / "fixture";
    fs::create_directories(root / "served");
    auto server = tk::fixture::Server::start(root / "served");
    if (!server) throw std::runtime_error(server.error());
    auto s = std::make_unique<Served>(Served{std::move(home), root / "primary", root / "index", root / "served", std::move(*server)});
    tk::write_file(s->primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(s->index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    const auto client = "min_client = '2026.12.14.1'";
    recipe_(*s, "dep", {"1.0.0", "2.0.0", "4.0.0"}, "");
    // Follows dep inside its range: a switch outside it is refused.
    recipe_(*s, "follower", {"1.0.0"}, "deps = { runtime = { { 'dep@>=1 <4', bind = 'follow' } } },",
            [&](const std::string&) { return std::string(", ") + client; });
    // Bound by default: a switch outside the range is said once.
    recipe_(*s, "binder", {"1.0.0"}, "deps = { runtime = { 'dep@>=1 <4' } },");
    // Runs the program `dep` by its name: the version it is bound to, on its own PATH.
    recipe_(*s, "caller", {"1.0.0"}, "deps = { runtime = { 'dep@>=1 <4' } },");
    // The platform says ^1, the entry of 2.0.0 says ^2: the entry's deps are the version's.
    recipe_(*s, "versioned", {"1.0.0", "2.0.0"}, "deps = { runtime = { 'dep@^1' } },",
            [&](const std::string& v) { return v == "2.0.0" ? std::string(", ") + client + ", deps = { runtime = { 'dep@^2' } }" : std::string(); });
    const nlohmann::json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", s->primary.generic_string()}}},
        {"index_repos", nlohmann::json::array({
            {{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", s->primary.generic_string()}, {"source", "git"}},
            {{"name", "fixture"}, {"url", s->index.generic_string()}, {"source", "git"}}})}};
    tk::write_file(s->home.dir() / ".xlings.json", config.dump());
    fs::create_directories(s->home.dir() / "bin");
    tk::place_entry(s->home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    const auto init = s->home.xlings({"self", "init"});
    expect(fatal(eq(init.exit_code, 0))) << init.transcript();
    return s;
}

void install_(const Served& s, std::string_view spec) {
    const auto done = s.home.xlings({"install", std::string(spec), "-y", "--no-declare"});
    expect(fatal(eq(done.exit_code, 0))) << done.transcript();
}

}  // namespace

E2E VersionGraph__AnEntrysDepsChooseTheDependencyOfThatVersion{"VersionGraph.AnEntrysDepsChooseTheDependencyOfThatVersion", tag{"area:xvm"}, clause{"XPKG-ENTRY-DEPS"}, cap::xlings_bin, [] {
    auto s = serve_("graph-entry-deps");
    install_(*s, "fixture:dep@1.0.0");
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:versioned@2.0.0");
    // `^2` is the entry's; the platform's `^1` would have taken 1.0.0.
    const auto record = tk::read_file(s->home.dir() / "data" / "xpkgs" / "fixture-x-versioned" / "2.0.0" / ".xlings-resolution.json");
    expect(ne(record.find("\"version\": \"2.0.0\""), std::string::npos)) << record;
    expect(eq(record.find("\"version\": \"1.0.0\""), std::string::npos)) << record;
}};

E2E VersionGraph__ASwitchLeavingAFollowingVersionOutsideItsRangeIsRefused{"VersionGraph.ASwitchLeavingAFollowingVersionOutsideItsRangeIsRefused", tag{"area:xvm"}, clause{"XVGRAPH-USE-FOLLOW"}, clause{"XVGRAPH-DOCTOR"}, cap::xlings_bin, [] {
    auto s = serve_("graph-follow");
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:dep@4.0.0");
    install_(*s, "fixture:follower@1.0.0");
    const auto settle = s->home.xlings({"use", "dep", "2.0.0"});
    expect(fatal(eq(settle.exit_code, 0))) << settle.transcript();

    const auto refused = s->home.xlings({"use", "dep", "4.0.0"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    const auto text = refused.transcript();
    expect(ne(text.find("would leave follower 1.0.0 outside the range it requires"), std::string::npos)) << text;
    expect(ne(text.find("follower"), std::string::npos)) << "the version that would be left is named\n" << text;
    expect(ne(text.find(">=1 <4"), std::string::npos)) << "with the range it requires\n" << text;
    expect(ne(text.find("--force"), std::string::npos) && ne(text.find("subos new"), std::string::npos)) << "and the ways on\n" << text;
    // Nothing changed: dep is still 2.0.0.
    const auto still = s->home.xlings({"use", "dep"});
    expect(ne(still.transcript().find("2.0.0"), std::string::npos)) << still.transcript();

    // `info` says which dependency follows.
    const auto info = s->home.xlings({"info", "fixture:follower"});
    expect(ne(info.transcript().find("dep@>=1 <4 (follow)"), std::string::npos)) << info.transcript();

    const auto forced = s->home.xlings({"use", "dep", "4.0.0", "--force"});
    expect(eq(forced.exit_code, 0)) << forced.transcript();
    // What was forced is what the doctor reports, with the use that answers it.
    const auto doctor = s->home.xlings({"self", "doctor"});
    const auto said = doctor.transcript();
    expect(ne(said.find("follower 1.0.0 follows dep and requires `>=1 <4`, and dep is active at 4.0.0"), std::string::npos)) << said;
    expect(ne(said.find("xlings use dep 2.0.0"), std::string::npos)) << "with the use that answers it\n" << said;
    expect(ne(doctor.exit_code, 0)) << said;
}};

E2E VersionGraph__ASwitchLeavingABoundVersionOutsideItsRangeIsToldOnce{"VersionGraph.ASwitchLeavingABoundVersionOutsideItsRangeIsToldOnce", tag{"area:xvm"}, clause{"XVGRAPH-USE-BOUND"}, cap::xlings_bin, [] {
    auto s = serve_("graph-bound");
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:dep@4.0.0");
    install_(*s, "fixture:binder@1.0.0");
    const auto settle = s->home.xlings({"use", "dep", "2.0.0"});
    expect(fatal(eq(settle.exit_code, 0))) << settle.transcript();
    const auto moved = s->home.xlings({"use", "dep", "4.0.0"});
    expect(eq(moved.exit_code, 0)) << moved.transcript();
    const auto text = moved.transcript();
    expect(ne(text.find("binder"), std::string::npos) && ne(text.find("still runs on 2.0.0"), std::string::npos)) << text;
}};

// `[bindings]` of the scope's xlings.toml over what the recipe wrote (XT-30): `binder` binds `dep` as
// every dependency does, and the home says it follows.
E2E VersionGraph__AScopeFlipsABindingAndTheSwitchIsRefusedAsForAFollower{"VersionGraph.AScopeFlipsABindingAndTheSwitchIsRefusedAsForAFollower", tag{"area:xvm"}, clause{"XVGRAPH-BINDINGS"}, cap::xlings_bin, [] {
    auto s = serve_("graph-flip");
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:dep@4.0.0");
    install_(*s, "fixture:binder@1.0.0");
    expect(fatal(eq(s->home.xlings({"use", "dep", "2.0.0"}).exit_code, 0)));

    tk::write_file(s->home.dir() / "xlings.toml", "[bindings.binder]\ndep = \"follow\"\n");
    const auto refused = s->home.xlings({"use", "dep", "4.0.0"});
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("would leave binder 1.0.0 outside the range it requires"), std::string::npos)) << refused.transcript();

    // The other way: a flip back to bound lets the switch through, once told.
    tk::write_file(s->home.dir() / "xlings.toml", "[bindings.binder]\ndep = \"bound\"\n");
    const auto moved = s->home.xlings({"use", "dep", "4.0.0"});
    expect(eq(moved.exit_code, 0)) << moved.transcript();
}};

// A binding the file words wrongly is a file that cannot be used, named with its fix (XT-23).
E2E VersionGraph__ABindingWrittenWronglyIsNamed{"VersionGraph.ABindingWrittenWronglyIsNamed", tag{"area:xvm"}, clause{"XVGRAPH-BINDINGS"}, cap::xlings_bin, [] {
    auto s = serve_("graph-flip-bad");
    for (const auto& [text, said] : std::vector<std::pair<std::string, std::string>>{
             {"[bindings.binder]\ndep = \"linked\"\n", "`bound` or `follow`"},
             {"[bindings]\nbinder = \"follow\"\n", "<dependency> = \"bound\" or \"follow\""}}) {
        tk::write_file(s->home.dir() / "xlings.toml", text);
        const auto r = s->home.xlings({"use", "dep"});
        expect(ne(r.transcript().find(said), std::string::npos)) << text << "\n" << r.transcript();
    }
}};

// A version a dependent is bound to is a root of the store's collection: removing its name and
// cleaning leaves the payload the dependent runs on (design 2026-12-14, E2).
E2E VersionGraph__AVersionADependentIsBoundToSurvivesRemovalAndTheCollection{"VersionGraph.AVersionADependentIsBoundToSurvivesRemovalAndTheCollection", tag{"area:xvm"}, clause{"XVGRAPH-GC-ROOT"}, cap::xlings_bin, [] {
    auto s = serve_("graph-gc-root");
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:binder@1.0.0");
    install_(*s, "fixture:dep@4.0.0");
    expect(fatal(eq(s->home.xlings({"use", "dep", "4.0.0"}).exit_code, 0)));
    const auto payload = s->home.dir() / "data" / "xpkgs" / "fixture-x-dep" / "2.0.0";
    expect(fatal(static_cast<bool>(fs::exists(payload))));

    const auto removed = s->home.xlings({"remove", "fixture:dep@2.0.0", "-y"});
    const auto cleaned = s->home.xlings({"self", "clean"});
    expect(eq(cleaned.exit_code, 0)) << cleaned.transcript();
    expect(static_cast<bool>(fs::exists(payload))) << "the payload binder runs on was collected\n" << removed.transcript() << cleaned.transcript();
}};

// A version a dependent is bound to is in use (design 2026-12-14 D103): `binder` runs on `dep` 2.0.0, which its
// range `>=1 <4` shares with the active 1.0.0, and `remove` keeps 2.0.0 -- the other version in range is no reason
// to take away the one it runs on. 4.0.0 is outside every range and goes.
std::unique_ptr<Served> bound_scope_(std::string_view name) {
    auto s = serve_(name);
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:binder@1.0.0");
    install_(*s, "fixture:dep@1.0.0");
    install_(*s, "fixture:dep@4.0.0");
    expect(fatal(eq(s->home.xlings({"use", "dep", "1.0.0"}).exit_code, 0)));
    return s;
}

E2E VersionGraph__RemovalKeepsTheVersionADependentIsBoundTo{"VersionGraph.RemovalKeepsTheVersionADependentIsBoundTo", tag{"area:xvm"}, clause{"XVGRAPH-REMOVE-BOUND"}, cap::xlings_bin, [] {
    auto s = bound_scope_("graph-remove-bound");
    const auto payload = [&](std::string_view v) { return s->home.dir() / "data" / "xpkgs" / "fixture-x-dep" / std::string(v); };

    const auto dry = s->home.xlings({"remove", "dep", "--unused", "--dry-run"});
    expect(eq(dry.exit_code, 0)) << dry.transcript();
    expect(ne(dry.transcript().find("remove  4.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.transcript().find("keep    2.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.transcript().find("bound by fixture:binder@1.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.transcript().find("active in subos 'default'"), std::string::npos)) << dry.transcript();

    const auto older = s->home.xlings({"remove", "dep", "--older-than", "3.0.0", "--dry-run"});
    expect(ne(older.transcript().find("bound by fixture:binder@1.0.0"), std::string::npos)) << older.transcript();

    // An explicit removal of the bound version is refused, and says who it is bound by.
    const auto refused = s->home.xlings({"remove", "fixture:dep@2.0.0", "-y"});
    expect(eq(refused.exit_code, 2)) << refused.transcript();
    expect(ne(refused.transcript().find("is bound to it"), std::string::npos)) << refused.transcript();
    expect(static_cast<bool>(fs::exists(payload("2.0.0")))) << refused.transcript();

    const auto done = s->home.xlings({"remove", "dep", "--unused", "-y"});
    expect(eq(done.exit_code, 0)) << done.transcript();
    expect(!static_cast<bool>(fs::exists(payload("4.0.0")))) << done.transcript();
    expect(static_cast<bool>(fs::exists(payload("2.0.0")))) << done.transcript();
    expect(static_cast<bool>(fs::exists(payload("1.0.0")))) << done.transcript();
}};

// The scope's `[bindings]` over the recipe's kind (XT-30): a dependent that follows pins nothing but the active version, so
// the 2.0.0 it was resolved to may go; and a dependent that is gone pins nothing either.
E2E VersionGraph__AFollowedVersionAndAGoneDependentPinNothing{"VersionGraph.AFollowedVersionAndAGoneDependentPinNothing", tag{"area:xvm"}, clause{"XVGRAPH-REMOVE-BOUND"}, cap::xlings_bin, [] {
    auto s = bound_scope_("graph-remove-follow");
    const auto payload = [&](std::string_view v) { return s->home.dir() / "data" / "xpkgs" / "fixture-x-dep" / std::string(v); };

    tk::write_file(s->home.dir() / "xlings.toml", "[bindings.binder]\ndep = \"follow\"\n");
    const auto follow = s->home.xlings({"remove", "dep", "--unused", "--dry-run"});
    expect(ne(follow.transcript().find("remove  2.0.0"), std::string::npos)) << follow.transcript();
    expect(eq(follow.transcript().find("bound by"), std::string::npos)) << follow.transcript();

    tk::write_file(s->home.dir() / "xlings.toml", "[bindings.binder]\ndep = \"bound\"\n");
    const auto bound = s->home.xlings({"remove", "dep", "--unused", "--dry-run"});
    expect(ne(bound.transcript().find("bound by fixture:binder@1.0.0"), std::string::npos)) << bound.transcript();

    expect(fatal(eq(s->home.xlings({"remove", "binder", "-y"}).exit_code, 0)));
    const auto gone = s->home.xlings({"remove", "dep", "--unused", "-y"});
    expect(eq(gone.exit_code, 0)) << gone.transcript();
    expect(!static_cast<bool>(fs::exists(payload("2.0.0")))) << gone.transcript();
    expect(static_cast<bool>(fs::exists(payload("1.0.0")))) << gone.transcript();
}};

// "Could not read" is never "none": a dependent whose record cannot be read may be bound to anything it could have
// resolved, so the version it could run on stays, and the record is named.
E2E VersionGraph__ARecordThatCannotBeReadKeepsWhatItMayRunOn{"VersionGraph.ARecordThatCannotBeReadKeepsWhatItMayRunOn", tag{"area:xvm"}, clause{"XVGRAPH-REMOVE-BOUND"}, cap::xlings_bin, [] {
    auto s = bound_scope_("graph-remove-unreadable");
    const auto record = s->home.dir() / "data" / "xpkgs" / "fixture-x-binder" / "1.0.0" / ".xlings-resolution.json";
    expect(fatal(static_cast<bool>(fs::exists(record))));
    tk::write_file(record, "{ not json");
    const auto dry = s->home.xlings({"remove", "dep", "--unused", "--dry-run"});
    expect(eq(dry.exit_code, 0)) << dry.transcript();
    expect(ne(dry.transcript().find("keep    2.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.transcript().find("cannot be read"), std::string::npos)) << dry.transcript();
    expect(ne(dry.transcript().find(".xlings-resolution.json"), std::string::npos)) << dry.transcript();
}};

// The version a program is bound to is on its PATH, in front of what the caller had and whatever the
// caller reset (design 2026-12-14, E4): `caller` runs `dep`, which is 4.0.0 for the scope and 2.0.0 for it.
E2E VersionGraph__AProgramRunsOnTheVersionItIsBoundToWhateverPathTheCallerHas{"VersionGraph.AProgramRunsOnTheVersionItIsBoundToWhateverPathTheCallerHas", tag{"area:xvm"}, clause{"XVGRAPH-VIEW"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto s = serve_("graph-view");
    install_(*s, "fixture:dep@2.0.0");
    install_(*s, "fixture:caller@1.0.0");
    install_(*s, "fixture:dep@4.0.0");
    expect(fatal(eq(s->home.xlings({"use", "dep", "4.0.0"}).exit_code, 0)));
    const auto shim = s->home.dir() / "subos" / "default" / "bin" / "caller";
    expect(fatal(static_cast<bool>(fs::exists(shim))));
    const auto run = [&](const std::string& path) {
        tk::RunOptions o;
        o.argv = {shim.string()};
        o.env = s->home.env();
        o.env["PATH"] = path;
        o.cwd = s->home.root();
        return tk::run(o);
    };
    // The scope's dep is 4.0.0 and is first on the PATH the shim is given; the version bound is 2.0.0.
    const auto inherited = run(s->home.dir().string() + "/subos/default/bin:" + std::string(std::getenv("PATH") ? std::getenv("PATH") : "/usr/bin:/bin"));
    expect(eq(inherited.exit_code, 0)) << inherited.transcript();
    expect(eq(inherited.out, "dep 2.0.0\n")) << inherited.transcript();
    // A PATH reset to the system's finds the same version: it is not the caller's to decide. (A
    // program started through an ok package needs its runner to be found, which is the lane's.)
    const auto* runner = std::getenv("XLINGS_TEST_RUNNER_DIR");
    const auto reset = run(std::string("/usr/bin:/bin") + (runner && *runner ? std::string(":") + runner : std::string()));
    expect(eq(reset.out, "dep 2.0.0\n")) << reset.transcript();
    // And the scope itself has 4.0.0.
    const auto direct = s->home.xlings({"use", "dep"});
    expect(ne(direct.transcript().find("4.0.0"), std::string::npos)) << direct.transcript();
}};

// An installed version installed again runs (xlings#776): the selection follows the version the
// install declares, in both directions, and `self doctor` names a declaration the selection does
// not follow. A prefix of the declared version selects it (`use dep 1.0` under a declared 1.0.0).
E2E VersionGraph__AnInstalledVersionInstalledAgainRuns{"VersionGraph.AnInstalledVersionInstalledAgainRuns", tag{"area:xvm"}, clause{"INSTALL-INSTALLED-RUNS"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto s = serve_("graph-install-installed");
    const auto shim = s->home.dir() / "subos" / "default" / "bin" / "dep";
    const auto declaration = s->home.dir() / "subos" / "default" / "xlings.toml";
    const auto runs = [&] {
        tk::RunOptions o;
        o.argv = {shim.string()};
        o.env = s->home.env();
        o.cwd = s->home.root();
        return tk::run(o).out;
    };
    const auto install = [&](std::string_view version) {
        const auto r = s->home.xlings({"install", std::format("fixture:dep@{}", version), "-y"});
        expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    };
    for (const auto* version : {"1.0.0", "2.0.0", "1.0.0", "2.0.0", "1.0.0"}) {
        install(version);
        expect(eq(runs(), std::format("dep {}\n", version)))
            << "after installing " << version << "; the declaration: " << tk::read_file(declaration);
    }

    // Asked for by a constraint, the version it admits runs as one asked for by its name does.
    install("2");
    expect(eq(runs(), std::string("dep 2.0.0\n"))) << tk::read_file(declaration);
    install("1");
    expect(eq(runs(), std::string("dep 1.0.0\n"))) << tk::read_file(declaration);
    expect(tk::read_file(declaration).contains("\"1\"")) << tk::read_file(declaration);
    const auto followed = s->home.xlings({"self", "doctor"});
    expect(!followed.transcript().contains("the selection has not followed")) << followed.transcript();
    install("1.0.0");

    // A declaration the selection does not follow: named, with the `use` that answers it.
    auto text = tk::read_file(declaration);
    const auto at = text.find("\"1.0.0\"");
    expect(fatal(at != std::string::npos)) << text;
    text.replace(at, 7, "\"2.0.0\"");
    tk::write_file(declaration, text);
    const auto doctor = s->home.xlings({"self", "doctor"});
    expect(ne(doctor.transcript().find("dep is declared at 2.0.0, and 1.0.0 runs"), std::string::npos)) << doctor.transcript();
    expect(ne(doctor.transcript().find("xlings use dep 2.0.0"), std::string::npos)) << doctor.transcript();
    expect(fatal(eq(s->home.xlings({"use", "dep", "2.0.0"}).exit_code, 0)));
    expect(eq(runs(), std::string("dep 2.0.0\n")));
    const auto clean = s->home.xlings({"self", "doctor"});
    expect(eq(clean.transcript().find("the selection has not followed"), std::string::npos)) << clean.transcript();

    // A prefix that is the declared version selects it; one that is another version is refused.
    install("1.0.0");
    const auto prefix = s->home.xlings({"use", "dep", "1.0"});
    expect(eq(prefix.exit_code, 0)) << prefix.transcript();
    expect(eq(runs(), std::string("dep 1.0.0\n")));
    const auto other = s->home.xlings({"use", "dep", "2.0"});
    expect(ne(other.exit_code, 0)) << other.transcript();
}};
