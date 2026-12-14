// `subos use <name> --sandbox --cmd <c>`: the command's exit code is the
// exit code, and the command saw the sandbox's home (T1's proof case).
//
// Replaces subos_cmd_contract_test.sh (macOS) and .ps1 (Windows), which were
// one contract written twice. The macOS copy never asserted anything: macOS
// ships bash 3.2, where a failing `[[ ]]` does not trip `set -e`, so the run
// on 2026-10-04 printed `cat: .../sandbox-home/marker: No such file` and then
// `ok`. The path it checked was never the one xlings uses. One C++ test, one
// set of assertions, three platforms.
import luban.testkit;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

fs::path sandbox_home(const tk::Home& home, std::string_view subos) {
    return home.dir() / "subos" / subos / "home" / tk::current_user();
}

}  // namespace

E2E SubosCmdContract__ExitCodeAndHomeOnLinux{"SubosCmdContract.ExitCodeAndHomeOnLinux", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-CMD-EXIT"}, clause{"SUBOS-CMD-HOME"}, clause{"SUBOS-CMD-STDOUT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("cmd-contract");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    auto created = home.xlings({"subos", "new", "probe"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();

    auto r = home.xlings({"subos", "use", "probe", "--sandbox", "--cmd",
                          R"(printf "%s" "$HOME" > "$HOME/marker"; exit 37)"});
    expect(eq(r.exit_code, 37)) << r.transcript();
    // Inside, HOME is /home/<user>; outside, that is <subos>/home/<user>.
    expect(eq(tk::read_file(sandbox_home(home, "probe") / "marker"), "/home/" + tk::current_user()));

    // A `--cmd` run is a script: its standard output is the command's alone,
    // byte for byte (what a program reading it -- the Luban OS window reading
    // a desktop's stream -- depends on).
    auto out = home.xlings({"subos", "use", "probe", "--sandbox", "--cmd", R"(printf 'A\001B')"});
    expect(eq(out.exit_code, 0)) << out.transcript();
    expect(eq(out.out, std::string("A\001B", 3))) << out.transcript();
}};

E2E SubosCmdContract__ExitCodeAndHomeOnMacos{"SubosCmdContract.ExitCodeAndHomeOnMacos", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-CMD-EXIT"}, clause{"SUBOS-CMD-HOME"}, only{mcpplibs::mtest::platform::macos}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("cmd-contract");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "probe"}).exit_code, 0)));

    auto r = home.xlings({"subos", "use", "probe", "--sandbox", "--cmd",
                          R"(printf "%s" "$HOME" > "$HOME/marker"; exit 37)"});
    expect(eq(r.exit_code, 37)) << r.transcript();
    // home-redirect: HOME is the sandbox home's real path.
    auto expected = sandbox_home(home, "probe");
    expect(eq(fs::path(tk::read_file(expected / "marker")).lexically_normal(), expected.lexically_normal()));

    // `exec -- argv` runs the argv with the same home, not a shell.
    auto e = home.xlings({"subos", "exec", "probe", "--sandbox", "--", "/bin/sh", "-c",
                          R"(printf "%s" "$HOME" > "$HOME/exec-marker"; exit 38)"});
    expect(eq(e.exit_code, 38)) << e.transcript();
    expect(eq(fs::path(tk::read_file(expected / "exec-marker")).lexically_normal(), expected.lexically_normal()));
}};

E2E SubosCmdContract__ExitCodeHomeAndCmdQuotingOnWindows{"SubosCmdContract.ExitCodeHomeAndCmdQuotingOnWindows", tag{"area:subos"}, tag{"medium"}, tag{"gap:okb-windows-cmdline"}, clause{"SUBOS-CMD-EXIT"}, clause{"SUBOS-CMD-HOME"}, clause{"SUBOS-CMD-WIN-QUOTING"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("cmd-contract");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "probe"}).exit_code, 0)));

    auto r = home.xlings({"subos", "use", "probe", "--sandbox", "--cmd",
        R"($env:USERPROFILE | Set-Content -NoNewline "$env:USERPROFILE\marker"; exit 37)"});
    expect(eq(r.exit_code, 37)) << r.transcript();
    auto expected = sandbox_home(home, "probe");
    expect(eq(fs::path(tk::read_file(expected / "marker")), expected));

    // `exec -- argv` runs the argv -- not an interactive shell -- and returns
    // its exit code.
    auto e = home.xlings({"subos", "exec", "probe", "--sandbox", "--", "cmd", "/c", "exit", "38"});
    expect(eq(e.exit_code, 38)) << e.transcript();

    // cmd.exe has its own quote / metacharacter grammar; the CRT quoting used
    // for PowerShell must not leak into what follows `cmd /s /c`.
    auto c = home.xlings({"subos", "use", "probe", "--sandbox", "--cmd",
                          R"(echo quoted^&pipe>"%USERPROFILE%\cmd-marker" & exit /b 37)"},
                         {{"XLINGS_SHELL", "cmd.exe"}});
    expect(eq(c.exit_code, 37)) << c.transcript();
    auto text = tk::read_file(expected / "cmd-marker");
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
        text.pop_back();
    expect(eq(text, "quoted&pipe"));
}};
