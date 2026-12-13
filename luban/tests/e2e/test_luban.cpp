// The luban command against a real xlings (Luban design §B3): where it is,
// the environments, a new one from a template, and what a person and an
// agent are each told.
import xlings.test.support;
import std;
import nlohmann.json;
import luban.platform;
import openhal.audio;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// luban beside the xlings under test: in a release `bin/luban`; in a
// development build `bin/luban-tool/luban`.
std::optional<fs::path> luban_binary() {
    if (const char* forced = std::getenv("LUBAN_BIN"); forced && *forced) return fs::path(forced);
    const auto xlings = tk::xlings_binary();
    if (xlings.empty()) return std::nullopt;
    for (const auto& candidate : {xlings.parent_path() / "luban", xlings.parent_path() / "luban-tool" / "luban"})
        if (fs::is_regular_file(candidate)) return candidate;
    return std::nullopt;
}

// A fixture system, built on the fixture's official edition (luban:base) unless it says otherwise.
std::string template_recipe(std::string_view name, Json manifest) {
    if (!manifest.contains("from")) manifest["from"] = "luban:base@1.0.0";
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

// A home with a fixture index (one template that declares a root and one
// package), xlings and luban in its bin/, and a bwrap of its own that says yes.
tk::Home luban_home(std::string_view name, const fs::path& luban,
                    const std::function<void(const fs::path& primary, const fs::path& repo)>& more = {}) {
    auto home = tk::Home::isolated(name);
    const auto primary = home.root() / "primary";
    const auto repo = home.root() / "index";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    // The official index's edition every fixture system is built on (design
    // 2026-10-18 §4.4: a Luban system's chain reaches an official edition).
    tk::write_file(primary / "pkgs/luban/base.lua", R"LUA(
package = { spec = '1', name = 'base', namespace = 'luban', type = 'subos', categories = {'subos', 'distribution'},
            archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(dir)
    io.writefile(path.join(dir, '.xlings.json'), '{"subos_kind":"rootfs","packages":[],"workspace":{}}')
    return true
end
)LUA");
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(repo / "pkgs/h/hello.lua", R"LUA(
package = { spec = '1', name = 'hello', archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'hello'), '#!/bin/sh\necho hello\n')
    return true
end
)LUA");
    tk::write_file(repo / "pkgs/m/my-os.lua", template_recipe("my-os",
        Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0"}}, {"workspace", Json::object()}}));
    // Shells a root gets while it is made (LUBAN-SHELL): fish and bash, from a
    // package the template installs -- after the root's first layout.
    tk::write_file(repo / "pkgs/f/fish.lua", R"LUA(
package = { spec = '1', name = 'fish', archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    io.writefile(path.join(dir, 'bin', 'fish'), '#!/bin/sh\necho fish\n')
    io.writefile(path.join(dir, 'bin', 'bash'), '#!/bin/sh\necho bash\n')
    return true
end
function config()
    local bindir = path.join(pkginfo.install_dir(), 'bin')
    xvm.add('fish', { bindir = bindir })
    xvm.add('bash', { bindir = bindir, binding = 'fish@' .. pkginfo.version() })
    return true
end
)LUA");
    tk::write_file(repo / "pkgs/s/shell-os.lua", template_recipe("shell-os",
        Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0", "fixture:fish@1.0.0"}}, {"workspace", Json::object()}}));
    // The same, its edition naming bash (usr/share/luban/settings.json).
    tk::write_file(repo / "pkgs/b/bash-os.lua", R"LUA(
package = { spec = '1', name = 'bash-os', type = 'subos', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'usr', 'share', 'luban'))
    io.writefile(path.join(dir, '.xlings.json'), '{"subos_kind":"rootfs","from":"luban:base@1.0.0","packages":["fixture:hello@1.0.0","fixture:fish@1.0.0"],"workspace":{}}')
    io.writefile(path.join(dir, 'usr', 'share', 'luban', 'settings.json'), '{"login_shell":"/usr/bin/bash"}')
    return true
end
)LUA");
    // Two versions of a system, the newest needing a client from the future.
    tk::write_file(repo / "pkgs/n/next-os.lua", R"LUA(
package = { spec = '1', name = 'next-os', type = 'subos', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['latest'] = { ref = '2.0.0' }, ['1.0.0'] = {}, ['2.0.0'] = { min_client = '9999.1.1.1' } } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(dir)
    io.writefile(path.join(dir, '.xlings.json'), '{"subos_kind":"rootfs","from":"luban:base@1.0.0","packages":["fixture:hello@1.0.0"],"workspace":{}}')
    return true
end
)LUA");
    // A system from the future: its manifest needs what no luban has yet.
    tk::write_file(repo / "pkgs/f/future-os.lua", template_recipe("future-os",
        Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0"}}, {"workspace", Json::object()},
             {"luban", {{"requires", {"root-layout>=2", "warp-drive>=1"}}}}}));
    // A community system that names itself, with settings and a policy of its own.
    tk::write_file(repo / "pkgs/m/myos.lua", template_recipe("myos",
        Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0"}}, {"workspace", Json::object()},
             {"luban", {{"os", {{"name", "MyOS"}}}, {"settings", {{"persist", "home"}}}}}}));
    // One built on nothing of Luban's.
    tk::write_file(repo / "pkgs/l/loner.lua", template_recipe("loner",
        Json{{"subos_kind", "rootfs"}, {"from", ""}, {"packages", {"fixture:hello@1.0.0"}}, {"workspace", Json::object()}}));
    // A desktop, by its category and its session (design 2026-10-18 §4.1): a community one ...
    auto desktop = [](std::string_view name, std::string_view ns) {
        return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', namespace = '{1}', type = 'package', categories = {{'luban-desktop'}},
            archs = {{'x86_64', 'aarch64'}}, xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    local d = pkginfo.install_dir()
    os.mkdir(path.join(d, 'share', 'wayland-sessions'))
    io.writefile(path.join(d, 'share', 'wayland-sessions', '{0}.desktop'), '[Desktop Entry]\nName={0}\nExec={0}\n')
    os.mkdir(path.join(d, 'bin'))
    io.writefile(path.join(d, 'bin', '{0}'), '#!/bin/sh\n')
    return true
end
function config()
    xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
    return true
end
)LUA", name, ns);
    };
    tk::write_file(repo / "pkgs/h/hyper.lua", desktop("hyper", "fixture"));
    // ... and Luban's own, which `--desktop fancy` brings.
    tk::write_file(primary / "pkgs/luban/fancy.lua", desktop("fancy", "luban"));
    // An agent workspace in miniature: a template that declares its policy.
    tk::write_file(repo / "pkgs/a/agent-ws.lua", template_recipe("agent-ws",
        Json{{"subos_kind", "rootfs"}, {"packages", {"fixture:hello@1.0.0"}}, {"policy", "fixture:agent-test@1.0.0"},
             {"workspace", Json::object()}}));
    tk::write_file(repo / "pkgs/a/agent-test.lua", R"LUA(
package = { spec = '1', name = 'agent-test', type = 'subos-policy', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['1.0.0'] = {} }, macosx = { ['1.0.0'] = {} }, windows = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(dir)
    io.writefile(path.join(dir, 'policy.json'),
        '{"extends":"private","isolation":{"net":"none"},"permissions":{"fetch":"ask"}}')
    return true
end
)LUA");
    if (more) more(primary, repo);
    Json config{{"mirror", "GLOBAL"}, {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", Json::array({{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
                                    {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    // Linked where the file system allows (a sanitizer build is hundreds of
    // megabytes, and every test here makes a home), else copied.
    const auto place = [](const fs::path& from, const fs::path& to) {
        std::error_code ec;
        fs::create_hard_link(from, to, ec);
        if (ec) fs::copy_file(from, to);
    };
    place(tk::xlings_binary(), home.dir() / "bin/xlings");
    place(luban, home.dir() / "bin/luban");
    const auto bwrap = home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap";
    tk::write_file(bwrap, "#!/bin/sh\nexit 0\n");
    fs::permissions(bwrap, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    auto initialized = home.xlings({"self", "init"});
    expect(eq(initialized.exit_code, 0)) << initialized.transcript();
    return home;
}

// The desktop a system's settings resolve to, as luban config says it.
std::string svc_settings_desktop(const tk::Home& home, std::string_view name);

tk::RunResult run_luban(const tk::Home& home, std::vector<std::string> args, bool pty = false) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "bin/luban").string()};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.env = home.env();
    o.env["XLINGS_TOOLS_SEARCH"] = "home";
    o.env.erase("XLINGS_SUBOS_MODE");
    o.env.erase("XLINGS_ACTIVE_SUBOS");
    o.pty = pty;
    o.timeout = std::chrono::seconds(90);
    return tk::run(o);
}

std::string svc_settings_desktop(const tk::Home& home, std::string_view name) {
    auto shown = run_luban(home, {"--json", "config", std::string(name)});
    std::istringstream in(shown.out);
    for (std::string line; std::getline(in, line);)
        if (auto d = Json::parse(line, nullptr, false); d.is_object() && d.contains("result"))
            return d["result"].value("desktop", std::string{});
    return {};
}

}  // namespace

// An image boots on the monitor its home installs the first time, as a
// machine's start installs it (luban-os-ci L6-02: in a new home `luban enter
// <iso>` only said "xlings install qemu-system").
E2E Luban__AnImageBootsOnTheMonitorItsHomeInstallsTheFirstTime{"Luban.AnImageBootsOnTheMonitorItsHomeInstallsTheFirstTime", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-IMAGE-VMM"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a machine monitor on Linux").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-image-vmm", *bin, [](const fs::path& primary, const fs::path&) {
        // A monitor that never opens a console, and the firmware an aarch64
        // boot asks for.
        tk::write_file(primary / "pkgs/q/qemu-system.lua", R"LUA(
package = { spec = '1', name = 'qemu-system', archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(path.join(dir, 'bin'))
    os.mkdir(path.join(dir, 'share', 'qemu'))
    for _, name in ipairs({'qemu-system-x86_64', 'qemu-system-aarch64'}) do
        io.writefile(path.join(dir, 'bin', name), '#!/bin/sh\nexit 1\n')
    end
    io.writefile(path.join(dir, 'share', 'qemu', 'edk2-aarch64-code.fd'), '')
    return true
end
)LUA");
    });
    const auto image = home.root() / "t.iso";
    tk::write_file(image, "not a real image");
    auto booted = run_luban(home, {"enter", image.string()});
    expect(ne(booted.exit_code, 0)) << booted.transcript();
    expect(ne(booted.transcript().find("installing the virtual machine monitor"), std::string::npos)) << booted.transcript();
    expect(static_cast<bool>(fs::is_directory(home.dir() / "data/xpkgs/xim-x-qemu-system/1.0.0/bin"))) << booted.transcript();
    expect(ne(booted.transcript().find("booting t.iso"), std::string::npos)) << "booted with it: " << booted.transcript();
    expect(eq(booted.transcript().find("needs a virtual machine monitor"), std::string::npos)) << booted.transcript();
}};

// What this computer can do: one line per way of running a system, ready
// or why not and the next step -- on every platform the test runs on.
E2E Luban__TheHostStatusSaysWhatThisComputerCanRun{"Luban.TheHostStatusSaysWhatThisComputerCanRun", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, cap::xlings_bin, [] {
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-caps", *bin);
    auto st = run_luban(home, {"status", "--json"});
    expect(fatal(!static_cast<bool>(st.timed_out))) << st.transcript();
    const auto j = Json::parse(st.out, nullptr, false);
    expect(fatal(static_cast<bool>(j.is_object()))) << st.transcript();
    expect(fatal(eq(j["modes"].size(), 3u))) << st.out;
    bool any = false;
    for (const auto& m : j["modes"]) {
        expect(fatal(static_cast<bool>(m["ready"].is_boolean()))) << m.dump();
        if (m["ready"].get<bool>()) expect(!static_cast<bool>(m.value("how", std::string{}).empty())) << m.dump();
        else {
            expect(!static_cast<bool>(m.value("reason", std::string{}).empty())) << m.dump();
            expect(!static_cast<bool>(m.value("route", std::string{}).empty())) << m.dump();
        }
        if (m["name"] != "desktop" && m["ready"].get<bool>()) any = true;
    }
    expect(eq(st.exit_code, any ? 0 : 1)) << st.transcript();
    for (const auto* kind : {"gpu", "display", "audio-output", "audio-input", "input", "terminal"})
        expect(static_cast<bool>(j["devices"].contains(kind))) << kind;
    auto text = run_luban(home, {"status"});
    for (const auto* word : {"sandbox", "machine", "desktop", "devices"})
        expect(ne(text.out.find(word), std::string::npos)) << text.transcript();
}};

// A program's way in (part 4 §7): the verbs described, one run from JSON
// arguments reported as openas lines ending with its result, and the journal
// naming who ran it -- inherited by every process it started -- and which
// step started which.
E2E Luban__AProgramDescribesTheVerbsRunsOneAndTheJournalSaysWhoAndWhy{"Luban.AProgramDescribesTheVerbsRunsOneAndTheJournalSaysWhoAndWhy", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-DESCRIBE"}, clause{"CONTROL-PRINCIPAL"}, cap::xlings_bin, [] {
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-interface", *bin);
    auto d = run_luban(home, {"interface", "--describe"});
    expect(fatal(eq(d.exit_code, 0))) << d.transcript();
    const auto desc = Json::parse(d.out, nullptr, false);
    expect(fatal(static_cast<bool>(desc.is_object()))) << d.out;
    expect(eq(desc["client"], "luban"));
    bool rm_asks = false;
    for (const auto& v : desc["verbs"])
        if (v["name"] == "rm") rm_asks = v["effect"] == "irreversible" && v["answers"].size() > 0;
    expect(static_cast<bool>(rm_asks)) << d.out;

    // Who: the agent that runs it says so through XLINGS_ACTOR.
    tk::RunOptions o;
    o.argv = {(home.dir() / "bin/luban").string(), "interface", "status", "--args", "{}"};
    o.env = home.env();
    o.env["XLINGS_TOOLS_SEARCH"] = "home";
    o.env["XLINGS_ACTOR"] = "agent:tester;via=person:dev";
    o.env.erase("XLINGS_TRACE_ID");
    o.timeout = std::chrono::seconds(90);
    auto r = tk::run(o);
    std::vector<Json> lines;
    std::istringstream in(r.out);
    for (std::string l; std::getline(in, l);)
        if (!l.empty()) lines.push_back(Json::parse(l, nullptr, false));
    expect(fatal(!static_cast<bool>(lines.empty()))) << r.transcript();
    for (const auto& l : lines) expect(fatal(static_cast<bool>(l.is_object() && l.contains("kind")))) << r.out;
    const auto& result = lines.back();
    expect(eq(result["kind"], "result")) << r.out;
    expect(eq(result["exitCode"].get<int>(), r.exit_code));
    expect(eq(result["actor"], "agent:tester;via=person:dev"));
    expect(static_cast<bool>(std::ranges::any_of(lines, [](const Json& l) { return l["kind"] == "data" && l["data"].contains("modes"); }))) << r.out;
    // A verb that is not luban's, or arguments it does not take: refused, as a result.
    auto bad = run_luban(home, {"interface", "ls", "--args", R"({"bogus":1})"});
    expect(eq(bad.exit_code, 1)) << bad.transcript();
    expect(ne(bad.out.find("E_INVALID_ARGS"), std::string::npos)) << bad.out;

    // The journal of that run: every process names the actor, and each
    // names the step that started it.
    const auto trace = result["trace"].get<std::string>();
    expect(fatal(!static_cast<bool>(trace.empty())));
    std::vector<Json> journal;
    for (const auto& day : fs::directory_iterator(home.dir() / "logs/ops"))
        if (fs::exists(day.path() / (trace + ".ndjson"))) {
            std::istringstream f(tk::read_file(day.path() / (trace + ".ndjson")));
            for (std::string l; std::getline(f, l);) journal.push_back(Json::parse(l, nullptr, false));
        }
    std::map<std::string, std::string> parent_of;
    std::string first;
    for (const auto& j : journal) {
        if (j.value("line", "") != "op" && j.value("line", "") != "child") continue;
        expect(eq(j.value("principal", ""), "agent:tester;via=person:dev")) << j.dump();
        parent_of[j["proc"]] = j.value("parent", "");
        if (j["line"] == "op") first = j["proc"];
    }
    expect(fatal(!static_cast<bool>(first.empty()))) << trace;
    expect(ge(parent_of.size(), 2u)) << "the verb ran as a process of its own";
    for (const auto& [proc, parent] : parent_of)
        if (proc != first) expect(static_cast<bool>(parent_of.contains(parent))) << proc << " names " << parent;
}};

// Who ran it, and how the journal knows (openas §2.5): given on the command
// line (--as), inherited from what started it (XLINGS_ACTOR), or observed.
E2E Luban__TheJournalSaysWhoRanItAndHowItKnows{"Luban.TheJournalSaysWhoRanItAndHowItKnows", tag{"luban"}, tag{"area:luban"}, clause{"CONTROL-PRINCIPAL"}, cap::xlings_bin, [] {
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-as", *bin);
    const auto ops_of = [&](const std::string& trace) {
        std::vector<Json> lines;
        for (const auto& day : fs::directory_iterator(home.dir() / "logs/ops"))
            if (fs::exists(day.path() / (trace + ".ndjson"))) {
                std::istringstream f(tk::read_file(day.path() / (trace + ".ndjson")));
                for (std::string l; std::getline(f, l);) lines.push_back(Json::parse(l, nullptr, false));
            }
        return lines;
    };
    int runs = 0;
    const auto first_line = [&](std::vector<std::string> args, std::map<std::string, std::string> env) {
        tk::RunOptions o;
        o.argv = {(home.dir() / "bin/luban").string()};
        o.argv.insert(o.argv.end(), args.begin(), args.end());
        o.env = home.env();
        o.env["XLINGS_TOOLS_SEARCH"] = "home";
        o.env["XLINGS_TRACE_ID"] = std::format("as-test-{}", ++runs);
        for (auto& [k, v] : env) o.env[k] = v;
        o.timeout = std::chrono::seconds(60);
        (void)tk::run(o);
        for (const auto& l : ops_of(o.env["XLINGS_TRACE_ID"]))
            if (l.value("client", "") == "luban") return l;
        return Json();
    };
    auto given = first_line({"--as", "agent:tester;via=person:dev", "config", "nobox"}, {});
    expect(eq(given.value("principal", ""), "agent:tester;via=person:dev")) << given.dump();
    expect(eq(given.value("principal_source", ""), "given")) << given.dump();
    auto inherited = first_line({"config", "nobox"}, {{"XLINGS_ACTOR", "agent:other"}});
    expect(eq(inherited.value("principal", ""), "agent:other")) << inherited.dump();
    expect(eq(inherited.value("principal_source", ""), "inherited")) << inherited.dump();
    // What is not an actor is not believed.
    auto bad = first_line({"--as", "root:me", "config", "nobox"}, {});
    expect(ne(bad.value("principal", ""), "root:me")) << bad.dump();
    expect(eq(bad.value("principal_source", ""), "observed")) << bad.dump();
}};

E2E Luban__ANewEnvironmentFromATemplateIsListedAndDescribed{"Luban.ANewEnvironmentFromATemplateIsListedAndDescribed", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-CLI-E2E"}, clause{"LUBAN-CLI-MAP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-new", *bin);

    auto empty = run_luban(home, {});
    expect(fatal(eq(empty.exit_code, 0))) << empty.transcript();
    expect(ne(empty.out.find("on this host"), std::string::npos)) << empty.out;
    expect(ne(empty.out.find("no environments yet"), std::string::npos)) << empty.out;

    auto made = run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}, /*pty=*/true);
    expect(fatal(!static_cast<bool>(made.timed_out))) << made.transcript();
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/fixture-x-hello/1.0.0/bin/hello")));

    auto overview = run_luban(home, {"--json"});
    expect(fatal(eq(overview.exit_code, 0))) << overview.transcript();
    const auto j = Json::parse(overview.out);
    expect(eq(j["place"], "host"));
    expect(fatal(eq(j["environments"].size(), 1u))) << overview.out;
    expect(eq(j["environments"][0]["name"], "box"));

    auto listed = run_luban(home, {"ls"});
    expect(fatal(eq(listed.exit_code, 0))) << listed.transcript();
    expect(ne(listed.out.find("box"), std::string::npos)) << listed.out;

    auto status = run_luban(home, {"status", "box", "--json"});
    expect(fatal(eq(status.exit_code, 0))) << status.transcript();
    expect(static_cast<bool>(Json::parse(status.out, nullptr, false).is_object())) << status.out;
}};

E2E Luban__AnAgentIsNeverAskedAndAPersonIsToldTheNearestCommand{"Luban.AnAgentIsNeverAskedAndAPersonIsToldTheNearestCommand", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CLI-E2E"}, clause{"UX-AGENT-NO-PROMPT"}, clause{"LUBAN-CLI-SUGGEST"}, clause{"LUBAN-APP-WINDOW"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-agent", *bin);
    auto made = run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();

    // Removing asks first. An agent, with nobody to ask and no --yes: exit 2,
    // nothing removed, nothing waited for.
    auto refused = run_luban(home, {"--agent", "rm", "box"});
    expect(fatal(!static_cast<bool>(refused.timed_out))) << "an agent waited on a question\n" << refused.transcript();
    expect(eq(refused.exit_code, 2)) << refused.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "subos/box")));

    auto typo = run_luban(home, {"entr", "box"});
    expect(eq(typo.exit_code, 2));
    expect(ne(typo.err.find("did you mean `luban enter`"), std::string::npos)) << typo.transcript();
    auto typoJson = run_luban(home, {"--json", "entr"});
    expect(eq(Json::parse(typoJson.out)["suggestions"][0], "enter")) << typoJson.out;
    // A program runs here or alone in a window; nothing else, and as whom is the terminal's to say.
    auto display = run_luban(home, {"run", "box", "--display", "screen", "--", "true"});
    expect(eq(display.exit_code, 2)) << display.transcript();
    expect(ne(display.err.find("--display terminal|window"), std::string::npos)) << display.transcript();
    auto as = run_luban(home, {"run", "box", "--display", "window", "--user", "root", "--", "true"});
    expect(eq(as.exit_code, 2)) << as.transcript();

    auto removed = run_luban(home, {"rm", "box", "-y"});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box")));
}};

E2E Luban__AWorkspaceIsPrivateWhenItIsMadeNotAfter{"Luban.AWorkspaceIsPrivateWhenItIsMadeNotAfter", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-WS-POLICY-AT-NEW"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto home = luban_home("luban-ws", *bin);
    auto made = run_luban(home, {"new", "agent", "--xpkg", "fixture:agent-ws@1.0.0", "--proxy", "socks5h://127.0.0.1:1080", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    // Before anything has entered it: the template's policy, selected and
    // locked, with the proxy as its only network.
    const auto file = home.dir() / "config/subos/agent/policy.json";
    expect(fatal(static_cast<bool>(fs::exists(file)))) << made.transcript();
    const auto doc = Json::parse(tk::read_file(file));
    expect(eq(doc["extends"], "fixture:agent-test@1.0.0")) << doc.dump();
    expect(eq(doc["resolved"]["from"], "fixture:agent-test@1.0.0")) << doc.dump();
    expect(eq(doc["isolation"]["net"], "proxy")) << doc.dump();
    expect(eq(doc["isolation"]["proxy"], "socks5h://127.0.0.1:1080")) << doc.dump();
}};

// The default output is the conclusion and the next step (design §5.2): one
// line for what was made, how to go in, and none of the steps' own lines --
// those are -v's.
E2E Luban__NewSaysWhatItMadeAndHowToGoInAndNotItsSteps{"Luban.NewSaysWhatItMadeAndHowToGoInAndNotItsSteps", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-OUTPUT"}, clause{"LUBAN-PROGRESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-output", *bin);
    auto made = run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(ne(made.out.find("making box"), std::string::npos)) << made.out;
    // The fixture's root has no shell (as nano): the next step is a command
    // run in it, and going in is refused with that.
    expect(ne(made.out.find("it has no shell"), std::string::npos)) << made.out;
    expect(ne(made.out.find("luban run box --"), std::string::npos)) << made.out;
    auto entered = run_luban(home, {"enter", "box"});
    expect(eq(entered.exit_code, 1)) << entered.transcript();
    expect(ne(entered.err.find("box has no shell to go into"), std::string::npos)) << entered.transcript();
    expect(ne(entered.err.find("luban run box -- <command>"), std::string::npos)) << entered.transcript();
    expect(eq(made.transcript().find("[xlings]"), std::string::npos)) << "an xlings step's own line\n" << made.transcript();
    expect(eq(made.transcript().find("xlings subos use"), std::string::npos)) << "an xlings command as the next step\n"
                                                                            << made.transcript();
    auto again = run_luban(home, {"new", "box2", "--xpkg", "fixture:my-os@1.0.0", "-v", "-y"});
    expect(fatal(eq(again.exit_code, 0))) << again.transcript();
    expect(gt(again.out.size(), made.out.size())) << "-v shows the steps\n" << again.out;
    auto json = run_luban(home, {"--json", "new", "box3", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(fatal(eq(json.exit_code, 0))) << json.transcript();
    bool result = false;
    double overall = 0;
    int measured = 0;
    std::istringstream in(json.out);
    for (std::string line; std::getline(in, line);) {
        auto j = Json::parse(line, nullptr, false);
        expect(fatal(static_cast<bool>(j.is_object()))) << "not an event: " << line;
        result = result || j.contains("result");
        // One progress for the whole of it, never going back (design 2026-10-20 G22).
        if (j.contains("overall")) {
            expect(ge(j["overall"].get<double>(), overall)) << line;
            overall = j["overall"].get<double>();
            ++measured;
        }
    }
    expect(static_cast<bool>(result)) << json.out;
    expect(gt(measured, 0)) << "no event carried the whole progress\n" << json.out;
}};

// A name while it is made, and what an unfinished making left (design
// 2026-10-20 WuXian §11, H1): a record alone is said as that, with `luban
// rm`, which clears it; a name held by a making that runs is said, one held
// by a process that is gone is taken over.
E2E Luban__ANameIsHeldWhileItIsMadeAndAHalfMadeOneIsSaidAndCleared{"Luban.ANameIsHeldWhileItIsMadeAndAHalfMadeOneIsSaidAndCleared", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-NEW-NAME"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-new-names", *bin);
    // What a `new` that stopped half way leaves: its record, no root.
    const auto record = home.dir() / "config" / "subos" / "half";
    tk::write_file(record / "instance.json", R"({"kind":"rootfs"})");
    auto refused = run_luban(home, {"new", "half", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(eq(refused.exit_code, 2)) << refused.transcript();
    expect(ne(refused.err.find("an unfinished 'half' left its record"), std::string::npos)) << refused.transcript();
    expect(ne(refused.err.find("luban rm half"), std::string::npos)) << refused.transcript();
    expect(eq(refused.transcript().find("usage: xlings"), std::string::npos)) << refused.transcript();
    auto cleared = run_luban(home, {"rm", "half"});
    expect(eq(cleared.exit_code, 0)) << "a record only is removed without asking\n" << cleared.transcript();
    expect(!static_cast<bool>(fs::exists(record))) << cleared.transcript();
    auto made = run_luban(home, {"new", "half", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(eq(made.exit_code, 0)) << made.transcript();
    // Held by a making that runs (this test, as far as luban can tell): said.
    const auto names = home.dir() / "run" / "luban" / "names";
    tk::write_file(names / "held", std::format("{} 0\n", static_cast<int>(luban::platform::get_pid())));
    auto busy = run_luban(home, {"new", "held", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(eq(busy.exit_code, 2)) << busy.transcript();
    expect(ne(busy.err.find("'held' is being made"), std::string::npos)) << busy.transcript();
    // Held by one that is gone: taken over, and let go when it is made.
    tk::write_file(names / "stale", "2147483646 0\n");
    auto stale = run_luban(home, {"new", "stale", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(eq(stale.exit_code, 0)) << stale.transcript();
    expect(!static_cast<bool>(fs::exists(names / "stale"))) << "the making let it go";
    expect(!static_cast<bool>(fs::exists(names / "half")));
}};

// The running phase's line is rewritten in place with `\r`; a line wider
// than the terminal wraps, `\r` returns only to the wrapped part, and every
// refresh added a line (2026.10.19.2, an 80-column terminal).
E2E Luban__TheRunningPhaseLineFitsTheTerminal{"Luban.TheRunningPhaseLineFitsTheTerminal", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-PROGRESS-WIDTH"}, clause{"LUBAN-PROGRESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::pty, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-progress-width", *bin);
    tk::RunOptions o;
    o.argv = {(home.dir() / "bin/luban").string(), "new", "box-with-a-rather-long-name", "--xpkg",
              "fixture:my-os@1.0.0", "-y"};
    o.env = home.env();
    o.env["XLINGS_TOOLS_SEARCH"] = "home";
    o.env.erase("XLINGS_SUBOS_MODE");
    o.env.erase("XLINGS_ACTIVE_SUBOS");
    o.pty = true;
    o.pty_columns = 30;
    o.timeout = std::chrono::seconds(90);
    const auto made = tk::run(o);
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    // Each piece the terminal draws between two `\r` / `\n`, its escapes
    // removed; one holding `▸` is the running phase's line.
    int running = 0, staged = 0;
    std::string piece;
    auto check = [&] {
        std::string plain;
        for (std::size_t i = 0; i < piece.size(); ++i) {
            if (piece[i] == '\033') {
                while (i < piece.size() && !std::isalpha(static_cast<unsigned char>(piece[i]))) ++i;
                continue;
            }
            plain += piece[i];
        }
        piece.clear();
        // The running phase's line, or the stage's under it (WuXian design §10).
        const bool stage_line = plain.starts_with("    ") && plain.find(" · ") != std::string::npos && plain.ends_with(" s");
        staged += stage_line;
        if (plain.find("▸") == std::string::npos && !stage_line) return;
        ++running;
        int cols = 0;
        for (unsigned char c : plain) cols += (c & 0xC0) != 0x80;
        expect(le(cols, 29)) << "wider than the terminal less one: " << plain;
    };
    for (char c : made.out) {
        if (c == '\r' || c == '\n') check();
        else piece += c;
    }
    check();
    expect(gt(running, 0)) << made.out;
    expect(gt(staged, 0)) << "the stage's own line under the phase's\n" << made.out;
    expect(ne(made.out.find("…"), std::string::npos)) << "the cut is marked\n" << made.out;
}};

E2E Luban__AnEnvironmentsSettingsAreItsAndItsShellIsItsPasswds{"Luban.AnEnvironmentsSettingsAreItsAndItsShellIsItsPasswds", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-SETTINGS"}, clause{"LUBAN-SHELL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-config", *bin);
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    auto set = run_luban(home, {"config", "box", "--mode", "machine", "--persist", "home", "--on-close", "background", "--files", "9p"});
    expect(fatal(eq(set.exit_code, 0))) << set.transcript();
    const auto doc = Json::parse(tk::read_file(home.dir() / "config/subos/box/machine.json"));
    expect(eq(doc["mode"], "machine"));
    expect(eq(doc["persist"], "home"));
    expect(eq(doc["on_close"], "background"));
    expect(eq(doc["files"], "9p"));
    auto bad = run_luban(home, {"config", "box", "--persist", "sometimes"});
    expect(eq(bad.exit_code, 2)) << bad.transcript();
    auto shown = run_luban(home, {"--json", "config", "box"});
    expect(fatal(eq(shown.exit_code, 0))) << shown.transcript();
    expect(ne(shown.out.find("\"persist\":\"home\""), std::string::npos)) << shown.out;
    // A shell the root does not have is refused with the install that brings it.
    auto noFish = run_luban(home, {"config", "box", "--shell", "fish"});
    expect(ne(noFish.exit_code, 0));
    expect(ne(noFish.err.find("xlings install fish --subos box"), std::string::npos)) << noFish.transcript();
}};

// The login shell is the best the finished root has, and its edition's when
// it names one (design 2026-10-18 §11, E1, E2): the root's first layout runs
// before the packages, when only /bin/sh is there. Its user copies root's.
E2E Luban__ARootsLoginShellIsTheBestItHasOnceMade{"Luban.ARootsLoginShellIsTheBestItHasOnceMade", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-SHELL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-shell", *bin);
    // A user's shell in a system's passwd (the last field of its line).
    const auto shell = [&](std::string_view name, std::string_view user) {
        std::istringstream in(tk::read_file(home.dir() / "subos" / name / "rootfs/etc/passwd"));
        for (std::string line; std::getline(in, line);)
            if (line.starts_with(std::string(user) + ":")) return line.substr(line.rfind(':') + 1);
        return std::string("(no user)");
    };
    auto made = run_luban(home, {"new", "fishy", "--xpkg", "fixture:shell-os@1.0.0", "--user", "alice", "--no-password", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(eq(shell("fishy", "root"), "/usr/bin/fish"));
    expect(eq(shell("fishy", "alice"), "/usr/bin/fish")) << "its user copies root's shell";
    auto named = run_luban(home, {"new", "bashy", "--xpkg", "fixture:bash-os@1.0.0", "-y"});
    expect(fatal(eq(named.exit_code, 0))) << named.transcript();
    expect(eq(shell("bashy", "root"), "/usr/bin/bash")) << "the edition's own choice";
    // Nothing to choose from: sh stays.
    expect(fatal(eq(run_luban(home, {"new", "plain", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    expect(eq(shell("plain", "root"), "/bin/sh"));
}};

// A system's user and sudo (design 2026-10-20 §4.5): given no password, the
// default one, said, and said again by status until changed; --no-password is
// a choice -- no password, and a sudo that asks nothing. sudo's rules are the
// system's: the wheel group, 15 minutes, xlings on its path, the proxy kept.
E2E Luban__AUserGivenNoPasswordHasTheDefaultOneAndNoPasswordIsAChoice{"Luban.AUserGivenNoPasswordHasTheDefaultOneAndNoPasswordIsAChoice", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-SUDO"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-sudo", *bin);
    const auto etc = [&](std::string_view name) { return home.dir() / "subos" / name / "rootfs/etc"; };
    auto made = run_luban(home, {"new", "box", "--xpkg", "fixture:shell-os@1.0.0", "--user", "alice", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(ne(made.transcript().find("password lubanoser (the default) -- passwd changes it"), std::string::npos)) << made.transcript();
    const auto rules = tk::read_file(etc("box") / "sudoers.d/luban");
    for (const auto* line : {"%wheel ALL=(ALL:ALL) ALL", "timestamp_timeout=15", "/xlings/bin", "HTTPS_PROXY"})
        expect(ne(rules.find(line), std::string::npos)) << line << "\n" << rules;
    expect(ne(tk::read_file(etc("box") / "sudoers").find("@includedir /etc/sudoers.d"), std::string::npos));
    expect(!static_cast<bool>(fs::exists(etc("box") / "sudoers.d/luban-alice"))) << "a password: sudo asks for it";
    auto status = run_luban(home, {"status", "box"});
    expect(ne(status.out.find("alice's password is still the default"), std::string::npos)) << status.transcript();
    expect(ne(status.out.find("luban run box --user alice -- passwd"), std::string::npos)) << status.transcript();
    // No password, chosen: none, and sudo asks nothing.
    auto open = run_luban(home, {"new", "open", "--xpkg", "fixture:shell-os@1.0.0", "--user", "bob", "--no-password", "-y"});
    expect(fatal(eq(open.exit_code, 0))) << open.transcript();
    expect(ne(open.transcript().find("without a password; its sudo asks nothing"), std::string::npos)) << open.transcript();
    expect(ne(tk::read_file(etc("open") / "sudoers.d/luban-bob").find("bob ALL=(ALL:ALL) NOPASSWD: ALL"), std::string::npos));
    expect(ne(tk::read_file(etc("open") / "shadow").find("bob::"), std::string::npos)) << tk::read_file(etc("open") / "shadow");
    expect(eq(run_luban(home, {"status", "open"}).out.find("still the default"), std::string::npos));
}};

// A template named without a version is the index's; when the index has no
// such package and one is installed, that one is used and said -- never
// silently (design 2026-10-19 §9.2).
E2E Luban__ATemplateOnlyInstalledIsUsedAndSaid{"Luban.ATemplateOnlyInstalledIsUsedAndSaid", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"SUBOS-FROM-NO-SILENT-INSTALLED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-installed-only", *bin);
    expect(fatal(eq(home.xlings({"install", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    fs::remove(home.root() / "index/pkgs/m/my-os.lua");
    expect(fatal(eq(home.xlings({"update"}).exit_code, 0)));
    const auto made = home.xlings({"interface", "subos_command", "--args",
                                   R"({"argv":["new","box","--rootfs","--from","fixture:my-os"],"yes":true})"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    int said = 0;
    for (const auto& j : made.json_lines())
        if (j.value("kind", "") == "data" && j.value("dataKind", "") == "installed_only") {
            ++said;
            expect(eq(j["payload"].value("version", ""), "1.0.0")) << j.dump();
        }
    expect(eq(said, 1)) << "said once, though the base is resolved twice\n" << made.out;
}};

// A home with no index fetched yet (a fresh one, a carrier's own) gets it
// before deciding which version to make: not "could not be read", not
// whichever is installed (design 2026-10-19 §9.2; the luban-wsl2 lane).
E2E Luban__AHomeWithoutItsIndexYetFetchesItBeforeChoosingAVersion{"Luban.AHomeWithoutItsIndexYetFetchesItBeforeChoosingAVersion", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"SUBOS-FROM-NO-SILENT-INSTALLED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-index-fetched", *bin);
    std::error_code ec;
    for (const auto* gone : {"data/xim-pkgindex", "data/xim-index-repos", "data/fixture"}) fs::remove_all(home.dir() / gone, ec);
    const auto made = home.xlings({"interface", "subos_command", "--args",
                                   R"({"argv":["new","box","--rootfs","--from","fixture:my-os"],"yes":true})"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(eq(made.out.find("could not be read"), std::string::npos)) << made.out;
    expect(static_cast<bool>(fs::is_directory(home.dir() / "subos/box")));
}};

// A window for a system is opened only through an app that says what it can
// do (design 2026-10-19 §10.3): one too old to be asked is not taken as
// compatible -- refused with the update, before anything starts.
E2E Luban__AWindowIsOpenedOnlyThroughAnAppThatSaysWhatItCanDo{"Luban.AWindowIsOpenedOnlyThroughAnAppThatSaysWhatItCanDo", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-OS-APP-CAPABILITIES"}, clause{"LUBAN-CAPS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-window-app", *bin);
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    // An app of 2026.10.18.1: no __capabilities; its --version answers.
    const auto app = home.dir() / "bin/luban-os";
    tk::write_file(app, "#!/bin/sh\nfor a in \"$@\"; do [ \"$a\" = --version ] && { echo 'luban-os 2026.10.18.1'; exit 0; }; done\n"
                        "touch \"$0.opened\"; sleep 30\n");
    fs::permissions(app, fs::perms::owner_all, fs::perm_options::add);
    const auto refused = run_luban(home, {"run", "box", "--display", "window", "--", "true"});
    expect(eq(refused.exit_code, 1)) << refused.transcript();
    expect(ne(refused.err.find("cannot say what it can do"), std::string::npos)) << refused.transcript();
    expect(ne(refused.err.find("xlings update luban-os"), std::string::npos)) << refused.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "bin/luban-os.opened"))) << "nothing was opened";
    // An app that answers, and provides what the system needs, is used.
    tk::write_file(app, "#!/bin/sh\n[ \"$1\" = __capabilities ] && { echo '{\"version\":\"9\",\"provides\":{\"root-layout\":9},\"needs\":[]}'; exit 0; }\n"
                        "touch \"$0.opened\"\n");
    const auto opened = run_luban(home, {"run", "box", "--display", "window", "--", "true"});
    expect(eq(opened.exit_code, 0)) << opened.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "bin/luban-os.opened")));
}};

// What is not an edition is said in luban's words before xlings is asked
// (E14); an older edition than the index's newest, chosen because the newest
// needs a newer xlings, is said with the update (E8, B22).
E2E Luban__NewSaysWhatItCannotMakeAndWhyItMadeAnOlderOne{"Luban.NewSaysWhatItCannotMakeAndWhyItMadeAnOlderOne", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-EDITION-MIN-CLIENT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-new-edition", *bin);
    auto unknown = run_luban(home, {"new", "box", "--edition", "labwc-desktop"});
    expect(eq(unknown.exit_code, 2)) << unknown.transcript();
    expect(ne(unknown.err.find("no edition 'labwc-desktop'"), std::string::npos)) << unknown.transcript();
    expect(eq(unknown.transcript().find("subos new"), std::string::npos)) << "xlings's usage\n" << unknown.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box"))) << "nothing was made";
    auto older = run_luban(home, {"--json", "new", "box", "--xpkg", "fixture:next-os", "-y"});
    expect(fatal(eq(older.exit_code, 0))) << older.transcript();
    expect(ne(older.out.find("next-os@2.0.0 needs xlings >= 9999.1.1.1"), std::string::npos)) << older.out;
    expect(ne(older.out.find("xlings self update"), std::string::npos)) << older.out;
    expect(ne(older.out.find("\"passed_over\""), std::string::npos)) << "in the result\n" << older.out;
    // Where it came from is recorded with it (design 2026-10-18 §4.4).
    const auto record = Json::parse(tk::read_file(home.dir() / "config/subos/box/instance.json"), nullptr, false);
    expect(fatal(static_cast<bool>(record.is_object())));
    expect(eq(record["edition"].value("index", std::string{}), "fixture")) << record.dump();
    auto text = run_luban(home, {"new", "box2", "--xpkg", "fixture:next-os", "-y"});
    expect(fatal(eq(text.exit_code, 0))) << text.transcript();
    expect(ne(text.transcript().find("needs xlings >= 9999.1.1.1"), std::string::npos)) << text.transcript();
}};

// What a system needs of the luban that runs it (design 2026-10-18 §9,
// opencaps): its root's layout and its manifest's requires; what this luban
// does not have is said, with the update.
E2E Luban__WhatASystemNeedsThatThisLubanLacksIsSaid{"Luban.WhatASystemNeedsThatThisLubanLacksIsSaid", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-CAPS"}, clause{"LUBAN-NETWORK-PROXY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-caps-needs", *bin);
    // Not made by this luban: it says why before anything is fetched.
    auto refused = run_luban(home, {"new", "box", "--xpkg", "fixture:future-os@1.0.0", "-y"});
    expect(eq(refused.exit_code, 1)) << refused.transcript();
    expect(ne(refused.err.find("warp-drive"), std::string::npos)) << refused.transcript();
    expect(ne(refused.err.find("xlings update luban"), std::string::npos)) << refused.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box")));
    // One made another way (an older luban, xlings itself): said by status.
    expect(fatal(eq(home.xlings({"subos", "new", "box", "--from", "fixture:future-os@1.0.0", "--rootfs"}).exit_code, 0)));
    auto st = run_luban(home, {"--json", "status", "box"});
    expect(fatal(eq(st.exit_code, 0))) << st.transcript();
    Json j;
    std::istringstream in(st.out);
    for (std::string line; std::getline(in, line);)
        if (auto d = Json::parse(line, nullptr, false); d.is_object() && d.contains("result")) j = d["result"];
    expect(fatal(static_cast<bool>(j.is_object()))) << st.out;
    expect(eq(j["layout"], 2)) << j.dump();
    expect(eq(j["needs"], Json::array({"root-layout>=2", "warp-drive>=1"})));
    expect(fatal(eq(j["unmet"].size(), 1u))) << j.dump();
    expect(ne(j["unmet"][0].get<std::string>().find("warp-drive"), std::string::npos)) << j.dump();
    auto text = run_luban(home, {"status", "box"});
    expect(ne(text.out.find("xlings update luban"), std::string::npos)) << text.transcript();
    // One that needs nothing it lacks says nothing of it.
    expect(fatal(eq(run_luban(home, {"new", "plain", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    const auto plain = run_luban(home, {"status", "plain"});
    expect(eq(plain.out.find("xlings update luban"), std::string::npos));
    // Its network in one line (design 2026-10-19 §27.2): like the host; as a
    // machine, the host's proxy on its loopback is the NAT's gateway inside.
    expect(ne(plain.out.find("network   like the host"), std::string::npos)) << plain.out;
    expect(fatal(eq(run_luban(home, {"config", "plain", "--mode", "machine"}).exit_code, 0)));
    tk::RunOptions o;
    o.argv = {(home.dir() / "bin/luban").string(), "status", "plain"};
    o.env = home.env();
    o.env["XLINGS_TOOLS_SEARCH"] = "home";
    o.env["HTTPS_PROXY"] = "http://127.0.0.1:7890";
    const auto proxied = tk::run(o);
    expect(ne(proxied.out.find("proxy http://10.0.2.2:7890 (the host's http://127.0.0.1:7890)"), std::string::npos)) << proxied.out;
}};

// Any system and any components by --xpkg (design 2026-10-18 §5): what each
// is, read from the index; one system, built on Luban; a third party's part
// agreed to once and remembered; what luban config takes, given at once; the
// official desktop --desktop names, brought; its name and os-release its own.
E2E Luban__AnyIndexsSystemAndComponentsAreMadeByXpkg{"Luban.AnyIndexsSystemAndComponentsAreMadeByXpkg", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-DIST-XPKG"}, clause{"LUBAN-DIST-LINEAGE"}, clause{"LUBAN-NAMESPACE"}, clause{"LUBAN-DESKTOP-GRANTS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-xpkg", *bin);
    // What it would be, nothing made.
    auto dry = run_luban(home, {"--json", "new", "box", "--xpkg", "fixture:myos@1.0.0", "--xpkg", "fixture:hyper", "--dry-run"});
    expect(fatal(eq(dry.exit_code, 0))) << dry.transcript();
    expect(ne(dry.out.find("MyOS 1.0.0 (Luban base)"), std::string::npos)) << dry.out;
    expect(ne(dry.out.find(R"("needs_confirmation":true)"), std::string::npos)) << dry.out;
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box")));
    // Nobody to ask: refused, with the flag that answers it.
    auto unasked = run_luban(home, {"new", "box", "--xpkg", "fixture:myos@1.0.0"});
    expect(eq(unasked.exit_code, 2)) << unasked.transcript();
    expect(ne(unasked.err.find("--yes"), std::string::npos)) << unasked.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box")));
    // Agreed: made, with its component, its settings and its names.
    auto made = run_luban(home, {"--json", "new", "box", "--xpkg", "fixture:myos@1.0.0", "--xpkg", "fixture:hyper",
                             "--mode", "machine", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    Json result;
    std::istringstream in(made.out);
    for (std::string line; std::getline(in, line);)
        if (auto d = Json::parse(line, nullptr, false); d.is_object() && d.contains("result")) result = d["result"];
    expect(fatal(static_cast<bool>(result.is_object()))) << made.out;
    expect(eq(result["distribution"], "MyOS 1.0.0 (Luban base)"));
    expect(eq(result["luban_base"], "base 1.0.0"));
    expect(eq(result["desktops"], Json::array({"hyper"}))) << "the component's session";
    const auto settings = Json::parse(tk::read_file(home.dir() / "config/subos/box/machine.json"), nullptr, false);
    expect(eq(settings.value("mode", ""), "machine"));
    const auto release = tk::read_file(home.dir() / "subos/box/rootfs/etc/os-release");
    expect(ne(release.find("ID=myos"), std::string::npos)) << release;
    expect(ne(release.find("ID_LIKE=luban"), std::string::npos)) << release;
    expect(static_cast<bool>(fs::exists(home.dir() / "config/luban/confirmed.json"))) << "the answer is kept";
    // What it is, on three lines: the system, the desktop, the way in (design §3).
    auto status = run_luban(home, {"status", "box"});
    expect(ne(status.out.find("system    MyOS 1.0.0 (Luban base)"), std::string::npos)) << status.out;
    expect(ne(status.out.find("desktop   hyper"), std::string::npos)) << status.out;
    expect(ne(status.out.find("enter     desktop · machine"), std::string::npos)) << status.out;
    // Kept: the same again is not asked (its user given: a desktop's system has one).
    auto again = run_luban(home, {"new", "box2", "--xpkg", "fixture:myos@1.0.0", "--xpkg", "fixture:hyper", "--user", "alice",
                              "--no-password"});
    expect(eq(again.exit_code, 0)) << again.transcript();
    // A desktop's grants (design 2026-10-20 WuXian §7.4, §9): its sound and
    // this computer's GPU; the clipboard only for one made in the window by a
    // person at it -- not by a command, which an agent may be.
    const auto policy = Json::parse(tk::read_file(home.dir() / "config/subos/box2/policy.json"), nullptr, false);
    expect(fatal(static_cast<bool>(policy.is_object()))) << tk::read_file(home.dir() / "config/subos/box2/policy.json");
    const auto granted = policy.dump();
    expect(ne(granted.find("\"audio\""), std::string::npos)) << granted;
    expect(ne(granted.find("\"gpu\""), std::string::npos)) << granted;
    expect(eq(granted.find("\"clipboard\""), std::string::npos)) << granted;
    // The official desktop --desktop names, brought and said.
    auto fancy = run_luban(home, {"new", "box3", "--xpkg", "fixture:my-os@1.0.0", "--desktop", "fancy", "-y"});
    expect(fatal(eq(fancy.exit_code, 0))) << fancy.transcript();
    expect(ne(fancy.transcript().find("luban:fancy"), std::string::npos)) << fancy.transcript();
    auto st = run_luban(home, {"--json", "status", "box3"});
    expect(ne(st.out.find("fancy"), std::string::npos)) << st.out;
    // What is refused, and the right way.
    auto two = run_luban(home, {"new", "x", "--xpkg", "fixture:myos@1.0.0", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(eq(two.exit_code, 2)) << two.transcript();
    expect(ne(two.err.find("both systems"), std::string::npos)) << two.transcript();
    auto coord = run_luban(home, {"new", "x", "--edition", "fixture:myos@1.0.0"});
    expect(eq(coord.exit_code, 2)) << coord.transcript();
    expect(ne(coord.err.find("--xpkg fixture:myos@1.0.0"), std::string::npos)) << coord.transcript();
    auto loner = run_luban(home, {"new", "x", "--xpkg", "fixture:loner@1.0.0", "-y"});
    expect(eq(loner.exit_code, 1)) << loner.transcript();
    expect(ne(loner.err.find("not built on a Luban edition"), std::string::npos)) << loner.transcript();
    auto desk = run_luban(home, {"new", "x", "--edition", "fancy"});
    expect(eq(desk.exit_code, 2)) << desk.transcript();
    expect(ne(desk.err.find("fancy is a desktop, not a system"), std::string::npos)) << desk.transcript();
    expect(ne(desk.err.find("--desktop fancy"), std::string::npos)) << desk.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/x")));
    // An official short name: a name in the luban: namespace.
    auto base = run_luban(home, {"new", "plain", "--edition", "base"});
    expect(eq(base.exit_code, 0)) << base.transcript();
    // And its published package's name, as luban took it before (luban-base).
    auto named = run_luban(home, {"new", "plain2", "--edition", "luban-base", "--dry-run"});
    expect(eq(named.exit_code, 0)) << named.transcript();
}};

// A published name, frozen, moves to the official edition that replaces it
// (design 2026-10-18 §15.1), and what it showed stays what it shows (§15.2).
E2E Luban__AFrozenEditionMovesToItsSuccessorKeepingWhatItShows{"Luban.AFrozenEditionMovesToItsSuccessorKeepingWhatItShows", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-NAMESPACE"}, clause{"LUBAN-DESKTOP-SWITCH"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto edition = [](std::string_view ns, std::string_view name, const Json& manifest) {
        return std::format(R"LUA(
package = {{ spec = '1', name = '{}', namespace = '{}', type = 'subos', categories = {{'subos', 'distribution'}},
            archs = {{'x86_64', 'aarch64'}}, xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
function install()
    local dir = pkginfo.install_dir()
    os.mkdir(dir)
    io.writefile(path.join(dir, '.xlings.json'), {})
    return true
end
)LUA", name, ns, Json(manifest.dump()).dump());
    };
    auto home = luban_home("luban-successor", *bin, [&](const fs::path& primary, const fs::path&) {
        tk::write_file(primary / "pkgs/luban/luban-canvas.lua", edition("subos", "luban-canvas",
            Json{{"subos_kind", "rootfs"}, {"from", "luban:base@1.0.0"}, {"packages", Json::array()}, {"workspace", Json::object()},
                 {"luban", {{"settings", {{"desktop", "xdesk-canvas"}}}}}}));
        tk::write_file(primary / "pkgs/luban/next.lua", edition("luban", "next",
            Json{{"subos_kind", "rootfs"}, {"from", "luban:base@1.0.0"}, {"packages", Json::array()}, {"workspace", Json::object()},
                 {"replaces", "subos:luban-canvas"}, {"luban", {{"settings", {{"desktop", "xdesk-classic"}}}}}}));
    });
    auto made = run_luban(home, {"new", "box", "--edition", "canvas"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(eq(svc_settings_desktop(home, "box"), "xdesk-canvas"));
    auto up = run_luban(home, {"upgrade", "box", "-y"});
    expect(fatal(eq(up.exit_code, 0))) << up.transcript();
    expect(ne(up.transcript().find("which replaces it"), std::string::npos)) << up.transcript();
    expect(ne(up.transcript().find("keeps desktop xdesk-canvas"), std::string::npos)) << up.transcript();
    const auto record = Json::parse(tk::read_file(home.dir() / "config/subos/box/instance.json"), nullptr, false);
    expect(eq(record["edition"].value("ref", std::string{}), "luban:next@1.0.0")) << record.dump();
    const auto settings = Json::parse(tk::read_file(home.dir() / "config/subos/box/machine.json"), nullptr, false);
    expect(eq(settings.value("desktop", std::string{}), "xdesk-canvas")) << "what it showed, kept";
    // xlings honours a replacement within one index only.
    auto foreign = home.xlings({"subos", "upgrade", "box", "--to", "fixture:my-os@1.0.0", "-y"});
    expect(ne(foreign.exit_code, 0)) << foreign.transcript();
    expect(ne(foreign.transcript().find("does not replace"), std::string::npos)) << foreign.transcript();
}};

E2E Luban__AnExportedEnvironmentIsImportedWithItsStateAndANewPersona{"Luban.AnExportedEnvironmentIsImportedWithItsStateAndANewPersona", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-ARCHIVE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-archive-e2e", *bin);
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    const auto tree = home.dir() / "subos/box/rootfs";
    expect(fatal(static_cast<bool>(fs::is_directory(tree / "etc")))) << "the fixture made no root";
    tk::write_file(tree / "root/notes.txt", "mine\n");
    // A package beyond its edition's: it comes along (an archive's workspace
    // entries are {active, installed} since 2026.10.20 -- read as versions,
    // they were all skipped).
    auto extra = home.xlings({"install", "-y", "--subos", "box", "fixture:fish@1.0.0"});
    expect(fatal(eq(extra.exit_code, 0))) << extra.transcript();
    // A link a package's configuration made into the home's store (as
    // ca-certificates' /etc/ssl one is): named by where it is, not where it points.
    // What a package's configuration makes (ca-certificates): an absolute link
    // to the environment's own etc on this host, which links into the store.
    const auto stored = home.dir() / "data/xpkgs/xim-x-ca-certificates/1/cacert.pem";
    tk::write_file(stored, "a certificate\n");
    fs::create_directories(home.dir() / "subos/box/etc/ssl");
    fs::create_symlink(stored, home.dir() / "subos/box/etc/ssl/cert.pem");
    fs::create_directories(tree / "etc/ssl");
    fs::create_symlink(home.dir() / "subos/box/etc/ssl/cert.pem", tree / "etc/ssl/cert.pem");
    // And one that means something inside the root: a zone set inside, in
    // place of this computer's (part 2 J43) -- the system's own, kept.
    fs::remove(tree / "etc/localtime");
    fs::create_symlink("/usr/share/zoneinfo/UTC", tree / "etc/localtime");
    expect(fatal(eq(run_luban(home, {"config", "box", "--persist", "home"}).exit_code, 0)));
    const auto file = home.root() / "box.luban";
    auto exported = run_luban(home, {"export", "box", file.string()});
    expect(fatal(eq(exported.exit_code, 0))) << exported.transcript();
    expect(ne(exported.out.find("luban import"), std::string::npos)) << exported.out;
    auto taken = run_luban(home, {"import", file.string()});
    expect(eq(taken.exit_code, 2)) << "the name is taken\n" << taken.transcript();
    auto imported = run_luban(home, {"import", file.string(), "--name", "copy"});
    expect(fatal(eq(imported.exit_code, 0))) << imported.transcript();
    expect(eq(tk::read_file(home.dir() / "subos/copy/rootfs/root/notes.txt"), "mine\n"));
    expect(static_cast<bool>(Json::parse(tk::read_file(home.dir() / "subos/copy/.xlings.json"))["workspace"].contains("fish")))
        << "the package beyond its edition's did not come along\n" << imported.transcript();
    // This host's link is not carried (the copy makes its own); the root's is.
    expect(!static_cast<bool>(fs::is_symlink(home.dir() / "subos/copy/rootfs/etc/ssl/cert.pem")
                 && fs::read_symlink(home.dir() / "subos/copy/rootfs/etc/ssl/cert.pem").string().find("/subos/box/")
                        != std::string::npos)) << "the copy points at the original's files";
    expect(eq(fs::read_symlink(home.dir() / "subos/copy/rootfs/etc/localtime"), "/usr/share/zoneinfo/UTC"));
    expect(eq(Json::parse(tk::read_file(home.dir() / "config/subos/copy/machine.json"))["persist"], "home"));
}};

// An archive carries what its system runs on -- its payloads and the index
// naming them -- and is imported with no network, no index and none of its
// payloads at hand (design 2026-10-19 §9.3: a .luban shared to another
// machine, offline).
E2E Luban__AnArchiveIsImportedWithoutTheNetworkFromWhatItCarries{"Luban.AnArchiveIsImportedWithoutTheNetworkFromWhatItCarries", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"SUBOS-INDEX-SNAPSHOT"}, clause{"LUBAN-ARCHIVE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    if (std::system("unshare -rn true >/dev/null 2>&1") != 0) skip((std::ostringstream{} << "no unprivileged network namespace here").str());
    auto home = luban_home("luban-archive-offline", *bin);
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    tk::write_file(home.dir() / "subos/box/rootfs/root/notes.txt", "mine\n");
    const auto file = home.root() / "box.luban";
    const auto exported = run_luban(home, {"export", "box", file.string()});
    expect(fatal(eq(exported.exit_code, 0))) << exported.transcript();
    // What it says it carries.
    std::string carried;
    {
        std::ifstream in(file, std::ios::binary);
        carried.assign(std::istreambuf_iterator<char>(in), {});
    }
    expect(ne(carried.find("payloads/fixture-x-hello/1.0.0"), std::string::npos));
    expect(ne(carried.find("payloads/fixture-x-my-os/1.0.0"), std::string::npos)) << "the edition it was made from";
    expect(ne(carried.find("index/"), std::string::npos));
    // Elsewhere: none of it here, and no network.
    expect(fatal(eq(run_luban(home, {"rm", "box", "-y"}).exit_code, 0)));
    std::error_code ec;
    for (const auto* gone : {"data/xpkgs/fixture-x-hello", "data/xpkgs/fixture-x-my-os", "data/xim-pkgindex", "data/xim-index-repos",
                             "data/fixture"})
        fs::remove_all(home.dir() / gone, ec);
    for (const auto* gone : {"index", "primary"}) fs::remove_all(home.root() / gone, ec);
    for (const auto& d : fs::directory_iterator(home.dir() / "domains", ec)) fs::remove_all(d.path() / "private/data/xpkgs", ec);
    tk::RunOptions o;
    o.argv = {"unshare", "-rn", (home.dir() / "bin/luban").string(), "import", file.string()};
    o.env = home.env();
    o.env["XLINGS_TOOLS_SEARCH"] = "home";
    o.env.erase("XLINGS_SUBOS_MODE");
    o.env.erase("XLINGS_ACTIVE_SUBOS");
    o.timeout = std::chrono::seconds(120);
    const auto imported = tk::run(o);
    expect(fatal(eq(imported.exit_code, 0))) << imported.transcript();
    expect(eq(tk::read_file(home.dir() / "subos/box/rootfs/root/notes.txt"), "mine\n"));
    expect(static_cast<bool>(fs::is_directory(home.dir() / "data/xpkgs/fixture-x-hello/1.0.0")
                || !fs::is_empty(home.dir() / "domains", ec)))
        << "its package came from the archive";
    // Still no network: another made from what is here now (design 2026-10-19
    // §9.3 -- the no-network cases run in a network namespace; entering one,
    // which needs the release client, is the fresh suite's).
    tk::RunOptions n = o;
    n.argv = {"unshare", "-rn", (home.dir() / "bin/luban").string(), "new", "box2", "--xpkg", "fixture:my-os@1.0.0", "-y"};
    const auto made = tk::run(n);
    expect(eq(made.exit_code, 0)) << made.transcript();
}};

// What is here and what the index offers (design 2026-10-19 §6): `luban ls`
// with a name pattern (without one, as it always was), and `luban search`,
// grouped and ordered as the quick start shows them -- desktops by tier, the
// unrated last, a community one said so.
E2E Luban__LsTakesANamePatternAndSearchListsWhatTheIndexOffers{"Luban.LsTakesANamePatternAndSearchListsWhatTheIndexOffers", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-LS-SEARCH"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-ls-search", *bin, [](const fs::path& primary, const fs::path& repo) {
        const auto desktop = [](std::string_view name, std::string_view ns, std::string_view ext) {
            return std::format(R"LUA(
package = {{ spec = '1', name = '{}', namespace = '{}', description = 'a desktop', type = 'package', status = 'stable',
            categories = {{'luban-desktop'}}, archs = {{'x86_64', 'aarch64'}}, {}
            xpm = {{ linux = {{ ['1.0.0'] = {{}} }} }} }}
)LUA", name, ns, ext);
        };
        tk::write_file(primary / "pkgs/luban/heavy.lua", desktop("heavy", "luban", "extensions = { luban = { tier = 4, gpu = 'better', title = { en = 'Heavy' } } },"));
        tk::write_file(primary / "pkgs/luban/light.lua", desktop("light", "luban", "extensions = { luban = { tier = 1, title = { en = 'Light' } } },"));
        tk::write_file(repo / "pkgs/w/wild.lua", desktop("wild", "fixture", "extensions = { luban = { tier = 9 } },"));
    });
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    expect(fatal(eq(run_luban(home, {"new", "work", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    const auto all = run_luban(home, {"--json", "ls"});
    expect(fatal(eq(all.exit_code, 0))) << all.transcript();
    const auto listed = Json::parse(all.out, nullptr, false);
    expect(fatal(static_cast<bool>(listed.is_object() && listed.contains("place") && listed["environments"].size() == 2))) << all.out;
    const auto some = run_luban(home, {"--json", "ls", "wk"});
    expect(fatal(eq(some.exit_code, 0))) << some.transcript();
    const auto picked = Json::parse(some.out, nullptr, false);
    expect(fatal(eq(picked["environments"].size(), 1u))) << some.out;
    expect(eq(picked["environments"][0]["name"], "work")) << "w..k, in order";

    const auto found = run_luban(home, {"--json", "search", "--desktops"});
    expect(fatal(eq(found.exit_code, 0))) << found.transcript();
    const auto groups = Json::parse(found.out, nullptr, false);
    expect(fatal(static_cast<bool>(groups.is_object() && groups["groups"].size() == 1))) << found.out;
    // By tier, the unrated after (the fixture's own desktops are unrated too).
    std::vector<std::string> order;
    std::map<std::string, Json> by_ref;
    for (const auto& d : groups["groups"][0]["items"]) {
        order.push_back(d.value("ref", ""));
        by_ref[d.value("ref", "")] = d;
    }
    const auto at = [&](std::string_view ref) { return std::ranges::find(order, ref) - order.begin(); };
    expect(fatal(eq(at("luban:light"), 0))) << found.out;
    expect(fatal(eq(at("luban:heavy"), 1))) << found.out;
    expect(lt(at("fixture:wild"), static_cast<long>(order.size()))) << found.out;
    expect(eq(by_ref["luban:heavy"].value("gpu", ""), "better"));
    expect(eq(by_ref["fixture:wild"].value("source", ""), "community"));
    expect(!static_cast<bool>(by_ref["fixture:wild"].contains("tier"))) << "a tier out of range is not taken";
    expect(eq(by_ref["fixture:wild"]["ignored"][0], "tier 9"));
    const auto text = run_luban(home, {"search", "heavy"});
    expect(ne(text.out.find("T4"), std::string::npos)) << text.out;
    expect(ne(text.out.find("GPU better"), std::string::npos)) << text.out;
}};

// The parts' versions in one place (design 2026-10-19 §11), and what to do
// where they disagree: an app too old to say what it can do.
E2E Luban__StatusSaysThePartsVersionsAndWhatToDoWhenTheyDisagree{"Luban.StatusSaysThePartsVersionsAndWhatToDoWhenTheyDisagree", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-VERSIONS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-versions", *bin);
    const auto plain = run_luban(home, {"status"});
    expect(ne(plain.out.find("versions"), std::string::npos)) << plain.out;
    expect(ne(plain.out.find("xlings "), std::string::npos)) << plain.out;
    const auto app = home.dir() / "bin/luban-os";
    tk::write_file(app, "#!/bin/sh\necho 'luban-os 2026.10.17.1'\n");
    fs::permissions(app, fs::perms::owner_all, fs::perm_options::add);
    const auto status = run_luban(home, {"--json", "status"});
    const auto j = Json::parse(status.out, nullptr, false);
    expect(fatal(static_cast<bool>(j.is_object() && j.contains("versions")))) << status.out;
    const auto& v = j["versions"];
    expect(!static_cast<bool>(v.value("xlings", "").empty())) << v.dump();
    expect(!static_cast<bool>(v.value("luban", "").empty())) << v.dump();
    bool told = false;
    for (const auto& m : v["mismatches"])
        told = told || (m.value("what", "") == "luban-os" && m.value("next", "") == "xlings update luban-os");
    expect(static_cast<bool>(told)) << v.dump();
    const auto text = run_luban(home, {"status"});
    expect(ne(text.out.find("xlings update luban-os"), std::string::npos)) << text.out;
}};

// What is shown before a system is made is what is made (design 2026-10-19
// §9.1): the plan's version is named to xlings, not resolved again.
E2E Luban__TheVersionShownIsTheVersionMade{"Luban.TheVersionShownIsTheVersionMade", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-EDITION-PINNED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-pinned", *bin);
    const auto dry = run_luban(home, {"--json", "new", "box", "--xpkg", "fixture:next-os", "--dry-run"});
    expect(fatal(eq(dry.exit_code, 0))) << dry.transcript();
    std::string shown;
    for (const auto& j : dry.json_lines())
        if (j.contains("result") && j["result"].is_object()) shown = j["result"].value("system", "");
    expect(fatal(!static_cast<bool>(shown.empty()))) << dry.out;
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:next-os", "-y"}).exit_code, 0)));
    const auto record = Json::parse(tk::read_file(home.dir() / "config/subos/box/instance.json"), nullptr, false);
    expect(eq(record["edition"].value("ref", std::string{}), shown)) << record.dump();
    expect(ne(shown.find('@'), std::string::npos)) << "a version, not a name to resolve again: " << shown;
}};

// A move into its own userland keeps what the system was before it, and the
// way back (design 2026-10-19 §12.4): history names it first, rollback
// --to relayout asks for -y, then makes the system again from it -- its files
// as they were -- and the archive goes only with a confirmed removal.
E2E Luban__WhatASystemWasBeforeItsMoveIsKeptAndItsWayBack{"Luban.WhatASystemWasBeforeItsMoveIsKeptAndItsWayBack", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-UPGRADE-REVERSIBLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-relayout-back", *bin);
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    const auto root = home.dir() / "subos/box/rootfs";
    tk::write_file(root / "root/before.txt", "before\n");
    // What a move keeps, where it keeps it.
    const auto kept = home.dir() / "state/luban/relayout/box.luban";
    fs::create_directories(kept.parent_path());
    expect(fatal(eq(run_luban(home, {"export", "box", kept.string()}).exit_code, 0)));
    tk::write_file(root / "root/before.txt", "changed since\n");
    const auto history = run_luban(home, {"history", "box"});
    expect(ne(history.out.find("before its move"), std::string::npos)) << history.out;
    expect(ne(history.out.find("luban rollback box --to relayout"), std::string::npos)) << history.out;
    const auto status = run_luban(home, {"--json", "status", "box"});
    expect(ne(status.out.find("luban rollback box --to relayout"), std::string::npos)) << "in its notes\n" << status.out;
    const auto asked = run_luban(home, {"rollback", "box", "--to", "relayout"});
    expect(eq(asked.exit_code, 2)) << asked.transcript();
    expect(ne(asked.err.find("luban rollback box --to relayout -y"), std::string::npos)) << asked.transcript();
    const auto back = run_luban(home, {"rollback", "box", "--to", "relayout", "-y"});
    expect(fatal(eq(back.exit_code, 0))) << back.transcript();
    expect(eq(tk::read_file(home.dir() / "subos/box/rootfs/root/before.txt"), "before\n"));
    expect(static_cast<bool>(fs::exists(kept))) << "still the way back";
    expect(fatal(eq(run_luban(home, {"rm", "box", "-y"}).exit_code, 0)));
    expect(!static_cast<bool>(fs::exists(kept))) << "it goes with the system";
}};

// A move this host cannot make carries nothing away (design 2026-10-23 part
// 3, J47): the domain is tried first; where it does not build, the system is
// not exported, removed and made again where it was -- it stays, said once and
// not tried again. An archive such a move left is named as freeable.
E2E Luban__AMoveThisHostCannotMakeCarriesNothingAway{"Luban.AMoveThisHostCannotMakeCarriesNothingAway", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-RELAYOUT-TRIED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-relayout-tried", *bin);
    // A host that cannot build the domain, on any host: its namespace backend
    // fails (XDEV_BWRAP, the domain producer's explicit one). Where it builds,
    // the move is made (tests/e2e/fresh-install/luban.sh).
    const auto no_bwrap = home.root() / "no-bwrap";
    tk::write_file(no_bwrap, "#!/bin/sh\nexit 1\n");
    fs::permissions(no_bwrap, fs::perms::owner_all, fs::perm_options::add);
    const auto run_luban = [&](std::vector<std::string> args) {
        tk::RunOptions o;
        o.argv = {(home.dir() / "bin/luban").string()};
        o.argv.insert(o.argv.end(), args.begin(), args.end());
        o.env = home.env();
        o.env["XLINGS_TOOLS_SEARCH"] = "home";
        o.env["XDEV_BWRAP"] = no_bwrap.string();
        o.env.erase("XLINGS_SUBOS_MODE");
        o.env.erase("XLINGS_ACTIVE_SUBOS");
        o.timeout = std::chrono::seconds(90);
        return tk::run(o);
    };
    expect(fatal(eq(run_luban({"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    const auto relayout = home.dir() / "state/luban/relayout";
    const auto up = run_luban({"upgrade", "box", "-y"});
    expect(fatal(eq(up.exit_code, 0))) << up.transcript();
    expect(ne(up.transcript().find("box stays in this home's prefix"), std::string::npos)) << up.transcript();
    expect(eq(up.transcript().find("moving box into its own userland"), std::string::npos)) << "not carried: " << up.transcript();
    expect(!static_cast<bool>(fs::exists(relayout / "box.luban")));
    expect(static_cast<bool>(fs::exists(relayout / "box.stays")));
    const auto again = run_luban({"upgrade", "box", "-y"});
    expect(fatal(eq(again.exit_code, 0))) << again.transcript();
    expect(eq(again.transcript().find("stays in this home's prefix"), std::string::npos)) << "said once: " << again.transcript();
    // An archive from such a move before this one (2026.10.23.1 and earlier made them).
    expect(fatal(eq(run_luban({"export", "box", (relayout / "box.luban").string()}).exit_code, 0)));
    const auto status = run_luban({"--json", "status", "box"});
    expect(ne(status.out.find("lives in this home's prefix and runs without it"), std::string::npos)) << status.out;
    expect(ne(status.out.find("rm " + (relayout / "box.luban").string()), std::string::npos)) << status.out;
}};

E2E Luban__BootSaysWhatThisBootWas{"Luban.BootSaysWhatThisBootWas", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-BOOT-ENTRIES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "boot entries are a Linux machine's").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-boot", *bin);
    // What stage-0 records of the boot it made (boot.json's `last`).
    tk::write_file(home.dir() / "boot.json",
                   R"({"default":"default","fallback":"default","once":null,"tries":{},)"
                   R"("last":{"subos":"default","via":"default","good":true}})");
    auto shown = run_luban(home, {"boot"});
    expect(fatal(eq(shown.exit_code, 0))) << shown.transcript();
    expect(ne(shown.out.find("default   default"), std::string::npos)) << shown.out;
    expect(ne(shown.out.find("this boot default via default, marked good"), std::string::npos)) << shown.out;
}};

E2E Luban__AnUpgradesPlanIsShownBeforeAnythingMovesAndTheOldNewOrderIsAnswered{"Luban.AnUpgradesPlanIsShownBeforeAnythingMovesAndTheOldNewOrderIsAnswered", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-UPGRADE-PLAN"}, clause{"LUBAN-CLI-SUGGEST"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-upgrade-plan", *bin);
    // An edition with two versions: the newer one adds a package.
    const auto repo = home.root() / "index";
    tk::write_file(repo / "pkgs/w/world.lua", R"LUA(
package = { spec = '1', name = 'world', archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
    io.writefile(path.join(pkginfo.install_dir(), 'bin', 'world'), '#!/bin/sh\necho world\n')
    return true
end
)LUA");
    tk::write_file(repo / "pkgs/e/evolving.lua", R"LUA(
package = { spec = '1', name = 'evolving', type = 'subos', archs = {'x86_64', 'aarch64'},
            xpm = { linux = { ['latest'] = { ref = '1.1.0' }, ['1.0.0'] = {}, ['1.1.0'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local packages = '"fixture:hello@1.0.0"'
    if pkginfo.version() == '1.1.0' then packages = packages .. ', "fixture:world@1.0.0"' end
    os.mkdir(pkginfo.install_dir())
    io.writefile(path.join(pkginfo.install_dir(), '.xlings.json'),
        '{"subos_kind":"rootfs","from":"luban:base@1.0.0","packages":[' .. packages .. '],"workspace":{}}')
    return true
end
)LUA");
    auto old = run_luban(home, {"new", "box", "--xpkg", "fixture:evolving@1.0.0", "-y"});
    expect(fatal(eq(old.exit_code, 0))) << old.transcript();
    auto plan = run_luban(home, {"upgrade", "box", "--dry-run"});
    expect(fatal(eq(plan.exit_code, 0))) << plan.transcript();
    expect(ne(plan.out.find("planning box's upgrade"), std::string::npos)) << plan.out;
    expect(eq(plan.out.find("moving box"), std::string::npos)) << "a dry run moves nothing\n" << plan.out;
    expect(ne(plan.out.find("fixture:evolving@1.0.0 -> fixture:evolving@1.1.0"), std::string::npos)) << plan.out;
    expect(ne(plan.out.find("add      fixture:world@1.0.0"), std::string::npos)) << plan.out;
    expect(ne(plan.out.find("luban upgrade box"), std::string::npos)) << "the command that applies it\n" << plan.out;
    auto as_json = run_luban(home, {"--json", "upgrade", "box", "--dry-run"});
    expect(fatal(eq(as_json.exit_code, 0))) << as_json.transcript();
    expect(ne(as_json.out.find(R"("up_to_date":false)"), std::string::npos)) << as_json.out;

    auto fresh = run_luban(home, {"new", "box2", "--xpkg", "fixture:evolving", "-y"});
    expect(fatal(eq(fresh.exit_code, 0))) << fresh.transcript();
    auto none = run_luban(home, {"upgrade", "box2", "--dry-run"});
    expect(fatal(eq(none.exit_code, 0))) << none.transcript();
    expect(ne(none.out.find("box2 is up to date"), std::string::npos)) << none.out;

    // `luban new <name> <edition>`, the order before 2026.10.13.1.
    auto order = run_luban(home, {"new", "box3", "fixture:evolving"});
    expect(eq(order.exit_code, 2)) << order.transcript();
    expect(ne(order.err.find("luban new box3 --edition fixture:evolving"), std::string::npos)) << order.err;
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box3"))) << "nothing is made from a guess";
}};

E2E Luban__AnExportWithoutStageZeroSaysAMachineCannotBootIt{"Luban.AnExportWithoutStageZeroSaysAMachineCannotBootIt", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-EXPORT-STAGE0"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::static_xlings, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    // This home's bin/ has xlings and luban, and no luban-init.
    auto home = luban_home("luban-export-stage0", *bin);
    expect(fatal(!static_cast<bool>(fs::exists(home.dir() / "bin/luban-init"))));
    auto made = run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    const auto dir = home.root() / "out" / "rootfs";
    auto exported = run_luban(home, {"export", "box", dir.string() + "/"});
    expect(fatal(eq(exported.exit_code, 0))) << exported.transcript();
    expect(ne(exported.transcript().find("a machine cannot boot it"), std::string::npos)) << exported.transcript();
    expect(ne(exported.transcript().find("xlings self update"), std::string::npos)) << exported.transcript();
}};

E2E Luban__SetupIsOneStepOnAHostWithNoBwrap{"Luban.SetupIsOneStepOnAHostWithNoBwrap", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-SETUP-ONE-STEP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the isolation setup is Linux's").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-setup", *bin);
    // A fresh machine: no bwrap anywhere this home looks (XLINGS_TOOLS_SEARCH=home),
    // and the index has one.
    fs::remove_all(home.dir() / "data/xpkgs/xim-x-bwrap");
    tk::write_file(home.root() / "primary/pkgs/b/bwrap.lua", R"LUA(
package = { spec = '1', name = 'bwrap', archs = {'x86_64', 'aarch64'}, xpm = { linux = { ['0.11.2'] = {} } } }
import('xim.libxpkg.pkginfo')
function install()
    local bin = path.join(pkginfo.install_dir(), 'bin')
    os.mkdir(bin)
    io.writefile(path.join(bin, 'bwrap'), '#!/bin/sh\nexit 0\n')
    os.execute('chmod 755 "' .. path.join(bin, 'bwrap') .. '"')
    return true
end
)LUA");
    auto setup = run_luban(home, {"setup"});
    expect(ne(setup.transcript().find("installing xim:bwrap first"), std::string::npos)) << setup.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap"))) << setup.transcript();
    expect(eq(setup.transcript().find("then run this again"), std::string::npos)) << setup.transcript();
    expect(eq(setup.exit_code, 0)) << setup.transcript();
}};

E2E Luban__ARollbackTakesThePackagesBackSoTheNextEntryKeepsIt{"Luban.ARollbackTakesThePackagesBackSoTheNextEntryKeepsIt", tag{"luban"}, tag{"area:luban"}, tag{"medium"}, clause{"LUBAN-ROLLBACK-PACKAGES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "a Luban root is a Linux root").str());
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = luban_home("luban-rollback", *bin);
    // A package that registers a program, as a real one does (xvm).
    tk::write_file(home.root() / "index/pkgs/w/world.lua", R"LUA(
package = { spec = '1', name = 'world', archs = {'x86_64', 'aarch64'}, xvm_enable = true,
            xpm = { linux = { ['1.0.0'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    io.writefile(path.join(pkginfo.install_dir(), 'world'), '#!/bin/sh\necho world\n')
    return true
end
function config()
    xvm.add('world', { bindir = pkginfo.install_dir() })
    return true
end
)LUA");
    expect(fatal(eq(run_luban(home, {"new", "box", "--xpkg", "fixture:my-os@1.0.0", "-y"}).exit_code, 0)));
    const auto workspace = [&] {
        auto j = Json::parse(tk::read_file(home.dir() / "subos/box/.xlings.json"), nullptr, false);
        return j.is_object() ? j.value("workspace", Json::object()) : Json::object();
    };
    expect(fatal(!static_cast<bool>(workspace().contains("world"))));
    auto added = home.xlings({"install", "-y", "--subos", "box", "fixture:world@1.0.0"});
    expect(fatal(eq(added.exit_code, 0))) << added.transcript();
    expect(fatal(static_cast<bool>(workspace().contains("world")))) << workspace().dump();
    auto back = run_luban(home, {"rollback", "box", "-y"});
    expect(fatal(eq(back.exit_code, 0))) << back.transcript();
    // The packages are the earlier generation's: the next entry rebuilds that root.
    expect(!static_cast<bool>(workspace().contains("world"))) << workspace().dump();
    expect(eq(back.transcript().find("made before generations recorded"), std::string::npos)) << back.transcript();
}};

E2E Luban__TheHostStatusIsWhatThisComputerCanMake{"Luban.TheHostStatusIsWhatThisComputerCanMake", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-HOST-STATUS"}, cap::xlings_bin, [] {
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = tk::Home::isolated("luban-host-status");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    tk::RunOptions o;
    o.argv = {bin->string(), "status"};
    o.env = home.env();
    o.env["LUBAN_XLINGS"] = tk::xlings_binary().string();
    o.timeout = std::chrono::seconds(60);
    auto r = tk::run(o);
    expect(static_cast<bool>(r.exit_code == 0 || r.exit_code == 1)) << r.transcript();
    expect(ne(r.out.find("ready"), std::string::npos)) << r.transcript();
    if constexpr (!tk::is_linux) {
        // Elsewhere a Luban system runs in the Luban host machine: the status
        // is its carrier's answer, never "isolated here" (which no carrier
        // made true) -- ready in it, or why not and what to do.
        expect(ne(r.out.find("sandbox"), std::string::npos)) << r.transcript();
        expect(eq(r.out.find("isolated here"), std::string::npos)) << r.transcript();
        expect(static_cast<bool>(r.out.find("Luban host machine") != std::string::npos || r.out.find("do it:") != std::string::npos))
            << r.transcript();
    }
}};

// A system's sound to the window (design 2026-10-20 §20.1): what its sound
// server writes into the `luban` sink's named pipe comes out as an openhal
// audio stream -- 48 kHz stereo, whole frames, the same samples.
E2E Luban__ASystemsSoundLeavesItAsAnOpenhalStream{"Luban.ASystemsSoundLeavesItAsAnOpenhalStream", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-SOUND"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test").str());
    auto home = tk::Home::isolated("luban-sound");
    const auto fifo = home.root() / "sink.pcm";
    expect(fatal(static_cast<bool>(luban::platform::make_fifo(fifo, 0600))));
    const int fd = luban::platform::open_device(fifo);
    expect(fatal(ge(fd, 0)));
    // A known wave: 1200 frames of a ramp, 4800 bytes.
    std::string wave;
    for (int k = 0; k < 1200; ++k)
        for (int ch = 0; ch < 2; ++ch) {
            const auto v = static_cast<std::uint16_t>(k * 37 + ch * 1000);
            wave += static_cast<char>(v & 0xff);
            wave += static_cast<char>(v >> 8);
        }
    expect(fatal(static_cast<bool>(luban::platform::write_all(fd, wave))));
    tk::RunOptions o;
    o.argv = {bin->string(), "__audio", fifo.string()};
    o.env = home.env();
    o.timeout = std::chrono::seconds(20);
    const auto r = tk::run(o);
    std::vector<int> fds{fd};
    luban::platform::close_fds(fds);
    expect(eq(r.exit_code, 0)) << r.transcript();
    openhal::audio::Decoder d;
    d.feed(r.out);
    std::optional<openhal::audio::Open> opened;
    std::string samples;
    for (auto m = d.next(); m && *m; m = d.next()) {
        if (const auto* op = std::get_if<openhal::audio::Open>(&**m)) opened = *op;
        if (const auto* s = std::get_if<openhal::audio::Samples>(&**m)) samples += s->bytes;
    }
    expect(fatal(static_cast<bool>(opened)));
    expect(eq(opened->format, (openhal::audio::Format{48000, 2})));
    expect(eq(opened->direction, openhal::audio::Direction::output));
    expect(eq(samples, wave));
}};
