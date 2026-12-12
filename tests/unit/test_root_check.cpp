// A Luban system's self-check (design 2026-10-16 L §11): what it asks of a
// root, which failures make it not usable, and the command that runs it.
import xlings.test.support;
import std;
import xlings.platform;
import xlings.subos.root_check;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace rc = xlings::subos::root_check;

namespace {
void exe(const fs::path& p) {
    tk::write_file(p, "#!/bin/sh\n");
    fs::permissions(p, fs::perms::owner_all, fs::perm_options::add);
}
const rc::Item* item(const rc::Report& r, std::string_view id) {
    const auto it = std::ranges::find(r.items, std::string(id), &rc::Item::id);
    return it == r.items.end() ? nullptr : &*it;
}
// A root as a distribution lays one out, its /usr a directory.
fs::path a_root(const fs::path& dir) {
    exe(dir / "usr/bin/sh");
    exe(dir / "usr/bin/fish");
    fs::create_directory_symlink("usr/bin", dir / "bin");
    tk::write_file(dir / "etc/passwd", "root:x:0:0:root:/root:/usr/bin/fish\n");
    tk::write_file(dir / "etc/hostname", "box\n");
    tk::write_file(dir / "usr/share/terminfo/x/xterm-256color", "entry");
    return dir;
}
}  // namespace

UTest RootCheck__AUsableRootPassesTheFastCheck{"RootCheck.AUsableRootPassesTheFastCheck", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "Luban roots are Linux").str());
    auto home = tk::Home::isolated("root-check");
    const auto root = a_root(home.root() / "tree");
    const auto r = rc::check(root, rc::Depth::Fast, {.term = "xterm-256color", .run = false});
    expect(static_cast<bool>(r.ok()));
    for (const auto* id : {"usr", "passwd", "shell", "hostname", "terminfo"}) {
        expect(fatal(ne(item(r, id), nullptr))) << id;
        expect(static_cast<bool>(item(r, id)->ok)) << id << ": " << item(r, id)->detail;
    }
    expect(eq(item(r, "loader"), nullptr)) << "the closure is a full check's";
    const auto kitty = rc::check(root, rc::Depth::Fast, {.term = "xterm-kitty", .run = false});
    expect(static_cast<bool>(kitty.ok())) << "a terminal it does not describe is not a reason to refuse it";
    expect(!static_cast<bool>(item(kitty, "terminfo")->ok));
}};

UTest RootCheck__NoUsrOrNoRootUserIsNotUsable{"RootCheck.NoUsrOrNoRootUserIsNotUsable", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "Luban roots are Linux").str());
    auto home = tk::Home::isolated("root-check-bad");
    const auto root = a_root(home.root() / "tree");
    tk::write_file(root / "etc/passwd", "nobody:x:65534:65534::/:/bin/false\n");
    auto r = rc::check(root, rc::Depth::Fast, {.run = false});
    expect(!static_cast<bool>(r.ok()));
    expect(static_cast<bool>(item(r, "passwd")->critical));
    expect(!static_cast<bool>(item(r, "passwd")->ok));
    fs::remove_all(root / "usr/bin");
    r = rc::check(root, rc::Depth::Fast, {.run = false});
    expect(!static_cast<bool>(item(r, "usr")->ok));
    const auto json = rc::to_json(r);
    expect(!static_cast<bool>(json["ok"].get<bool>()));
    expect(ge(json["failed"].get<int>(), 2));
}};

UTest RootCheck__ADesktopListsApplicationsAndHasCursors{"RootCheck.ADesktopListsApplicationsAndHasCursors", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "Luban roots are Linux").str());
    auto home = tk::Home::isolated("root-check-desktop");
    const auto root = a_root(home.root() / "tree");
    tk::write_file(root / "usr/share/wayland-sessions/labwc.desktop", "[Desktop Entry]");
    auto r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(static_cast<bool>(r.ok())) << "what a desktop lacks is said, not a refusal";
    expect(!static_cast<bool>(item(r, "applications")->ok));
    expect(!static_cast<bool>(item(r, "cursors")->ok));
    tk::write_file(root / "usr/share/applications/foot.desktop", "[Desktop Entry]");
    tk::write_file(root / "usr/share/icons/Adwaita/cursors/left_ptr", "xcursor");
    r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(static_cast<bool>(item(r, "applications")->ok));
    expect(static_cast<bool>(item(r, "cursors")->ok));
}};

// A package's checks (design 2026-10-21 §6.1): `launcher` -- its desktop
// entry where launchers look, and shown; `gui` and `sound` are a desktop
// session's -- from outside a system nothing is run, and only what a file
// says (a launcher's entry) is checked.
UTest RootCheck__APackagesLauncherCheckLooksWhereLaunchersLook{"RootCheck.APackagesLauncherCheckLooksWhereLaunchersLook", tag{"area:luban"}, clause{"LUBAN-PACKAGE-CHECKS"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "Luban roots are Linux").str());
    auto home = tk::Home::isolated("root-check-package");
    const auto root = a_root(home.root() / "tree");
    tk::write_file(root / rc::kDeclaredDir / "falkon.json", R"({"checks": [
        {"id": "falkon-listed", "what": "the launcher lists it", "launcher": "org.kde.falkon"},
        {"id": "falkon-window", "what": "it opens a page", "gui": "falkon file:///x.html", "timeout": 30},
        {"id": "falkon-sound", "what": "it is heard", "sound": "falkon --play x.ogg"}]})");
    auto r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(fatal(ne(item(r, "falkon-listed"), nullptr)));
    expect(!static_cast<bool>(item(r, "falkon-listed")->ok));
    expect(ne(item(r, "falkon-listed")->detail.find("org.kde.falkon.desktop"), std::string::npos)) << item(r, "falkon-listed")->detail;
    // From outside the system nothing is run: the session's checks are not listed here.
    for (const auto* id : {"falkon-window", "falkon-sound"}) expect(eq(item(r, id), nullptr)) << id;
    tk::write_file(root / "usr/share/applications/org.kde.falkon.desktop", "[Desktop Entry]\nName=Falkon\n");
    r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(static_cast<bool>(item(r, "falkon-listed")->ok)) << item(r, "falkon-listed")->detail;
    tk::write_file(root / "usr/share/applications/org.kde.falkon.desktop", "[Desktop Entry]\nNoDisplay=true\n");
    r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(!static_cast<bool>(item(r, "falkon-listed")->ok)) << "hidden: not listed";
}};

UTest RootCheck__TheCommandAnswersOnlyInsideASystem{"RootCheck.TheCommandAnswersOnlyInsideASystem", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Luban systems are Linux").str());
    if (fs::exists("/etc/xlings/usr")) skip((std::ostringstream{} << "this host is a Luban system").str());
    auto home = tk::Home::isolated("root-check-cmd");
    const auto outside = home.xlings({"subos", "__check", "--json"});
    expect(eq(outside.exit_code, 2)) << outside.transcript();
    expect(ne(outside.transcript().find("not a Luban system"), std::string::npos)) << outside.transcript();
    const auto inside = home.xlings({"subos", "__check", "--json", "--fast"}, {{"XLINGS_ROOT_INSTANCE", "box"}});
    const auto lines = inside.json_lines();
    expect(fatal(!static_cast<bool>(lines.empty()))) << inside.transcript();
    const auto& json = lines.back();
    expect(fatal(static_cast<bool>(json.contains("items")))) << inside.transcript();
    expect(eq(inside.exit_code, json["ok"].get<bool>() ? 0 : 1));
}};

UTest RootCheck__AProgramThatAnsweredStarted{"RootCheck.AProgramThatAnsweredStarted", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, [] {
    expect(static_cast<bool>(rc::started(0, false, "bash 5.2")));
    expect(static_cast<bool>(rc::started(1, false, "unknown option --version"))) << "no --version is not a failure to start";
    expect(static_cast<bool>(rc::started(127, false, "lsattr: applet not found"))) << "BusyBox ran: an applet it was not built with";
    expect(!static_cast<bool>(rc::started(127, false, "sh: foo: not found")));
    expect(!static_cast<bool>(rc::started(1, false, "foo: error while loading shared libraries: libx.so.1")));
    expect(!static_cast<bool>(rc::started(139, false, "")));
    expect(static_cast<bool>(rc::started(255, false, "error: Running xmake as root is extremely dangerous")))
        << "a program's own -1 is not a signal: it ran";
    expect(static_cast<bool>(rc::started(-1, true, ""))) << "still running when the limit came: it started";
}};

UTest RootCheck__AProgramIsCheckedByItsPackagesChecksOrWithoutADisplay{"RootCheck.AProgramIsCheckedByItsPackagesChecksOrWithoutADisplay", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, clause{"LUBAN-PACKAGE-CHECKS"}, [] {
    // A desktop's check said "falkon starts -- exit 134" though Falkon runs
    // (part 2 J42): it declares checks of its own, and Qt without a display aborts.
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "Luban roots are Linux").str());
    auto home = tk::Home::isolated("root-check-starts");
    const auto root = a_root(home.root() / "tree");
    const auto program = [&](std::string_view package, std::string_view body) {
        const auto payload = home.root() / "xpkgs" / std::format("luban-x-{}", package) / "1.0" / "bin" / package;
        tk::write_file(payload, std::format("#!/bin/sh\n{}\n", body));
        fs::permissions(payload, fs::perms::owner_all, fs::perm_options::add);
        fs::create_symlink(payload, root / "usr/bin" / package);
    };
    // Aborts as Qt does without a platform it can open.
    const std::string qt = R"([ "$QT_QPA_PLATFORM" = offscreen ] && { echo "1.0"; exit 0; }
echo "error while loading shared libraries: could not load the Qt platform plugin" >&2; exit 134)";
    program("falkon", qt);
    program("viewer", qt);
    tk::write_file(root / rc::kDeclaredDir / "falkon.json",
                   R"({"checks": [{"id": "falkon-listed", "launcher": "org.kde.falkon"}]})");
    const rc::Report r{.items = rc::programs_start(root, {.run = true})};
    expect(eq(item(r, "starts:falkon"), nullptr)) << "checked by its own checks";
    expect(fatal(ne(item(r, "starts:viewer"), nullptr)));
    expect(static_cast<bool>(item(r, "starts:viewer")->ok)) << item(r, "starts:viewer")->detail;
}};

// The loader at the standard path is the one /xlings/abi binds (#724 §4.3):
// said as an item, which a root whose two differ fails.
UTest RootCheck__TheStandardLoaderIsTheRuntimes{"RootCheck.TheStandardLoaderIsTheRuntimes", tag{"area:luban"}, clause{"ROOT-STD-LOADER-RUNTIME"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "Luban roots are Linux").str());
    auto home = tk::Home::isolated("root-check-runtime");
    const auto root = a_root(home.root() / "tree");
    const auto payload = home.root() / "glibc/lib64";
    tk::write_file(payload / "ld-linux-x86-64.so.2", "the runtime's loader");
    tk::write_file(home.root() / "other/ld-linux-x86-64.so.2", "another glibc's loader");
    fs::create_directories(root / "usr/lib/xlings-abi/linux-x86_64-glibc");
    fs::create_symlink(payload / "ld-linux-x86-64.so.2", root / "usr/lib/xlings-abi/linux-x86_64-glibc/ld-linux-x86-64.so.2");
    fs::create_directory_symlink("lib", root / "usr/lib64");
    fs::create_symlink(payload / "ld-linux-x86-64.so.2", root / "usr/lib/ld-linux-x86-64.so.2");
    auto r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(fatal(ne(item(r, "runtime"), nullptr)));
    expect(static_cast<bool>(item(r, "runtime")->ok)) << item(r, "runtime")->detail;
    fs::remove(root / "usr/lib/ld-linux-x86-64.so.2");
    fs::create_symlink(home.root() / "other/ld-linux-x86-64.so.2", root / "usr/lib/ld-linux-x86-64.so.2");
    r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(fatal(ne(item(r, "runtime"), nullptr)));
    expect(!static_cast<bool>(item(r, "runtime")->ok));
    expect(ne(item(r, "runtime")->detail.find("not the loader"), std::string::npos)) << item(r, "runtime")->detail;
    // A root without a glibc runtime has nothing to say.
    fs::remove_all(root / "usr/lib/xlings-abi");
    r = rc::check(root, rc::Depth::Full, {.run = false});
    expect(eq(item(r, "runtime"), nullptr));
}};
