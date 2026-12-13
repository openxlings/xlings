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
        {.path = top + "/bin/" + std::string(name), .content = std::format("#!/bin/sh\necho {} {}\n", name, version), .mode = 0755}};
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
    const auto done = s.home.xlings({"install", std::string(spec), "-y"});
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
