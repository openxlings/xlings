// A regular user's xlings inside a Luban system is a view of the system's
// store (design 2026-10-20 §4): the system's index and packages are read, not
// copied; what the system provides is not installed again; a version the store
// lacks goes into it once, as the administrator, through the one door; and
// with nobody to ask the exact command is given instead.
import luban.testkit;
import std;
import luban.platform;
import luban.subos.door;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

// The system's home, written by root and read by its users: read-only here.
struct ReadOnly {
    fs::path dir;
    explicit ReadOnly(fs::path d) : dir(std::move(d)) { set(false); }
    ~ReadOnly() { set(true); }
    void set(bool writable) {
        fs::permissions(dir, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                        writable ? fs::perm_options::add : fs::perm_options::remove);
    }
};

// What `sudo` does for the test: the system's home writable while the
// command runs, as its owner, with the environment root's xlings would have.
fs::path fake_sudo(const tk::Home& home, const fs::path& system) {
    const auto dir = home.root() / "fake-sudo";
    tk::write_file(dir / "sudo", std::format(R"(#!/bin/sh
[ "$1" = "-n" ] && shift
[ "$1" = "--" ] && shift
echo "sudo $*" >> "{0}/sudo.log"
chmod u+w "{1}"
env -u XLINGS_SYSTEM_LAYER XLINGS_HOME="{1}" "$@"
rc=$?
chmod u-w "{1}"
exit $rc
)", dir.string(), system.string()));
    fs::permissions(dir / "sudo", fs::perms::owner_all);
    return dir;
}

}  // namespace

E2E UserView__AUsersViewReadsTheSystemsStoreAndAsksOnceForWhatItLacks{"UserView.AUsersViewReadsTheSystemsStoreAndAsksOnceForWhatItLacks", tag{"area:subos"}, clause{"LUBAN-USER-VIEW"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Luban systems are Linux").str());
    // A view reads the system's recipes in a worker of its own.
    if (const auto why = tk::probe("bwrap")) skip((std::ostringstream{} << *why).str());
    if (luban::subos::door::is_admin()) skip((std::ostringstream{} << "root writes every home").str());
    auto home = tk::Home::isolated("user-view");
    // The system's home where a real one is visible to a sandboxed recipe
    // worker (a sandbox has its own /tmp): outside /tmp, its index a copy.
    struct Away {
        fs::path dir = fs::path("/var/tmp") / std::format("xtest-user-view-{}", luban::platform::get_pid());
        ~Away() {
            std::error_code ec;
            for (auto& e : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
                fs::permissions(e.path(), fs::perms::owner_all, fs::perm_options::add, ec);
            fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
            fs::remove_all(dir, ec);
        }
    } away;
    const auto system = away.dir / "system";
    fs::create_directories(system);
    fs::copy_file(home.dir() / ".xlings.json", system / ".xlings.json");
    const std::map<std::string, std::string> asSystem{{"XLINGS_HOME", system.string()}};
    auto r = home.xlings({"self", "init"}, asSystem);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    r = home.xlings({"install", "fixture-tool", "-y"}, asSystem);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    {
        // The index as a system carries it: its own tree, not a link.
        const auto index = system / "data/xim-pkgindex";
        const auto source = fs::canonical(index);
        fs::remove(index);
        fs::copy(source, index, fs::copy_options::recursive);
    }
    // A system's home, as a Luban root declares it: shared by its users.
    auto marker = Json::parse(tk::read_file(system / ".xlings-home"));
    marker["mode"] = "root";
    marker["layout"] = "multi";
    marker["root_layout"] = "multi";
    tk::write_file(system / ".xlings-home", marker.dump());
    // The user has nothing of their own yet: the view is made on first write.
    fs::remove_all(home.dir());
    // A policy around the system, as a desktop has (its sound): already in
    // force around everything inside, so a recipe is read without another
    // confinement -- one that needs the home written (design 2026-10-20
    // §4.13 V12: a desktop's search found nothing).
    tk::write_file(system / "config/subos/default/policy.json", R"({"extends":"private","isolation":{"net":"none"}})");

    ReadOnly guard(system);
    auto inSystem = asSystem;
    inSystem["XLINGS_ROOT_INSTANCE"] = "default";

    r = home.xlings({"search", "fixture-tool"}, inSystem);
    expect(ne(r.out.find("xim:fixture-tool"), std::string::npos)) << r.transcript();
    fs::remove_all(home.dir());

    // What the system provides is the user's already: said, not installed.
    r = home.xlings({"install", "fixture-tool"}, inSystem);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(ne(r.transcript().find("fixture-tool 1.0.0 is provided by the system"), std::string::npos)) << r.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/xim-x-fixture-tool"))) << "nothing installed in the view";
    expect(!static_cast<bool>(fs::exists(home.dir() / "data/xim-pkgindex"))) << "the view has no index of its own";
    // Its subos is the system's description with a workspace of its own:
    // `self doctor` reads one with no subos_info as broken.
    {
        const auto mine = Json::parse(tk::read_file(home.dir() / "subos/default/.xlings.json"), nullptr, false);
        const auto theirs = Json::parse(tk::read_file(system / "subos/default/.xlings.json"), nullptr, false);
        expect(fatal(static_cast<bool>(mine.is_object() && mine.contains("subos_info")))) << mine.dump();
        // Its description, not what the system's packages export (the layer below does).
        auto described = theirs["subos_info"];
        if (described.is_object()) described["envs"] = Json::object();
        expect(eq(mine["subos_info"], described));
    }

    // The system's packages are in the user's list, marked.
    r = home.xlings({"list"}, inSystem);
    expect(ne(r.out.find("xim:fixture-tool@1.0.0"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("system"), std::string::npos)) << r.transcript();

    // Its versions are the user's to see and choose (G15).
    r = home.xlings({"use", "fixture-tool"}, inSystem);
    expect(ne(r.transcript().find("1.0.0"), std::string::npos)) << r.transcript();
    expect(ne(r.transcript().find("system"), std::string::npos)) << r.transcript();

    // Not in the store, and nobody to ask: the exact command, nothing done.
    auto agent = inSystem;
    agent["XLINGS_AGENT_MODE"] = "1";
    agent["PATH"] = "/usr/bin:/bin";
    r = home.xlings({"install", "fixture-data", "-y"}, agent);
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(ne(r.transcript().find("sudo xlings install xim:fixture-data@1.0.0"), std::string::npos)) << r.transcript();
    expect(!static_cast<bool>(fs::exists(system / "data/xpkgs/xim-x-fixture-data")));

    // At a terminal (here -y): into the store once, through sudo; the view
    // borrows it and installs nothing itself.
    const auto sudo = fake_sudo(home, system);
    auto asked = inSystem;
    asked["PATH"] = sudo.string() + ":/usr/bin:/bin";
    r = home.xlings({"install", "fixture-data", "-y"}, asked);
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(tk::read_file(sudo / "sudo.log").find("__store-add xim:fixture-data@1.0.0"), std::string::npos))
        << tk::read_file(sudo / "sudo.log");
    expect(static_cast<bool>(fs::exists(system / "data/xpkgs/xim-x-fixture-data/1.0.0"))) << r.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/xim-x-fixture-data/1.0.0"))) << "borrowed, not copied";
    {
        // The user's, not everyone's (part 2 J33): the system registers the
        // version and uses none of it; the view uses it.
        const auto scope = Json::parse(tk::read_file(system / "subos/default/.xlings.json"));
        expect(static_cast<bool>(scope.value("configured", Json::object()).contains("xim:fixture-data@1.0.0"))) << scope.dump();
        bool active = false;
        for (auto it = scope["workspace"].begin(); it != scope["workspace"].end(); ++it)
            if (it.key().starts_with("fixture-data")) active = active || it.value().contains("active");
        expect(!static_cast<bool>(active)) << "not in use for everyone: " << scope.dump();
    }
    {
        // Already the system's: a second install by the user asks nothing more.
        const auto before = tk::read_file(sudo / "sudo.log");
        auto again = home.xlings({"install", "fixture-data", "-y"}, asked);
        expect(eq(again.exit_code, 0)) << again.transcript();
        expect(eq(tk::read_file(sudo / "sudo.log"), before)) << "asked for sudo again";
    }

    // A payload in the store that the system does not register -- another
    // system sharing the store (one home's) took it in: in the store means
    // the system's, so it is added once more, through the same door, and
    // then borrowed (luban-os-ci L2-02: a second system's user could not).
    r = home.xlings({"remove", "fixture-data", "-y"}, inSystem);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    // It registers no command: the user's choice is taken back, and the payload is the system's to keep.
    const auto chosen = Json::parse(tk::read_file(home.dir() / "subos/default/.xlings.json"));
    expect(!chosen.value("configured", Json::object()).contains("xim:fixture-data@1.0.0")) << r.transcript() << chosen.dump(1);
    guard.set(true);
    {
        const auto file = system / "subos/default/.xlings.json";
        auto scope = Json::parse(tk::read_file(file));
        for (auto* part : {&scope["workspace"], &scope["configured"]})
            for (auto it = part->begin(); it != part->end();)
                it = it.key().find("fixture-data") != std::string::npos ? part->erase(it) : std::next(it);
        tk::write_file(file, scope.dump(2));
    }
    guard.set(false);
    expect(fatal(static_cast<bool>(fs::exists(system / "data/xpkgs/xim-x-fixture-data/1.0.0"))));
    r = home.xlings({"install", "fixture-data", "-y"}, asked);
    expect(eq(r.exit_code, 0)) << r.transcript();
    const auto log = tk::read_file(sudo / "sudo.log");
    expect(ne(log.find("__store-add xim:fixture-data@1.0.0", log.find("__store-add xim:fixture-data@1.0.0") + 1), std::string::npos)) << "added again: " << log;
    expect(ne(tk::read_file(system / "subos/default/.xlings.json").find("fixture-data"), std::string::npos))
        << "the system registers it";

    // The system's own is root's to remove, for everyone: said.
    r = home.xlings({"remove", "fixture-tool", "-y"}, inSystem);
    expect(ne(r.transcript().find("sudo xlings remove fixture-tool"), std::string::npos)) << r.transcript();

    // Choosing the system's version is the view's own choice: root removing
    // it keeps the payload while a user has chosen it, and says who (§4.7).
    r = home.xlings({"use", "fixture-tool", "1.0.0"}, inSystem);
    expect(eq(r.exit_code, 0)) << r.transcript();
    // What a user chooses is what runs for them (part 2 J48): their view has
    // the `current` their PATH names (a version of their own gets a shim
    // there; the system's own, chosen, runs from the system's /usr/bin).
    expect(static_cast<bool>(fs::is_symlink(home.dir() / "subos/current"))) << "no subos/current in the view";
    // Root configures it again with another recipe: what the view took over is out of date, reported, and `use` brings
    // it current (docs/specs/derived-state.md §3.2).
    const auto taken = [&] {
        return Json::parse(tk::read_file(home.dir() / ".xlings.json"))["versions"]["fixture-tool"]["versions"].dump();
    };
    r = home.xlings({"self", "doctor"}, inSystem);
    expect(eq(r.transcript().find("registered it again"), std::string::npos)) << r.transcript();
    const auto as_first = taken();
    guard.set(true);
    {
        const auto recipe = system / "data/xim-pkgindex/pkgs/f/fixture-tool.lua";
        auto text = tk::read_file(recipe);
        const auto at = text.find("xvm.add(");
        expect(fatal(ne(at, std::string::npos))) << text;
        text.insert(at, "xvm.add(\"fixture-tool-more\", { alias = \"fixture-tool\" })\n    ");
        tk::write_file(recipe, text);
        r = home.xlings({"install", "fixture-tool", "--reconfig", "-y"}, asSystem);
        expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    }
    guard.set(false);
    r = home.xlings({"self", "doctor"}, inSystem);
    expect(ne(r.transcript().find("registered it again"), std::string::npos)) << r.transcript();
    r = home.xlings({"use", "fixture-tool", "1.0.0"}, inSystem);
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(taken(), as_first)) << taken();
    r = home.xlings({"self", "doctor"}, inSystem);
    expect(eq(r.transcript().find("registered it again"), std::string::npos)) << r.transcript();
    const auto passwd = home.root() / "passwd";
    tk::write_file(passwd, std::format("root:x:0:0::/root:/bin/sh\nalice:x:1000:1000::{}:/bin/sh\n", home.root().string()));
    guard.set(true);
    r = home.xlings({"remove", "fixture-tool", "-y"}, {{"XLINGS_HOME", system.string()}, {"XLINGS_ETC_PASSWD", passwd.string()}});
    guard.set(false);
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.transcript().find("alice"), std::string::npos)) << r.transcript();
    expect(static_cast<bool>(fs::exists(system / "data/xpkgs/xim-x-fixture-tool/1.0.0/bin"))) << "a user's choice keeps it";

    // Removing in the view takes back the choice only: the store keeps it.
    r = home.xlings({"remove", "fixture-tool", "-y"}, inSystem);
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(static_cast<bool>(fs::exists(system / "data/xpkgs/xim-x-fixture-tool/1.0.0/bin"))) << "the store is root's";
}};
