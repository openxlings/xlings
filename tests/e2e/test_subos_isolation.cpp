// Isolation, measured from inside a real sandbox (L4, design §24.4).
//
// Each case runs `xlings subos use <s> --sandbox --cmd ...` with the backend
// this host has and asserts what the process inside can and cannot see.
// These are the only tests that may cover an isolation requirement
// (`proves = "isolation"`): the spec goldens show what was asked for; these
// show the kernel did it.
import xlings.test.support;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

namespace {

// A home with a sandbox backend and one instance.
struct Box {
    tk::Home home = tk::Home::isolated("iso");
    std::string name = "box";

    Box() {
        home.seed_sandbox_backend();
        auto r = home.xlings({"subos", "new", name});
        if (r.exit_code != 0) expect(false) << r.transcript();
    }

    tk::RunResult run(const std::string& cmd, std::map<std::string, std::string> env = {}) const {
        return home.xlings({"subos", "use", name, "--sandbox", "--cmd", cmd}, std::move(env));
    }
};

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

}  // namespace

Suite SubosIsolation__OnlyAllowListedEnvironmentEnters{"SubosIsolation.OnlyAllowListedEnvironmentEnters", tag{"area:subos"}, tag{"medium"}, clause{"F3"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F3"}, [] {
    Box box;
    auto r = box.run("env", {{"GITHUB_TOKEN", "do-not-leak"}, {"SSH_AUTH_SOCK", "/tmp/agent"},
                             {"EDITOR", "vi"}, {"LANG", "C.UTF-8"}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(r.out.find("do-not-leak"), std::string::npos)) << r.out;
    expect(eq(r.out.find("SSH_AUTH_SOCK"), std::string::npos)) << r.out;
    expect(ne(r.out.find("EDITOR=vi"), std::string::npos)) << r.out;
    expect(ne(r.out.find("XLINGS_SUBOS_MODE=sandbox"), std::string::npos)) << r.out;
}};

Suite SubosIsolation__HostProcessesAreInvisible{"SubosIsolation.HostProcessesAreInvisible", tag{"area:subos"}, tag{"medium"}, clause{"F4"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F4"}, [] {
    Box box;
    auto r = box.run("ls /proc | grep -c '^[0-9][0-9]*$'");
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    // bwrap's init, the shell, ls and grep -- not the host's hundreds. The
    // count is the last line; what xlings itself said comes before it.
    auto out = trim(r.out);
    auto last = out.substr(out.rfind('\n') == std::string::npos ? 0 : out.rfind('\n') + 1);
    expect(fatal(!static_cast<bool>(last.empty()))) << r.transcript();
    expect(fatal(static_cast<bool>(std::isdigit(static_cast<unsigned char>(last[0]))))) << r.transcript();
    expect(lt(std::stoi(last), 10)) << r.out;
}};

Suite SubosIsolation__ANonInteractiveCommandHasNoControllingTerminal{"SubosIsolation.ANonInteractiveCommandHasNoControllingTerminal", tag{"area:subos"}, tag{"medium"}, clause{"F8"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pty, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F8"}, [] {
    Box box;
    // The case that matters: run from a terminal with stdin redirected. The
    // caller HAS a controlling terminal; the command inside must not, or it
    // could open /dev/tty and push input into the user's shell.
    // Field 7 of /proc/<pid>/stat is the controlling terminal (0 = none).
    tk::RunOptions o;
    o.argv = {"/bin/sh", "-c", "exec \"$0\" \"$@\" < /dev/null",
              tk::xlings_binary().string(), "subos", "use", box.name, "--sandbox", "--cmd",
              R"(set -- $(cat /proc/$$/stat); echo "TTY_NR=$7")"};
    o.env = box.home.env();
    o.pty = true;
    o.timeout = std::chrono::seconds(60);
    auto r = tk::run(o);
    expect(ne(r.out.find("TTY_NR=0"), std::string::npos)) << r.transcript();
}};

Suite SubosIsolation__AnInteractiveSandboxCannotInjectIntoTheTerminal{"SubosIsolation.AnInteractiveSandboxCannotInjectIntoTheTerminal", tag{"area:subos"}, tag{"medium"}, clause{"F8"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, cap::pty, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:F8"}, [] {
    Box box;
    tk::RunOptions o;
    o.argv = {"subos", "use", box.name, "--sandbox", "--cmd",
              "python3 -c 'import fcntl,termios\n"
              "try:\n fcntl.ioctl(0, termios.TIOCSTI, b\"x\"); print(\"TIOCSTI-ALLOWED\")\n"
              "except OSError as e: print(\"TIOCSTI-ERRNO\", e.errno)'"};
    o.pty = true;
    o.timeout = std::chrono::seconds(60);
    auto r = box.home.xlings(o);
    if (r.out.find("python3: not found") != std::string::npos
        || r.out.find("No such file") != std::string::npos)
        skip((std::ostringstream{} << "no python3 on this host").str());
    // EPERM (1) is the filter. A kernel with legacy_tiocsti=0 would answer
    // EIO on its own; EPERM proves it was ours.
    expect(ne(r.out.find("TIOCSTI-ERRNO 1"), std::string::npos)) << r.transcript();
}};

Suite SubosIsolation__AFailedProbeQuotesBwrapAndNeverAdvisesASysctl{"SubosIsolation.AFailedProbeQuotesBwrapAndNeverAdvisesASysctl", tag{"area:subos"}, tag{"medium"}, clause{"F12"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("probe-text");
    // A root-owned or system bwrap is tried before the payload, so the fake
    // below is only reached on a host where none of those works.
    for (const char* host : {"/usr/lib/xlings/bwrap", "/usr/bin/bwrap", "/usr/local/bin/bwrap"}) {
        if (!fs::exists(host)) continue;
        if (tk::run({.argv = {host, "--ro-bind", "/", "/", "--", "/bin/true"}}).exit_code == 0)
            skip((std::ostringstream{} << host << " works here; the isolation-fix lane covers the failing case").str());
    }
    // A bwrap that fails the way Ubuntu 24.04's AppArmor makes it fail.
    auto bin = home.dir() / "data" / "xpkgs" / "xim-x-bwrap" / "0.0.0" / "bin" / "bwrap";
    tk::write_file(bin, "#!/bin/sh\necho 'bwrap: setting up uid map: Permission denied' >&2\nexit 1\n");
    fs::permissions(bin, fs::perms::owner_all);
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto r = home.xlings({"subos", "use", "box", "--sandbox", "bwrap", "--cmd", "true"});
    expect(ne(r.exit_code, 0));
    auto all = r.transcript();
    expect(ne(all.find("setting up uid map: Permission denied"), std::string::npos)) << all;
    expect(ne(all.find("self doctor --isolation --fix"), std::string::npos)) << all;
    expect(eq(all.find("sysctl -w"), std::string::npos)) << all;
}};

Suite SubosIsolation__LandlockFencesWritesWithoutANamespace{"SubosIsolation.LandlockFencesWritesWithoutANamespace", tag{"area:subos"}, tag{"medium"}, clause{"ISO-LANDLOCK"}, clause{"XIM-WORKER-REMOTE-HOME"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::landlock, tag{"proves:isolation"}, clause{"isolation:ISO-LANDLOCK"}, clause{"isolation:XIM-WORKER-REMOTE-HOME"}, [] {
    auto home = tk::Home::isolated("landlock");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto outside = home.root() / "outside";
    const auto mounted = home.root() / "work";
    fs::create_directories(outside);
    fs::create_directories(mounted);
    tk::write_file(outside / "file", "keep\n");
    const auto cfg_before = tk::read_file(home.dir() / ".xlings.json");
    auto r = home.xlings({"subos", "exec", "box", "--sandbox", "landlock", "--mount", mounted.string(),
        "--", "/bin/sh", "-c",
        "echo x >> \"$XLINGS_HOME/.xlings.json\" 2>/dev/null && echo WROTE-HOME || echo RO-HOME; "
        "echo x >> '" + (outside / "file").string() + "' 2>/dev/null && echo WROTE-OUTSIDE || echo RO-OUTSIDE; "
        "touch /tmp/xlings-landlock-$$ 2>/dev/null && echo WROTE-TMP || echo RO-TMP; "
        "touch \"$HOME/mine\" && echo OWN-HOME; "
        "t=$(mktemp) && echo OWN-TMP; "
        "echo y > '" + (mounted / "out").string() + "' && echo MOUNTED; "
        "cat '" + (outside / "file").string() + "'; "
        // The fence's directories stay held across exec (J1): a filesystem
        // that keeps no inodes would forget a rule's directory otherwise.
        "for f in /proc/self/fd/*; do [ \"$(readlink $f)\" = '" + mounted.string() + "' ] && echo HELD; done; true"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    for (auto want : {"RO-HOME", "RO-OUTSIDE", "RO-TMP", "OWN-HOME", "OWN-TMP", "MOUNTED", "keep", "HELD"})
        expect(ne(r.out.find(want), std::string::npos)) << want << "\n" << r.transcript();
    expect(eq(tk::read_file(home.dir() / ".xlings.json"), cfg_before));
    expect(eq(tk::read_file(outside / "file"), "keep\n"));
    expect(eq(tk::read_file(mounted / "out"), "y\n"));

    // What only namespaces give is refused, with the reason.
    auto locked = home.xlings({"subos", "exec", "box", "--sandbox=locked", "--sandbox", "landlock", "--", "true"});
    expect(eq(locked.exit_code, 125)) << locked.transcript();
    expect(ne(locked.transcript().find("Landlock"), std::string::npos)) << locked.transcript();
}};
