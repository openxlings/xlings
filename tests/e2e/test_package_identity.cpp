// A package's identity, what a bare name means, and a command several packages provide (design 2026-12-27 §9, D244 to
// D249; #816). A name written without a namespace is the default index's package, and another index's only when that
// has none; the declaration, the lock and a removal keep to the package they are about; the package that serves a
// command goes on serving it. In one index here: `xim:duo`, `intel:duo` and `acme:duo`, all with the command `duo`.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

struct Recipe {
    std::string ns;                          // empty: the index's own
    std::string name;
    std::vector<std::string> versions;
    std::vector<std::string> deps;
    std::string flavor;
    std::string says;                        // what its command prints; empty: `<ns>:<name>`
    bool registers { true };                 // its config() registers the command; a package used by its path does not
    std::vector<std::string> commands;       // empty: the package's name
};

// Its hook writes the commands there are: nothing is downloaded.
void publish(const fs::path& index, const Recipe& r) {
    std::string entries, deps, programs;
    for (const auto& v : r.versions) entries += std::format("['{}'] = {{}}, ", v);
    for (const auto& d : r.deps) deps += std::format("'{}', ", d);
    for (const auto& c : r.commands.empty() ? std::vector{r.name} : r.commands) programs += std::format("'{}', ", c);
    const auto platform = [&] {
        return "{ " + entries + (deps.empty() ? "" : "deps = { " + deps + "}") + " }";
    }();
    const auto says = r.says.empty() ? (r.ns.empty() ? "xim" : r.ns) + ":" + r.name : r.says;
    tk::write_file(index / "pkgs" / r.name.substr(0, 1) / std::format("{}{}.lua", r.ns.empty() ? "" : r.ns + "-", r.name),
                   std::format(R"LUA(
package = {{ spec = '1', name = '{0}', {1} description = '{2}', type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    {7} xpm = {{ linux = {3}, macosx = {3}, windows = {3} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
local commands = {{ {6} }}
function install()
    local bin = path.join(pkginfo.install_dir(), 'bin')
    os.tryrm(pkginfo.install_dir())
    os.mkdir(bin)
    for _, command in ipairs(commands) do
        io.writefile(path.join(bin, command), '#!/bin/sh\necho {2} ' .. pkginfo.version() .. '\n')
        if os.host() ~= 'windows' then os.exec('chmod +x "' .. path.join(bin, command) .. '"') end
    end
    return true
end
function config()
    if not {5} then return true end
    for _, command in ipairs(commands) do
        xvm.add(command, {{ bindir = path.join(pkginfo.install_dir(), 'bin'){4} }})
    end
    return true
end
function uninstall()
    if not {5} then return true end
    for _, command in ipairs(commands) do xvm.remove(command) end
    return true
end
)LUA", r.name, r.ns.empty() ? "" : std::format("namespace = '{}',", r.ns), says, platform,
                               r.flavor.empty() ? "" : std::format(", flavor = '{}'", r.flavor), r.registers, programs,
                               r.registers ? "programs = { " + programs + "}," : ""));
}

struct Fixture {
    tk::Home home;
    fs::path index;    // the default one
    Json     indexes = Json::array();

    fs::path add_index(std::string_view name, std::string_view store = {}) {
        const auto dir = home.root() / "indexes" / name;
        tk::write_file(dir / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        fs::create_directories(dir / "pkgs");
        Json entry{{"name", std::string(name)}, {"url", dir.generic_string()}, {"source", "git"}};
        if (!store.empty()) entry["store"] = std::string(store);
        indexes.push_back(std::move(entry));
        return dir;
    }
    // The home as it is configured now, its indexes fetched.
    void configure() const {
        auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"), nullptr, false);
        if (!config.is_object()) config = Json::object();
        config["mirror"] = "GLOBAL";
        config["xim"] = {{"index-repo", index.generic_string()}};
        config["index_repos"] = indexes;
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        if (fs::exists(home.dir() / "subos")) expect(fatal(eq(home.xlings({"update"}).exit_code, 0)));
    }

    fs::path payload(std::string_view ns, std::string_view name, std::string_view version) const {
        return home.dir() / "data" / "xpkgs" / std::format("{}-x-{}", ns, name) / version;
    }
    fs::path project(std::string_view name, std::string_view declaration = "[dependencies]\n") const {
        const auto dir = home.root() / name;
        tk::write_file(dir / "xlings.toml", std::string(declaration));
        return dir;
    }
    tk::RunResult in(const fs::path& dir, std::vector<std::string> args) const {
        return home.xlings(tk::RunOptions{.argv = std::move(args), .cwd = dir});
    }
    tk::RunResult here(std::vector<std::string> args) const { return in(home.root(), std::move(args)); }

    Json shell() const {
        return Json::parse(tk::read_file(home.dir() / "subos" / "default" / ".xlings.json"), nullptr, false)["workspace"];
    }
    // The registration the shell's scope serves a command from: `3.0.0`, `intel:3.0.0`; empty when none does.
    std::string serves(std::string_view command) const {
        return shell().value(std::string(command), Json::object()).value("active", std::string{});
    }
    std::set<std::string> has(std::string_view command) const {
        std::set<std::string> out;
        for (const auto& v : shell().value(std::string(command), Json::object()).value("installed", Json::array()))
            out.insert(v.get<std::string>());
        return out;
    }
};

std::unique_ptr<Fixture> fixture_(std::string_view name, bool with_default = true) {
    auto f = std::make_unique<Fixture>(Fixture{tk::Home::isolated(name), {}});
    f->index = f->add_index(xlings::Config::DEFAULT_INDEX_REPO_NAME);
    if (with_default) publish(f->index, {.name = "duo", .versions = {"1.0.0"}});
    publish(f->index, {.ns = "intel", .name = "duo", .versions = {"3.0.0"}});
    f->configure();
    fs::create_directories(f->home.dir() / "bin");
    tk::place_entry(f->home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(fatal(eq(f->home.xlings({"self", "init"}).exit_code, 0)));
    return f;
}

void ok_(const tk::RunResult& run) { expect(fatal(eq(run.exit_code, 0))) << run.transcript(); }
bool says_(const tk::RunResult& run, std::string_view text) { return run.transcript().find(text) != std::string::npos; }
using Keys = std::set<std::string>;

}  // namespace

// #816: a package of a namespace beside the one there was made the name of it ambiguous, for every command.
E2E PackageIdentity__ABareNameIsTheDefaultIndexsPackage{"PackageIdentity.ABareNameIsTheDefaultIndexsPackage", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-bare");
    const auto other = f->add_index("other");
    publish(other, {.ns = "other", .name = "uses", .versions = {"1.0.0"}, .deps = {"duo"}});
    f->configure();

    const auto info = f->here({"info", "duo"});
    ok_(info);
    expect(says_(info, "xim:duo") && !says_(info, "intel:duo")) << info.transcript();
    const auto one = f->here({"install", "duo", "-y"});
    ok_(one);
    expect(eq(f->serves("duo"), std::string("1.0.0"))) << one.transcript();
    expect(!says_(one, "intel")) << "it is what the name means: nothing is said\n" << one.transcript();
    // A version it does not have does not make the name another package's.
    const auto three = f->here({"install", "duo@3.0.0", "-y"});
    expect(ne(three.exit_code, 0)) << three.transcript();
    expect(!fs::exists(f->payload("intel", "duo", "3.0.0"))) << three.transcript();

    // In a recipe of another index, and in a declaration.
    ok_(f->here({"install", "other:uses", "-y"}));
    expect(!fs::exists(f->payload("intel", "duo", "3.0.0")));
    const auto project = f->project("project", "[dependencies]\nduo = \">=1\"\n");
    ok_(f->in(project, {"install"}));
    expect(!fs::exists(f->payload("intel", "duo", "3.0.0")));
}};

E2E PackageIdentity__WithoutOneItIsTheOnlyOtherAndSeveralAreNamed{"PackageIdentity.WithoutOneItIsTheOnlyOtherAndSeveralAreNamed", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-other", /*with_default=*/false);
    ok_(f->here({"install", "duo", "-y"}));
    expect(eq(f->serves("duo"), std::string("intel:3.0.0")));

    publish(f->index, {.ns = "acme", .name = "duo", .versions = {"2.0.0"}});
    ok_(f->here({"update"}));
    const auto several = f->here({"info", "duo"});
    expect(ne(several.exit_code, 0)) << several.transcript();
    expect(says_(several, "acme:duo") && says_(several, "intel:duo")) << several.transcript();
}};

E2E PackageIdentity__RemoveAndUpdateReadItAmongWhatIsInstalled{"PackageIdentity.RemoveAndUpdateReadItAmongWhatIsInstalled", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-installed");
    ok_(f->here({"install", "intel:duo", "-y"}));
    publish(f->index, {.ns = "intel", .name = "duo", .versions = {"3.0.0", "3.1.0"}});
    const auto updated = f->here({"update", "duo", "-y"});
    ok_(updated);
    expect(eq(f->serves("duo"), std::string("intel:3.1.0"))) << updated.transcript();
    expect(!fs::exists(f->payload("xim", "duo", "1.0.0"))) << updated.transcript();
    ok_(f->here({"remove", "duo", "-y"}));
    ok_(f->here({"remove", "duo", "-y"}));
    expect(f->has("duo").empty()) << Json(f->has("duo")).dump();

    // With both, it is the default index's.
    ok_(f->here({"install", "duo", "intel:duo", "-y"}));
    expect(f->has("duo") == Keys{"1.0.0", "intel:3.1.0"}) << Json(f->has("duo")).dump();
    const auto removed = f->here({"remove", "duo", "-y"});
    ok_(removed);
    expect(f->has("duo") == Keys{"intel:3.1.0"}) << removed.transcript();

    // Of two others none is the one meant; each is named by the command that removes it.
    publish(f->index, {.ns = "acme", .name = "duo", .versions = {"2.0.0"}});
    ok_(f->here({"install", "acme:duo", "-y"}));
    const auto asked = f->here({"remove", "duo", "-y"});
    expect(eq(asked.exit_code, 2)) << asked.transcript();
    expect(says_(asked, "xlings remove acme:duo") && says_(asked, "xlings remove intel:duo")) << asked.transcript();
    expect(eq(f->has("duo").size(), 2u));
    ok_(f->here({"remove", "acme:duo", "-y"}));
    expect(f->has("duo") == Keys{"intel:3.1.0"}) << Json(f->has("duo")).dump();
}};

// A package whose command has another name, by either name: the one removed is the package's, with its declaration; the
// index's newest version, gone already, is not taken for the one that is here.
E2E PackageIdentity__APackageIsRemovedByItsCommandsNameToo{"PackageIdentity.APackageIsRemovedByItsCommandsNameToo", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-command");
    publish(f->index, {.name = "suite", .versions = {"1.0.0", "2.0.0"}, .commands = {"tool"}});
    ok_(f->here({"install", "suite@1.0.0", "suite@2.0.0", "-y"}));
    // The first one named, which is the one declared: the order of the plan was the standard library's.
    expect(eq(f->serves("tool"), std::string("1.0.0")));
    ok_(f->here({"use", "tool", "2.0.0"}));
    const auto by_command = f->here({"remove", "tool", "-y"});
    ok_(by_command);
    expect(says_(by_command, "xim:suite@2.0.0")) << by_command.transcript();
    expect(f->has("tool") == Keys{"1.0.0"}) << by_command.transcript();
    expect(!fs::exists(f->payload("xim", "suite", "2.0.0")) && fs::exists(f->payload("xim", "suite", "1.0.0"))) << by_command.transcript();
    const auto by_package = f->here({"remove", "suite", "-y"});
    ok_(by_package);
    expect(f->has("tool").empty() && !fs::exists(f->payload("xim", "suite", "1.0.0"))) << by_package.transcript();
    expect(!says_(by_package, "not registered")) << by_package.transcript();
    expect(!f->shell().contains("suite")) << f->shell().dump(1);

    // Its only version: the declaration goes with it, by either name.
    ok_(f->here({"install", "suite", "-y"}));
    ok_(f->here({"remove", "tool", "-y"}));
    expect(!f->shell().contains("suite") && !fs::exists(f->payload("xim", "suite", "2.0.0"))) << f->shell().dump(1);
}};

// A project's own index keeps its payloads in the project, and the shell's package is registered in the home: each of
// the project's is found there and leaves it, with its declaration, and the shell keeps its own, of the same version.
E2E PackageIdentity__AProjectLosesThePackageItRemoves{"PackageIdentity.AProjectLosesThePackageItRemoves", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-project-remove");
    ok_(f->here({"install", "duo", "-y"}));
    const auto own = f->home.root() / "own";
    tk::write_file(own / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    publish(own, {.ns = "acme", .name = "duo", .versions = {"1.0.0"}});
    publish(own, {.ns = "acme", .name = "suite", .versions = {"1.0.0"}, .commands = {"tool", "tool-extra"}});
    publish(own, {.ns = "acme", .name = "plain", .versions = {"1.0.0"}, .registers = false});
    const auto project = f->project("project", std::format(
        "[dependencies]\nduo = \"1.0.0\"\n\"acme:duo\" = \"1.0.0\"\n\"acme:suite\" = \"1.0.0\"\n\"acme:plain\" = \"1.0.0\"\n\n"
        "[[index]]\nname = \"own\"\nurl = \"{}\"\n", own.generic_string()));
    ok_(f->in(project, {"update"}));
    ok_(f->in(project, {"install"}));
    ok_(f->in(project, {"use", "duo", "acme:1.0.0"}));
    const auto state = [&] { return Json::parse(tk::read_file(project / ".xlings" / ".xlings.json"), nullptr, false); };
    const auto keys = [&](std::string_view command) {
        return state()["workspace"].value(std::string(command), Json::object()).value("installed", Json::array()).dump();
    };
    for (const auto& [asked, package] : {std::pair{"duo", "xim:duo@1.0.0"}, std::pair{"duo", "acme:duo@1.0.0"},
                                         std::pair{"tool", "acme:suite@1.0.0"}, std::pair{"acme:plain", "acme:plain@1.0.0"}}) {
        const auto removed = f->in(project, {"remove", asked, "-y"});
        ok_(removed);
        expect(says_(removed, package) && !says_(removed, "not installed") && !says_(removed, "registers no")) << removed.transcript();
    }
    for (const auto* command : {"duo", "tool", "tool-extra"}) expect(eq(keys(command), std::string("[]"))) << command << state().dump(1);
    for (const auto* payload : {"acme-x-duo", "acme-x-suite", "acme-x-plain"})
        expect(!fs::exists(project / ".xlings" / "data" / "xpkgs" / payload)) << payload;
    expect(!tk::read_file(project / "xlings.toml").contains("1.0.0")) << tk::read_file(project / "xlings.toml");
    expect(f->has("duo") == Keys{"1.0.0"} && fs::exists(f->payload("xim", "duo", "1.0.0"))) << f->shell().dump(1);
}};

// The version in use is the package's: `update` said "not installed" of a package whose command has another name, or that
// has none, where no declaration named it.
E2E PackageIdentity__AnUpdateReadsThePackageWhateverItRegisters{"PackageIdentity.AnUpdateReadsThePackageWhateverItRegisters", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-update");
    const auto offer = [&](std::vector<std::string> versions) {
        publish(f->index, {.name = "suite", .versions = versions, .commands = {"tool"}});
        publish(f->index, {.name = "plain", .versions = versions, .registers = false});
        f->configure();
    };
    offer({"1.0.0"});
    ok_(f->here({"install", "suite", "plain", "-y"}));
    offer({"1.0.0", "2.0.0"});
    for (const auto* name : {"suite", "plain"}) {
        const auto declared = f->here({"update", name, "-y"});
        ok_(declared);
        expect(says_(declared, "1.0.0 -> 2.0.0") && says_(declared, std::format("xlings remove {}@1.0.0", name))) << declared.transcript();
    }
    expect(eq(f->serves("tool"), std::string("2.0.0")));

    // Not declared anywhere, and the version that serves is the one a bare removal takes.
    for (const auto* name : {"suite", "plain"})
        for (int version = 0; version < 2; ++version) ok_(f->here({"remove", name, "-y"}));
    expect(f->has("tool").empty() && !fs::exists(f->payload("xim", "plain", "1.0.0")) && !fs::exists(f->payload("xim", "plain", "2.0.0")));
    ok_(f->here({"install", "suite@1.0.0", "plain@1.0.0", "--no-declare", "-y"}));
    for (const auto* name : {"suite", "plain"}) {
        const auto updated = f->here({"update", name, "-y"});
        ok_(updated);
        expect(says_(updated, "1.0.0 -> 2.0.0")) << updated.transcript();
    }
    ok_(f->here({"use", "tool", "1.0.0"}));
    ok_(f->here({"remove", "suite", "-y"}));
    expect(f->has("tool") == Keys{"2.0.0"}) << f->shell().dump(1);
}};

// A package whose recipe no index has any more is still removed, whole (#578): the record says what there is of it. The
// release form ended here by a check of its standard library, before the payload was deleted.
E2E PackageIdentity__APackageNoIndexHasAnyMoreIsRemoved{"PackageIdentity.APackageNoIndexHasAnyMoreIsRemoved", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-withdrawn");
    ok_(f->here({"install", "duo", "-y"}));
    fs::remove(f->index / "pkgs" / "d" / "duo.lua");
    f->configure();
    const auto removed = f->here({"remove", "duo", "-y"});
    ok_(removed);
    expect(f->has("duo").empty() && !fs::exists(f->payload("xim", "duo", "1.0.0"))) << removed.transcript();
    expect(!f->shell().contains("duo")) << f->shell().dump(1);
}};

// The same of a payload an older client installed, with no recipe kept beside it.
E2E PackageIdentity__AnOldPayloadWithoutItsRecipeIsRemoved{"PackageIdentity.AnOldPayloadWithoutItsRecipeIsRemoved", tag{"area:xim"}, clause{"PKG-BARE-NAME"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-old-payload");
    publish(f->index, {.name = "suite", .versions = {"1.0.0"}, .commands = {"tool", "tool-extra"}});
    f->configure();
    ok_(f->here({"install", "duo", "suite", "-y"}));
    for (const auto* name : {"duo", "suite"}) {
        fs::remove_all(f->payload("xim", name, "1.0.0") / ".xpkg");
        fs::remove(f->index / "pkgs" / std::string(name).substr(0, 1) / (std::string(name) + ".lua"));
    }
    f->configure();
    for (const auto* name : {"duo", "suite"}) {
        const auto removed = f->here({"remove", name, "-y"});
        ok_(removed);
        expect(!fs::exists(f->payload("xim", name, "1.0.0"))) << removed.transcript();
    }
    for (const auto* command : {"duo", "tool", "tool-extra"})
        expect(f->has(command).empty() && f->serves(command).empty()) << command << "\n" << f->shell().dump(1);
}};

// What a scope has in use is what it installed, not a command called like the package: a package whose commands have
// other names, and one used by its path, went with a `remove` in another SubOS, and the second with `self clean`.
E2E PackageIdentity__APackageIsInUseWhateverItRegisters{"PackageIdentity.APackageIsInUseWhateverItRegisters", tag{"area:xim"}, clause{"PKG-PAYLOAD-IN-USE"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-in-use");
    publish(f->index, {.name = "suite", .versions = {"1.0.0"}, .commands = {"tool", "tool-extra"}});
    publish(f->index, {.name = "plain", .versions = {"1.0.0"}, .registers = false});
    f->configure();
    ok_(f->here({"subos", "new", "other"}));
    ok_(f->here({"install", "suite", "plain", "-y"}));
    ok_(f->here({"install", "suite", "plain", "--subos", "other", "-y"}));
    for (const auto* name : {"suite", "plain"}) {
        const auto removed = f->here({"remove", name, "-y"});
        ok_(removed);
        expect(fs::exists(f->payload("xim", name, "1.0.0") / "bin") && says_(removed, "other")) << removed.transcript();
    }
    expect(f->has("tool").empty() && f->has("tool-extra").empty()) << f->shell().dump(1);
    const auto other = Json::parse(tk::read_file(f->home.dir() / "subos" / "other" / ".xlings.json"), nullptr, false)["workspace"];
    expect(other.contains("tool") && other.contains("tool-extra")) << other.dump(1);

    // The collection of what nothing uses reads it the same.
    const auto cleaned = f->here({"self", "clean", "-y"});
    ok_(cleaned);
    for (const auto* name : {"suite", "plain"}) {
        expect(fs::exists(f->payload("xim", name, "1.0.0") / "bin")) << cleaned.transcript();
        // By its command's name where it has one.
        const auto removed = f->here({"remove", std::string_view(name) == "suite" ? "tool" : name, "--subos", "other", "-y"});
        ok_(removed);
        expect(!fs::exists(f->payload("xim", name, "1.0.0"))) << removed.transcript();
    }
}};

E2E PackageIdentity__ADeclarationInstallsBothAndLosesTheOneRemoved{"PackageIdentity.ADeclarationInstallsBothAndLosesTheOneRemoved", tag{"area:xvm"}, clause{"PKG-DECLARED-IDENTITY"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-declared");
    const auto project = f->project("project", "[dependencies]\nduo = \"1.0.0\"\n\"intel:duo\" = \">=2\"\n");
    const auto installed = f->in(project, {"install"});
    ok_(installed);
    expect(fs::exists(f->payload("xim", "duo", "1.0.0")) && fs::exists(f->payload("intel", "duo", "3.0.0"))) << installed.transcript();
    const auto lock = [&] { return tk::read_file(project / "xlings.lock"); };
    expect(lock().contains("id = \"xim:duo\"") && lock().contains("id = \"intel:duo\"")) << lock();
    ok_(f->in(project, {"install", "--locked"}));

    ok_(f->in(project, {"remove", "intel:duo", "-y"}));
    const auto declared = tk::read_file(project / "xlings.toml");
    expect(declared.contains("duo = \"1.0.0\"") && !declared.contains("intel:duo")) << declared;
    expect(lock().contains("id = \"xim:duo\"") && !lock().contains("id = \"intel:duo\"")) << lock();
}};

E2E PackageIdentity__ALockedVersionIsItsPackages{"PackageIdentity.ALockedVersionIsItsPackages", tag{"area:xim"}, clause{"PKG-DECLARED-IDENTITY"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-locked");
    // The version the lock keeps for `xim:duo` is one `intel:duo` has too, and older than its newest.
    publish(f->index, {.ns = "intel", .name = "duo", .versions = {"1.0.0", "3.0.0"}});
    publish(f->index, {.ns = "intel", .name = "uses", .versions = {"1.0.0"}, .deps = {"intel:duo@>=1"}});
    const auto project = f->project("project", "[dependencies]\nduo = \"1.0.0\"\n");
    ok_(f->in(project, {"install"}));
    const auto added = f->in(project, {"install", "intel:uses", "-y"});
    ok_(added);
    expect(fs::exists(f->payload("intel", "duo", "3.0.0")) && !fs::exists(f->payload("intel", "duo", "1.0.0"))) << added.transcript();
}};

// The lock keeps what a bare name led to: a package the default index publishes later is not what was declared.
E2E PackageIdentity__ALockKeepsThePackageABareNameLedTo{"PackageIdentity.ALockKeepsThePackageABareNameLedTo", tag{"area:xvm"}, clause{"PKG-DECLARED-IDENTITY"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-lock-bound");
    publish(f->index, {.ns = "farna", .name = "apitab", .versions = {"1.0.0"}});
    const auto project = f->project("project", "[dependencies]\napitab = \"^1\"\n");
    ok_(f->in(project, {"install"}));
    const auto lock = [&] { return tk::read_file(project / "xlings.lock"); };
    expect(lock().contains("id = \"farna:apitab\"") && lock().contains("declared_as = \"apitab\"")) << lock();
    const auto locked = f->in(project, {"install", "--locked"});
    ok_(locked);

    publish(f->index, {.name = "apitab", .versions = {"1.5.0"}});
    ok_(f->here({"update"}));
    const auto before = lock();
    ok_(f->in(project, {"install", "--locked"}));
    ok_(f->in(project, {"install"}));
    expect(eq(lock(), before));
    expect(!fs::exists(f->payload("xim", "apitab", "1.5.0")));
    // Taken out by the package's name or by the declaration's, it is the one entry.
    ok_(f->in(project, {"remove", "farna:apitab", "-y"}));
    expect(!tk::read_file(project / "xlings.toml").contains("apitab"));
    expect(!lock().contains("apitab")) << lock();
}};

E2E PackageIdentity__AFlavorTellsTheCommandsApart{"PackageIdentity.AFlavorTellsTheCommandsApart", tag{"area:xvm"}, clause{"PKG-COMMAND-FLAVOR"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-flavor");
    publish(f->index, {.name = "duo", .versions = {"1.0.0", "3.0.0"}});
    publish(f->index, {.ns = "intel", .name = "duo", .versions = {"3.0.0"}, .flavor = "intel"});
    ok_(f->here({"install", "duo", "intel:duo", "-y"}));
    ok_(f->here({"use", "duo", "3-intel"}));
    expect(eq(f->serves("duo"), std::string("intel:3.0.0-intel")));
    const auto listed = f->here({"use", "duo"});
    expect(says_(listed, "3.0.0-intel") && !says_(listed, "intel:3.0.0-intel")) << listed.transcript();
    ok_(f->here({"use", "duo", "3"}));
    expect(eq(f->serves("duo"), std::string("3.0.0")));

    // The one in use is removed by its package's name, whatever its command's version is called.
    ok_(f->here({"use", "duo", "3-intel"}));
    const auto removed = f->here({"remove", "intel:duo", "-y"});
    ok_(removed);
    expect(f->has("duo") == Keys{"3.0.0"}) << removed.transcript();

    // Two flavors and neither the default line: the request does not choose.
    ok_(f->here({"remove", "duo", "-y"}));
    publish(f->index, {.ns = "acme", .name = "duo", .versions = {"3.0.0"}, .flavor = "acme"});
    ok_(f->here({"install", "intel:duo", "acme:duo", "-y"}));
    const auto several = f->here({"use", "duo", "3"});
    expect(ne(several.exit_code, 0)) << several.transcript();
    expect(says_(several, "3.0.0-acme") && says_(several, "3.0.0-intel")) << several.transcript();
    ok_(f->here({"use", "duo", "3-acme"}));
    expect(eq(f->serves("duo"), std::string("acme:3.0.0-acme")));
}};

E2E PackageIdentity__APackageInstalledBesideDoesNotTakeTheCommand{"PackageIdentity.APackageInstalledBesideDoesNotTakeTheCommand", tag{"area:xvm"}, clause{"PKG-COMMAND-KEPT"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-serves");
    ok_(f->here({"install", "duo", "-y"}));
    const auto beside = f->here({"install", "intel:duo", "-y"});
    ok_(beside);
    expect(eq(f->serves("duo"), std::string("1.0.0"))) << beside.transcript();
    expect(says_(beside, "xlings use duo intel:3.0.0")) << "how to take it\n" << beside.transcript();
    // What is said of each is of that package.
    const auto info = f->here({"info", "intel:duo"});
    expect(says_(info, "1.0.0 (xim:duo)") && !says_(info, "3.0.0 (active)")) << info.transcript();
    const auto rows = f->here({"interface", "list_packages"});
    const auto row = [&](std::string_view package) {
        std::istringstream lines(rows.out);
        for (std::string line; std::getline(lines, line);) {
            const auto event = Json::parse(line, nullptr, false);
            if (!event.is_object() || !event.contains("payload") || !event["payload"].is_object()) continue;
            for (const auto& p : event["payload"].value("packages", Json::array()))
                if (p.is_object() && p.value("package", std::string{}) == package) return p;
        }
        return Json{};
    };
    expect(row("xim:duo").value("active", false) && !row("intel:duo").value("active", true)) << rows.transcript();
    expect(row("xim:duo").value("declared", false) && row("intel:duo").value("declared", false)) << rows.transcript();
    ok_(f->here({"use", "duo", "intel:3.0.0"}));
    expect(eq(f->serves("duo"), std::string("intel:3.0.0")));
    ok_(f->here({"install", "duo", "-y"}));
    expect(eq(f->serves("duo"), std::string("intel:3.0.0"))) << "installed already, it does not take it back";

    // Neither served before: the default index's does, in whatever order they are named or needed.
    ok_(f->here({"remove", "duo", "-y"}));
    ok_(f->here({"remove", "duo", "-y"}));
    publish(f->index, {.name = "both", .versions = {"1.0.0"}, .deps = {"intel:duo", "xim:duo"}});
    ok_(f->here({"install", "both", "-y"}));
    expect(eq(f->serves("duo"), std::string("1.0.0")));

    // A project that declares both serves the default index's, and what `use` chose since.
    const auto project = f->project("project", "[dependencies]\n\"intel:duo\" = \"3.0.0\"\nduo = \"1.0.0\"\n");
    const auto serving = [&] {
        const auto state = Json::parse(tk::read_file(project / ".xlings" / ".xlings.json"), nullptr, false);
        return state["workspace"].value("duo", Json::object()).value("active", std::string{});
    };
    ok_(f->in(project, {"install"}));
    expect(eq(serving(), std::string("1.0.0")));
    ok_(f->in(project, {"use", "duo", "intel:3.0.0"}));
    expect(eq(serving(), std::string("intel:3.0.0")));
    ok_(f->in(project, {"install"}));
    expect(eq(serving(), std::string("intel:3.0.0"))) << "the choice stands";
}};

// The shell's command of a name goes on starting the shell's package when a project takes the same package from an
// index of its own: the record its shim starts from is the shell's, not the project's.
E2E PackageIdentity__AProjectsPackageDoesNotChangeTheShells{"PackageIdentity.AProjectsPackageDoesNotChangeTheShells", tag{"area:xvm"}, clause{"PKG-COMMAND-KEPT"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-project-index");
    ok_(f->here({"install", "xim:duo", "-y"}));
    const auto own = f->home.root() / "own";
    tk::write_file(own / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    publish(own, {.ns = "xim", .name = "duo", .versions = {"1.0.0"}, .says = "project-index"});
    const auto project = f->project("project", std::format("[dependencies]\n\"xim:duo\" = \"1.0.0\"\n\n[[index]]\nname = \"own\"\nurl = \"{}\"\n",
                                                           own.generic_string()));
    ok_(f->in(project, {"update"}));
    ok_(f->in(project, {"install"}));
    const auto record = Json::parse(tk::read_file(f->home.dir() / "subos" / "default" / "shim-records" / "duo.json"), nullptr, false);
    const auto started = fs::path(record.value("file", std::string{})).lexically_relative(f->home.dir() / "data" / "xpkgs").generic_string();
    expect(started.starts_with("xim-x-duo/1.0.0/")) << record.dump(1);
    if (tk::is_windows) return;   // the fixture's program is a shell script
    const auto shim = f->home.dir() / "subos" / "default" / "bin" / "duo";
    const auto in = [&](const fs::path& dir) { return tk::run(tk::RunOptions{.argv = {shim.string()}, .env = f->home.env(), .cwd = dir}); };
    expect(eq(in(f->home.root()).out, std::string("xim:duo 1.0.0\n"))) << in(f->home.root()).transcript();
    expect(eq(in(project).out, std::string("project-index 1.0.0\n"))) << in(project).transcript();
}};

E2E PackageIdentity__OnePackageInTwoIndexesIsSaidWithTheIndexes{"PackageIdentity.OnePackageInTwoIndexesIsSaidWithTheIndexes", tag{"area:xim"}, clause{"PKG-ONE-IDENTITY"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-twice");
    const auto other = f->add_index("other");
    publish(other, {.ns = "xim", .name = "duo", .versions = {"1.0.0"}});
    f->configure();
    const auto said = f->here({"install", "duo", "-y"});
    expect(ne(said.exit_code, 0)) << said.transcript();
    expect(says_(said, "'xim'") && says_(said, "'other'") && says_(said, "xlings config --rm-index-repo other")) << said.transcript();
    expect(!says_(said, "use one of")) << "one command twice is no choice\n" << said.transcript();
}};

// An index with a store of its own (mcpp's, beside the default one): both publish one identity, and each scope's install
// is the one it asked for. Its package registers nothing, and the shell's registration of the other is not its.
E2E PackageIdentity__AnIndexWithItsOwnStoreKeepsItsPayload{"PackageIdentity.AnIndexWithItsOwnStoreKeepsItsPayload", tag{"area:xim"}, clause{"PKG-ONE-IDENTITY"}, cap::xlings_bin, [] {
    const auto f = fixture_("identity-store");
    ok_(f->here({"install", "xim:duo", "-y"}));
    const auto own = f->home.root() / "own";
    tk::write_file(own / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    publish(own, {.ns = "xim", .name = "duo", .versions = {"1.0.0"}, .says = "other-index", .registers = false});
    const auto store = f->home.root() / "store" / "xpkgs";
    const auto project = f->project("project", std::format("[dependencies]\n\"xim:duo\" = \"1.0.0\"\n\n[[index]]\nname = \"own\"\nurl = \"{}\"\nstore = \"{}\"\n",
                                                           own.generic_string(), store.generic_string()));
    ok_(f->in(project, {"update"}));
    const auto installed = f->in(project, {"install"});
    ok_(installed);
    const auto program = fs::path("xim-x-duo") / "1.0.0" / "bin" / "duo";
    expect(tk::read_file(store / program).contains("other-index")) << installed.transcript();
    expect(tk::read_file(f->home.dir() / "data" / "xpkgs" / program).contains("xim:duo"));
}};
