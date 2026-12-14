// The prompt of a shell that entered an environment says so, and the shape is the information: `(name)` for
// an environment that shows the host's files, `[name]` for a sandbox with a view of its own (design 2026-12-15
// §5.8). Sourcing the profile again does not add a second mark, and a prompt an older profile marked keeps it.
import luban.testkit;
import xlings.test.support.home_contract;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace hc = home_contract;

namespace {

// The prompt after sourcing the home's profile once or `times` times, from `prompt`.
std::string prompt_(const tk::Home& home, std::string_view prompt, std::map<std::string, std::string> extra, int times = 1) {
    auto env = home.env();
    env["XLINGS_ACTIVE_SUBOS"] = "web";
    env["NO_COLOR"] = "1";
    for (auto& [k, v] : extra) env[k] = v;
    std::string script = std::format("PS1='{}'; ", prompt);
    for (int i = 0; i < times; ++i) script += ". \"$0\"; ";
    script += "printf %s \"$PS1\"";
    const auto profile = home.dir() / "config" / "shell" / "xlings-profile.sh";
    const auto r = tk::run({.argv = {"/usr/bin/env", "bash", "--norc", "--noprofile", "-c", script, profile.string()}, .env = std::move(env)});
    return r.out;
}

}  // namespace

E2E PromptMarks__TheShapeSaysWhichViewTheShellHasAndOnceIsEnough{"PromptMarks.TheShapeSaysWhichViewTheShellHasAndOnceIsEnough", tag{"area:xself"}, clause{"PROFILE-PROMPT-MARK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = hc::seeded("prompt-marks", {});
    expect(eq(prompt_(home, "orig> ", {}), "(web) orig> "));
    expect(eq(prompt_(home, "orig> ", {{"XLINGS_SUBOS_MODE", "sandbox"}}), "[web] orig> "));
    expect(eq(prompt_(home, "orig> ", {}, 3), "(web) orig> ")) << "sourced three times, marked once";
    expect(eq(prompt_(home, "[xsubos:web] orig> ", {}), "[xsubos:web] orig> ")) << "an older profile's mark stands";
    expect(eq(prompt_(home, "orig> ", {{"XLINGS_ACTIVE_SUBOS", ""}}), "orig> ")) << "no environment entered, no mark";
}};

// A project's environment entered with `subos use`: marked by its name, and its bin is the shell's XLINGS_BIN.
E2E PromptMarks__AProjectsEnvironmentIsMarkedAndItsDirectoryIsTheBin{"PromptMarks.AProjectsEnvironmentIsMarkedAndItsDirectoryIsTheBin", tag{"area:xself"}, clause{"PROFILE-PROMPT-MARK"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = hc::seeded("prompt-marks-project", {});
    const auto dir = (home.root() / "app" / ".xlings" / "subos" / "_").string();
    expect(eq(prompt_(home, "orig> ", {{"XLINGS_ACTIVE_SUBOS", ""}, {"XLINGS_ENTERED", "app"}, {"XLINGS_ENTERED_DIR", dir}}), "(app) orig> "));
    auto env = home.env();
    env["XLINGS_ENTERED_DIR"] = dir;
    env["XLINGS_ENTERED"] = "app";
    const auto profile = home.dir() / "config" / "shell" / "xlings-profile.sh";
    const auto r = tk::run({.argv = {"/usr/bin/env", "bash", "--norc", "--noprofile", "-c", ". \"$0\"; printf %s \"$XLINGS_BIN\"", profile.string()}, .env = std::move(env)});
    expect(eq(r.out, dir + "/bin")) << r.transcript();
}};
