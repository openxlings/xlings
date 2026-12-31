// What an install writes, and when (design 2026-12-29): a record per release, the selection by package, one transaction
// and one generation of a root per command, archives extracted before the home is locked, and a dependency kept while
// its recipe's floor allows it.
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
using Json = nlohmann::json;

namespace {

struct Package {
    std::string deps;                 // `'fixture:lib'`
    std::string entry = "{}";         // of version 1.0.0
    std::string config;               // before its program is registered
};

struct Shop {
    tk::Home home;
    fs::path index;

    explicit Shop(std::string_view name) : home(tk::Home::isolated(name)), index(home.root() / "index") {
        const auto primary = home.root() / "primary";
        for (const auto& repo : {primary, index}) {
            tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
            fs::create_directories(repo / "pkgs");
        }
        state(home.dir() / ".xlings.json", Json{
            {"mirror", "GLOBAL"},
            {"xim", {{"index-repo", primary.generic_string()}}},
            {"index_repos", Json::array({
                {{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)}, {"url", primary.generic_string()}, {"source", "git"}},
                {{"name", "fixture"}, {"url", index.generic_string()}, {"source", "git"}}})}});
        tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
        const auto ready = home.xlings({"self", "init"});
        if (ready.exit_code != 0) throw std::runtime_error(ready.transcript());
    }

    static void state(const fs::path& file, const Json& json) { tk::write_file(file, json.dump(2)); }
    static Json state(const fs::path& file) {
        return fs::exists(file) ? Json::parse(tk::read_file(file), nullptr, false) : Json::object();
    }

    // A package whose one program prints its name.
    void offer(std::string_view name, const Package& package = {}) const {
        tk::write_file(index / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name), std::format(R"LUA(
package = {{ spec = '1', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }}, programs = {{ '{0}' }},
    xpm = {{ linux = {{ deps = {{ {1} }}, ['1.0.0'] = {2} }}, macosx = {{ deps = {{ {1} }}, ['1.0.0'] = {2} }},
             windows = {{ deps = {{ {1} }}, ['1.0.0'] = {2} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
    local program = path.join(pkginfo.install_dir(), 'bin', '{0}')
    io.writefile(program, '#!/bin/sh\necho {0}\n')
    if os.host() ~= 'windows' then os.exec('chmod +x "' .. program .. '"') end
    return true
end
function config()
    {3}
    xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
    return true
end
)LUA", name, package.deps, package.entry, package.config));
    }

    tk::RunResult install(std::vector<std::string> args) const {
        args.insert(args.begin(), "install");
        args.push_back("-y");
        return home.xlings(std::move(args));
    }

    fs::path data() const { return home.dir() / "data"; }
    fs::path payload(std::string_view name) const { return data() / "xpkgs" / std::format("fixture-x-{}", name) / "1.0.0"; }
    fs::path record(std::string_view name) const { return data() / "releases" / std::format("fixture-x-{}@1.0.0.json", name); }
    fs::path subos(std::string_view name = "default") const { return home.dir() / "subos" / name; }
    bool selected(std::string_view name, std::string_view in = "default") const {
        return state(subos(in) / "packages.json").value("packages", Json::object()).contains(std::format("fixture:{}", name));
    }
    // What a client before 2026.12.29.2 reads.
    bool exported(std::string_view name) const {
        return state(home.dir() / ".xlings.json").value("versions", Json::object()).contains(std::string(name)) &&
               state(subos() / ".xlings.json").value("workspace", Json::object()).contains(std::string(name));
    }
    int revision(std::string_view name) const { return state(payload(name) / ".xpkg-install.json").value("revision", -1); }
};

// What a client before 2026.12.29.2 does when it installs one package and removes another: it writes the two files it
// knows, and leaves the door of the one it removed.
void earlier_client(const Shop& shop, std::string_view installed, std::string_view removed = {}) {
    const auto config = shop.home.dir() / ".xlings.json";
    const auto scope = shop.subos() / ".xlings.json";
    auto versions = Shop::state(config);
    auto workspace = Shop::state(scope);
    if (!removed.empty()) {
        versions["versions"].erase(std::string(removed));
        workspace["workspace"].erase(std::string(removed));
    }
    versions["versions"][std::string(installed)] = {{"type", "program"}, {"versions", {{"fixture:1.0.0",
        {{"path", std::format("${{XLINGS_HOME}}/data/xpkgs/fixture-x-{}/1.0.0/bin", installed)}}}}}};
    workspace["workspace"][std::string(installed)] = {{"active", "fixture:1.0.0"}, {"installed", Json::array({"fixture:1.0.0"})}};
    Shop::state(config, versions);
    Shop::state(scope, workspace);
}

// Every record of the home, by name: its text, and when it was written.
std::map<std::string, std::pair<std::string, fs::file_time_type>> records_of(const Shop& shop) {
    std::map<std::string, std::pair<std::string, fs::file_time_type>> found;
    for (const auto& one : fs::directory_iterator(shop.data() / "releases"))
        found[one.path().filename().string()] = {tk::read_file(one.path()), fs::last_write_time(one)};
    return found;
}

// An instance whose presenter keeps the generation it was given, and refuses one with a program `bad` in it.
void present_box(const Shop& shop) {
    if (const auto made = shop.home.xlings({"subos", "new", "box"}); made.exit_code != 0) throw std::runtime_error(made.transcript());
    const auto payload = shop.data() / "xpkgs/xim-x-demo-presenter/1.0.0";
    tk::write_file(payload / "bin/demo-present",
                   "#!/bin/sh\n"
                   "echo presented >> \"$2/asked\"\n"
                   "grep -q '\"bad\"' \"$2/content/next.json\" && exit 3\n"
                   "cp \"$2/content/next.json\" \"$2/presented.json\"\n");
    fs::permissions(payload / "bin/demo-present", fs::perms::owner_all);
    tk::write_file(payload / ".xpkg/pkgs/d/demo-presenter.lua", R"LUA(
package = { spec = "1", name = "demo-presenter", type = "package", programs = { "demo-present" },
    presents = { demo = { program = "demo-present", command = { "${program}", "__present", "${scope}" } } },
    xpm = { linux = { ["1.0.0"] = {} }, macosx = { ["1.0.0"] = {} } } }
)LUA");
    const auto owner = shop.home.dir() / "config/subos/box/instance.json";
    auto instance = Shop::state(owner);
    instance["presenter"] = "demo";
    Shop::state(owner, instance);
}

}  // namespace

E2E InstallPipeline__AHomeOfAnEarlierClientIsTakenOverAndAnInstallWritesItsOwnRecord{"InstallPipeline.AHomeOfAnEarlierClientIsTakenOverAndAnInstallWritesItsOwnRecord", tag{"area:xim"}, clause{"STATE-BY-RELEASE"}, cap::xlings_bin, [] {
    Shop shop("pipeline-records");
    shop.offer("one");
    shop.offer("two");
    // Three hundred releases, as an earlier client had them: in the configuration, and nowhere else.
    auto config = Shop::state(shop.home.dir() / ".xlings.json");
    for (int i = 0; i != 300; ++i) {
        const auto name = std::format("bulk-{}", i);
        config["versions"][name] = {{"type", "program"}, {"versions", {{"fixture:1.0.0",
            {{"path", std::format("${{XLINGS_HOME}}/data/xpkgs/fixture-x-{}/1.0.0/bin", name)}}}}}};
    }
    std::error_code ec;
    fs::remove_all(shop.data() / "releases", ec);
    fs::remove(shop.data() / "releases.index", ec);
    fs::remove(shop.home.dir() / "state/releases-exported.json", ec);
    Shop::state(shop.home.dir() / ".xlings.json", config);
    const auto written = tk::read_file(shop.home.dir() / ".xlings.json");
    // A command that was ended while it took such a home over left this.
    tk::write_file(shop.data() / ".releases.new/fixture-x-half@1.0.0.json", "{}");

    // Taking it over is no change of it: a command that ends by doing nothing leaves the file as it was.
    auto r = shop.home.xlings({"use", "one", "9.9.9"});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(eq(records_of(shop).size(), 300u)) << r.transcript();
    expect(tk::read_file(shop.home.dir() / ".xlings.json") == written);
    expect(!fs::exists(shop.data() / ".releases.new"));

    r = shop.install({"fixture:one"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    const auto before = records_of(shop);
    expect(before.contains("fixture-x-one@1.0.0.json") && before.contains("fixture-x-bulk-299@1.0.0.json"));
    expect(std::ranges::none_of(before, [](const auto& one) { return one.first.starts_with("unowned"); }));

    r = shop.install({"fixture:two"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    const auto after = records_of(shop);
    expect(eq(after.size(), before.size() + 1));
    for (const auto& [name, was] : before) expect(after.contains(name) && after.at(name) == was) << name << " was written again";
    expect(shop.selected("one") && shop.selected("two"));
    // The earlier client goes on with all of it.
    expect(shop.exported("one") && shop.exported("two"));
    expect(eq(Shop::state(shop.home.dir() / ".xlings.json")["versions"].count("bulk-0"), 1u));
}};

// A script and the interpreter that runs it: the script's program lies in the interpreter's directory.
E2E InstallPipeline__AProgramInAnotherPackagesDirectoryLeavesThatOneItsOwn{"InstallPipeline.AProgramInAnotherPackagesDirectoryLeavesThatOneItsOwn", tag{"area:xim"}, clause{"STATE-BY-RELEASE"}, cap::xlings_bin, [] {
    Shop shop("pipeline-borrowed");
    shop.offer("interp", {.config = "xvm.add('interp-extra', { bindir = path.join(pkginfo.install_dir(), 'bin'), alias = 'interp' })"});
    shop.offer("script", {.deps = "'fixture:interp'",
                          .config = "xvm.add('script-run', { bindir = path.join(pkginfo.dep_install_dir('fixture:interp'), 'bin'), alias = 'interp' })"});
    const auto has = [&] {
        std::set<std::string> names;
        const auto versions = Shop::state(shop.home.dir() / ".xlings.json")["versions"];
        for (const auto* name : {"interp", "interp-extra", "script", "script-run"})
            if (versions.contains(name)) names.insert(name);
        return names;
    };
    const std::set<std::string> all{"interp", "interp-extra", "script", "script-run"};
    auto r = shop.install({"fixture:script"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(has() == all) << tk::read_file(shop.record("interp"));
    // Again, now that the interpreter is known to have the script's program in its record.
    r = shop.install({"fixture:script", "--reconfig"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(has() == all) << tk::read_file(shop.record("interp"));
    r = shop.home.xlings({"self", "doctor"});
    expect(eq(r.exit_code, 0)) << r.transcript();

    // A home in which an earlier client left the script's program alone in the interpreter's record.
    // It is named, and an install of the interpreter or of a package that needs it brings its programs back.
    shop.offer("later", {.deps = "'fixture:interp'"});
    for (const auto* wanted : {"fixture:interp", "fixture:later"}) {
        auto record = Shop::state(shop.record("interp"));
        for (const auto* name : {"interp", "interp-extra"}) record["commands"].erase(name);
        expect(fatal(record["commands"].contains("script-run"))) << record.dump(1);
        Shop::state(shop.record("interp"), record);
        std::error_code ec;
        fs::remove(shop.data() / "releases.index", ec);
        r = shop.home.xlings({"self", "doctor"});
        expect(ne(r.exit_code, 0)) << r.transcript();
        expect(r.out.contains("xlings install fixture:interp@1.0.0")) << r.transcript();
        r = shop.install({wanted});
        expect(eq(r.exit_code, 0)) << r.transcript();
        expect(has() == all) << wanted << '\n' << tk::read_file(shop.record("interp"));
        r = shop.home.xlings({"self", "doctor"});
        expect(eq(r.exit_code, 0)) << r.transcript();
    }

    // The script goes with what it registered, and nothing of the interpreter's.
    r = shop.home.xlings({"remove", "fixture:script", "-y"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(has() == std::set<std::string>{"interp", "interp-extra"}) << r.transcript();
}};

E2E InstallPipeline__WhatAnEarlierClientChangedIsTakenOver{"InstallPipeline.WhatAnEarlierClientChangedIsTakenOver", tag{"area:xim"}, clause{"STATE-BY-RELEASE"}, cap::xlings_bin, [] {
    Shop shop("pipeline-alternate");
    for (const auto* name : {"kept", "gone", "late"}) shop.offer(name);
    auto r = shop.install({"fixture:kept", "fixture:gone"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    tk::write_file(shop.payload("earlier") / "bin/earlier", "#!/bin/sh\necho earlier\n");
    earlier_client(shop, "earlier", "gone");
    // Its program starts before a command of this client has read what it wrote, and the one it removed does not.
    if constexpr (!tk::is_windows) {
        fs::permissions(shop.payload("earlier") / "bin/earlier", fs::perms::owner_all);
        const auto doors = shop.subos() / "bin";
        fs::copy(doors / "kept", doors / "earlier", fs::copy_options::copy_symlinks);
        const auto start = [&](std::string_view name) {
            return tk::run(tk::RunOptions{.argv = {(doors / name).string()}, .env = shop.home.env(), .cwd = shop.home.root()});
        };
        if (const auto ran = start("earlier"); true) expect(eq(ran.out, "earlier\n")) << ran.transcript();
        if (const auto ran = start("gone"); true) expect(ne(ran.exit_code, 0)) << ran.transcript();
    }
    // Nor is its change taken for known where this client writes the same file for another reason.
    r = shop.home.xlings({"config", "--mirror", "CN"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(Shop::state(shop.home.dir() / ".xlings.json").value("mirror", std::string{}), "CN"));

    r = shop.install({"fixture:late"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(shop.selected("kept") && shop.selected("late") && shop.selected("earlier"));
    expect(!shop.selected("gone"));
    expect(fs::exists(shop.record("earlier")) && !fs::exists(shop.record("gone")));
    for (const auto* name : {"kept", "late", "earlier"}) expect(shop.exported(name)) << name;
}};

E2E InstallPipeline__WhatIsTakenAwayAfterAnEarlierClientStaysAway{"InstallPipeline.WhatIsTakenAwayAfterAnEarlierClientStaysAway", tag{"area:xim"}, clause{"STATE-BY-RELEASE"}, cap::xlings_bin, [] {
    Shop shop("pipeline-taken-away");
    shop.offer("kept");
    auto r = shop.install({"fixture:kept"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    // The first command to read what the earlier client installed is the one that removes it.
    tk::write_file(shop.payload("earlier") / "bin/earlier", "#!/bin/sh\necho earlier\n");
    earlier_client(shop, "earlier");
    r = shop.home.xlings({"remove", "earlier", "-y"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    // And the repair that drops a registration without a payload.
    earlier_client(shop, "dead");
    r = shop.home.xlings({"self", "doctor", "--fix"});
    expect(r.transcript().contains("dead")) << r.transcript();
    for (const auto* name : {"earlier", "dead"}) {
        expect(!fs::exists(shop.record(name)) && !shop.selected(name) && !shop.exported(name)) << name;
        expect(eq(Shop::state(shop.home.dir() / ".xlings.json")["versions"].count(name), 0u)) << name;
    }
    r = shop.home.xlings({"self", "doctor"});
    expect(!r.transcript().contains("dead")) << r.transcript();
    expect(shop.selected("kept") && shop.exported("kept"));
}};

E2E InstallPipeline__ACommandThatWasKilledIsCompletedByTheNext{"InstallPipeline.ACommandThatWasKilledIsCompletedByTheNext", tag{"area:xim"}, clause{"STATE-PENDING"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Shop shop("pipeline-killed");
    shop.offer("first");
    shop.offer("killer", {.config = "os.exec('kill -9 $PPID')"});
    shop.offer("next");
    // Held, a hook ends nothing but itself; this one is to end the command it runs in.
    auto r = shop.home.xlings({"install", "fixture:first", "fixture:killer", "-y"}, {{"XLINGS_HOOK_BOUNDARY", "off"}});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(fatal(fs::exists(shop.home.dir() / "state/pending.json"))) << r.transcript();
    // What it registered is there for whoever reads, and what earlier clients read is not written yet.
    expect(fs::exists(shop.record("first")) && shop.selected("first"));
    expect(!shop.exported("first"));

    r = shop.install({"fixture:next"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(!fs::exists(shop.home.dir() / "state/pending.json"));
    expect(shop.selected("first") && shop.selected("next") && !shop.selected("killer"));
    expect(shop.exported("first") && shop.exported("next"));
    const auto ran = tk::run(tk::RunOptions{.argv = {(shop.subos() / "bin/first").string()}, .env = shop.home.env(), .cwd = shop.home.root()});
    expect(eq(ran.out, "first\n")) << ran.transcript();
}};

E2E InstallPipeline__ACommandIsOneGenerationOfARoot{"InstallPipeline.ACommandIsOneGenerationOfARoot", tag{"area:subos"}, clause{"ROOT-ONE-GENERATION"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    Shop shop("pipeline-generation");
    for (const auto* name : {"a", "b", "bad"}) shop.offer(name);
    shop.offer("c", {.deps = "'fixture:a'"});
    shop.offer("d", {.deps = "'fixture:bad'"});
    present_box(shop);
    const auto box = shop.subos("box");
    const auto presented = [&] { return Shop::state(box / "presented.json"); };

    auto r = shop.install({"fixture:b", "fixture:c", "--subos", "box"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(tk::read_file(box / "content/current"), "1\n")) << r.transcript();
    expect(eq(tk::read_file(box / "asked"), "presented\n"));
    for (const auto* name : {"a", "b", "c"}) expect(presented()["programs"].contains(name)) << presented().dump();

    // The one it refuses stays out with what needs it, and the others are kept.
    for (const auto* name : {"b", "c", "a"}) {
        r = shop.home.xlings({"remove", std::format("fixture:{}", name), "--subos", "box", "-y"});
        expect(eq(r.exit_code, 0)) << r.transcript();
    }
    r = shop.install({"fixture:b", "fixture:d", "fixture:c", "--subos", "box"});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(r.transcript().contains("bad")) << r.transcript();
    for (const auto* name : {"a", "b", "c"}) {
        expect(presented()["programs"].contains(name)) << presented().dump();
        expect(shop.selected(name, "box")) << name;
    }
    for (const auto* name : {"bad", "d"}) {
        expect(!presented()["programs"].contains(name)) << presented().dump();
        expect(!shop.selected(name, "box")) << name;
    }
    expect(!fs::exists(shop.home.dir() / "state/pending.json"));
}};

E2E InstallPipeline__ADamagedArchiveIsMetBeforeTheHomeIsChanged{"InstallPipeline.ADamagedArchiveIsMetBeforeTheHomeIsChanged", tag{"area:xim"}, clause{"INSTALL-UNPACK-FIRST"}, cap::xlings_bin, [] {
    Shop shop("pipeline-damaged");
    const auto served = shop.home.root() / "served";
    fs::create_directories(served);
    auto server = tk::fixture::Server::start(served);
    expect(fatal(server.has_value()));
    const auto archive = [&](std::string_view name, bool damaged) {
        const std::vector<xim::TarEntry> entries{{.path = std::string(name), .content = std::string(200'000, 'x'), .mode = 0755}};
        const auto file = served / std::format("{}.tar.gz", name);
        if (auto written = xim::write_tar_gz_entries(file, entries); !written) throw std::runtime_error(written.error());
        // Its digest is the recipe's: what is wrong with it only its extraction finds.
        if (damaged) fs::resize_file(file, fs::file_size(file) / 2);
        return std::format("{{ url = '{}/{}', sha256 = '{}' }}", server->url(), file.filename().string(), luban::sha256::hex(tk::read_file(file)));
    };
    shop.offer("whole", {.entry = archive("whole", false)});
    shop.offer("damaged", {.entry = archive("damaged", true)});
    auto r = shop.install({"fixture:whole"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(shop.selected("whole"));
    const auto config = tk::read_file(shop.home.dir() / ".xlings.json"), selection = tk::read_file(shop.subos() / "packages.json");
    const auto records = records_of(shop);
    r = shop.install({"fixture:damaged"});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(!fs::exists(shop.payload("damaged") / "bin")) << r.transcript();
    expect(!fs::exists(shop.record("damaged")) && !shop.selected("damaged"));
    expect(eq(tk::read_file(shop.home.dir() / ".xlings.json"), config));
    expect(eq(tk::read_file(shop.subos() / "packages.json"), selection));
    expect(records_of(shop) == records);
    std::error_code ec;
    expect(!fs::exists(shop.data() / "incoming") || fs::is_empty(shop.data() / "incoming", ec)) << "something of the extraction is left";
}};

E2E InstallPipeline__ADependencyIsKeptWhileItsFloorAllowsIt{"InstallPipeline.ADependencyIsKeptWhileItsFloorAllowsIt", tag{"area:xim"}, clause{"REVISION-USABLE"}, cap::xlings_bin, [] {
    Shop shop("pipeline-floor");
    shop.offer("lib", {.entry = "{ revision = 1, floor = 1 }"});
    for (const auto* name : {"app", "other"}) shop.offer(name, {.deps = "'fixture:lib'"});
    auto r = shop.install({"fixture:lib"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(shop.revision("lib"), 1));

    // Packaged again, and what is installed is still good: another package's dependency stays as it is.
    shop.offer("lib", {.entry = "{ revision = 2, floor = 1 }"});
    r = shop.install({"fixture:app"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(shop.revision("lib"), 1)) << r.transcript();
    r = shop.home.xlings({"info", "fixture:lib"});
    expect(r.out.contains("1 (the index has 2)")) << r.transcript();
    // Asked for by name, it is brought up to date.
    r = shop.install({"fixture:lib"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(eq(shop.revision("lib"), 2)) << r.transcript();
    // An update asks for it by its name too, and says what it brought.
    shop.offer("lib", {.entry = "{ revision = 3, floor = 1 }"});
    r = shop.home.xlings({"update", "fixture:lib", "-y"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(eq(shop.revision("lib"), 3)) << r.transcript();
    expect(r.transcript().contains("fixture:lib@1.0.0: revision 2 -> 3")) << r.transcript();
    r = shop.home.xlings({"update", "fixture:lib", "-y"});
    expect(r.transcript().contains("already the latest")) << r.transcript();
    // And one that is here for another package alone, which no file declares.
    shop.offer("lone", {.entry = "{ revision = 1, floor = 0 }"});
    shop.offer("user", {.deps = "'fixture:lone'"});
    expect(fatal(eq(shop.install({"fixture:user"}).exit_code, 0)));
    shop.offer("lone", {.entry = "{ revision = 2, floor = 0 }"});
    r = shop.home.xlings({"update", "fixture:lone", "-y"});
    expect(eq(shop.revision("lone"), 2)) << r.transcript();
    expect(r.transcript().contains("fixture:lone@1.0.0: revision 1 -> 2")) << r.transcript();
    // Below the floor, it is not usable, for whoever needs it.
    shop.offer("lib", {.entry = "{ revision = 4, floor = 4 }"});
    r = shop.install({"fixture:other"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(eq(shop.revision("lib"), 4)) << r.transcript();
}};
