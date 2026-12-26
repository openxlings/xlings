// A command whose name holds a dot (#807): `ld.mold`, the link to `mold` that a linker package
// registers. Its shim started the host's `ld`, the name having been cut at its dot.
import luban.testkit;
import std;
import nlohmann.json;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// A payload that says the name it was started by, `ld.mold` a link to it in its bin directory.
constexpr std::string_view kRecipe = R"LUA(
package = { spec = '1', name = 'mold', description = 'a linker', type = 'package', archs = {'x86_64', 'aarch64'},
  programs = { 'mold', 'ld.mold' }, xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, 'mold'), '#!/bin/sh\necho "payload mold as ${0##*/} $*"\n')
  os.exec('chmod +x ' .. path.join(bin, 'mold'))
  os.exec('ln -s mold ' .. path.join(bin, 'ld.mold'))
  return true
end
function config()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  xvm.add('mold', { bindir = bin })
  xvm.add('ld.mold', { bindir = bin })
  return true
end
)LUA";

}  // namespace

E2E DottedCommandNames__ALinkerNameStartsItsPayload{"DottedCommandNames.ALinkerNameStartsItsPayload", tag{"area:xvm"}, tag{"medium"}, clause{"PROGRAM-NAME-DOTTED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("dotted-names");
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs/m/mold.lua", std::string(kRecipe));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    auto installed = home.xlings({"install", "--no-declare", "xim:mold", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();

    const auto scope = home.dir() / "subos" / "default";
    const auto start = [&](std::vector<std::string> argv) {
        tk::RunOptions o;
        o.argv = std::move(argv);
        o.env = home.env();
        const std::string rest = o.env.contains("PATH") ? o.env.at("PATH") : std::string("/usr/bin:/bin");
        o.env["PATH"] = (scope / "bin").string() + ":" + rest;
        o.cwd = home.root();
        return tk::run(o);
    };
    for (const std::string name : {"ld.mold", "mold"}) {
        const auto run = start({(scope / "bin" / name).string(), "-v"});
        expect(eq(run.exit_code, 0)) << run.transcript();
        expect(eq(run.out, "payload mold as " + name + " -v\n")) << run.transcript();
        // Its record is its own, and names the payload.
        const auto record = Json::parse(tk::read_file(scope / "shim-records" / (name + ".json")));
        expect(!record.value("fallback", true)) << record.dump();
        expect(eq(fs::path(record.value("file", std::string())).filename().string(), name));
    }
    expect(!fs::exists(scope / "shim-records" / "ld.json"));
    expect(!fs::exists(fs::symlink_status(scope / "bin" / "ld")));
    // `ld` stays the host's, where the machine has one.
    if (fs::exists("/usr/bin/ld")) {
        const auto host = start({"/bin/sh", "-c", "command -v ld && ld -v"});
        expect(eq(host.exit_code, 0)) << host.transcript();
        expect(eq(host.out.find("payload"), std::string::npos)) << host.transcript();
        expect(eq(host.out.find(home.dir().string()), std::string::npos)) << host.transcript();
    }
    // The command lists name both whole.
    auto listed = home.xlings({"use", "ld.mold"});
    expect(eq(listed.exit_code, 0)) << listed.transcript();
}};
