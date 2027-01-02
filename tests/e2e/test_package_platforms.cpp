// The platform a package is taken from (xpkg §4.10; design 2027-01-01 §4): a property beside the version. An environment
// says in which order platforms are asked, a declaration or a command may name one, and what is installed of each is
// beside the other. Here `tool` is for this system and for openkal, whose programs a package of the index starts.
import luban.testkit;
import std;
import nlohmann.json;
import luban.platform;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// This machine's platform and one whose programs nothing starts here, as a recipe names them, and the rows a lock has of
// the machine's and of images.
constexpr std::string_view kHere = tk::is_windows ? "windows" : tk::is_macos ? "macosx" : "linux";
constexpr std::string_view kElsewhere = tk::is_windows ? "linux" : "windows";
constexpr bool kArm = mcpplibs::os::ARCH == mcpplibs::os::architecture::aarch64;
const std::string kImages = std::format("openkal-{}", kArm ? "aarch64" : "x86_64");
const std::string kMachine = std::format("{}-{}", kHere, !kArm ? "x86_64" : tk::is_linux ? "aarch64" : "arm64");

// Before the tests: on Windows a runner is a program and no script, and a copy of this binary named `okrun` is the one
// of the fixture. It says what it was given: its version (the directory it lies in), the name, the image and the words.
[[maybe_unused]] const bool kOkrunProbe = [] {
    const fs::path self = luban::platform::get_executable_path();
    if (self.stem() != "okrun" || std::getenv("XTEST_ARGV_PROBE")) return false;   // test_shim_argv.cpp has an okrun too
    const auto args = tk::own_arguments();
    std::string line = std::format("okrun {}", self.parent_path().parent_path().filename().string());
    for (std::size_t i = 1; i < args.size(); ++i) line += " " + (i == 2 ? tk::read_file(args[i]) : args[i]);
    std::println("{}", line);
    std::fflush(nullptr);
    std::_Exit(0);
}();

// What starts images here: it says so, with the name and the file it was given. `@self@` is this binary.
constexpr std::string_view kOkrun = R"LUA(
package = { spec = '1', name = 'okrun', description = 'starts images', type = 'package', archs = {'x86_64', 'aarch64'},
  programs = { 'okrun' },
  runs = { ok = { program = 'okrun', command = { '${program}', '${argv0}', '${file}' } } },
  xpm = { linux = { ['0.9.0'] = {}, ['0.10.5'] = {} }, macosx = { ['0.9.0'] = {}, ['0.10.5'] = {} },
          windows = { ['0.9.0'] = {}, ['0.10.5'] = {} } } }
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  if os.host() == 'windows' then
    os.cp('@self@', path.join(bin, 'okrun.exe'))
  else
    io.writefile(path.join(bin, 'okrun'),
      '#!/bin/sh\na0="$1"; f="$2"; shift 2\necho "okrun ' .. pkginfo.version() .. ' $a0 $(cat "$f") $*"\n')
    os.exec('chmod +x ' .. path.join(bin, 'okrun'))
  end
  return true
end
function config()
  xvm.add('okrun', { bindir = path.join(pkginfo.install_dir(), 'bin') })
  return true
end
)LUA";

// A package with one table for this system and one for openkal, each empty for none. Its hook writes what it was told of the
// two: the platform the package is of, and the machine's.
std::string recipe_(std::string_view name, std::string_view here, std::string_view openkal, std::string_view others = {}) {
    const auto table = [](std::string_view platform, std::string_view versions, std::string_view deps) {
        return versions.empty() ? std::string{} : std::format("{} = {{ {}{} }}, ", platform, deps, versions);
    };
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  programs = {{ '{0}' }}, xpm = {{ {1}{2}{3} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.system')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  if pkginfo.platform() == 'openkal' then
    io.writefile(path.join(bin, '{0}'), 'image of {0} ' .. pkginfo.version() .. ' on ' .. system.platform() .. ' as ' .. os.host())
  elseif os.host() == 'windows' then
    io.writefile(path.join(bin, '{0}.cmd'), '@echo native {0} ' .. pkginfo.version() .. ' %*\r\n')
  else
    io.writefile(path.join(bin, '{0}'), '#!/bin/sh\necho "native {0} ' .. pkginfo.version() .. ' $*"\n')
    os.exec('chmod +x ' .. path.join(bin, '{0}'))
  end
  return true
end
function config()
  xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
function uninstall()
  xvm.remove('{0}', pkginfo.version())
  return true
end
)LUA", name, table(kHere, here, ""), table("openkal", openkal, "deps = { runner = 'xim:okrun@>=0.10.0' }, "), others);
}

struct Fixture {
    tk::Home home;
    fs::path index, project;

    explicit Fixture(std::string_view name) : home(tk::Home::isolated(name)) {
        index = home.root() / "index";
        project = home.root() / "project";
        tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        std::string okrun(kOkrun);
        okrun.replace(okrun.find("@self@"), std::string_view("@self@").size(), fs::path(luban::platform::get_executable_path()).generic_string());
        tk::write_file(index / "pkgs/o/okrun.lua", okrun);
        tk::write_file(index / "pkgs/t/tool.lua", recipe_("tool", "['1.0.0'] = {}, ['1.1.0'] = {}", "['1.0.0'] = {}, ['2.0.0'] = {}"));
        tk::write_file(index / "pkgs/p/plain.lua", recipe_("plain", "['3.0.0'] = {}", ""));
        tk::write_file(index / "pkgs/i/image.lua", recipe_("image", "", "['4.0.0'] = {}"));
        tk::write_file(index / "pkgs/e/elsewhere.lua", recipe_("elsewhere", "", "", std::format("{} = {{ ['5.0.0'] = {{}} }}", kElsewhere)));
        tk::write_file(index / "pkgs/l/lib.lua", recipe_("lib", "['6.0.0'] = {}", "['6.0.0'] = {}"));
        tk::write_file(index / "pkgs/n/needs.lua", recipe_("needs", "deps = { runtime = { 'xim:lib@6' } }, ['1.0.0'] = {}", ""));
        // A package whose program has another name, as `sqlite` gives `sqlite3`.
        auto base = recipe_("base3", "['7.0.0'] = {}", "['7.0.0'] = {}");
        base.replace(base.find("name = 'base3'"), std::string_view("name = 'base3'").size(), "name = 'base'");
        tk::write_file(index / "pkgs/b/base.lua", base);
        auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
        config["xim"] = {{"index-repo", index.generic_string()}};
        config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        fs::create_directories(home.dir() / "bin");
        tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
        const auto init = home.xlings({"self", "init"});
        expect(fatal(eq(init.exit_code, 0))) << init.transcript();
        // The index has no C library; where no program takes one of a package, nothing is said of it.
        if constexpr (!tk::is_linux) expect(!init.transcript().contains("glibc")) << init.transcript();
        fs::create_directories(project);
    }

    tk::RunResult xlings(std::vector<std::string> args, const fs::path& dir = {}) const {
        tk::RunOptions o;
        o.argv = std::move(args);
        o.cwd = dir.empty() ? home.root() : dir;
        return home.xlings(std::move(o));
    }
    tk::RunResult does(std::vector<std::string> args, const fs::path& dir = {}) const {
        auto r = xlings(std::move(args), dir);
        expect(fatal(eq(r.exit_code, 0))) << r.transcript();
        return r;
    }
    tk::RunResult program(std::string_view name, const fs::path& dir = {}) const {
        tk::RunOptions o;
        o.argv = {(home.dir() / "subos" / "default" / "bin" / (std::string(name) + (tk::is_windows ? ".exe" : ""))).string(), "a"};
        o.env = home.env();
        o.cwd = dir.empty() ? home.root() : dir;
        auto r = tk::run(o);
        std::erase(r.out, '\r');   // a command script's lines
        return r;
    }
    fs::path payload(std::string_view name, std::string_view version) const {
        return home.dir() / "data" / "xpkgs" / std::format("xim-x-{}", name) / version;
    }
    bool has(std::string_view name, std::string_view version) const { return fs::is_directory(payload(name, version)); }
};

bool says(const tk::RunResult& r, std::string_view what) { return r.transcript().contains(what); }

// The image that answered: `program` of the release. An entry of Windows that is a loader itself (the ok package) takes
// the image in the runner's place, and names the file, which is none.
bool image_ran(const tk::RunResult& r, std::string_view package, std::string_view version, std::string_view program = {}) {
    if (program.empty()) program = package;
    if (r.out.starts_with(std::format("okrun 0.10.5 {} image of {} {}", program, program, version))) return true;
    return tk::is_windows && says(r, std::format("xim-x-{}\\{}+openkal\\bin\\{}: shorter than an ELF header", package, version, program));
}

}  // namespace

E2E PackagePlatforms__TheOrderOfAnEnvironmentChoosesAndTheLockKeeps{"PackagePlatforms.TheOrderOfAnEnvironmentChoosesAndTheLockKeeps", tag{"area:xim"}, tag{"medium"}, clause{"PLATFORM-ORDER"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-order"};
    // Nothing stated: the machine's own platform first, as before there was another.
    f.does({"install", "--no-declare", "tool", "-y"});
    expect(f.has("tool", "1.1.0"));
    expect(!f.has("tool", "2.0.0+openkal"));
    expect(!fs::exists(f.home.dir() / "data/xpkgs/xim-x-okrun")) << "what starts images is brought with an image alone";
    expect(eq(f.program("tool").out, "native tool 1.1.0 a\n"));

    // A project that wants images first, and has one package that is there for the machine alone.
    tk::write_file(f.project / "xlings.toml", "[subos]\nplatforms = [\"openkal\", \"host\"]\n");
    f.does({"install", "tool", "plain", "-y"}, f.project);
    expect(f.has("tool", "2.0.0+openkal"));
    expect(f.has("okrun", "0.10.5")) << "the runner an image needs comes with it";
    expect(f.has("plain", "3.0.0"));
    const auto image = f.program("tool", f.project);
    expect(image_ran(image, "tool", "2.0.0")) << image.transcript();
    if (image.out.starts_with("okrun"))
        expect(eq(image.out, std::format("okrun 0.10.5 tool image of tool 2.0.0 on {} as openkal a\n", kHere)));
    expect(eq(f.program("plain", f.project).out, "native plain 3.0.0 a\n"));
    expect(eq(f.program("tool").out, "native tool 1.1.0 a\n")) << "outside the project nothing changed";

    // What a package needs is of its own platform, whatever the order has first: a native one takes the native library.
    f.does({"install", "--no-declare", "needs", "-y"}, f.project);
    expect(f.has("lib", "6.0.0"));
    expect(!f.has("lib", "6.0.0+openkal"));

    // The declaration says the version, the order the platform, and the lock what came of both.
    const auto declared = tk::read_file(f.project / "xlings.toml");
    expect(declared.contains("tool = \"2.0.0\"")) << declared;
    const auto lock = tk::read_file(f.project / "xlings.lock");
    expect(lock.contains(std::format("id = \"xim:tool\"\nversion = \"2.0.0\"\nplatform = \"{}\"", kImages))) << lock;
    expect(lock.contains(std::format("id = \"xim:okrun\"\nversion = \"0.10.5\"\nplatform = \"{}\"", kMachine))) << lock;
    f.does({"install", "--locked"}, f.project);
}};

E2E PackagePlatforms__AStatedPlatformIsTheOnlyOne{"PackagePlatforms.AStatedPlatformIsTheOnlyOne", tag{"area:xim"}, tag{"medium"}, clause{"PLATFORM-STATED"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-stated"};
    tk::write_file(f.project / "xlings.toml", "[dependencies]\n");
    f.does({"install", "tool@1.0.0", "--platform", "openkal", "-y"}, f.project);
    expect(f.has("tool", "1.0.0+openkal"));
    const auto declared = tk::read_file(f.project / "xlings.toml");
    expect(declared.contains("tool = { version = \"1.0.0\", platform = \"openkal\" }")) << declared;
    expect(image_ran(f.program("tool", f.project), "tool", "1.0.0"));
    // A version alone stays on the platform the declaration states.
    f.does({"install", "tool@2.0.0", "-y"}, f.project);
    expect(tk::read_file(f.project / "xlings.toml").contains("tool = { version = \"2.0.0\", platform = \"openkal\" }"));
    f.does({"install", "--locked"}, f.project);
    // The declaration states the platform, so that `use` of another one is refused with the command that changes it.
    f.does({"install", "--no-declare", "tool@1.0.0", "--platform", "host", "-y"}, f.project);
    const auto kept = f.xlings({"use", "tool", "--platform", "host"}, f.project);
    expect(ne(kept.exit_code, 0));
    expect(says(kept, "xlings install tool@")) << kept.transcript();
    expect(says(kept, std::format("--platform {}", kHere))) << kept.transcript();
    // A declaration that states the version alone admits both, and `use` chooses.
    tk::write_file(f.project / "xlings.toml", "[dependencies]\ntool = \"1.0.0\"\n");
    f.does({"install", "-y"}, f.project);
    f.does({"use", "tool", "--platform", "host"}, f.project);
    expect(eq(f.program("tool", f.project).out, "native tool 1.0.0 a\n"));
    f.does({"use", "tool", "--platform", "openkal"}, f.project);
    expect(image_ran(f.program("tool", f.project), "tool", "1.0.0"));
    expect(eq(tk::read_file(f.project / "xlings.toml"), "[dependencies]\ntool = \"1.0.0\"\n"));

    // One that has nothing there is refused before anything is installed, with the platforms that have it.
    const auto none = f.xlings({"install", "--no-declare", "plain", "--platform", "openkal", "-y"});
    expect(ne(none.exit_code, 0));
    expect(says(none, kHere)) << none.transcript();
    const auto other = f.xlings({"install", "--no-declare", "elsewhere", "-y"});
    expect(ne(other.exit_code, 0));
    expect(says(other, std::format("available on: {}", kElsewhere))) << other.transcript();
    const auto word = f.xlings({"install", "--no-declare", "tool", "--platform", "beos", "-y"});
    expect(eq(word.exit_code, 2)) << word.transcript();
    // A system nothing starts here is not installed from.
    const auto starts = f.xlings({"install", "--no-declare", "elsewhere", "--platform", std::string(kElsewhere), "-y"});
    expect(eq(starts.exit_code, 2)) << starts.transcript();
    expect(says(starts, std::format("nothing starts the programs of {} here", kElsewhere))) << starts.transcript();
    // One that is there as an image alone is taken as one.
    f.does({"install", "--no-declare", "image", "-y"});
    expect(image_ran(f.program("image"), "image", "4.0.0")) << f.program("image").transcript();
}};

E2E PackagePlatforms__OneVersionOfTwoPlatforms{"PackagePlatforms.OneVersionOfTwoPlatforms", tag{"area:xvm"}, tag{"medium"}, clause{"PLATFORM-BESIDE"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-beside"};
    f.does({"install", "--no-declare", "tool@1.0.0", "-y"});
    f.does({"install", "--no-declare", "tool@1.0.0", "--platform", "openkal", "-y"});
    expect(f.has("tool", "1.0.0"));
    expect(f.has("tool", "1.0.0+openkal"));
    expect(eq(f.program("tool").out, "native tool 1.0.0 a\n")) << "the one that served goes on serving";
    // The command a repeated request names is that of the same release.
    const auto again = f.does({"install", "--no-declare", "tool@1.0.0", "--platform", "openkal", "-y"});
    expect(says(again, "xlings install xim:tool@1.0.0 --platform openkal")) << again.transcript();
    const auto native = f.does({"install", "--no-declare", "tool@1.0.0", "-y"});
    expect(says(native, "xlings install xim:tool@1.0.0 ")) << native.transcript();
    expect(!says(native, "--platform")) << native.transcript();
    // The version stays, the platform changes, and back.
    f.does({"use", "tool", "--platform", "openkal"});
    expect(image_ran(f.program("tool"), "tool", "1.0.0")) << f.program("tool").transcript();
    f.does({"use", "tool", "--platform", "host"});
    expect(eq(f.program("tool").out, "native tool 1.0.0 a\n"));
    f.does({"use", "tool", "1.0.0", "--platform", "openkal"});
    // An update stays on the platform in use: 2.0.0 is openkal's alone, 1.1.0 the machine's.
    f.does({"update", "tool", "-y"});
    expect(f.has("tool", "2.0.0+openkal"));
    expect(!f.has("tool", "1.1.0"));
    expect(image_ran(f.program("tool"), "tool", "2.0.0"));

    // Both are `tool 1.0.0`: which one is removed is the person's to say.
    const auto which = f.xlings({"remove", "tool@1.0.0", "-y"});
    expect(eq(which.exit_code, 2)) << which.transcript();
    expect(says(which, "--platform openkal")) << which.transcript();
    expect(says(which, std::format("--platform {}", kHere))) << which.transcript();
    f.does({"remove", "tool@1.0.0", "--platform", std::string(kHere), "-y"});
    expect(!f.has("tool", "1.0.0"));
    expect(f.has("tool", "1.0.0+openkal"));
    // What starts the images is needed while one is here.
    const auto needed = f.xlings({"remove", "okrun", "-y"});
    expect(eq(needed.exit_code, 2)) << needed.transcript();
    f.does({"remove", "tool", "--all", "-y"});
    expect(!f.has("tool", "1.0.0+openkal"));
    expect(!f.has("tool", "2.0.0+openkal"));
    f.does({"remove", "okrun", "-y"});
    f.does({"self", "doctor"});
}};

E2E PackagePlatforms__WhatIsReadHasThePlatformBesideTheVersion{"PackagePlatforms.WhatIsReadHasThePlatformBesideTheVersion", tag{"area:interface"}, tag{"medium"}, clause{"PLATFORM-BESIDE"}, clause{"PLATFORM-ORDER"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-read"};
    const auto record = [&](const tk::RunResult& r, std::string_view kind) {
        for (const auto line : std::views::split(r.out, '\n')) {
            const auto event = Json::parse(std::string_view(line), nullptr, false);
            if (event.is_object() && event.value("dataKind", "") == kind) return event["payload"];
        }
        return Json{};
    };
    const auto installed = f.does({"interface", "install_packages", "--args", R"({"targets":["tool@1.0.0"],"platform":"openkal","yes":true})"});
    const auto target = record(installed, "install_targets");
    expect(fatal(target.contains("targets"))) << installed.transcript();
    expect(eq(target["targets"][0].value("version", ""), "1.0.0"));
    expect(eq(target["targets"][0].value("platform", ""), "openkal"));
    const auto path_of = [](const Json& text) { return fs::path(text.get<std::string>()).generic_string(); };
    expect(eq(path_of(target["targets"][0]["payload_dir"]), f.payload("tool", "1.0.0+openkal").generic_string()));
    f.does({"install", "--no-declare", "tool@1.0.0", "--platform", "host", "-y"});

    // One query has everything a client needs to start them: the directory, the platform and the words.
    const auto listed = Json::parse(f.does({"list", "--json"}).out, nullptr, false);
    expect(fatal(listed.contains("packages"))) << listed.dump();
    std::map<std::string, Json> tools;
    for (const auto& row : listed["packages"])
        if (row.value("name", "") == "tool") tools[row.value("platform", "")] = row;
    expect(fatal(eq(tools.size(), 2u))) << listed.dump();
    expect(eq(tools[std::string(kHere)].value("version", ""), "1.0.0"));
    expect(eq(tools["openkal"].value("version", ""), "1.0.0"));
    const auto& own = tools[std::string(kHere)];
    expect(fatal(eq(own["start"]["tool"].size(), 1u))) << own.dump();
    expect(eq(path_of(own["start"]["tool"][0]), (f.payload("tool", "1.0.0") / "bin" / (tk::is_windows ? "tool.cmd" : "tool")).generic_string()));
    const auto words = tools["openkal"]["start"]["tool"].get<std::vector<std::string>>();
    expect(fatal(ge(words.size(), 3u))) << tools["openkal"].dump();
    const auto starter = fs::path(words.front()).stem().string();
    expect(starter == "okrun" || (tk::is_windows && starter == "xlings")) << words.front();
    expect(eq(path_of(words.back()), (f.payload("tool", "1.0.0+openkal") / "bin" / "tool").generic_string()));
    tk::RunOptions start;
    start.argv = words;
    start.env = f.home.env();
    expect(image_ran(tk::run(start), "tool", "1.0.0"));

    const auto info = record(f.does({"interface", "environment_info", "--args", "{}"}), "environment_info");
    expect(info["platforms"] == Json::array({kHere, "openkal"})) << info.dump();
    const auto refused = f.xlings({"interface", "install_packages", "--args", R"({"targets":["tool"],"platform":"beos","yes":true})"});
    expect(ne(refused.exit_code, 0));
    expect(says(refused, "'beos' is not a platform"));
    // What a person reads has no word of a record in it, and the command that is shown can be run.
    const auto shown = f.does({"list"});
    expect(says(shown, "tool@1.0.0 · openkal")) << shown.transcript();
    expect(!says(shown, "+openkal")) << shown.transcript();
}};

// A package whose program has another name is declared under its own: a list shows it once, as what is installed.
E2E PackagePlatforms__AListShowsADeclaredReleaseOnce{"PackagePlatforms.AListShowsADeclaredReleaseOnce", tag{"area:xim"}, tag{"medium"}, clause{"PLATFORM-BESIDE"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-list"};
    tk::write_file(f.home.dir() / "subos/default/xlings.toml", "[subos]\nplatforms = [\"openkal\", \"host\"]\n");
    f.does({"install", "base", "-g", "-y"});
    expect(image_ran(f.program("base3"), "base", "7.0.0", "base3")) << f.program("base3").transcript();
    const auto list = f.does({"list", "base"});
    expect(says(list, "base@7.0.0 · openkal")) << list.transcript();
    expect(says(list, "declared")) << list.transcript();
    expect(says(list, "1 package")) << list.transcript();
    expect(!says(list, "not installed")) << list.transcript();
}};

// What is used stays on its platform while the package has something for it: an update says where another one has gone
// further, and where the recipe has nothing for it any more, it goes on with the platform that has.
E2E PackagePlatforms__AnUpdateSaysWhereAnotherPlatformIsFurther{"PackagePlatforms.AnUpdateSaysWhereAnotherPlatformIsFurther", tag{"area:xim"}, tag{"medium"}, clause{"PLATFORM-BESIDE"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-update"};
    f.does({"install", "--no-declare", "tool@1.0.0", "-y"});
    const auto moved = f.does({"update", "tool", "-y"});
    expect(eq(f.program("tool").out, "native tool 1.1.0 a\n"));
    expect(says(moved, "xlings update tool --platform openkal")) << moved.transcript();
    expect(says(moved, "2.0.0 is there for openkal")) << moved.transcript();
    const auto stays = f.does({"update", "tool", "-y"});
    expect(says(stays, "already the latest")) << stays.transcript();
    expect(says(stays, "xlings update tool --platform openkal")) << stays.transcript();

    // Each of several platforms is named in a list, and the versions of each in what there is.
    f.does({"install", "--no-declare", "tool@1.0.0", "--platform", "openkal", "-y"});
    const auto versions = f.does({"use", "tool"});
    expect(says(versions, "1.0.0 · openkal")) << versions.transcript();
    expect(says(versions, std::format("1.1.0 · {}", kHere))) << versions.transcript();
    const auto info = f.does({"info", "tool"});
    expect(says(info, std::format("2.0.0 (openkal), 1.1.0 ({}), 1.0.0", kHere))) << "a version both have says nothing: " << info.transcript();
    expect(says(info, std::format("the first of {}, openkal", kHere))) << info.transcript();
    const auto none = f.xlings({"install", "--no-declare", "plain", "--platform", "openkal", "-y"});
    expect(ne(none.exit_code, 0));
    expect(says(none, std::format("xlings install plain --platform {}", kHere))) << none.transcript();

    // The recipe goes on without the table of this system.
    tk::write_file(f.index / "pkgs/t/tool.lua", recipe_("tool", "", "['1.0.0'] = {}, ['2.0.0'] = {}"));
    const auto other = f.does({"update", "tool", "-y"});
    expect(says(other, std::format("has nothing for {} any more", kHere))) << other.transcript();
    expect(image_ran(f.program("tool"), "tool", "2.0.0")) << f.program("tool").transcript();
    expect(f.has("tool", "1.1.0")) << "the version that was used stays until it is removed";
    f.does({"remove", "tool@1.1.0", "-y"});
    expect(!f.has("tool", "1.1.0"));

    // A release of another platform that was packaged again is brought again, where a declaration states it as well.
    tk::write_file(f.project / "xlings.toml", "[dependencies]\ntool = { version = \"2.0.0\", platform = \"openkal\" }\n");
    f.does({"install", "-y"}, f.project);
    tk::write_file(f.index / "pkgs/t/tool.lua", recipe_("tool", "", "['1.0.0'] = {}, ['2.0.0'] = { revision = 1 }"));
    const auto again = f.does({"update", "tool", "-y"}, f.project);
    expect(says(again, "revision 0 -> 1")) << again.transcript();
}};

// A lock made before an environment had an order of platforms goes on holding; an install adds rows, and changes none.
E2E PackagePlatforms__ALockOfOnePlatformHoldsUnderAnOrder{"PackagePlatforms.ALockOfOnePlatformHoldsUnderAnOrder", tag{"area:lock"}, tag{"medium"}, clause{"PLATFORM-ORDER"}, cap::xlings_bin, [] {
    const Fixture f{"platforms-lock"};
    const auto manifest = f.project / "xlings.toml";
    const auto lock = f.project / "xlings.lock";
    tk::write_file(manifest, "[subos]\nplatforms = [\"host\"]\n\n[dependencies]\ntool = \"1\"\nplain = \"3\"\n");
    f.does({"install", "-y"}, f.project);
    const auto before = tk::read_file(lock);
    expect(before.contains(std::format("id = \"xim:tool\"\nversion = \"1.1.0\"\nplatform = \"{}\"", kMachine))) << before;
    expect(!before.contains("openkal")) << before;

    tk::write_file(manifest, "[subos]\nplatforms = [\"openkal\", \"host\"]\n\n[dependencies]\ntool = \"1\"\nplain = \"3\"\n");
    f.does({"install", "--locked"}, f.project);
    expect(eq(tk::read_file(lock), before));
    expect(eq(f.program("tool", f.project).out, "native tool 1.1.0 a\n"));

    // Another package is added: the rows that were there are there.
    f.does({"install", "image", "-y"}, f.project);
    const auto after = tk::read_file(lock);
    expect(after.contains(std::format("id = \"xim:image\"\nversion = \"4.0.0\"\nplatform = \"{}\"", kImages))) << after;
    for (const auto& row : {std::format("id = \"xim:tool\"\nversion = \"1.1.0\"\nplatform = \"{}\"", kMachine), std::format("id = \"xim:plain\"\nversion = \"3.0.0\"\nplatform = \"{}\"", kMachine)})
        expect(after.contains(row)) << row << "\n" << after;
}};
