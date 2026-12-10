// Who a Luban system is and who logs in (part 3 §6, §7): its users from its
// passwd, its host name, the prompt's mark, the welcome's shape.
import xlings.test.support;
import std;
import xlings.subos.root_etc;
import luban.service;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace etc = xlings::subos::root_etc;

Suite LubanIdentity__AUserIsMadeInTheSystemsOwnEtc{"LubanIdentity.AUserIsMadeInTheSystemsOwnEtc", tag{"luban"}, tag{"area:luban"}, clause{"USER-LOGIN"}, clause{"USER-PASSWORD"}, [] {
    auto home = tk::Home::isolated("luban-user");
    const auto tree = home.dir() / "tree";
    tk::write_file(tree / "etc/passwd", "root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:Nobody:/:/bin/false\n");
    tk::write_file(tree / "etc/group", "root:x:0:\nwheel:x:10:\n");
    expect(!static_cast<bool>(etc::valid_user_name("Alice")));
    expect(!static_cast<bool>(etc::valid_user_name("1x")));
    expect(static_cast<bool>(etc::valid_user_name("lubanoser")));
    const auto hash = std::string("$6$salt$abc");
    auto made = etc::add_user(tree, "alice", "/bin/sh", hash, 4242);
    expect(fatal(static_cast<bool>(made))) << made.error();
    expect(eq(made->uid, 4242u)) << "the host user's uid when free";
    expect(eq(made->home, "/home/alice"));
    expect(static_cast<bool>(fs::is_directory(tree / "home/alice")));
    expect(ne(tk::read_file(tree / "etc/group").find("wheel:x:10:alice"), std::string::npos));
    const auto shadow = tk::read_file(tree / "etc/shadow");
    expect(ne(shadow.find("alice:" + hash + ":"), std::string::npos)) << shadow;
    expect(ne(shadow.find("root:!:"), std::string::npos)) << "root stays locked: its way in is --user root";
    expect(!static_cast<bool>(etc::add_user(tree, "alice", "/bin/sh", ""))) << "a second alice";
    auto second = etc::add_user(tree, "bob", "/bin/sh", "");
    expect(fatal(static_cast<bool>(second)));
    expect(eq(second->uid, 1000u));
    // Who luban enter logs in as.
    expect(eq(etc::login_user(tree / "etc"), "root"));
    expect(fatal(static_cast<bool>(etc::set_login_user(tree / "etc", "alice"))));
    expect(eq(etc::login_user(tree / "etc"), "alice"));
    expect(!static_cast<bool>(etc::set_login_user(tree / "etc", "nobody-here")));
    // A desktop's system is never root's: what it is built on decides.
    luban::service::NewPreview desktop{.lineage = {.layers = {{"subos:luban-desktop@2026.10.13.1", "xim", {}}}}};
    expect(static_cast<bool>(luban::service::needs_user(desktop)));
    luban::service::NewPreview on_desktop{.lineage = {.layers = {{"awesome:myos@1", "awesome", {}}, {"luban:desktop@2026.10.19.1", "xim", {}}}}};
    expect(static_cast<bool>(luban::service::needs_user(on_desktop)));
    luban::service::NewPreview core{.lineage = {.layers = {{"luban:core@2026.10.19.1", "xim", {}}}}};
    expect(!static_cast<bool>(luban::service::needs_user(core)));
    // Any desktop is a desktop (design 2026-10-20 G33): core with --desktop lxqt, or a desktop package given.
    luban::service::NewOptions with_lxqt{.settings = {{"desktop", "lxqt"}}};
    expect(static_cast<bool>(luban::service::needs_user(core, &with_lxqt)));
    luban::service::NewOptions console{.settings = {{"desktop", "none"}}};
    expect(!static_cast<bool>(luban::service::needs_user(core, &console)));
}};

Suite LubanIdentity__ASystemIsNamedByItsNameAndMarkedInThePrompt{"LubanIdentity.ASystemIsNamedByItsNameAndMarkedInThePrompt", tag{"luban"}, tag{"area:luban"}, clause{"ID-HOSTNAME"}, clause{"ID-PROMPT"}, clause{"LUBAN-PROMPT-MARK"}, [] {
    auto home = tk::Home::isolated("luban-name");
    const auto e = home.dir() / "etc";
    expect(eq(etc::hostname(e, "box"), "box")) << "no /etc/hostname";
    tk::write_file(e / "hostname", "luban\n");
    expect(eq(etc::hostname(e, "box"), "box")) << "the edition's placeholder is no name";
    tk::write_file(e / "hostname", "workbench\n");
    expect(eq(etc::hostname(e, "box"), "workbench")) << "the system's own choice";

    expect(eq(etc::prompt("sandbox", "all", "dumb", false), "[luban] \\u@\\h:\\w\\$ "));
    expect(eq(etc::prompt("machine", "none", "", false), "<luban:temp> \\u@\\h:\\w\\$ "));
    expect(eq(etc::prompt("sandbox", "home", "xterm-256color", true), "[luban:home] \\u@\\h:\\w\\$ ")) << "NO_COLOR";
    const auto painted = etc::prompt("machine", "all", "xterm-256color", false);
    expect(ne(painted.find("\\[\\033[35m\\]<luban>\\[\\033[0m\\]"), std::string::npos)) << painted;

    auto first = etc::ensure_prompt_script(e);
    expect(fatal(static_cast<bool>(first)));
    expect(eq(*first, (std::vector<std::string>{"profile.d/luban.sh", "fish/conf.d/luban.fish", "profile.d/luban-network.sh",
                                                "fish/conf.d/luban-network.fish"})));
    // The host's proxy for this boot, in every login shell (design 2026-10-19 §27.3).
    expect(ne(tk::read_file(e / "profile.d/luban-network.sh").find("/run/luban/network.env"), std::string::npos));
    expect(ne(tk::read_file(e / "fish/conf.d/luban-network.fish").find("set -gx"), std::string::npos));
    const auto fish = tk::read_file(e / "fish/conf.d/luban.fish");
    expect(ne(fish.find("function fish_prompt"), std::string::npos)) << "fish reads no PS1 (F26)";
    expect(ne(fish.find("<luban$keep>"), std::string::npos));
    tk::write_file(e / "profile.d/luban.sh", "# mine\n");
    auto again = etc::ensure_prompt_script(e);
    expect(fatal(static_cast<bool>(again)));
    expect(static_cast<bool>(again->empty()));
    expect(eq(tk::read_file(e / "profile.d/luban.sh"), "# mine\n")) << "machine state: an edit stays";
}};

Suite LubanIdentity__TheWelcomeFitsSeventyTwoColumnsAndReadsWithoutColour{"LubanIdentity.TheWelcomeFitsSeventyTwoColumnsAndReadsWithoutColour", tag{"luban"}, tag{"area:luban"}, clause{"ID-WELCOME"}, [] {
    luban::service::Environment e;
    e.name = "a-system-with-a-rather-long-name";
    e.kind = "root";
    e.edition = "subos:luban-core@2026.10.11.1";
    e.packages = 412;
    e.generation = 3;
    e.settings.persist = "all";
    luban::service::WelcomeFacts facts;
    facts.kernel = "Linux 6.8.0-a-very-long-kernel-release-string-from-a-distribution-that-likes-them";
    for (const bool utf8 : {true, false}) {
        const auto lines = luban::service::welcome(e, "sandbox", false, {.zh = false, .color = false, .utf8 = utf8}, facts);
        expect(fatal(ge(lines.size(), 8u)));
        expect(ne(lines[0].find("[luban] " + e.name), std::string::npos)) << lines[0];
        for (const auto& line : lines) {
            expect(eq(line.find('\x1b'), std::string::npos)) << "colour without asking: " << line;
            if (!utf8) expect(static_cast<bool>(std::ranges::all_of(line, [](char c) { return static_cast<unsigned char>(c) < 0x80; }))) << line;
            std::size_t columns = 0;
            for (std::size_t i = 0; i < line.size(); ++i)
                if ((static_cast<unsigned char>(line[i]) & 0xC0) != 0x80) ++columns;
            expect(le(columns, 72u)) << line;
        }
    }
    const auto machine = luban::service::welcome(e, "machine", true, {.zh = false, .color = false, .utf8 = true}, facts);
    expect(ne(machine[0].find("<luban:temp>"), std::string::npos)) << machine[0];
    expect(ne(machine[machine.size() - 2].find("Ctrl-] p"), std::string::npos));
    const auto zh = luban::service::welcome(e, "sandbox", false, {.zh = true, .color = false, .utf8 = true}, facts);
    expect(ne(zh[2].find("系统"), std::string::npos)) << zh[2];
}};

Suite LubanIdentity__AUsersOwnPackagesComeBeforeTheSystemsAndEveryUserHasCompletion{"LubanIdentity.AUsersOwnPackagesComeBeforeTheSystemsAndEveryUserHasCompletion", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-USER-LAYER"}, clause{"LUBAN-COMPLETION"}, [] {
    auto home = tk::Home::isolated("luban-user-layer");
    const auto e = home.dir() / "etc";
    auto first = etc::ensure_user_layer_scripts(e);
    expect(fatal(static_cast<bool>(first))) << first.error();
    expect(eq(*first, (std::vector<std::string>{"profile.d/xlings-user.sh", "fish/conf.d/xlings-user.fish",
                                                "profile.d/xlings-complete.sh", "fish/conf.d/xlings-complete.fish"})));
    // Tab completion for every user, fish included (G17): xlings and luban.
    for (const auto* file : {"profile.d/xlings-complete.sh", "fish/conf.d/xlings-complete.fish"}) {
        const auto text = tk::read_file(e / file);
        expect(ne(text.find("__complete"), std::string::npos)) << file;
        expect(ne(text.find("luban"), std::string::npos)) << file;
    }
    // Every shell reads profile.d: a plain sh parses it, bash defines the completion.
    if constexpr (tk::is_linux) {
        const auto sh = tk::run({.argv = {"/bin/sh", "-n", (e / "profile.d/xlings-complete.sh").string()},
                                 .env = {{"PATH", "/usr/bin:/bin"}}});
        expect(eq(sh.exit_code, 0)) << sh.transcript();
        if (std::filesystem::exists("/bin/bash")) {
            const auto bash = tk::run({.argv = {"/bin/bash", "-c", ". '" + (e / "profile.d/xlings-complete.sh").string() +
                                                                       "'; complete -p luban"},
                                       .env = {{"PATH", "/usr/bin:/bin"}}});
            expect(eq(bash.exit_code, 0)) << bash.transcript();
            expect(ne(bash.out.find("_luban_os_complete"), std::string::npos)) << bash.transcript();
        }
    }
    expect(ne(tk::read_file(e / "profile.d/xlings-user.sh").find("$HOME/.xlings/subos/current/bin"), std::string::npos));
    expect(ne(tk::read_file(e / "fish/conf.d/xlings-user.fish").find("$HOME/.xlings/subos/current/bin"), std::string::npos));
    tk::write_file(e / "profile.d/xlings-user.sh", "# mine\n");
    auto again = etc::ensure_user_layer_scripts(e);
    expect(fatal(static_cast<bool>(again)));
    expect(static_cast<bool>(again->empty()));
    expect(eq(tk::read_file(e / "profile.d/xlings-user.sh"), "# mine\n")) << "machine state: an edit stays";
    // The completion 2026.10.20.1-.3 wrote, which a plain sh could not parse:
    // ours, unedited, so replaced; an edited one stays.
    const std::string stale = "# Tab completion for xlings and luban, every user (Luban OS): each program\n"
        "# answers from its own command tree (`<program> __complete <words>`).\n"
        "# Machine state: edit freely; an upgrade never rewrites it.\n"
        "if [ -n \"${BASH_VERSION-}\" ] && command -v complete >/dev/null 2>&1; then\n"
        "    _luban_os_complete() {\n"
        "        local IFS=$'\n'\n"
        "        COMPREPLY=($(compgen -W \"$(\"${COMP_WORDS[0]}\" __complete \"${COMP_WORDS[@]:1:COMP_CWORD}\" 2>/dev/null | cut -f1)\" -- \"${COMP_WORDS[COMP_CWORD]}\"))\n"
        "    }\n"
        "    complete -o default -F _luban_os_complete xlings luban\n"
        "fi\n";
    tk::write_file(e / "profile.d/xlings-complete.sh", stale);
    auto fixed = etc::ensure_user_layer_scripts(e);
    expect(fatal(static_cast<bool>(fixed)));
    expect(eq(*fixed, (std::vector<std::string>{"profile.d/xlings-complete.sh"})));
    expect(ne(tk::read_file(e / "profile.d/xlings-complete.sh").find("XLINGS_COMPLETE"), std::string::npos));
    tk::write_file(e / "profile.d/xlings-complete.sh", stale + "# mine\n");
    auto edited = etc::ensure_user_layer_scripts(e);
    expect(fatal(static_cast<bool>(edited)));
    expect(static_cast<bool>(edited->empty())) << "an edited one is the machine's";
}};
