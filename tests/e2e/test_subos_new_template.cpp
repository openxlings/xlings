// `subos new --from <template>` at a terminal: one command, one plan.
//
// Measured on 2026.10.9.2 with subos:luban-core: the template and its `from`
// were each installed by a child xlings with its own plan, then the declared
// packages by another child -- which, in its own process group, was stopped
// by the kernel the moment it probed the terminal, and the command sat there
// for 30 minutes. The template also said "installed, but 'luban-core' still
// resolves to subos:0.1.0 -- `xlings use` to switch": the same version, under
// its namespaced key.
import luban.testkit;
import luban.subos.rootfs;
import luban.subos.service.generation;
import xlings.test.support.presenter;
import std;
import nlohmann.json;
import luban.platform.target;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::size_t count(std::string_view text, std::string_view what) {
    std::size_t n = 0;
    for (auto at = text.find(what); at != std::string_view::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

std::string template_recipe(std::string_view name, const Json& manifest) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{}', type = 'subos', archs = {{'x86_64', 'aarch64'}},
            xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(dir)
    io.writefile(path.join(dir, '.xlings.json'), {})
    return true
end
)LUA", name, Json(manifest.dump()).dump());
}

tk::Home fixture_home(std::string_view name,
                      const std::function<void(const fs::path&)>& more = {}) {
    auto home = tk::Home::isolated(name);
    const auto primary = home.root() / "primary";
    const auto repo = home.root() / "index";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(repo / "pkgs/h/hello.lua", R"LUA(
package = { spec = '1', name = 'hello', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'hello'), '#!/bin/sh\necho hello\n')
    return true
end
)LUA");
    tk::write_file(repo / "pkgs/t/t-base.lua", template_recipe("t-base",
        Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0"}}, {"workspace", Json::object()}}));
    tk::write_file(repo / "pkgs/t/t-top.lua", template_recipe("t-top",
        Json{{"subos_kind", "rootfs"}, {"from", "fixture:t-base@1.0.0"}, {"packages", Json::array()},
             {"workspace", Json::object()}}));
    if (more) more(repo);
    Json config{{"mirror", "GLOBAL"}, {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", Json::array({{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
                                    {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin/xlings");
    auto initialized = home.xlings({"self", "init"});
    expect(eq(initialized.exit_code, 0)) << initialized.transcript();
    // Its roots' presenter, as a release has Luban's.
    xlings::test::place_presenter(home.dir());
    return home;
}

}  // namespace

E2E SubosNewTemplate__AtATerminalTheChainAndItsPackagesAreOnePlanAndNothingHangs{"SubosNewTemplate.AtATerminalTheChainAndItsPackagesAreOnePlanAndNothingHangs", tag{"area:subos"}, tag{"medium"}, clause{"UX-NO-HANG"}, clause{"UX-ONE-PLAN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    auto home = fixture_home("subos-new-template");
    // Whatever this machine's own bwrap can do, the home's says yes: the
    // host check is the other test's subject, not this one's.
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    // A terminal, as a person has one: the nested installs must neither be
    // stopped for touching it nor print a plan of their own.
    tk::RunOptions run;
    run.argv = {"subos", "new", "box", "--owner", xlings::test::root_owner(), "--from", "fixture:t-top@1.0.0"};
    run.pty = true;
    run.env = {{"XLINGS_TOOLS_SEARCH", "home"}};
    run.timeout = std::chrono::seconds(90);
    auto created = home.xlings(run);
    // The words without their colours: a coordinate has two of them.
    created.out = std::regex_replace(created.out, std::regex("\x1b\\[[0-9;]*m"), "");
    expect(fatal(!static_cast<bool>(created.timed_out))) << "subos new did not finish:\n" << created.transcript();
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    // By its last word: an install that takes a moment is drawn in the rows of its progress too.
    expect(eq(count(created.out, "fixture:hello@1.0.0 installed"), 1u))
        << "one plan: the declared packages; the templates are plumbing\n" << created.out;
    expect(eq(count(created.out, "t-base@1.0.0"), 1u)) << "a template is no package that was installed\n" << created.out;
    expect(eq(count(created.out, "still resolves to"), 0u)) << created.out;
    expect(eq(count(created.out, "created from fixture:t-top@1.0.0"), 1u)) << created.out;
    expect(static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/fixture-x-hello/1.0.0/bin/hello")));
    const auto made = Json::parse(tk::read_file(home.dir() / "config/subos/box/instance.json"));
    expect(eq(made["edition"]["ref"], "fixture:t-top@1.0.0")) << made.dump();
    expect(eq(made["edition"]["chain"], Json::array({"fixture:t-base@1.0.0"}))) << made.dump();
    expect(eq(made["edition"]["packages"]["fixture:hello"], "1.0.0")) << made.dump();
}};

E2E SubosNewTemplate__AHostThatCannotMakeARootIsToldBeforeAnythingIsFetched{"SubosNewTemplate.AHostThatCannotMakeARootIsToldBeforeAnythingIsFetched", tag{"area:subos"}, tag{"medium"}, clause{"UX-PREFLIGHT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    if (tk::current_user() == "root") skip((std::ostringstream{} << "root is not who the user-namespace restriction is for").str());
    auto home = fixture_home("subos-new-preflight");
    // The only bwrap this home can see fails the way Ubuntu's AppArmor
    // restriction makes it fail.
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\necho 'bwrap: setting up uid map: Permission denied' >&2\nexit 1\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    // Nobody at a terminal (an agent): the one-time setup cannot be asked.
    auto created = home.xlings({"subos", "new", "box", "--owner", xlings::test::root_owner(), "--from", "fixture:t-top@1.0.0"},
                               {{"XLINGS_TOOLS_SEARCH", "home"}}, std::chrono::seconds(90));
    expect(fatal(!static_cast<bool>(created.timed_out))) << created.transcript();
    std::ifstream sysctl("/proc/sys/kernel/apparmor_restrict_unprivileged_userns");
    std::string restricted;
    std::getline(sysctl, restricted);
    if (restricted == "1") {
        expect(!static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/fixture-x-hello")))
            << "the declared packages were fetched for a root this host cannot run\n" << created.transcript();
        expect(eq(created.exit_code, 2)) << "a question nobody can answer: exit 2\n" << created.transcript();
        expect(ne(created.transcript().find("one-time setup"), std::string::npos)) << created.transcript();
        expect(ne(created.transcript().find("-y"), std::string::npos)) << "the answer, spelled\n" << created.transcript();
    } else {
        // Nothing the setup lifts: said before the download, and the root is
        // still made (an export does not need to enter it).
        expect(ne(created.transcript().find("cannot enter a root yet"), std::string::npos))
            << "the cause, first\n" << created.transcript();
    }
}};

E2E SubosNewTemplate__AnEditionDeclaresItsAbiAndOneThisMachineCannotRunIsRefusedFirst{"SubosNewTemplate.AnEditionDeclaresItsAbiAndOneThisMachineCannotRunIsRefusedFirst", tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-ABI"}, clause{"LUBAN-EDITION-MIN-CLIENT"}, clause{"LUBAN-EDITION-RECORD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    auto home = fixture_home("subos-new-abi");
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    const auto repo = home.root() / "index";
    const std::string host = luban::platform::host().arch;
    const std::string other = host == "x86_64" ? "aarch64" : "x86_64";
    auto edition = [&](std::string name, nlohmann::json abi) {
        tk::write_file(repo / "pkgs" / name.substr(0, 1) / (name + ".lua"), template_recipe(name,
            Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0"}}, {"abi", abi},
                 {"boot", {{"init", "/sbin/init"}, {"kernel", "xim:linux-kernel-virt"}, {"kernel_min", "5.10"}}},
                 {"workspace", Json::object()}}));
    };
    edition("abi-other", other + "-linux-gnu");
    edition("abi-musl", Json{{"arch", host}, {"kernel", "linux"}, {"libc", "musl"}});
    edition("abi-uclibc", Json{{"arch", host}, {"kernel", "linux"}, {"libc", "uclibc"}});
    edition("abi-here", host + "-linux-gnu");
    tk::write_file(repo / "pkgs/n/newer.lua", template_recipe("newer",
        Json{{"subos_kind", "rootfs"}, {"min_client", "9999.1.1.1"}, {"packages", {"fixture:hello@1.0.0"}},
             {"abi", host + "-linux-gnu"}, {"workspace", Json::object()}}));
    const std::map<std::string, std::string> env{{"XLINGS_TOOLS_SEARCH", "home"}};
    // An edition that uses what a newer client reads says so: refused first.
    auto newer = home.xlings({"subos", "new", "n", "--owner", xlings::test::root_owner(), "--from", "fixture:newer@1.0.0"}, env);
    expect(ne(newer.exit_code, 0)) << newer.transcript();
    expect(ne(newer.transcript().find("needs xlings >= 9999.1.1.1"), std::string::npos)) << newer.transcript();
    expect(ne(newer.transcript().find("xlings self update"), std::string::npos)) << newer.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/n"))) << "half-made";
    auto refused = home.xlings({"subos", "new", "a", "--owner", xlings::test::root_owner(), "--from", "fixture:abi-other@1.0.0"}, env);
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("built for " + other), std::string::npos)) << refused.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/fixture-x-hello"))) << "fetched for a root it then refused";
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/a"))) << "half-made";
    // libc is a choice: musl is made (luban-tiny-musl), one the index has no
    // payloads for is refused, naming it.
    auto musl = home.xlings({"subos", "new", "b", "--owner", xlings::test::root_owner(), "--from", "fixture:abi-musl@1.0.0"}, env);
    expect(eq(musl.exit_code, 0)) << musl.transcript();
    auto uclibc = home.xlings({"subos", "new", "b2", "--owner", xlings::test::root_owner(), "--from", "fixture:abi-uclibc@1.0.0"}, env);
    expect(ne(uclibc.exit_code, 0));
    expect(ne(uclibc.transcript().find("libc=uclibc"), std::string::npos)) << uclibc.transcript();
    auto made = home.xlings({"subos", "new", "c", "--owner", xlings::test::root_owner(), "--from", "fixture:abi-here@1.0.0"}, env);
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    const auto instance = Json::parse(tk::read_file(home.dir() / "config/subos/c/instance.json"));
    expect(eq(instance["root_abi"]["arch"], host));
    expect(eq(instance["root_abi"]["libc"], "gnu"));
    // The edition layer, as it resolved: what an upgrade diffs against.
    expect(eq(instance["edition"]["ref"], "fixture:abi-here@1.0.0")) << instance.dump();
    expect(static_cast<bool>(instance["edition"]["chain"].empty())) << instance.dump();
    expect(eq(instance["edition"]["packages"]["fixture:hello"], "1.0.0")) << instance.dump();
    expect(eq(instance["boot"]["kernel"], "xim:linux-kernel-virt")) << "a hint for an image, recorded";
    expect(!static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/xim-x-linux-kernel-virt"))) << "never installed into the root";
}};

E2E SubosNewTemplate__AnUpgradeMovesTheEditionsPackagesKeepsTheUsersAndNeedsAYes{"SubosNewTemplate.AnUpgradeMovesTheEditionsPackagesKeepsTheUsersAndNeedsAYes", tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-UPGRADE"}, clause{"LUBAN-EDITION-RECORD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    auto home = fixture_home("subos-upgrade");
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    const auto repo = home.root() / "index";
    const std::string host = luban::platform::host().arch;
    // A package in two versions, one the edition drops, one it adds.
    auto plain = [&](std::string name, std::vector<std::string> versions) {
        std::string xpm;
        for (auto& v : versions) xpm += std::format("['{}'] = {{}}, ", v);
        tk::write_file(repo / "pkgs" / name.substr(0, 1) / (name + ".lua"), std::format(R"LUA(
package = {{ spec = '1', name = '{}', archs = {{'x86_64', 'aarch64'}}, xpm = {{ linux = {{ {} }} }} }}
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'share'))
    io.writefile(path.join(dir, 'share', 'v'), pkginfo.version())
    return true
end
)LUA", name, xpm));
    };
    plain("lib", {"1.0.0", "2.0.0"});
    plain("old", {"1.0.0"});
    plain("added", {"1.0.0"});
    // A program, whose name in the system is the version its edition has.
    tk::write_file(repo / "pkgs/t/tool.lua", R"LUA(
package = { spec = '1', name = 'tool', archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['1.0.0'] = {}, ['2.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'tool'), '#!/bin/sh\necho tool ' .. pkginfo.version() .. '\n')
    return true
end
function config() xvm.add('tool', { bindir = path.join(pkginfo.install_dir(), 'bin') }) return true end
)LUA");
    const auto tool = [&] {
        std::error_code none;
        return fs::weakly_canonical(home.dir() / "subos/u/root/usr/bin/tool", none).parent_path().parent_path().filename().string();
    };
    const Json v1{{"subos_kind", "rootfs"}, {"abi", host + "-linux-gnu"},
                  {"packages", {"fixture:lib@1.0.0", "fixture:old@1.0.0", "fixture:tool@1.0.0"}}, {"workspace", Json::object()}};
    const Json v2{{"subos_kind", "rootfs"}, {"abi", host + "-linux-gnu"},
                  {"packages", {"fixture:lib@2.0.0", "fixture:added@1.0.0", "fixture:tool@2.0.0"}}, {"workspace", Json::object()}};
    // The edition, in the versions given (the last is its newest).
    auto edition = [&](const std::vector<std::pair<std::string, Json>>& versions) {
        std::string xpm, manifests;
        for (const auto& [v, m] : versions) {
            xpm += std::format("['{}'] = {{}}, ", v);
            manifests += std::format("['{}'] = {}, ", v, Json(m.dump()).dump());
        }
        tk::write_file(repo / "pkgs/e/ed.lua", std::format(R"LUA(
package = {{ spec = '1', name = 'ed', type = 'subos', archs = {{'x86_64', 'aarch64'}},
            xpm = {{ linux = {{ ['latest'] = {{ ref = '{}' }}, {} }} }} }}
import('xim.libxpkg.pkginfo')
local manifests = {{ {} }}
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'usr', 'share', 'factory', 'etc'))
    io.writefile(path.join(dir, '.xlings.json'), manifests[pkginfo.version()])
    io.writefile(path.join(dir, 'usr', 'share', 'factory', 'etc', 'motd'), 'ed ' .. pkginfo.version() .. '\n')
    return true
end
)LUA", versions.back().first, xpm, manifests));
    };
    edition({{"1.0.0", v1}, {"2.0.0", v2}});
    const std::map<std::string, std::string> env{{"XLINGS_TOOLS_SEARCH", "home"}};
    auto made = home.xlings({"subos", "new", "u", "--owner", xlings::test::root_owner(), "--from", "fixture:ed@1.0.0"}, env);
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    auto record = [&] { return Json::parse(tk::read_file(home.dir() / "config/subos/u/instance.json"))["edition"]; };
    expect(eq(record()["ref"], "fixture:ed@1.0.0"));
    expect(eq(tool(), "1.0.0"));

    // The plan: lib follows the edition, added comes, old stays (said).
    auto dry = home.xlings({"subos", "upgrade", "u", "--dry-run"}, env);
    expect(fatal(eq(dry.exit_code, 0))) << dry.transcript();
    expect(ne(dry.out.find("fixture:ed@1.0.0 -> fixture:ed@2.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.out.find("upgrade  fixture:lib 1.0.0 -> 2.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.out.find("add      fixture:added@1.0.0"), std::string::npos)) << dry.transcript();
    expect(ne(dry.out.find("fixture:old (the edition no longer has it"), std::string::npos)) << dry.transcript();
    expect(eq(record()["ref"], "fixture:ed@1.0.0")) << "a dry run changes nothing";

    // Nobody to ask: nothing changes, the exact flag is given.
    auto unasked = home.xlings({"subos", "upgrade", "u"}, env);
    expect(eq(unasked.exit_code, 2)) << unasked.transcript();
    expect(ne(unasked.transcript().find("-y"), std::string::npos)) << unasked.transcript();
    expect(eq(record()["ref"], "fixture:ed@1.0.0"));

    auto done = home.xlings({"subos", "upgrade", "u", "-y"}, env);
    expect(fatal(eq(done.exit_code, 0))) << done.transcript();
    expect(eq(record()["ref"], "fixture:ed@2.0.0")) << record().dump();
    expect(eq(record()["packages"]["fixture:lib"], "2.0.0")) << record().dump();
    expect(eq(record()["packages"]["fixture:added"], "1.0.0")) << record().dump();
    expect(eq(tool(), "2.0.0")) << "what the edition moved to is what runs";
    expect(static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/fixture-x-old/1.0.0"))) << "dropped by the edition, kept here";
    expect(ne(tk::read_file(home.dir() / "subos/u/usr/share/factory/etc/motd").find("ed 2.0.0"), std::string::npos))
        << "the edition's files are the new one's";
    auto again = home.xlings({"subos", "upgrade", "u", "-y"}, env);
    expect(fatal(eq(again.exit_code, 0))) << again.transcript();
    expect(ne(again.out.find("up to date"), std::string::npos)) << again.transcript();
    expect(eq(record()["brought"]["fixture:lib"], Json::array({"1.0.0"}))) << "what it moved on from: " << record().dump();

    // The next edition moves lib again: lib 1.0.0, still here, is what the
    // edition brought before -- not a version the user chose.
    plain("lib", {"1.0.0", "2.0.0", "3.0.0"});
    const Json v3{{"subos_kind", "rootfs"}, {"abi", host + "-linux-gnu"},
                  {"packages", {"fixture:lib@3.0.0", "fixture:added@1.0.0", "fixture:tool@2.0.0"}}, {"workspace", Json::object()}};
    edition({{"1.0.0", v1}, {"2.0.0", v2}, {"3.0.0", v3}});
    auto second = home.xlings({"subos", "upgrade", "u", "--dry-run"}, env);
    expect(fatal(eq(second.exit_code, 0))) << second.transcript();
    expect(ne(second.out.find("upgrade  fixture:lib 2.0.0 -> 3.0.0"), std::string::npos)) << second.transcript();
    expect(eq(second.out.find("keep     fixture:lib"), std::string::npos)) << second.transcript();
    // A record from before the edition kept what it brought: the versions
    // older than the one it last brought are taken for its own.
    auto instance = Json::parse(tk::read_file(home.dir() / "config/subos/u/instance.json"));
    instance["edition"].erase("brought");
    tk::write_file(home.dir() / "config/subos/u/instance.json", instance.dump());
    auto older = home.xlings({"subos", "upgrade", "u", "-y"}, env);
    expect(fatal(eq(older.exit_code, 0))) << older.transcript();
    expect(ne(older.out.find("upgrade  fixture:lib 2.0.0 -> 3.0.0"), std::string::npos)) << older.transcript();
    expect(eq(record()["packages"]["fixture:lib"], "3.0.0")) << record().dump();
    expect(eq(record()["brought"]["fixture:lib"], Json::array({"1.0.0", "2.0.0"}))) << record().dump();

    // Prepared alone, as the owner of a system asks for it: the edition's record, its files and its packages are those in
    // effect until the generation is taken, and are the next one's then; one that is dropped leaves nothing.
    const Json v4{{"subos_kind", "rootfs"}, {"abi", host + "-linux-gnu"},
                  {"packages", {"fixture:lib@1.0.0", "fixture:added@1.0.0", "fixture:hello@1.0.0", "fixture:tool@1.0.0"}}, {"workspace", Json::object()}};
    edition({{"1.0.0", v1}, {"2.0.0", v2}, {"3.0.0", v3}, {"4.0.0", v4}});
    std::string said;
    const auto asked = [&](const std::string& capability, Json call) {
        call["subos"] = "u";
        const auto run = home.xlings({"interface", capability, "--args", call.dump()}, env);
        said = run.transcript();
        expect(fatal(eq(run.exit_code, 0))) << run.transcript();
        std::istringstream lines(run.out);
        Json last;
        for (std::string text; std::getline(lines, text);)
            if (const auto line = Json::parse(text, nullptr, false); line.is_object() && line.value("dataKind", "") == "generation")
                last = line["payload"].is_string() ? Json::parse(line["payload"].get<std::string>()) : line["payload"];
        return last;
    };
    const auto motd = [&](const fs::path& usr) { return tk::read_file(usr / "share/factory/etc/motd"); };
    const auto settings = [&] { return tk::read_file(home.dir() / "config/subos/u/instance.json") + tk::read_file(home.dir() / "subos/u/xlings.toml"); };
    const auto was = settings();
    for (const bool taken : {false, true}) {
        const auto next = asked("prepare_generation", {{"change", {{"edition", "4.0.0"}}}, {"asked_by", "luban upgrade"}, {"reason", "edition 4.0.0"}});
        expect(fatal(eq(next.value("state", ""), "prepared"))) << next.dump();
        expect(eq(settings(), was));
        expect(ne(motd(home.dir() / "subos/u/root/usr").find("ed 3.0.0"), std::string::npos)) << motd(home.dir() / "subos/u/root/usr");
        expect(ne(motd(next.value("usr", std::string{})).find("ed 4.0.0"), std::string::npos)) << motd(next.value("usr", std::string{}));
        expect(std::ranges::contains(next["packages"], Json("fixture:hello"), [](const Json& row) { return row["package"]; })) << next.dump();
        if (!taken) {
            (void)asked("drop_generation", {{"number", next["number"]}});
            expect(eq(settings(), was));
            continue;
        }
        (void)asked("take_generation", {{"number", next["number"]}, {"expected", next["base"]}});
        expect(eq(record()["ref"], "fixture:ed@4.0.0")) << record().dump();
        expect(eq(record()["packages"]["fixture:lib"], "1.0.0")) << record().dump();
        expect(eq(tool(), "1.0.0")) << "an edition may go back a version";
        expect(ne(motd(home.dir() / "subos/u/root/usr").find("ed 4.0.0"), std::string::npos)) << motd(home.dir() / "subos/u/root/usr");
        expect(ne(home.xlings({"subos", "upgrade", "u", "--dry-run"}, env).out.find("up to date"), std::string::npos));
    }

    // One that fails leaves the system as it was, what it did before it failed included; made again, it goes through.
    plain("broken", {"1.0.0"});
    const auto recipe = tk::read_file(repo / "pkgs/b/broken.lua");
    tk::write_file(repo / "pkgs/b/broken.lua", std::regex_replace(recipe, std::regex("function install\\(\\)"), "function install()\n    do return false end"));
    const Json v5{{"subos_kind", "rootfs"}, {"abi", host + "-linux-gnu"},
                  {"packages", {"fixture:lib@3.0.0", "fixture:added@1.0.0", "fixture:tool@2.0.0", "fixture:broken@1.0.0"}}, {"workspace", Json::object()}};
    edition({{"1.0.0", v1}, {"2.0.0", v2}, {"3.0.0", v3}, {"4.0.0", v4}, {"5.0.0", v5}});
    const auto at_four = settings();
    const auto generation = [&] { return luban::subos::rootfs::current(home.dir() / "subos/u").value_or(0); };
    const int four = generation();
    const auto failed = home.xlings({"subos", "upgrade", "u", "-y"}, env);
    expect(ne(failed.exit_code, 0)) << failed.transcript();
    expect(ne(failed.transcript().find("'u' is as it was"), std::string::npos)) << failed.transcript();
    expect(eq(generation(), four));
    expect(eq(settings(), at_four));
    expect(eq(tool(), "1.0.0"));
    expect(ne(tk::read_file(home.dir() / "subos/u/usr/share/factory/etc/motd").find("ed 4.0.0"), std::string::npos)) << "the files of the edition that failed";
    tk::write_file(repo / "pkgs/b/broken.lua", recipe);
    const auto through = home.xlings({"subos", "upgrade", "u", "-y"}, env);
    expect(fatal(eq(through.exit_code, 0))) << through.transcript();
    expect(eq(record()["ref"], "fixture:ed@5.0.0")) << record().dump();
    expect(eq(tool(), "2.0.0"));
    expect(eq(luban::subos::service::generations_of(home.dir() / "subos/u").previous, four)) << "one upgrade is one generation";

    // Every package that is the person's is brought up to date; those of the edition move with it.
    plain("mine", {"1.0.0"});
    expect(fatal(eq(home.xlings({"install", "fixture:mine", "--subos", "u", "-y"}, env).exit_code, 0)));
    plain("mine", {"1.0.0", "2.0.0"});
    plain("lib", {"1.0.0", "2.0.0", "3.0.0", "4.0.0"});
    const auto all = asked("prepare_generation", {{"change", {{"update", {"*"}}}}});
    expect(fatal(eq(all["packages"].size(), 1u))) << all.dump() << said;
    expect(eq(all["packages"][0]["package"], "fixture:mine")) << all.dump();
    expect(eq(all["packages"][0]["to"], "2.0.0")) << all.dump();
    (void)asked("drop_generation", {{"number", all["number"]}});

    // An unpinned package (an agent) is at the index's newest when made:
    // not an upgrade until the index has a newer one.
    tk::write_file(repo / "pkgs/u/unpinned.lua", template_recipe("unpinned",
        Json{{"subos_kind", "rootfs"}, {"abi", host + "-linux-gnu"}, {"packages", {"fixture:lib"}},
             {"workspace", Json::object()}}));
    auto fresh = home.xlings({"subos", "new", "un", "--owner", xlings::test::root_owner(), "--from", "fixture:unpinned@1.0.0"}, env);
    expect(fatal(eq(fresh.exit_code, 0))) << fresh.transcript();
    auto current = home.xlings({"subos", "upgrade", "un", "--dry-run"}, env);
    expect(fatal(eq(current.exit_code, 0))) << current.transcript();
    expect(ne(current.out.find("up to date"), std::string::npos)) << current.transcript();

    // Its first generation knows its edition: what comes of a change that is not taken is the record it had.
    const auto unpinned = [&] { return tk::read_file(home.dir() / "config/subos/un/instance.json"); };
    const auto at_first = unpinned();
    expect(at_first.contains("fixture:unpinned@1.0.0")) << at_first;
    const auto tried = home.xlings({"interface", "prepare_generation", "--args", R"({"subos":"un","change":{"install":["fixture:hello@1.0.0"]}})"}, env);
    expect(fatal(eq(tried.exit_code, 0))) << tried.transcript();
    expect(eq(unpinned(), at_first));

    // A system that is of none takes its first the same way: prepared, tried, taken, and gone back from.
    const auto bare = home.xlings({"subos", "new", "first", "--rootfs", "--owner", xlings::test::root_owner()}, env);
    expect(fatal(eq(bare.exit_code, 0))) << bare.transcript();
    const auto ask = [&](const std::string& capability, const Json& call) {
        const auto run = home.xlings({"interface", capability, "--args", call.dump()}, env);
        expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    };
    const auto first = [&] { return Json::parse(tk::read_file(home.dir() / "config/subos/first/instance.json")); };
    const auto at = [&] { return luban::subos::rootfs::current(home.dir() / "subos/first").value_or(0); };
    const int empty = at();
    ask("prepare_generation", {{"subos", "first"}, {"change", {{"edition", "fixture:ed@2.0.0"}}}});
    expect(!first().contains("edition")) << first().dump();
    expect(eq(at(), empty));
    ask("take_generation", {{"subos", "first"}, {"number", empty + 1}, {"expected", empty}});
    expect(eq(first()["edition"].value("ref", ""), "fixture:ed@2.0.0")) << first().dump();
    expect(eq(first()["edition"]["packages"]["fixture:tool"], "2.0.0")) << first().dump();
    expect(eq(first()["root_abi"].value("arch", ""), host)) << first().dump();
    expect(fs::exists(fs::symlink_status(home.dir() / "subos/first/root/usr/bin/tool")));
    ask("take_generation", {{"subos", "first"}, {"number", empty}, {"expected", empty + 1}});
    expect(!first().contains("edition") && !first().contains("root_abi")) << first().dump();
    expect(!fs::exists(fs::symlink_status(home.dir() / "subos/first/root/usr/bin/tool")));

    // An environment not made from an edition says so.
    expect(fatal(eq(home.xlings({"subos", "new", "plain"}, env).exit_code, 0)));
    auto none = home.xlings({"subos", "upgrade", "plain"}, env);
    expect(ne(none.exit_code, 0));
    expect(ne(none.transcript().find("has no edition to upgrade from"), std::string::npos)) << none.transcript();
}};

// A home an older client filled: its payloads carry no resolution record (the
// evidence a root scope checks), and a record of one points at a runtime this
// root does not have. `subos new --from` makes the root anyway -- the plan
// migrates what it can prove and reinstalls what it cannot -- instead of
// failing every node that needs one and telling the user to run
// `install --reconfig`.
E2E SubosNewTemplate__AnOlderClientsPayloadsAreMigratedNotRefused{"SubosNewTemplate.AnOlderClientsPayloadsAreMigratedNotRefused", tag{"area:subos"}, tag{"medium"}, clause{"UPGRADE-OLD-HOME-LUBAN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    // A root with a loader cache (an ldconfig) is one whose every payload is
    // checked against its resolution record when the root is refreshed.
    auto home = fixture_home("subos-new-old-payloads", [](const fs::path& repo) {
        tk::write_file(repo / "pkgs/l/libc.lua", R"LUA(
package = { spec = '1', name = 'libc', archs = {'x86_64', 'aarch64'}, programs = {'ldconfig'},
            xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'ldconfig'), '#!/bin/sh\nexit 0\n')
    return true
end
function config()
    xvm.add('ldconfig', {bindir = path.join(pkginfo.install_dir(), 'bin')})
    return true
end
)LUA");
        // A tool a package of the edition depends on (patchelf, make, ninja).
        tk::write_file(repo / "pkgs/t/tool.lua", R"LUA(
package = { spec = '1', name = 'tool', archs = {'x86_64', 'aarch64'}, programs = {'tool'},
            xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'tool'), '#!/bin/sh\necho tool\n')
    return true
end
function config()
    xvm.add('tool', {bindir = path.join(pkginfo.install_dir(), 'bin')})
    return true
end
)LUA");
        tk::write_file(repo / "pkgs/a/app.lua", R"LUA(
package = { spec = '1', name = 'app', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { deps = {'fixture:tool'}, ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'share'))
    io.writefile(path.join(pkginfo.install_dir(), 'share', 'app'), 'app')
    return true
end
)LUA");
        tk::write_file(repo / "pkgs/t/t-libc.lua", template_recipe("t-libc",
            Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:libc@1.0.0", "fixture:app@1.0.0"}},
                 {"workspace", Json::object()}}));
    });
    // The home's bwrap says yes, and "runs" the root's ldconfig: a cache in
    // the staging directory it is handed.
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nfor a in \"$@\"; do case \"$a\" in\n"
                          "  */ldcache-*/ld.so.cache) printf 'glibc-ld.so.cache1.1%040d' 0 > \"$a\";;\n"
                          "  */ldcache-*) [ -d \"$a\" ] && printf 'glibc-ld.so.cache1.1%040d' 0 > \"$a/ld.so.cache\";;\n"
                          "esac; done\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    const std::map<std::string, std::string> env{{"XLINGS_TOOLS_SEARCH", "home"}};

    auto installed = home.xlings({"install", "fixture:tool@1.0.0", "-y", "--no-declare"}, env);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto payload = home.dir() / "data/xpkgs/fixture-x-tool/1.0.0";
    expect(fatal(static_cast<bool>(fs::exists(payload / ".xlings-resolution.json"))));
    fs::remove(payload / ".xlings-resolution.json");   // as an older client left it

    auto made = home.xlings({"subos", "new", "box", "--owner", xlings::test::root_owner(), "--from", "fixture:t-libc@1.0.0", "-y"}, env);
    const auto out = made.transcript();
    expect(eq(made.exit_code, 0)) << out;
    expect(eq(out.find("--reconfig"), std::string::npos)) << out;
    expect(eq(out.find("missing checked runtime resolution"), std::string::npos)) << out;
    expect(static_cast<bool>(fs::exists(payload / ".xlings-resolution.json"))) << out;
}};

// A payload recorded against another runtime than the root's (zlib built
// against glibc 2.44, a root of 2.44.3) is reinstalled against the root's, in
// place -- unless a subos still uses it with the old runtime, which is a real
// conflict and is said before anything changes.
E2E SubosNewTemplate__APayloadBuiltAgainstAnotherRuntimeIsRebuiltOrTheConflictNamed{"SubosNewTemplate.APayloadBuiltAgainstAnotherRuntimeIsRebuiltOrTheConflictNamed", tag{"area:subos"}, tag{"medium"}, clause{"UPGRADE-OLD-HOME-LUBAN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    auto home = fixture_home("subos-new-rebind", [](const fs::path& repo) {
        tk::write_file(repo / "pkgs/l/libr.lua", R"LUA(
package = { spec = '1', name = 'libr', archs = {'x86_64', 'aarch64'}, programs = {'libr'},
            xpm = { linux = { ['1.0.0'] = {}, ['2.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin')); os.mkdir(path.join(dir, 'lib'))
    io.writefile(path.join(dir, 'bin', 'libr'), '#!/bin/sh\nexit 0\n')
    io.writefile(path.join(dir, 'lib', 'libr.so'), 'x')
    return true
end
function config()
    xvm.add('libr', {bindir = path.join(pkginfo.install_dir(), 'bin')})
    return true
end
)LUA");
        tk::write_file(repo / "pkgs/z/zz.lua", R"LUA(
package = { spec = '1', name = 'zz', archs = {'x86_64', 'aarch64'}, programs = {'zz'},
            xpm = { linux = { deps = {'fixture:libr@2.0.0'}, ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'zz'), '#!/bin/sh\nexit 0\n')
    return true
end
function config()
    xvm.add('zz', {bindir = path.join(pkginfo.install_dir(), 'bin')})
    return true
end
)LUA");
        tk::write_file(repo / "pkgs/t/t-zz.lua", template_recipe("t-zz",
            Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:libr@2.0.0", "fixture:zz@1.0.0"}},
                 {"workspace", Json::object()}}));
    });
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    const std::map<std::string, std::string> env{{"XLINGS_TOOLS_SEARCH", "home"}};
    for (const auto* t : {"fixture:libr@1.0.0", "fixture:libr@2.0.0", "fixture:zz@1.0.0"}) {
        auto r = home.xlings({"install", t, "-y", "--no-declare"}, env);
        expect(fatal(eq(r.exit_code, 0))) << t << "\n" << r.transcript();
    }
    const auto store = home.dir() / "data/xpkgs";
    const auto record = store / "fixture-x-zz/1.0.0/.xlings-resolution.json";
    // As a client of the old runtime recorded it: linked against libr 1.0.0.
    auto old_record = [&] {
        auto doc = Json::parse(tk::read_file(record));
        doc["deps"][0]["version"] = "1.0.0";
        doc["deps"][0]["install_dir"] = (store / "fixture-x-libr/1.0.0").string();
        doc["deps"][0]["libdirs"] = Json::array({(store / "fixture-x-libr/1.0.0/lib").string()});
        tk::write_file(record, doc.dump(2));
    };

    // default still uses zz with libr 1.0.0: a conflict, said before anything is made.
    old_record();
    expect(fatal(eq(home.xlings({"use", "libr", "1.0.0"}, env).exit_code, 0)));
    auto refused = home.xlings({"subos", "new", "conflict", "--owner", xlings::test::root_owner(), "--from", "fixture:t-zz@1.0.0", "-y"}, env);
    expect(ne(refused.exit_code, 0)) << refused.transcript();
    expect(ne(refused.transcript().find("which subos 'default' still uses"), std::string::npos))
        << refused.transcript();
    expect(ne(Json::parse(tk::read_file(record))["deps"][0]["version"], "2.0.0"));

    // default has moved to 2.0.0: zz is rebuilt against it, in place.
    expect(fatal(eq(home.xlings({"use", "libr", "2.0.0"}, env).exit_code, 0)));
    auto made = home.xlings({"subos", "new", "box", "--owner", xlings::test::root_owner(), "--from", "fixture:t-zz@1.0.0", "-y"}, env);
    expect(eq(made.exit_code, 0)) << made.transcript();
    expect(ne(made.transcript().find("built against libr 1.0.0"), std::string::npos)) << made.transcript();
    expect(eq(Json::parse(tk::read_file(record))["deps"][0]["version"], "2.0.0")) << made.transcript();
}};

// What `luban new` says (Luban design 2026-10-12 §5): the edition once, not
// one `[1/1] installed` per template; a package whose dependency failed is
// one line under the cause, not an error each; an unfinished environment is
// finished by running the same command again -- never by a pasted
// `xlings install` of every package.
E2E SubosNewTemplate__TheEditionIsOneLineAndTheSameCommandFinishesWhatFailed{"SubosNewTemplate.TheEditionIsOneLineAndTheSameCommandFinishesWhatFailed", tag{"area:subos"}, tag{"medium"}, clause{"LUBAN-NEW-OUTPUT"}, clause{"LUBAN-NEW-RERUN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a rootfs SubOS is a Linux root").str());
    fs::path gate;
    auto home = fixture_home("subos-new-rerun", [&](const fs::path& repo) {
        gate = repo.parent_path() / "base-fails";
        tk::write_file(repo / "pkgs/b/base.lua", std::format(R"LUA(
package = {{ spec = '1', name = 'base', archs = {{'x86_64', 'aarch64'}}, programs = {{'base'}},
            xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    if os.isfile('{}') then error('base cannot be built here') end
    os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
    io.writefile(path.join(pkginfo.install_dir(), 'bin', 'base'), '#!/bin/sh\n')
    return true
end
function config()
    xvm.add('base', {{bindir = path.join(pkginfo.install_dir(), 'bin')}})
    return true
end
)LUA", gate.generic_string()));
        for (const auto* top : {"onbase-a", "onbase-b"}) {
            tk::write_file(repo / "pkgs/o" / std::format("{}.lua", top), std::format(R"LUA(
package = {{ spec = '1', name = '{}', archs = {{'x86_64', 'aarch64'}},
            xpm = {{ linux = {{ deps = {{'fixture:base'}}, ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'share'))
    io.writefile(path.join(pkginfo.install_dir(), 'share', 'x'), 'x')
    return true
end
)LUA", top));
        }
        tk::write_file(repo / "pkgs/t/t-rerun.lua", template_recipe("t-rerun",
            Json{{"subos_kind", "rootfs"}, {"from", "fixture:t-base@1.0.0"},
                 {"packages", {"fixture:onbase-a@1.0.0", "fixture:onbase-b@1.0.0"}},
                 {"workspace", Json::object()}}));
    });
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    const std::map<std::string, std::string> env{{"XLINGS_TOOLS_SEARCH", "home"}};
    const std::vector<std::string> make{"subos", "new", "dev", "--owner", xlings::test::root_owner(), "--from", "fixture:t-rerun@1.0.0", "-y"};

    tk::write_file(gate, "1");
    auto failed = home.xlings(make, env);
    const auto out = failed.transcript();
    expect(ne(failed.exit_code, 0)) << out;
    expect(ne(out.find("from fixture:t-rerun@1.0.0 <- fixture:t-base@1.0.0"), std::string::npos)) << out;
    expect(eq(out.find("installed fixture:t-"), std::string::npos)) << "a template is plumbing\n" << out;
    expect(eq(out.find("root generation"), std::string::npos)) << out;
    expect(ne(out.find("base cannot be built here"), std::string::npos)) << out;
    expect(ne(out.find("2 package(s) not installed because fixture:base@1.0.0 failed"), std::string::npos)) << out;
    expect(eq(count(out, "its dependency"), 0u)) << "the cascade is one line\n" << out;
    expect(ne(out.find("the same command again finishes it"), std::string::npos)) << out;
    expect(eq(out.find("xlings install -y --subos"), std::string::npos)) << out;

    // Another edition under the same name is not a re-run.
    auto other = home.xlings({"subos", "new", "dev", "--owner", xlings::test::root_owner(), "--from", "fixture:t-top@1.0.0", "-y"}, env);
    expect(ne(other.exit_code, 0)) << other.transcript();
    expect(ne(other.transcript().find("was being made from fixture:t-rerun@1.0.0"), std::string::npos))
        << other.transcript();

    fs::remove(gate);
    auto finished = home.xlings(make, env);
    expect(eq(finished.exit_code, 0)) << finished.transcript();
    expect(ne(finished.transcript().find("finishing 'dev'"), std::string::npos)) << finished.transcript();
    const auto instance = Json::parse(tk::read_file(home.dir() / "config/subos/dev/instance.json"));
    expect(!static_cast<bool>(instance.contains("making"))) << instance.dump();
    expect(eq(instance["edition"]["ref"], "fixture:t-rerun@1.0.0")) << instance.dump();
    expect(eq(instance["edition"]["packages"]["fixture:onbase-a"], "1.0.0")) << instance.dump();
}};

// What a template would make, read and not made (design 2026-10-18 §5.3):
// each layer of its chain with its index and its manifest as written, the
// packages merged, as data and as lines; nothing in the home changes.
E2E SubosNewTemplate__ADryRunSaysWhatTheChainIsAndMakesNothing{"SubosNewTemplate.ADryRunSaysWhatTheChainIsAndMakesNothing", tag{"area:subos"}, tag{"medium"}, clause{"LUBAN-FROM-CHAIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = fixture_home("subos-dry-run", [](const fs::path& repo) {
        tk::write_file(repo / "pkgs/t/t-luban.lua", template_recipe("t-luban",
            Json{{"subos_kind", "rootfs"}, {"from", "fixture:t-top@1.0.0"}, {"packages", Json::array()},
                 {"workspace", Json::object()},
                 {"luban", {{"settings", {{"desktop", "lxqt"}}}, {"requires", {"root-layout>=2"}}}}}));
    });
    auto plan = home.xlings({"interface", "subos_command", "--args",
                             R"({"argv":["new","box","--from","fixture:t-luban@1.0.0","--dry-run"]})"});
    expect(fatal(eq(plan.exit_code, 0))) << plan.transcript();
    Json data;
    std::istringstream in(plan.out);
    for (std::string line; std::getline(in, line);) {
        auto j = Json::parse(line, nullptr, false);
        if (j.is_object() && j.value("dataKind", "") == "subos_plan")
            data = j["payload"].is_string() ? Json::parse(j["payload"].get<std::string>()) : j["payload"];
    }
    expect(fatal(static_cast<bool>(data.is_object()))) << plan.out;
    expect(fatal(eq(data["layers"].size(), 3u))) << data.dump();
    expect(eq(data["layers"][0]["ref"], "fixture:t-luban@1.0.0"));
    expect(eq(data["layers"][0]["index"], "fixture"));
    expect(eq(data["layers"][0]["manifest"]["luban"]["settings"]["desktop"], "lxqt")) << "the manifest as written";
    expect(eq(data["layers"][2]["ref"], "fixture:t-base@1.0.0"));
    expect(eq(data["packages"], Json::array({"fixture:hello@1.0.0"})));
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box"))) << "nothing was made";
    auto text = home.xlings({"subos", "new", "box", "--owner", xlings::test::root_owner(), "--from", "fixture:t-luban@1.0.0", "--dry-run"});
    expect(eq(text.exit_code, 0)) << text.transcript();
    expect(ne(text.transcript().find("fixture:t-top@1.0.0"), std::string::npos)) << text.transcript();
    expect(ne(home.xlings({"subos", "new", "box", "--dry-run"}).exit_code, 0)) << "nothing to read";
}};
