// What the hooks of a package write (design 2026-12-31 D334, D343; docs/specs/release-records.md is where a start is
// recorded). A hook writes the package's directory, the content of the SubOS it configures, its log and a temporary
// directory of its own; a write elsewhere is refused and named, with the word that lifts the boundary once. A recipe
// says what more it needs (`hook_access`), a person turns the boundary off, and a project does neither.
import luban.testkit;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.test.support.publisher;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

void recipe(const fs::path& repo, std::string_view name, std::string_view body, std::string_view fields = {}) {
    tk::write_file(repo / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name), std::format(R"LUA(
package = {{
    spec = '1', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }}, {2}
    xpm = {{ linux = {{ ['1.0.0'] = {{}} }}, macosx = {{ ['1.0.0'] = {{}} }}, windows = {{ ['1.0.0'] = {{}} }} }},
}}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.system')
import('xim.libxpkg.xvm')
local function put(file, text)
    local f, why = io.open(file, 'w')
    if not f then error(why) end
    f:write(text)
    f:close()
end
{1}
)LUA", name, body, fields));
}

struct Room {
    tk::Home home;
    fs::path person;    // whose HOME it is
    fs::path outside;   // a directory of the machine's, which the person may write
    fs::path session;   // the person's XDG_RUNTIME_DIR
    fs::path passing;   // what tidy leaves among the passing files, which are its own

    explicit Room(std::string_view name) : home(tk::Home::isolated(name)), person(home.root() / "person"), outside(home.root() / "outside"),
          session(home.root() / "session"), passing(fs::path("/tmp") / ("passing-" + home.root().filename().string())) {
        const auto repo = home.root() / "index", primary = home.root() / "primary";
        for (const auto& index : {repo, primary}) tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        fs::create_directories(primary / "pkgs");
        for (const auto& made : {outside, session}) fs::create_directories(made);
        tk::write_file(person / ".toolrc", "registry=here\n");
        recipe(repo, "tidy", std::format(R"LUA(
function install()
    put(path.join(pkginfo.install_dir(), 'payload'), 'x')
    put('/tmp/{}', 'x')
    put(path.join(pkginfo.install_dir(), 'read'), io.readfile(path.join(os.getenv('HOME'), '.toolrc')))
    put(path.join(os.getenv('HOME'), '.toolcache'), 'x')
    if os.getenv('XDG_RUNTIME_DIR') then put(path.join(os.getenv('XDG_RUNTIME_DIR'), 'tool.lock'), 'x') end
    return true
end
function config()
    os.mkdir(path.join(system.subos_sysrootdir(), 'usr', 'share', 'tidy'))
    put(path.join(system.subos_sysrootdir(), 'usr', 'share', 'tidy', 'configured'), 'x')
    return true
end
)LUA", passing.filename().string()));
        recipe(repo, "stray", std::format(R"LUA(
function install()
    put(path.join(pkginfo.install_dir(), 'payload'), 'x')
    put('{}', 'x')
    return true
end
)LUA", (outside / "stray").generic_string()));
        const std::string menu = R"LUA(
function install()
    put(path.join(pkginfo.install_dir(), 'payload'), 'x')
    return true
end
function config()
    put(path.join(os.getenv('HOME'), '.menu'), 'x')
    if os.getenv('XDG_RUNTIME_DIR') then put(path.join(os.getenv('XDG_RUNTIME_DIR'), 'menu.lock'), 'x') end
    return true
end
)LUA";
        recipe(repo, "menu", menu);
        recipe(repo, "menuer", menu, "hook_access = { 'user' },");
        recipe(repo, "ender", R"LUA(
function install()
    put(path.join(pkginfo.install_dir(), 'found'), tostring(os.isdir('/proc/' .. os.getenv('OF_THE_CASE'))))
    return true
end
)LUA");
        const Json config = {{"mirror", "GLOBAL"},
                             {"xim", {{"index-repo", primary.generic_string()}}},
                             {"index_repos", Json::array({{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
                                                          {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        tk::place_entry(home.dir() / "bin/xlings");
        expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    }

    ~Room() {
        std::error_code ec;
        fs::remove(passing, ec);
    }

    auto install(std::string_view name, std::map<std::string, std::string> env = {}) const {
        env.emplace("HOME", person.string());
        env.emplace("XDG_RUNTIME_DIR", session.string());
        return home.xlings({"install", std::format("fixture:{}@1.0.0", name), "-y"}, env);
    }
    fs::path payload(std::string_view name) const { return home.dir() / "data/xpkgs" / std::format("fixture-x-{}", name) / "1.0.0"; }
    // How the hooks of `name` were held, as the operations' journal has it.
    Json held(std::string_view name) const {
        Json last;
        std::error_code ec;
        std::vector<fs::path> files;
        for (fs::recursive_directory_iterator it(home.dir() / "logs/ops", ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".ndjson") files.push_back(it->path());
        std::ranges::sort(files, {}, [](const fs::path& f) { return fs::last_write_time(f); });
        for (const auto& file : files) {
            std::istringstream lines(tk::read_file(file));
            for (std::string line; std::getline(lines, line);)
                if (auto j = Json::parse(line, nullptr, false); j.is_object() && j.value("start", "") == "hook" && j.value("subject", "") == name) last = j;
        }
        return last;
    }
    // A machine where nothing holds a hook runs it as before and says why: what follows holds elsewhere.
    void needs_a_boundary() const {
        const auto how = held("tidy");
        expect(fatal(how.is_object())) << "no start is recorded";
        if (how.value("backend", "") == "none") skip("nothing holds a hook on this machine: " + how.dump());
        expect(how["held"] == Json::array({"writes", "programs"})) << how.dump();
    }
};

}  // namespace

E2E HookBoundary__AHookWritesWhatItIsForAndNothingElse{"HookBoundary.AHookWritesWhatItIsForAndNothingElse", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Room room("hook-boundary");
    const auto tidy = room.install("tidy");
    expect(fatal(eq(tidy.exit_code, 0))) << tidy.transcript();
    expect(eq(tk::read_file(room.payload("tidy") / "payload"), "x"));
    expect(eq(tk::read_file(room.payload("tidy") / "read"), "registry=here\n")) << "the person's configuration is found";
    expect(fs::exists(room.home.dir() / "subos/default/usr/share/tidy/configured"));
    room.needs_a_boundary();
    expect(!fs::exists(room.passing) && !fs::exists(room.person / ".toolcache")) << "what a hook writes on its way is not kept";
    expect(!tidy.transcript().contains(".toolcache")) << "a cache install() made is no finding";
    expect(!fs::exists(room.session / "tool.lock")) << "a lock is left where the hook has its own, not in the person's session";

    const auto stray = room.install("stray");
    expect(ne(stray.exit_code, 0)) << stray.transcript();
    expect(!fs::exists(room.outside / "stray"));
    expect(stray.transcript().contains("XLINGS_HOOK_BOUNDARY=off xlings install fixture:stray@1.0.0")) << stray.transcript();

    // The word holds for one command, and the record says whose it was.
    const auto once = room.install("stray", {{"XLINGS_HOOK_BOUNDARY", "off"}});
    expect(eq(once.exit_code, 0)) << once.transcript();
    expect(eq(tk::read_file(room.outside / "stray"), "x"));
    expect(eq(room.held("stray").value("backend", ""), "none")) << room.held("stray").dump();

    // A program outside is not found by its number.
    const auto ender = room.install("ender", {{"OF_THE_CASE", fs::read_symlink("/proc/self").string()}});
    expect(eq(ender.exit_code, 0)) << ender.transcript();
    expect(eq(tk::read_file(room.payload("ender") / "found"), "false"));
    const auto bad = room.install("menu", {{"XLINGS_HOOK_BOUNDARY", "sometimes"}});
    expect(ne(bad.exit_code, 0) && bad.transcript().contains("it is `held` or `off`")) << bad.transcript();
}};

// A command given in a directory it cannot read: its hooks are held as elsewhere, and stand in a directory of their own.
E2E HookBoundary__AHookIsHeldAlsoWhereTheCommandsPlaceIsClosed{"HookBoundary.AHookIsHeldAlsoWhereTheCommandsPlaceIsClosed", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Room room("hook-closed");
    const auto closed = room.home.root() / "closed";
    fs::create_directories(closed);
    tk::RunOptions run;
    run.argv = {"/bin/sh", "-c", R"(cd "$0" && chmod 0 . && { "$@"; s=$?; chmod 700 "$0"; exit $s; })", closed.string(),
                (room.home.dir() / "bin/xlings").string(), "install", "fixture:tidy@1.0.0", "-y"};
    run.env = room.home.env();
    run.env["HOME"] = room.person.string();
    run.cwd = room.home.root();
    run.timeout = std::chrono::seconds(60);
    const auto made = tk::run(run);
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(fs::exists(room.home.dir() / "subos/default/usr/share/tidy/configured"));
    const auto how = room.held("tidy");
    expect(fatal(!how.dump().contains("cannot start"))) << how.dump();
    room.needs_a_boundary();
    expect(!fs::exists(room.passing));
}};

// A package of xlings that was unpacked among the passing files, and is no part of the home, holds the hooks too: what
// it is made of is found by the start that has passing files of its own.
E2E HookBoundary__AHookIsHeldWhereverTheProgramLies{"HookBoundary.AHookIsHeldWhereverTheProgramLies", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Room room("hook-unpacked");
    auto env = room.home.env();
    env["HOME"] = room.person.string();
    const auto installs = [&](const fs::path& program, std::string_view name) {
        return tk::run({.argv = {program.string(), "install", std::format("fixture:{}@1.0.0", name), "-y"}, .env = env, .cwd = room.outside});
    };
    const auto installed = installs(room.home.dir() / "bin/xlings", "tidy");
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    room.needs_a_boundary();
    const auto unpacked = room.home.root() / "unpacked/bin/xlings";
    tk::place_entry(unpacked);
    const auto made = installs(unpacked, "menu");
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(eq(room.held("menu").value("backend", ""), "openkal")) << room.held("menu").dump();
}};

E2E HookBoundary__ARecipeSaysThatItWritesThePersonsOwn{"HookBoundary.ARecipeSaysThatItWritesThePersonsOwn", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Room room("hook-access");
    expect(fatal(eq(room.install("tidy").exit_code, 0)));
    const auto said = room.install("menuer");
    expect(eq(said.exit_code, 0)) << said.transcript();
    expect(eq(tk::read_file(room.person / ".menu"), "x"));
    expect(eq(tk::read_file(room.session / "menu.lock"), "x"));
    fs::remove(room.person / ".menu");
    fs::remove(room.session / "menu.lock");
    room.needs_a_boundary();
    // One that does not say it: nothing is there, and that is not passed over.
    const auto silent = room.install("menu");
    expect(eq(silent.exit_code, 0)) << silent.transcript();
    expect(!fs::exists(room.person / ".menu") && !fs::exists(room.session / "menu.lock"));
    expect(silent.transcript().contains("1 finding(s)")) << silent.transcript();
    expect(tk::read_file(room.home.dir() / "logs/findings.ndjson").contains("hook_access"));
}};

E2E HookBoundary__ThePersonTurnsItOffAndAProjectDoesNot{"HookBoundary.ThePersonTurnsItOffAndAProjectDoesNot", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Room room("hook-boundary-setting");
    expect(fatal(eq(room.install("tidy").exit_code, 0)));
    room.needs_a_boundary();
    const auto project = room.home.root() / "project";
    tk::write_file(project / ".xlings.json", R"({"hook_boundary": "off", "workspace": {}})");
    auto env = room.home.env();
    env["HOME"] = room.person.string();
    const auto there = room.home.xlings(tk::RunOptions{.argv = {"install", "fixture:stray@1.0.0", "-y"}, .env = env, .cwd = project});
    expect(!fs::exists(room.outside / "stray")) << there.transcript();
    const auto set = room.home.xlings({"config", "--hook-boundary", "off"});
    expect(fatal(eq(set.exit_code, 0))) << set.transcript();
    const auto off = room.install("stray");
    expect(eq(off.exit_code, 0)) << off.transcript();
    expect(eq(tk::read_file(room.outside / "stray"), "x"));
    expect(room.home.xlings({"config"}).transcript().contains("hook boundary"));
}};

// What a hook needs and its entry does not have (`fs.download`, xpkg 5.2): fetched by the client, which has the
// network, the cache and the other address, and known by its digest alone.
E2E HookBoundary__AHookAsksForFilesByTheirDigest{"HookBoundary.AHookAsksForFilesByTheirDigest", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-DOWNLOAD"}, cap::xlings_bin, [] {
    xlings::test::support::Publisher host;
    host.put("one.txt", "one");
    host.put("two.txt", "two");
    host.put("other.txt", "not what was asked for");
    const auto sum = [](std::string_view text) { return luban::sha256::hex(std::string(text)); };
    const auto fetches = [&](std::string_view files) {
        return std::format(R"LUA(
import('xim.libxpkg.fs')
function install()
    local paths = fs.download({{ {} }})
    for i, file in ipairs(paths) do fs.copy(file, path.join(pkginfo.install_dir(), 'part' .. i)) end
    return true
end
)LUA", files);
    };
    Room room("hook-download");
    const auto one = std::format("{{ url = {{ GLOBAL = '{0}/gone.txt', CN = '{0}/one.txt' }}, sha256 = '{1}' }}", host.url(), sum("one"));
    const auto two = std::format("{{ url = '{}/two.txt', sha256 = '{}' }}", host.url(), sum("two"));
    recipe(room.home.root() / "index", "parts", fetches(one + ", " + two));
    recipe(room.home.root() / "index", "swapped", fetches(std::format("{{ url = '{}/other.txt', sha256 = '{}' }}", host.url(), sum("asked for"))));

    const auto parts = room.install("parts");
    expect(fatal(eq(parts.exit_code, 0))) << parts.transcript();
    expect(eq(tk::read_file(room.payload("parts") / "part1"), "one")) << "from the other region's address";
    expect(eq(tk::read_file(room.payload("parts") / "part2"), "two"));
    // The cache has them, held or not.
    expect(fatal(eq(room.home.xlings({"remove", "fixture:parts@1.0.0", "-y"}).exit_code, 0)));
    const auto again = room.install("parts", {{"XLINGS_HOOK_BOUNDARY", "off"}});
    expect(eq(again.exit_code, 0)) << again.transcript();
    expect(eq(tk::read_file(room.payload("parts") / "part2"), "two"));
    expect(eq(host.asked("two.txt"), 1));

    const auto swapped = room.install("swapped");
    expect(ne(swapped.exit_code, 0)) << swapped.transcript();
    expect(swapped.transcript().contains("fs.download") && swapped.transcript().contains("other.txt")) << swapped.transcript();
    expect(!fs::exists(room.payload("swapped") / "part1"));
}};

// A resource that is one file is the hook's to change and to move, as what an archive holds is; the download stays what
// was fetched, and serves the next install.
E2E HookBoundary__AFileThatWasDownloadedIsTheHooksOwn{"HookBoundary.AFileThatWasDownloadedIsTheHooksOwn", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, cap::xlings_bin, [] {
    xlings::test::support::Publisher host;
    host.put("tool.bin", "a program");
    Room room("hook-one-file");
    const auto entry = std::format("{{ ['1.0.0'] = {{ url = '{}/tool.bin', sha256 = '{}' }} }}", host.url(), luban::sha256::hex(std::string("a program")));
    tk::write_file(room.home.root() / "index" / "pkgs" / "t" / "tool.lua", std::format(R"LUA(
package = {{
    spec = '1', name = 'tool', type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    xpm = {{ linux = {0}, macosx = {0}, windows = {0} }},
}}
import('xim.libxpkg.fs')
import('xim.libxpkg.pkginfo')
function install()
    local file = pkginfo.install_file()
    fs.write(path.join(path.directory(file), 'beside'), 'x')
    fs.chmod(file, '+x')
    fs.write(file, fs.read(file) .. ', changed')
    fs.move(file, path.join(pkginfo.install_dir(), 'tool'))
    return true
end
)LUA", entry));
    const auto made = room.install("tool");
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    expect(eq(tk::read_file(room.payload("tool") / "tool"), "a program, changed"));
    expect(eq(host.asked("tool.bin"), 1));
    expect(fatal(eq(room.home.xlings({"remove", "fixture:tool@1.0.0", "-y"}).exit_code, 0)));
    const auto again = room.install("tool");
    expect(eq(again.exit_code, 0)) << again.transcript();
    expect(eq(tk::read_file(room.payload("tool") / "tool"), "a program, changed")) << "the download is as it was fetched";
}};

// A hook reads a variable by the name its system knows it by: PowerShell starts a command with `Path`, not `PATH`.
E2E HookBoundary__AVariableIsFoundAsTheSystemComparesNames{"HookBoundary.AVariableIsFoundAsTheSystemComparesNames", tag{"area:xim"}, tag{"medium"}, clause{"HOOK-BOUNDARY"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    Room room("hook-variable");
    recipe(room.home.root() / "index", "asks", std::format(R"LUA(
function install()
    put(path.join(pkginfo.install_dir(), 'payload'), 'x')
    return true
end
function uninstall()
    put('{}', os.getenv('PATH') and 'found' or 'none')
    return true
end
)LUA", (room.outside / "seen").generic_string()));
    auto env = room.home.env();
    const auto same = [](std::string_view a) { return a.size() == 4 && (a[0] | 32) == 'p' && (a[1] | 32) == 'a' && (a[2] | 32) == 't' && (a[3] | 32) == 'h'; };
    std::string path;
    std::erase_if(env, [&](const auto& one) { return same(one.first) && (path = one.second, true); });
    env["Path"] = path;
    const auto as_powershell = [&](std::vector<std::string> words) { return room.home.xlings(tk::RunOptions{.argv = std::move(words), .env = env, .cwd = room.home.root()}); };
    const auto made = as_powershell({"install", "fixture:asks@1.0.0", "-y"});
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    const auto gone = as_powershell({"remove", "fixture:asks@1.0.0", "-y"});
    expect(eq(gone.exit_code, 0)) << gone.transcript();
    expect(eq(tk::read_file(room.outside / "seen"), "found")) << gone.transcript();
}};
