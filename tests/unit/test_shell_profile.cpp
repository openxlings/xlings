// tests/unit/test_shell_profile.cpp — the shell-profile hook registry.
//
// `self install` has to hook every shell that will later start an xlings
// session. On Windows there is more than one: Windows PowerShell 5.1
// (`powershell`) and PowerShell 7+ (`pwsh`) read DIFFERENT startup files, and
// `xlings subos use` spawns pwsh in preference to powershell — so hooking only
// the 5.1 profile leaves the shell xlings itself launches un-hooked (#387).
//
// Everything here is platform-neutral on purpose: the host list is data, the
// probe is injected, and the file mutation is ordinary C++. That is what makes
// the Windows-only policy testable on the Linux CI runner, and it is why the
// old inline `powershell -Command "...Add-Content..."` one-liner had no tests
// at all.
//
// Every case asserts the observable effect, not just the verdict — a hook that
// reported Added while appending nothing is exactly this codebase's recurring
// failure shape.
import std;
import xlings.core.xself.shell_profile;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace fs = std::filesystem;
namespace sp = xlings::xself::shell_profile;

using sp::HookResult;
using sp::ProbeStatus;

namespace {

// Answers each probe command from a scripted table and records what it was
// asked. Anything not in the table exits non-zero with the message cmd.exe
// produces for a missing executable — what a real runner reports for a box
// without pwsh.
struct FakeRunner {
    std::map<std::string, std::pair<int, std::string>> replies;
    mutable std::vector<std::string>                   ran;

    std::pair<int, std::string> operator()(const std::string& cmd) const {
        ran.push_back(cmd);
        if (auto it = replies.find(cmd); it != replies.end()) return it->second;
        return {1, "'" + cmd.substr(0, cmd.find(' ')) +
                       "' is not recognized as an internal or external command"};
    }
};

std::pair<int, std::string> ok(std::string out) { return {0, std::move(out)}; }

// A scratch directory per test, removed on teardown.
struct ShellProfileFileTest {
    fs::path dir;

    void SetUp() {
        auto base = fs::temp_directory_path() / "xlings-shell-profile-test";
        std::error_code ec;
        fs::remove_all(base, ec);
        fs::create_directories(base);
        dir = base;
    }
    void TearDown() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    std::string read(const fs::path& p) const {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }
    void write(const fs::path& p, std::string_view content) const {
        std::ofstream out(p, std::ios::binary);
        out << content;
    }
};

const std::vector<std::string_view> kHosts { "powershell", "pwsh" };

} // namespace

// ─── probe_command ──────────────────────────────────────────────────

// -NoProfile matters: without it the probe would source the very profile it
// is about to edit, and on a half-configured home that profile can fail.
// -NonInteractive keeps a misbehaving profile from parking on a prompt.
UTest ShellProfileProbe__ProbeCommandStartsHostWithoutItsOwnProfile{"ShellProfileProbe.ProbeCommandStartsHostWithoutItsOwnProfile", [] {
    auto cmd = sp::probe_command("pwsh");
    expect(static_cast<bool>(cmd.starts_with("pwsh "))) << cmd;
    expect(ne(cmd.find("-NoProfile"), std::string::npos)) << cmd;
    expect(ne(cmd.find("-NonInteractive"), std::string::npos)) << cmd;
    expect(ne(cmd.find("$PROFILE"), std::string::npos)) << cmd;
}};

// The answer is tagged rather than read as "whatever the process printed":
// the runner merges stderr into stdout, so an unrelated warning line would
// otherwise be adopted as a profile path and written to.
UTest ShellProfileProbe__ProbeCommandTagsTheAnswer{"ShellProfileProbe.ProbeCommandTagsTheAnswer", [] {
    expect(ne(sp::probe_command("powershell").find(sp::kProbePrefix), std::string::npos));
}};

// Two properties, both established the hard way on a real Windows runner.
//
// No DOUBLE quote: the command reaches powershell.exe through _popen ->
// cmd.exe, and powershell.exe 5.1 does not use argv for -Command — it takes
// the rest of the line and strips double quotes itself. Single quotes pass
// all three layers untouched, so the script can still quote its own literal.
//
// One whitespace-free token: the script must be an EXPRESSION, not a command
// with arguments. `Write-Output XLINGS_PROFILE=$PROFILE` relies on argument
// mode expanding a bare word, which pwsh 7 does and Windows PowerShell 5.1
// does not — 5.1 answered a literal `XLINGS_PROFILE=` with the path missing,
// which is indistinguishable from a host with no profile at all.
UTest ShellProfileProbe__ProbeCommandIsASingleUnquotedExpression{"ShellProfileProbe.ProbeCommandIsASingleUnquotedExpression", [] {
    for (auto host : sp::kPowerShellHosts) {
        auto cmd = sp::probe_command(host);
        expect(eq(cmd.find('"'), std::string::npos)) << cmd;

        auto script = cmd.substr(cmd.rfind(' ') + 1);
        expect(ne(script.find(sp::kProbePrefix), std::string::npos)) << cmd;
        expect(ne(script.find("$PROFILE"), std::string::npos)) << cmd;
    }
}};

// ─── parse_probe_output ─────────────────────────────────────────────
UTest ShellProfileParse__ReadsTheTaggedPath{"ShellProfileParse.ReadsTheTaggedPath", [] {
    auto p = sp::parse_probe_output(
        "XLINGS_PROFILE=C:\\Users\\me\\Documents\\PowerShell\\Microsoft.PowerShell_profile.ps1\n");
    expect(fatal(static_cast<bool>(p.has_value())));
    expect(eq(p->string(), "C:\\Users\\me\\Documents\\PowerShell\\Microsoft.PowerShell_profile.ps1"));
}};

// The failure this guards: a deprecation warning printed before the answer
// used to be indistinguishable from the answer itself.
UTest ShellProfileParse__IgnoresUntaggedNoise{"ShellProfileParse.IgnoresUntaggedNoise", [] {
    auto p = sp::parse_probe_output(
        "WARNING: module 'foo' shadowed\n"
        "XLINGS_PROFILE=C:\\p\\profile.ps1\n"
        "trailing chatter\n");
    expect(fatal(static_cast<bool>(p.has_value())));
    expect(eq(p->string(), "C:\\p\\profile.ps1"));
}};

// _popen hands back CRLF; an unstripped CR becomes part of the filename.
UTest ShellProfileParse__StripsCarriageReturnAndSurroundingSpace{"ShellProfileParse.StripsCarriageReturnAndSurroundingSpace", [] {
    auto p = sp::parse_probe_output("XLINGS_PROFILE=  C:\\p\\profile.ps1  \r\n");
    expect(fatal(static_cast<bool>(p.has_value())));
    expect(eq(p->string(), "C:\\p\\profile.ps1"));
}};

UTest ShellProfileParse__RejectsOutputWithoutTheTag{"ShellProfileParse.RejectsOutputWithoutTheTag", [] {
    expect(!static_cast<bool>(sp::parse_probe_output("'pwsh' is not recognized\n").has_value()));
    expect(!static_cast<bool>(sp::parse_probe_output("").has_value()));
}};

// A host that answers with an empty $PROFILE has nothing to hook; treating
// that as a path would create a file named after the current directory.
UTest ShellProfileParse__RejectsBlankTaggedValue{"ShellProfileParse.RejectsBlankTaggedValue", [] {
    expect(!static_cast<bool>(sp::parse_probe_output("XLINGS_PROFILE=\n").has_value()));
    expect(!static_cast<bool>(sp::parse_probe_output("XLINGS_PROFILE=   \r\n").has_value()));
}};

// ─── probe_hosts ────────────────────────────────────────────────────
UTest ShellProfileProbeHosts__ReportsThePathEachHostAnswered{"ShellProfileProbeHosts.ReportsThePathEachHostAnswered", [] {
    FakeRunner run {{
        {sp::probe_command("powershell"), ok("XLINGS_PROFILE=C:\\ps5\\profile.ps1\r\n")},
        {sp::probe_command("pwsh"),       ok("XLINGS_PROFILE=C:\\ps7\\profile.ps1\r\n")},
    }};

    auto probes = sp::probe_hosts(kHosts, std::ref(run));

    expect(fatal(eq(probes.size(), 2u)));
    expect(eq(probes[0].host, "powershell"));
    expect(eq(probes[0].status, ProbeStatus::Answered));
    expect(eq(probes[0].path.string(), "C:\\ps5\\profile.ps1"));
    expect(eq(probes[1].host, "pwsh"));
    expect(eq(probes[1].status, ProbeStatus::Answered));
    expect(eq(probes[1].path.string(), "C:\\ps7\\profile.ps1"));
}};

// The regression under test, from the other side: a machine WITH pwsh must
// yield a pwsh target. Before the fix there was no pwsh entry to yield.
UTest ShellProfileProbeHosts__HooksPwshEvenWhenItsProfileDiffersFromPowerShell5{"ShellProfileProbeHosts.HooksPwshEvenWhenItsProfileDiffersFromPowerShell5", [] {
    FakeRunner run {{
        {sp::probe_command("powershell"),
         ok("XLINGS_PROFILE=C:\\U\\Documents\\WindowsPowerShell\\Microsoft.PowerShell_profile.ps1\r\n")},
        {sp::probe_command("pwsh"),
         ok("XLINGS_PROFILE=C:\\U\\Documents\\PowerShell\\Microsoft.PowerShell_profile.ps1\r\n")},
    }};

    auto probes = sp::probe_hosts(kHosts, std::ref(run));

    expect(fatal(eq(probes.size(), 2u)));
    expect(ne(probes[0].path, probes[1].path));
}};

// A host that never started is a different fact from a host that started and
// said something unusable: the first is the ordinary 5.1-only machine, the
// second is a bug worth showing the user. They used to be the same silent
// `continue`, which is how a whole missing host went unnoticed for a release.
UTest ShellProfileProbeHosts__DistinguishesNotInstalledFromUnusableAnswer{"ShellProfileProbeHosts.DistinguishesNotInstalledFromUnusableAnswer", [] {
    FakeRunner run {{
        // pwsh absent -> FakeRunner's default: non-zero + cmd.exe's message.
        {sp::probe_command("powershell"), ok("WARNING: something odd\r\n")},
    }};

    auto probes = sp::probe_hosts(kHosts, std::ref(run));

    expect(fatal(eq(probes.size(), 2u)));
    expect(eq(probes[0].status, ProbeStatus::Unusable));
    expect(eq(probes[1].status, ProbeStatus::NotInstalled));
}};

// The raw text is what a maintainer needs to see when a host answers
// something unexpected — without it the report is "it did not work".
UTest ShellProfileProbeHosts__KeepsTheUnusableAnswerForTheReport{"ShellProfileProbeHosts.KeepsTheUnusableAnswerForTheReport", [] {
    FakeRunner run {{
        {sp::probe_command("powershell"), ok("Missing expression after unary operator\r\n")},
    }};

    auto probes = sp::probe_hosts(kHosts, std::ref(run));

    expect(fatal(!static_cast<bool>(probes.empty())));
    expect(eq(probes[0].status, ProbeStatus::Unusable));
    expect(ne(probes[0].output.find("Missing expression"), std::string::npos));
}};

// Every host gets an entry whatever happens. A host that vanishes from the
// result cannot be reported on, and an unreported host is how #387 looked
// from the outside: `self install` printed success and hooked nothing.
UTest ShellProfileProbeHosts__ReturnsOneEntryPerHostEvenWhenNoneAnswer{"ShellProfileProbeHosts.ReturnsOneEntryPerHostEvenWhenNoneAnswer", [] {
    FakeRunner run {};

    auto probes = sp::probe_hosts(kHosts, std::ref(run));

    expect(fatal(eq(probes.size(), 2u)));
    expect(eq(probes[0].host, "powershell"));
    expect(eq(probes[1].host, "pwsh"));
    for (const auto& p : probes) expect(eq(p.status, ProbeStatus::NotInstalled));
}};

// The shipped host list is the thing install.cppm actually passes, so assert
// on it rather than only on the hand-rolled list the other cases use. pwsh
// missing from it is the whole of #387.
UTest ShellProfileProbeHosts__TheShippedHostListCoversBothWindowsPowerShellHosts{"ShellProfileProbeHosts.TheShippedHostListCoversBothWindowsPowerShellHosts", [] {
    FakeRunner run {{
        {sp::probe_command("powershell"), ok("XLINGS_PROFILE=C:\\ps5\\profile.ps1\r\n")},
        {sp::probe_command("pwsh"),       ok("XLINGS_PROFILE=C:\\ps7\\profile.ps1\r\n")},
    }};

    auto probes = sp::probe_hosts(sp::kPowerShellHosts, std::ref(run));

    expect(fatal(eq(probes.size(), 2u)));
    expect(eq(probes[0].host, "powershell"));
    expect(eq(probes[0].status, ProbeStatus::Answered));
    expect(eq(probes[1].host, "pwsh"));
    expect(eq(probes[1].status, ProbeStatus::Answered));
}};

// Each host is started once. Probing pwsh twice would double a ~1s startup
// on every `self install` / `self update`.
UTest ShellProfileProbeHosts__StartsEachHostExactlyOnce{"ShellProfileProbeHosts.StartsEachHostExactlyOnce", [] {
    FakeRunner run {{
        {sp::probe_command("powershell"), ok("XLINGS_PROFILE=C:\\ps5\\profile.ps1\r\n")},
        {sp::probe_command("pwsh"),       ok("XLINGS_PROFILE=C:\\ps7\\profile.ps1\r\n")},
    }};

    sp::probe_hosts(kHosts, std::ref(run));

    expect(fatal(eq(run.ran.size(), 2u)));
    expect(eq(run.ran[0], sp::probe_command("powershell")));
    expect(eq(run.ran[1], sp::probe_command("pwsh")));
}};

// ─── powershell_snippet ─────────────────────────────────────────────
UTest ShellProfileSnippet__SourcesTheScriptBehindAnExistenceGuard{"ShellProfileSnippet.SourcesTheScriptBehindAnExistenceGuard", [] {
    auto s = sp::powershell_snippet("C:\\home\\config\\shell\\xlings-profile.ps1");
    expect(ne(s.find("Test-Path"), std::string::npos)) << s;
    expect(ne(s.find("C:\\home\\config\\shell\\xlings-profile.ps1"), std::string::npos)) << s;
}};

// hook() is idempotent by looking for the marker in the file, so the snippet
// it writes must carry that marker.
UTest ShellProfileSnippet__CarriesTheIdempotencyMarker{"ShellProfileSnippet.CarriesTheIdempotencyMarker", [] {
    auto s = sp::powershell_snippet("C:\\home\\config\\shell\\xlings-profile.ps1");
    expect(ne(s.find(sp::kMarker), std::string::npos)) << s;
}};

// A quote in the home path used to close the PowerShell string literal early
// and leave a syntactically broken profile behind — every later shell then
// started with a parse error. PowerShell escapes ' inside '...' by doubling.
UTest ShellProfileSnippet__EscapesSingleQuotesInThePath{"ShellProfileSnippet.EscapesSingleQuotesInThePath", [] {
    auto s = sp::powershell_snippet("C:\\Users\\o'brien\\.xlings\\xlings-profile.ps1");
    expect(eq(s.find("o'brien"), std::string::npos))
        << "raw quote left unescaped: " << s;
    expect(ne(s.find("o''brien"), std::string::npos)) << s;
}};

// ─── hook ───────────────────────────────────────────────────────────
struct ShellProfileFileTest__AppendsToAnExistingProfileAndKeepsItsContent : ShellProfileFileTest { void body_(); };

                                                                       

UTest ShellProfileFileTest__AppendsToAnExistingProfileAndKeepsItsContent_case{"ShellProfileFileTest.AppendsToAnExistingProfileAndKeepsItsContent", [] { ShellProfileFileTest__AppendsToAnExistingProfileAndKeepsItsContent f; luban::testkit::run_fixture(f); }};

                                                                       

void ShellProfileFileTest__AppendsToAnExistingProfileAndKeepsItsContent::body_() {
    auto prof = dir / "Microsoft.PowerShell_profile.ps1";
    write(prof, "Set-Alias ll Get-ChildItem\n");

    auto r = sp::hook(prof, "if(Test-Path 'p'){. 'p'}  # xlings-profile");

    expect(eq(r, HookResult::Added));
    auto content = read(prof);
    expect(static_cast<bool>(content.starts_with("Set-Alias ll Get-ChildItem\n"))) << content;
    expect(ne(content.find("xlings-profile"), std::string::npos)) << content;
}

struct ShellProfileFileTest__SecondHookLeavesTheFileByteIdentical : ShellProfileFileTest { void body_(); };

UTest ShellProfileFileTest__SecondHookLeavesTheFileByteIdentical_case{"ShellProfileFileTest.SecondHookLeavesTheFileByteIdentical", [] { ShellProfileFileTest__SecondHookLeavesTheFileByteIdentical f; luban::testkit::run_fixture(f); }};

void ShellProfileFileTest__SecondHookLeavesTheFileByteIdentical::body_() {
    auto prof = dir / "profile.ps1";
    write(prof, "# user config\n");
    std::string snippet = "if(Test-Path 'p'){. 'p'}  # xlings-profile";

    expect(fatal(eq(sp::hook(prof, snippet), HookResult::Added)));
    auto after_first = read(prof);

    expect(eq(sp::hook(prof, snippet), HookResult::AlreadyHooked));
    expect(eq(read(prof), after_first));
}

// A fresh Windows account has no Documents\PowerShell directory at all.
struct ShellProfileFileTest__CreatesTheProfileAndItsParentDirectories : ShellProfileFileTest { void body_(); };

                                                                        
UTest ShellProfileFileTest__CreatesTheProfileAndItsParentDirectories_case{"ShellProfileFileTest.CreatesTheProfileAndItsParentDirectories", [] { ShellProfileFileTest__CreatesTheProfileAndItsParentDirectories f; luban::testkit::run_fixture(f); }};

                                                                        
void ShellProfileFileTest__CreatesTheProfileAndItsParentDirectories::body_() {
    auto prof = dir / "Documents" / "PowerShell" / "Microsoft.PowerShell_profile.ps1";

    auto r = sp::hook(prof, "if(Test-Path 'p'){. 'p'}  # xlings-profile");

    expect(eq(r, HookResult::Added));
    expect(fatal(static_cast<bool>(fs::exists(prof))));
    expect(ne(read(prof).find("xlings-profile"), std::string::npos));
}

// Failure must be reported, not swallowed: `self install` prints a manual
// fallback hint when it could not hook a shell, and cannot do that if a
// failed write is indistinguishable from a successful one.
struct ShellProfileFileTest__ReportsFailureWhenTheProfilePathIsUnusable : ShellProfileFileTest { void body_(); };

                                                                          
                                                                        
                                                           
UTest ShellProfileFileTest__ReportsFailureWhenTheProfilePathIsUnusable_case{"ShellProfileFileTest.ReportsFailureWhenTheProfilePathIsUnusable", [] { ShellProfileFileTest__ReportsFailureWhenTheProfilePathIsUnusable f; luban::testkit::run_fixture(f); }};

                                                                          
                                                                        
                                                           
void ShellProfileFileTest__ReportsFailureWhenTheProfilePathIsUnusable::body_() {
    auto blocker = dir / "Documents";
    write(blocker, "not a directory\n");
    auto prof = blocker / "PowerShell" / "profile.ps1";

    expect(eq(sp::hook(prof, "# xlings-profile"), HookResult::Failed));
}
