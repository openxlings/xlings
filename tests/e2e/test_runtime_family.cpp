// A run-time family a package states (design 2026-12-25 §8.3, §12.1; contract S8): `exports.runtime.abi` with
// `${arch}`, the home's `abi/openkal-<arch>` and a program that names it through `lib/<arch>` beside its image.
// The program's install() does what the index's shared module does: `pkginfo.resolved_dep` answers
// `source == "scope"` and the home's directory, and the link names it. The run-time's own files stand for the
// run-time here: what a program opens through its link is the version the home has.
import luban.testkit;
import luban.testkit.fixture;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.config;
import xlings.core.xim.extract;
import luban.platform.target;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xim = xlings::xim;

namespace {

std::string arch_() { return std::string_view(luban::platform::build_arch()) == "x86_64" ? "x86_64" : "aarch64"; }

// A recipe of `name` with one archive per version, the same for every system; `platform` is what each system's
// table states beside its versions, and `hooks` what the package does.
void recipe_(const fs::path& index, const std::string& name, const std::map<std::string, std::string>& versions,
             std::string_view platform, std::string_view hooks) {
    std::string entries(platform);
    for (const auto& [version, resource] : versions) entries += std::format("['{}'] = {}, ", version, resource);
    tk::write_file(index / "pkgs" / name.substr(0, 1) / (name + ".lua"), std::format(R"LUA(
package = {{
    spec = '3', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    xpm = {{ linux = {{ {1} }}, macosx = {{ {1} }}, windows = {{ {1} }} }},
}}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.path')
import('xim.libxpkg.xvm')
import('xim.libxpkg.fs')
import('xim.libxpkg.system')
{2}
)LUA", name, entries, hooks));
}

// An archive of `<name>-<version>/` holding `files`, served, as a version's resource.
std::string archive_(const fs::path& served, const std::string& base, const std::string& name,
                     const std::string& version, const std::map<std::string, std::string>& files) {
    const auto top = name + "-" + version;
    std::vector<xim::TarEntry> tar{{.path = top, .mode = 0755, .directory = true}};
    std::set<std::string> directories;
    for (const auto& [file, content] : files) {
        for (auto at = file.find('/'); at != std::string::npos; at = file.find('/', at + 1))
            if (directories.insert(file.substr(0, at)).second)
                tar.push_back({.path = top + "/" + file.substr(0, at), .mode = 0755, .directory = true});
        tar.push_back({.path = top + "/" + file, .content = content, .mode = 0644});
    }
    const auto archive = served / (top + ".tar.gz");
    if (auto written = xim::write_tar_gz_entries(archive, tar); !written) throw std::runtime_error(written.error());
    return std::format("{{ url = '{}/{}.tar.gz', sha256 = '{}' }}", base, top, luban::sha256::hex(tk::read_file(archive)));
}

struct Fixture {
    tk::Home home;
    tk::fixture::Server server;

    tk::RunResult operator()(std::vector<std::string> args) const { return home.xlings(std::move(args)); }
    fs::path payload(std::string_view name, std::string_view version) const {
        return home.dir() / "data" / "xpkgs" / std::format("xim-x-{}", name) / version;
    }
    // What a program opens through the link beside its image.
    std::string opened() const {
        return tk::read_file(payload("program", "1.0.0") / "lib" / arch_() / "libokrt.okso");
    }
    nlohmann::json record(std::string_view name, std::string_view version) const {
        return nlohmann::json::parse(tk::read_file(payload(name, version) / ".xlings-resolution.json"));
    }
};

// What the program's install does, as `xim.pkgindex.library` does it: the link names the home's directory of the
// family where the client says the dependency is bound through it, else the dependency's own.
constexpr std::string_view kProgramHooks = R"LUA(
local function relative(to, from)
    local a, b = {}, {}
    for part in to:gmatch('[^/\\]+') do a[#a + 1] = part end
    for part in from:gmatch('[^/\\]+') do b[#b + 1] = part end
    local same = 1
    while a[same] and a[same] == b[same] do same = same + 1 end
    local out = {}
    for _ = same, #b do out[#out + 1] = '..' end
    for i = same, #a do out[#out + 1] = a[i] end
    return table.concat(out, '/')
end
function install()
    local root = pkginfo.install_dir()
    local arch = pkginfo.arch() == 'arm64' and 'aarch64' or pkginfo.arch()   -- as images have it, on every system
    local record = pkginfo.resolved_dep('xim:okrt')
    local runtime = record and record.source == 'scope' and record.libdirs[1]
        or path.join(pkginfo.dep_install_dir('xim:okrt'), 'lib', arch)
    local lib = path.join(root, 'lib')
    fs.mkdir(lib)
    if pkginfo.platform() == 'windows' then
        system.exec({ 'cmd', '/c', 'mklink', '/J', (path.join(lib, arch):gsub('/', '\\')), (runtime:gsub('/', '\\')) })
    else
        fs.symlink(relative(runtime, lib), path.join(lib, arch))
    end
    return true
end
function config() xvm.add('program', { type = 'group' }) return true end
function uninstall() xvm.remove('program') return true end
)LUA";

std::unique_ptr<Fixture> fixture_(std::string_view name) {
    auto home = tk::Home::isolated(std::string(name));
    const auto index = home.root() / "index", served = home.root() / "served";
    fs::create_directories(served);
    auto server = tk::fixture::Server::start(served);
    expect(fatal(static_cast<bool>(server))) << (server ? std::string() : server.error());
    const auto base = server->url();
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");

    std::map<std::string, std::string> okrt;
    for (const std::string version : {"1.0.0", "2.0.0"})
        okrt[version] = archive_(served, base, "okrt", version,
                                 {{"lib/x86_64/libokrt.okso", version + " x86_64"},
                                  {"lib/aarch64/libokrt.okso", version + " aarch64"}});
    recipe_(index, "okrt", okrt,
            "strip = 1, exports = { runtime = { abi = 'openkal-${arch}', libdirs = { 'lib/${arch}' } } }, ",
            "function config() xvm.add('okrt', { type = 'group' }) return true end\n"
            "function uninstall() xvm.remove('okrt') return true end\n");
    recipe_(index, "program", {{"1.0.0", archive_(served, base, "program", "1.0.0", {{"bin/program", "image\n"}})}},
            "strip = 1, deps = { 'xim:okrt@1.0.0' }, ", kProgramHooks);
    for (const std::string filter : {"blur", "soft"})
        recipe_(index, "acme-" + filter,
                {{"1.0.0", archive_(served, base, "acme-" + filter, "1.0.0",
                                    {{"lib/openkal/plugins/acme.Filter/blur.okso", filter}})}},
                "strip = 1, ",
                std::format("function config()\n"
                            "    xvm.add('acme-{0}.plugin', {{ type = 'lib', version = pkginfo.version(),\n"
                            "        bindir = path.join(pkginfo.install_dir(), 'lib'), filename = 'openkal/plugins/acme.Filter/blur.okso' }})\n"
                            "    xvm.add('acme-{0}', {{ type = 'group' }})\n"
                            "    return true\nend\n"
                            "function uninstall() xvm.remove('acme-{0}.plugin') xvm.remove('acme-{0}') return true end\n", filter));

    const nlohmann::json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", index.generic_string()}}},
        {"index_repos", nlohmann::json::array({{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
                                                {"url", index.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return std::make_unique<Fixture>(Fixture{std::move(home), std::move(*server)});
}

}  // namespace

E2E RuntimeFamily__AProgramTakesTheRuntimeTheHomeHas{"RuntimeFamily.AProgramTakesTheRuntimeTheHomeHas", tag{"area:xim"}, tag{"medium"}, clause{"RUNTIME-SCOPE"}, clause{"RUNTIME-PIN"}, cap::xlings_bin, [] {
    const auto at = fixture_("family-switch");
    const auto& xlings = *at;
    const auto family = "openkal-" + arch_();
    const auto installed = xlings({"install", "program", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(xlings.opened(), "1.0.0 " + arch_())) << installed.transcript();
    // The records: the provider says what it provides, the program that it is bound through the home's.
    const auto provider = xlings.record("okrt", "1.0.0");
    expect(eq(provider.at("runtime").at("abi").get<std::string>(), family)) << provider.dump(2);
    const auto program = xlings.record("program", "1.0.0");
    const auto& dep = program.at("deps").at(0);
    expect(eq(dep.at("source").get<std::string>(), std::string("scope"))) << program.dump(2);
    expect(fs::path(dep.at("libdirs").at(0).get<std::string>()).generic_string().ends_with("/abi/" + family)) << program.dump(2);

    // The update of the run-time: the program, installed once, takes it.
    const auto updated = xlings({"install", "okrt@2.0.0", "-y"});
    expect(fatal(eq(updated.exit_code, 0))) << updated.transcript();
    expect(eq(xlings.opened(), "2.0.0 " + arch_())) << updated.transcript();
    const auto pinned = xlings({"config", "--runtime", "okrt@1.0.0"});
    expect(eq(pinned.exit_code, 0)) << pinned.transcript();
    expect(eq(xlings.opened(), "1.0.0 " + arch_())) << pinned.transcript();
    const auto followed = xlings({"config", "--runtime", "okrt@latest"});
    expect(eq(followed.exit_code, 0)) << followed.transcript();
    expect(eq(xlings.opened(), "2.0.0 " + arch_())) << followed.transcript();

    // The version a SubOS selects is no choice of the home's run-time, and that is said where they differ.
    const auto selected = xlings({"install", "okrt@1.0.0", "-y"});
    expect(eq(selected.exit_code, 0)) << selected.transcript();
    expect(selected.transcript().contains("programs still run on okrt 2.0.0")) << selected.transcript();
    expect(selected.transcript().contains("xlings config --runtime okrt@1.0.0")) << selected.transcript();
    expect(eq(xlings.opened(), "2.0.0 " + arch_())) << selected.transcript();
    const auto same = xlings({"install", "okrt@2.0.0", "-y"});
    expect(eq(same.exit_code, 0) && !same.transcript().contains("still run on")) << same.transcript();

    // Removed, the home takes what it still has; the version the program was installed with stays while it is used.
    const auto removed = xlings({"remove", "okrt@2.0.0", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(eq(xlings.opened(), "1.0.0 " + arch_())) << removed.transcript();
    const auto used = xlings({"remove", "okrt@1.0.0", "-y"});
    expect(ne(used.exit_code, 0)) << used.transcript();
    expect(used.transcript().contains("program")) << used.transcript();
    expect(eq(xlings.opened(), "1.0.0 " + arch_()));
}};

E2E RuntimeFamily__AProgramRunsInASubosByItsStorePath{"RuntimeFamily.AProgramRunsInASubosByItsStorePath", tag{"area:subos"}, tag{"medium"}, clause{"RUNTIME-SCOPE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = fixture_("family-subos");
    const auto& xlings = *at;
    expect(fatal(eq(xlings({"install", "program", "-y"}).exit_code, 0)));
    expect(fatal(eq(xlings({"subos", "new", "work"}).exit_code, 0)));
    const auto through = (xlings.payload("program", "1.0.0") / "lib" / arch_() / "libokrt.okso").string();
    const auto plain = xlings({"subos", "exec", "work", "--", "/bin/cat", through});
    expect(eq(plain.exit_code, 0)) << plain.transcript();
    expect(plain.out.contains("1.0.0 " + arch_())) << plain.transcript();
}};

E2E RuntimeFamily__AProgramRunsInASandboxByItsStorePath{"RuntimeFamily.AProgramRunsInASandboxByItsStorePath", tag{"area:subos"}, tag{"medium"}, clause{"RUNTIME-SCOPE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    const auto at = fixture_("family-sandbox");
    const auto& xlings = *at;
    expect(fatal(eq(xlings({"install", "program", "-y"}).exit_code, 0)));
    expect(fatal(eq(xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto through = (xlings.payload("program", "1.0.0") / "lib" / arch_() / "libokrt.okso").string();
    for (const std::string preset : {"--sandbox=dev", "--sandbox=locked"}) {
        const auto boxed = xlings({"subos", "exec", "box", preset, "--", "/bin/cat", through});
        expect(eq(boxed.exit_code, 0)) << preset << "\n" << boxed.transcript();
        expect(boxed.out.contains("1.0.0 " + arch_())) << preset << "\n" << boxed.transcript();
    }
}};

// A plugin is registered in the environment under its interface's directory by the function that registers
// libraries; two packages that give one name are the conflict it is for libraries.
E2E RuntimeFamily__APluginIsRegisteredUnderItsInterface{"RuntimeFamily.APluginIsRegisteredUnderItsInterface", tag{"area:xim"}, tag{"medium"}, cap::xlings_bin, [] {
    const auto at = fixture_("family-plugins");
    const auto& xlings = *at;
    const auto registered = xlings.home.dir() / "subos" / "default" / "lib" / "openkal" / "plugins" / "acme.Filter" / "blur.okso";
    const auto first = xlings({"install", "acme-blur", "-y"});
    expect(fatal(eq(first.exit_code, 0))) << first.transcript();
    expect(eq(tk::read_file(registered), std::string("blur"))) << first.transcript();
    const auto second = xlings({"install", "acme-soft", "-y"});
    expect(eq(second.exit_code, 0)) << second.transcript();
    expect(eq(tk::read_file(registered), std::string("soft"))) << "the last registration, as for a library";
    const auto removed = xlings({"remove", "acme-blur", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(eq(tk::read_file(registered), std::string("soft")));
    // The one that has the place leaves it to the other.
    const auto again = xlings({"install", "acme-blur", "-y"});
    expect(eq(again.exit_code, 0)) << again.transcript();
    expect(eq(tk::read_file(registered), std::string("blur"))) << again.transcript();
    const auto left = xlings({"remove", "acme-blur", "-y"});
    expect(eq(left.exit_code, 0)) << left.transcript();
    expect(eq(tk::read_file(registered), std::string("soft"))) << left.transcript();
}};
