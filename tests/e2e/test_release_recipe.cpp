// The xlings recipe's two payload branches on the new client (design 2026-12-16 §5.5,
// RECIPE-PAYLOAD-BRANCH): a raw .okb is kept at the payload root and registered as format "ok"
// through the capability probe; a historical platform archive is moved as before and registered
// by bindir. The recipe declares no external okrun dependency: the entry carries libokrun.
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

struct Fixture {
    fs::path primary, index, served;
    std::string base;
};

void recipe_(Fixture& f, std::string_view name, std::string_view text) {
    tk::write_file(f.index / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name), text);
}

Fixture make_fixture_(const fs::path& root, std::string base) {
    Fixture f{root / "primary", root / "index", root / "served", std::move(base)};
    tk::write_file(f.primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(f.index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(f.served);

    // An archive release: one top-level directory with bin/okbprobe.
    std::vector<xim::TarEntry> entries{
        {.path = "okbprobe-1.0.0", .mode = 0755, .directory = true},
        {.path = "okbprobe-1.0.0/bin", .mode = 0755, .directory = true},
        {.path = "okbprobe-1.0.0/bin/okbprobe", .content = "#!/bin/sh\necho archive\n", .mode = 0755}};
    const auto tar = f.served / "okbprobe-1.0.0.tar.gz";
    auto written = xim::write_tar_gz_entries(tar, entries);
    if (!written) throw std::runtime_error(written.error());
    const auto tarSha = luban::sha256::hex(tk::read_file(tar));
    const auto okb = f.served / "okbprobe-2.0.0.okb";
    tk::write_file(okb, "raw-okb-payload\n");
    const auto okbSha = luban::sha256::hex(tk::read_file(okb));

    recipe_(f, "okbprobe", std::format(R"LUA(
package = {{
    spec = '1', name = 'okbprobe', description = 'fixture for the recipe payload branches',
    type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    programs = {{ 'okbprobe' }},
    xpm = {{
        linux = {{
            ['1.0.0'] = {{ url = '{0}/okbprobe-1.0.0.tar.gz', sha256 = {{ x86_64 = '{1}', aarch64 = '{1}' }} }},
            ['2.0.0'] = {{ url = '{0}/okbprobe-2.0.0.okb', sha256 = {{ x86_64 = '{2}', aarch64 = '{2}' }} }},
        }},
        macosx = {{
            ['1.0.0'] = {{ url = '{0}/okbprobe-1.0.0.tar.gz', sha256 = {{ aarch64 = '{1}' }} }},
            ['2.0.0'] = {{ url = '{0}/okbprobe-2.0.0.okb', sha256 = {{ aarch64 = '{2}' }} }},
        }},
        windows = {{
            ['1.0.0'] = {{ url = '{0}/okbprobe-1.0.0.tar.gz', sha256 = {{ x86_64 = '{1}' }} }},
            ['2.0.0'] = {{ url = '{0}/okbprobe-2.0.0.okb', sha256 = {{ x86_64 = '{2}' }} }},
        }},
    }},
}}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
local function is_okb(file)
    return file ~= nil and file:sub(-4) == '.okb'
end
local function supports_ok_format()
    local ok, elf = pcall(import, 'xim.libxpkg.elf')
    return ok and type(elf) == 'table' and type(elf.read) == 'function'
end
function install()
    if is_okb(pkginfo.install_file()) then
        os.cp(pkginfo.install_file(), path.join(pkginfo.install_dir(), 'xlings.okb'), {{ force = true }})
        io.writefile(path.join(pkginfo.install_dir(), 'BRANCH'), 'okb')
        return true
    end
    local dir = pkginfo.install_file():replace('.tar.gz', '')
    os.tryrm(pkginfo.install_dir())
    os.mv(dir, pkginfo.install_dir())
    io.writefile(path.join(pkginfo.install_dir(), 'BRANCH'), 'archive')
    return true
end
function config()
    local okb = path.join(pkginfo.install_dir(), 'xlings.okb')
    if os.isfile(okb) then
        if supports_ok_format() then
            xvm.add('okbprobe', {{ file = 'xlings.okb', format = 'ok' }})
        else
            xvm.add('okbprobe', {{ bindir = pkginfo.install_dir() }})
        end
    else
        xvm.add('okbprobe', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
    end
    return true
end
)LUA", f.base, tarSha, okbSha));
    return f;
}

void init_home_(const tk::Home& home, const Fixture& f) {
    const nlohmann::json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", f.primary.generic_string()}}},
        {"index_repos", nlohmann::json::array({
            {{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
             {"url", f.primary.generic_string()}, {"source", "git"}},
            {{"name", "fixture"}, {"url", f.index.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    const auto init = home.xlings({"self", "init"});
    expect(fatal(eq(init.exit_code, 0))) << init.transcript();
}

}  // namespace

E2E ReleaseRecipe__TheOkbAndArchivePayloadsEachTakeTheirBranch{"ReleaseRecipe.TheOkbAndArchivePayloadsEachTakeTheirBranch", tag{"area:xim"}, tag{"medium"}, clause{"RECIPE-PAYLOAD-BRANCH"}, clause{"CLIENT-CAPABILITY"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("release-recipe");
    const auto root = home.root() / "fixture";
    fs::create_directories(root / "served");
    auto server = tk::fixture::Server::start(root / "served");
    if (!server) throw std::runtime_error(server.error());
    const auto f = make_fixture_(root, server->url());
    init_home_(home, f);

    // The archive release: moved into the payload and registered by bindir.
    const auto archive = home.xlings({"install", "fixture:okbprobe@1.0.0", "-y"});
    expect(fatal(eq(archive.exit_code, 0))) << archive.transcript();
    const auto first = home.dir() / "data" / "xpkgs" / "fixture-x-okbprobe" / "1.0.0";
    expect(eq(tk::read_file(first / "BRANCH"), "archive"));
    expect(fs::exists(first / "bin" / "okbprobe"));
    auto doc = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"), nullptr, false);
    auto& oldData = doc["versions"]["okbprobe"]["versions"]["fixture:1.0.0"];
    expect(eq(fs::path(oldData.value("path", std::string{})).filename().string(), std::string("bin")))
        << doc.dump();
    expect(eq(oldData.value("format", std::string{}), std::string{}));

    // The .okb release: the capability probe is true on this client, so the payload keeps
    // xlings.okb and registers it with format "ok"; no external okrun package is installed.
    const auto okb = home.xlings({"install", "fixture:okbprobe@2.0.0", "-y", "--use"});
    expect(fatal(eq(okb.exit_code, 0))) << okb.transcript();
    const auto second = home.dir() / "data" / "xpkgs" / "fixture-x-okbprobe" / "2.0.0";
    expect(eq(tk::read_file(second / "BRANCH"), "okb"));
    expect(eq(tk::read_file(second / "xlings.okb"), "raw-okb-payload\n"));
    doc = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"), nullptr, false);
    auto& newData = doc["versions"]["okbprobe"]["versions"]["fixture:2.0.0"];
    expect(eq(newData.value("format", std::string{}), std::string("ok"))) << doc.dump();
    expect(eq(newData.value("file", std::string{}), std::string("xlings.okb"))) << doc.dump();
    expect(!doc["versions"].contains("okrun")) << "the ok entry's libokrun is the entry's own";
}};
