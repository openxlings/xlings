// xdesk.apps (Luban OS desktop part 2 §2.4): the applications a desktop
// offers, from freedesktop's desktop entries -- found, searched, started.
import xlings.test.support;
import std;
import xdesk.apps;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;

namespace apps = xdesk::apps;
namespace fs = std::filesystem;

Suite XdeskApps__ADesktopEntryIsReadInTheUsersLanguage{"XdeskApps.ADesktopEntryIsReadInTheUsersLanguage", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-APPS"}, [] {
    const auto a = apps::parse("[Desktop Entry]\nType=Application\nName=Files\nName[zh]=文件\nName[zh_CN]=文件管理\n"
                               "Comment=Browse\nComment[zh_CN]=浏览文件\nExec=nautilus %U\nKeywords=folder;explorer;\n"
                               "Terminal=false\n[Desktop Action new]\nExec=nope\n",
                               "org.gnome.Nautilus", "zh_CN.UTF-8");
    expect(fatal(static_cast<bool>(a)));
    expect(eq(a->name, "文件管理"));          // the full locale over the language
    expect(eq(a->comment, "浏览文件"));
    expect(eq(a->exec, "nautilus %U"));      // the entry's, not an action's
    expect(eq(apps::parse("[Desktop Entry]\nName=Files\nName[zh]=文件\nExec=x\n", "f", "zh_TW")->name, "文件"));
    expect(eq(apps::parse("[Desktop Entry]\nName=Files\nName[zh]=文件\nExec=x\n", "f", "")->name, "Files"));
    // What is not shown.
    expect(!static_cast<bool>(apps::parse("[Desktop Entry]\nName=x\nExec=x\nNoDisplay=true\n", "x")));
    expect(!static_cast<bool>(apps::parse("[Desktop Entry]\nName=x\nExec=x\nHidden=true\n", "x")));
    expect(!static_cast<bool>(apps::parse("[Desktop Entry]\nName=x\nType=Link\nURL=y\n", "x")));
    expect(!static_cast<bool>(apps::parse("[Desktop Entry]\nName=x\n", "x")));
}};

Suite XdeskApps__ExecBecomesArgvWithoutFieldCodes{"XdeskApps.ExecBecomesArgvWithoutFieldCodes", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-APPS"}, [] {
    expect(eq(apps::argv("foot"), (std::vector<std::string>{"foot"})));
    expect(eq(apps::argv("nvim %F"), (std::vector<std::string>{"nvim"})));
    expect(eq(apps::argv("app --file=%f --x"), (std::vector<std::string>{"app", "--file=", "--x"})));
    expect(eq(apps::argv(R"(sh -c "echo \"hi there\"; exit")"), (std::vector<std::string>{"sh", "-c", "echo \"hi there\"; exit"})));
    expect(eq(apps::argv("printf 100%%"), (std::vector<std::string>{"printf", "100%"})));
    expect(static_cast<bool>(apps::argv("").empty()));
}};

Suite XdeskApps__TheMoreSpecificDirectoryWinsAndSearchRanksTheName{"XdeskApps.TheMoreSpecificDirectoryWinsAndSearchRanksTheName", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-APPS"}, [] {
    const auto root = fs::temp_directory_path() / std::format("xdesk-apps-{}", std::random_device{}());
    const auto user = root / "user" / "applications", sys = root / "sys" / "applications";
    fs::create_directories(user);
    fs::create_directories(sys / "kde");
    std::ofstream(sys / "foot.desktop") << "[Desktop Entry]\nName=Foot\nGenericName=Terminal\nExec=foot\n";
    std::ofstream(sys / "nvim.desktop") << "[Desktop Entry]\nName=Neovim\nKeywords=editor;text;\nExec=nvim %F\nTerminal=true\n";
    std::ofstream(sys / "htop.desktop") << "[Desktop Entry]\nName=Htop\nComment=Process viewer\nExec=htop\n";
    std::ofstream(sys / "kde" / "konsole.desktop") << "[Desktop Entry]\nName=Konsole\nGenericName=Terminal Emulator\nExec=konsole\n";
    // The user's own hides the system's htop.
    std::ofstream(user / "htop.desktop") << "[Desktop Entry]\nName=Htop\nExec=htop\nNoDisplay=true\n";
    const auto found = apps::scan({user, sys});
    std::vector<std::string> ids;
    for (const auto& a : found) ids.push_back(a.id);
    expect(eq(ids, (std::vector<std::string>{"foot", "kde-konsole", "nvim"})));   // by name; htop hidden
    auto names = [](const std::vector<const apps::App*>& v) {
        std::vector<std::string> out;
        for (const auto* a : v) out.push_back(a->name);
        return out;
    };
    expect(eq(names(apps::search(found, "term")), (std::vector<std::string>{"Foot", "Konsole"})));   // generic names
    // A name's prefix, then anywhere in a name, then a generic name.
    expect(eq(names(apps::search(found, "N")), (std::vector<std::string>{"Neovim", "Konsole", "Foot"})));
    expect(eq(names(apps::search(found, "editor")), (std::vector<std::string>{"Neovim"})));          // keywords
    expect(eq(apps::search(found, "").size(), 3u));
    expect(static_cast<bool>(apps::search(found, "zzz").empty()));
    // Where they are looked for.
    const auto d = apps::dirs({{"HOME", "/home/u"}, {"XDG_DATA_DIRS", "/a:/b"}});
    expect(eq(d, (std::vector<fs::path>{"/home/u/.local/share/applications", "/a/applications", "/b/applications"})));
    std::error_code ec;
    fs::remove_all(root, ec);
}};

// An entry reached through a link has the id of its name where it is, not of
// where the link points (E9: the launcher said `xlings-data-xpkgs-...-foot`).
Suite XdeskApps__AnEntryThroughALinkKeepsItsOwnId{"XdeskApps.AnEntryThroughALinkKeepsItsOwnId", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-APPS"}, [] {
    const auto root = fs::temp_directory_path() / std::format("xdesk-link-{}", std::random_device{}());
    const auto store = root / "store" / "foot" / "share" / "applications", sys = root / "sys" / "applications";
    fs::create_directories(store);
    fs::create_directories(sys);
    std::ofstream(store / "foot.desktop") << "[Desktop Entry]\nName=Foot\nExec=foot\n";
    fs::create_symlink(store / "foot.desktop", sys / "foot.desktop");
    const auto found = apps::scan({sys});
    expect(fatal(eq(found.size(), 1u)));
    expect(eq(found[0].id, "foot"));
    std::error_code ec;
    fs::remove_all(root, ec);
}};

// The default terminal (design 2026-10-18 §6.3, E21): from xdg-terminals.list,
// else the first entry; a Terminal=true application runs in it titled and
// identified as itself, as the terminal's X-TerminalArg* keys say.
Suite XdeskApps__AnApplicationRunsInTheDefaultTerminalUnderItsOwnName{"XdeskApps.AnApplicationRunsInTheDefaultTerminalUnderItsOwnName", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-APPS"}, [] {
    // XDG directory lists are ':'-separated: a Linux desktop's (a Windows
    // path has a ':' of its own).
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "XDG lists of Windows paths").str());
    const auto root = fs::temp_directory_path() / std::format("xdesk-term-{}", std::random_device{}());
    const auto data = root / "share", config = root / "config";
    fs::create_directories(data / "xdg-terminals");
    fs::create_directories(config);
    std::ofstream(data / "xdg-terminals" / "foot.desktop")
        << "[Desktop Entry]\nName=Terminal\nExec=foot\nX-TerminalArgExec=\nX-TerminalArgTitle=--title=\nX-TerminalArgAppId=--app-id=\n";
    std::ofstream(data / "xdg-terminals" / "xterm.desktop") << "[Desktop Entry]\nName=XTerm\nExec=xterm\n";
    const std::map<std::string, std::string> env{{"HOME", (root / "home").string()}, {"XDG_DATA_DIRS", data.string()},
                                                 {"XDG_CONFIG_DIRS", config.string()}};
    // No list: the first entry (by name).
    auto t = apps::default_terminal(env);
    expect(fatal(static_cast<bool>(t)));
    expect(eq(apps::in_terminal(*t, {"nvim", "a b"}, "Neovim", "nvim"), (std::vector<std::string>{"foot", "--title=Neovim", "--app-id=nvim", "nvim", "a b"})));
    expect(eq(apps::in_terminal(*t, {}), (std::vector<std::string>{"foot"})));
    // A list names another; one that declares nothing takes -e and no title.
    std::ofstream(config / "xdg-terminals.list") << "# mine\nmissing.desktop\nxterm.desktop\n";
    t = apps::default_terminal(env);
    expect(fatal(static_cast<bool>(t)));
    expect(eq(apps::in_terminal(*t, {"htop"}, "Htop", "htop"), (std::vector<std::string>{"xterm", "-e", "htop"})));
    // A configured terminal takes the title and the id as its entry says
    // (found by program name), its own arguments kept; an unknown one only
    // takes the command (F19: `terminal = foot` gave nvim no title).
    expect(eq(apps::in_terminal(apps::configured_terminal(env, {"foot", "--config=/etc/foot.ini"}), {"nvim"}, "Neovim", "nvim"), (std::vector<std::string>{"foot", "--config=/etc/foot.ini", "--title=Neovim", "--app-id=nvim", "nvim"})));
    expect(eq(apps::in_terminal(apps::configured_terminal(env, {"/usr/bin/xterm"}), {"htop"}, "Htop", "htop"), (std::vector<std::string>{"/usr/bin/xterm", "-e", "htop"})));
    expect(eq(apps::in_terminal(apps::configured_terminal(env, {"kitty"}), {"htop"}, "Htop", "htop"), (std::vector<std::string>{"kitty", "htop"})));
    // None declared: none.
    expect(!static_cast<bool>(apps::default_terminal({{"HOME", "/nonexistent"}, {"XDG_DATA_DIRS", (root / "none").string()},
                                         {"XDG_CONFIG_DIRS", (root / "none").string()}})));
    std::error_code ec;
    fs::remove_all(root, ec);
}};

// The switcher's icons (design 2026-10-20 §10.1): Icon= found as the icon
// theme specification finds a PNG -- the size asked for or the next larger,
// hicolor before the others, pixmaps last; an SVG-only icon is none.
Suite XdeskApps__AnIconIsThePngNearestTheSizeInTheThemes{"XdeskApps.AnIconIsThePngNearestTheSizeInTheThemes", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-SWITCHERS"}, clause{"XDESK-ICONS"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("xdesk-icons");
    const auto share = home.root() / "share";
    for (const auto& f : {"icons/hicolor/32x32/apps/foot.png", "icons/hicolor/64x64/apps/foot.png", "icons/hicolor/256x256/apps/foot.png",
                          "icons/breeze/48x48/apps/foot.png", "icons/hicolor/scalable/apps/vector.svg", "pixmaps/old.png"})
        tk::write_file(share / f, "png");
    const std::map<std::string, std::string> env{{"XDG_DATA_HOME", (home.root() / "nothing").string()}, {"XDG_DATA_DIRS", share.string()}};
    expect(eq(apps::icon_file(env, "foot", 48), share / "icons/hicolor/64x64/apps/foot.png")) << "the next larger, in hicolor";
    expect(eq(apps::icon_file(env, "foot", 512), share / "icons/hicolor/256x256/apps/foot.png")) << "the largest there is";
    expect(eq(apps::icon_file(env, "old", 48), share / "pixmaps/old.png"));
    // Scalable: drawn at the size shown (design 2026-10-24 §9.5); a PNG of
    // the theme first, the SVG before the pixmaps.
    expect(eq(apps::icon_file(env, "vector", 48), share / "icons/hicolor/scalable/apps/vector.svg")) << "an SVG when there is no PNG";
    tk::write_file(share / "pixmaps/vector.png", "png");
    expect(eq(apps::icon_file(env, "vector", 48), share / "icons/hicolor/scalable/apps/vector.svg")) << "the theme's SVG before the pixmaps";
    expect(eq(apps::icon_file(env, (share / "icons/hicolor/scalable/apps/vector.svg").string(), 48), share / "icons/hicolor/scalable/apps/vector.svg"));
    expect(eq(apps::icon_file(env, (share / "pixmaps/old.png").string(), 48), share / "pixmaps/old.png")) << "a path as it is";
    expect(!static_cast<bool>(apps::icon_file(env, "", 48)));
}};
