// The test library's own tests (T1). Everything else trusts these four
// answers -- which binary, which home, which environment, why it did not run
// -- so they are checked first.
import xlings.test.support;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

Suite Testkit__RunReportsExitCodeAndBothStreams{"Testkit.RunReportsExitCodeAndBothStreams", tag{"area:testkit"}, clause{"TK-RUN"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto r = tk::run({ .argv = {"/bin/sh", "-c", "echo out; echo err >&2; exit 7"},
                       .env = {{"PATH", "/usr/bin:/bin"}} });
    expect(eq(r.exit_code, 7)) << r.transcript();
    expect(eq(r.out, "out\n"));
    expect(eq(r.err, "err\n"));
    expect(!static_cast<bool>(r.timed_out));
}};

Suite Testkit__RunStartsFromTheGivenEnvironmentOnly{"Testkit.RunStartsFromTheGivenEnvironmentOnly", tag{"area:testkit"}, clause{"TK-HERMETIC"}, except{mcpplibs::mtest::platform::windows}, [] {
    // Whatever the developer's shell exports must not reach the child: this
    // is the leak that made test_interface_protocol see the developer's subos.
    auto r = tk::run({ .argv = {"/usr/bin/env"}, .env = {{"ONLY", "1"}} });
    expect(eq(r.out, "ONLY=1\n")) << r.transcript();
}};

Suite Testkit__RunKillsATimedOutProcessGroup{"Testkit.RunKillsATimedOutProcessGroup", tag{"area:testkit"}, clause{"TK-TIMEOUT"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto r = tk::run({ .argv = {"/bin/sh", "-c", "sleep 30 & sleep 30"},
                       .env = {{"PATH", "/usr/bin:/bin"}},
                       .timeout = std::chrono::milliseconds(300) });
    expect(static_cast<bool>(r.timed_out));
    expect(eq(r.exit_code, -1));
    expect(lt(r.elapsed, std::chrono::seconds(5)));
}};

Suite Testkit__PtyWithNoInputExposesAProgramThatWaits{"Testkit.PtyWithNoInputExposesAProgramThatWaits", tag{"area:testkit"}, clause{"TK-PTY"}, cap::pty, [] {
    // `read` on a terminal nobody types into blocks: the agent contract scan
    // relies on exactly this to catch a command that asks a question.
    auto waits = tk::run({ .argv = {"/bin/sh", "-c", "read answer; echo got"},
                           .env = {{"PATH", "/usr/bin:/bin"}},
                           .timeout = std::chrono::milliseconds(500), .pty = true });
    expect(static_cast<bool>(waits.timed_out)) << waits.transcript();

    auto answered = tk::run({ .argv = {"/bin/sh", "-c", "read answer; echo got-$answer"},
                              .env = {{"PATH", "/usr/bin:/bin"}},
                              .timeout = std::chrono::seconds(5),
                              .stdin_data = "y\n", .pty = true });
    expect(!static_cast<bool>(answered.timed_out));
    expect(ne(answered.out.find("got-y"), std::string::npos)) << answered.transcript();
}};

Suite Testkit__IsolatedHomeIsOutsideTheUsersHomeAndIsRemoved{"Testkit.IsolatedHomeIsOutsideTheUsersHomeAndIsRemoved", tag{"area:testkit"}, clause{"TK-HOME"}, [] {
    fs::path root;
    {
        auto home = tk::Home::isolated("self");
        root = home.root();
        expect(static_cast<bool>(fs::is_directory(home.dir())));
        expect(eq(home.dir(), home.root() / ".xlings"));
        if (const char* h = std::getenv("HOME"); h && *h) {
            auto real = fs::path(h).lexically_normal().string();
            expect(!static_cast<bool>(home.root().string().starts_with(real + "/.xlings")));
        }
        auto env = home.env();
        expect(eq(env["XLINGS_HOME"], home.dir().string()));
        expect(!static_cast<bool>(env.contains("XLINGS_ACTIVE_SUBOS")));
        expect(!static_cast<bool>(env.contains("XLINGS_SUBOS_MODE")));
    }
    expect(!static_cast<bool>(fs::exists(root)));
}};

Suite Testkit__UnknownCapabilityIsNotPresent{"Testkit.UnknownCapabilityIsNotPresent", tag{"area:testkit"}, clause{"TK-CAPS"}, [] {
    auto why = tk::probe("bwarp");
    expect(fatal(static_cast<bool>(why.has_value())));
    expect(ne(why->find("unknown capability"), std::string::npos)) << *why;
}};

Suite Testkit__NetworkIsOptIn{"Testkit.NetworkIsOptIn", tag{"area:testkit"}, clause{"TK-CAPS"}, [] {
    if (std::getenv("XLINGS_TEST_NETWORK")) skip("this run opts in (XLINGS_TEST_NETWORK)");
    expect(static_cast<bool>(tk::probe("network").has_value()));
    expect(!static_cast<bool>(cap::network));
}};
