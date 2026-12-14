// A registration names its payload by identity, not by location (design 2026-12-11 §5.5, D9): the
// home's records written by a path are brought forward once, a project's at its first write; what
// cannot be read is named with its fix; and a record another home wrote resolves to this home's store
// or is an ordinary "needs install", never an installed package whose payload is not there.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::string recipe_(std::string_view name) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{0}'), '#!/bin/sh\necho {0} ' .. pkginfo.version() .. '\n')
  os.exec('chmod +x ' .. path.join(bin, '{0}'))
  return true
end
function config()
  xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", name);
}

tk::Home home_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", recipe_("demo"));
    tk::write_file(index / "pkgs" / "t" / "tool.lua", recipe_("tool"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

Json read_(const fs::path& file) { return Json::parse(tk::read_file(file)); }

// The record of `program`'s version 1.0.0 in a document's `versions`.
Json& record_(Json& doc, std::string_view program) {
    auto& versions = doc["versions"][std::string(program)]["versions"];
    for (auto it = versions.begin(); it != versions.end(); ++it)
        if (it.key().ends_with("1.0.0")) return it.value();
    return versions["missing"];
}

tk::RunResult in_(const tk::Home& home, const fs::path& dir, std::vector<std::string> args) {
    tk::RunOptions o;
    o.argv = std::move(args);
    o.cwd = dir;
    return home.xlings(std::move(o));
}

tk::RunResult program_(const tk::Home& home, const fs::path& dir, std::string_view name) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / name).string()};
    o.env = home.env();
    o.cwd = dir;
    return tk::run(o);
}

}  // namespace

E2E RecordIdentity__ARecordNamesItsPayloadAndAnOlderOneIsBroughtForwardOnce{"RecordIdentity.ARecordNamesItsPayloadAndAnOlderOneIsBroughtForwardOnce", tag{"area:xvm"}, tag{"medium"}, clause{"RECORD-IDENTITY-MIGRATION"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("record-identity");
    const auto config = home.dir() / ".xlings.json";
    expect(fatal(eq(home.xlings({"install", "xim:demo@1.0.0", "-y"}).exit_code, 0)));
    auto doc = read_(config);
    const auto written = record_(doc, "demo");
    expect(eq(written["payload"], Json{{"package", "xim:demo"}, {"version", "1.0.0"}, {"store", "home"}})) << written.dump();
    expect(eq(written.value("dir", ""), "bin")) << written.dump();
    // Beside it, derived from it, for the clients before this one.
    expect(eq(written.value("path", ""), (home.dir() / "data/xpkgs/xim-x-demo/1.0.0/bin").generic_string())) << written.dump();

    // An older client's record: the home's path, no identity. The first command that writes the
    // home brings it forward, once.
    auto& older = record_(doc, "demo");
    older.erase("payload");
    older.erase("dir");
    older["path"] = (home.dir() / "data/xpkgs/xim-x-demo/1.0.0/bin").generic_string();
    doc["upgrade"] = {{"to", "2026.1.1.1"}};
    tk::write_file(config, doc.dump());
    auto first = home.xlings({"subos", "new", "probe"});
    expect(fatal(eq(first.exit_code, 0))) << first.transcript();
    doc = read_(config);
    expect(eq(record_(doc, "demo")["payload"].value("package", ""), "xim:demo")) << record_(doc, "demo").dump();
    const auto ran = program_(home, home.root(), "demo");
    expect(eq(ran.exit_code, 0)) << ran.transcript();
    expect(ne(ran.out.find("demo 1.0.0"), std::string::npos)) << ran.transcript();

    // An identity that cannot be read is named with its fix, and its text is kept by a write.
    record_(doc, "demo")["payload"] = {{"package", 7}};
    tk::write_file(config, doc.dump());
    auto doctor = home.xlings({"self", "doctor"});
    expect(ne(doctor.transcript().find("payload-identity-unreadable"), std::string::npos)) << doctor.transcript();
    expect(ne(doctor.transcript().find("reinstall the package"), std::string::npos)) << doctor.transcript();
    expect(fatal(eq(home.xlings({"install", "xim:tool@1.0.0", "-y"}).exit_code, 0)));
    doc = read_(config);
    expect(eq(record_(doc, "demo")["payload"], Json{{"package", 7}})) << record_(doc, "demo").dump();

    // A project's record from before (an older client wrote the project's own registrations) is
    // brought forward at its first write.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ntool = '1.0.0'\n");
    expect(fatal(eq(in_(home, project, {"install"}).exit_code, 0)));
    const auto state = project / ".xlings" / ".xlings.json";
    auto projectDoc = read_(state);
    projectDoc["versions"] = {{"tool", {{"type", "program"}, {"filename", "tool"},
        {"versions", {{"1.0.0", {{"kind", "program"}, {"path", (home.dir() / "data/xpkgs/xim-x-tool/1.0.0/bin").generic_string()}}}}}}}};
    tk::write_file(state, projectDoc.dump());
    const auto read = in_(home, project, {"list"});
    expect(eq(read.exit_code, 0)) << read.transcript();
    expect(eq(read_(state).dump().find("\"payload\""), std::string::npos)) << "a read does not write";
    expect(fatal(eq(in_(home, project, {"install", "xim:demo@1.0.0", "-y"}).exit_code, 0)));
    projectDoc = read_(state);
    expect(eq(record_(projectDoc, "tool")["payload"].value("package", ""), "xim:tool")) << projectDoc.dump(2);
}};

E2E RecordIdentity__AnotherHomesRecordResolvesHereOrNeedsInstall{"RecordIdentity.AnotherHomesRecordResolvesHereOrNeedsInstall", tag{"area:xvm"}, tag{"medium"}, clause{"SCOPE-FOREIGN-RECORD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = home_("record-foreign");
    // A project carried from another machine: its records name that machine's home.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = '1.0.0'\n");
    Json foreign{{"versions", {{"demo", {{"type", "program"}, {"filename", "demo"},
        {"versions", {{"1.0.0", {{"path", "/elsewhere/.xlings/data/xpkgs/xim-x-demo/1.0.0/bin"}}}}}}}}}};
    tk::write_file(project / ".xlings" / ".xlings.json", foreign.dump());

    // Not in this home's store: not installed, and the install is the ordinary one.
    auto listed = in_(home, project, {"list", "--json"});
    expect(fatal(eq(listed.exit_code, 0))) << listed.transcript();
    const auto rows = Json::parse(listed.out)["packages"];
    const auto demo = std::ranges::find_if(rows, [](const Json& p) { return p.value("name", "") == "demo"; });
    expect(demo == rows.end() || !demo->value("installed", false)) << listed.out;
    const auto ran = program_(home, project, "demo");
    expect(ne(ran.exit_code, 0)) << ran.transcript();
    auto installed = in_(home, project, {"install"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(installed.transcript().find("elsewhere"), std::string::npos)) << installed.transcript();

    // In this home's store: the record resolves here, and the program runs.
    auto state = read_(project / ".xlings" / ".xlings.json");
    expect(eq(record_(state, "demo")["payload"].value("package", ""), "xim:demo")) << state.dump(2);
    const auto again = program_(home, project, "demo");
    expect(eq(again.exit_code, 0)) << again.transcript();
    expect(ne(again.out.find("demo 1.0.0"), std::string::npos)) << again.transcript();
}};
