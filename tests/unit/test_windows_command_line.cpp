// How an argv is spelled for a Windows program and for a command script. The
// spelling is host-independent, so every lane checks it; the Windows lane runs
// it for real through a shim (tests/e2e/test_shim_argv.cpp).
import xlings.test.support;
import std;
import xlings.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace p = xlings::platform;
using V = std::vector<std::string>;

namespace {

// The arguments after the program name, split as CommandLineToArgvW and the
// MSVC C runtime split them: white space separates outside quotes; 2n
// backslashes before a `"` give n and the quote toggles quoting, 2n+1 give n
// and a literal `"`; other backslashes are literal; `""` inside quotes is a
// literal quote.
V split_like_windows(std::string_view line) {
    V out;
    std::size_t i = 0;
    const auto n = line.size();
    for (;;) {
        while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= n) break;
        std::string arg;
        bool quoted = false;
        while (i < n) {
            const char c = line[i];
            if (!quoted && (c == ' ' || c == '\t')) break;
            if (c == '\\') {
                std::size_t b = 0;
                while (i < n && line[i] == '\\') { ++b; ++i; }
                if (i < n && line[i] == '"') {
                    arg.append(b / 2, '\\');
                    if (b % 2) { arg += '"'; ++i; }
                } else {
                    arg.append(b, '\\');
                }
                continue;
            }
            if (c == '"') {
                if (quoted && i + 1 < n && line[i + 1] == '"') { arg += '"'; i += 2; continue; }
                quoted = !quoted;
                ++i;
                continue;
            }
            arg += c;
            ++i;
        }
        out.push_back(std::move(arg));
    }
    return out;
}

const V kHard{"plain", "two words", "", "say \"hi\"", "a&echo injected>marker", "100%", "%PATH%",
              "caret^x", "trail\\", "trail space\\ \\", "back\\\\\"slash", "\\\\server\\share\\",
              "|<>()", "tab\there", "\"", "\\\"", "C:\\Program Files\\x\\", "e\xc3\xa9\xe4\xb8\xad"};

}  // namespace

Suite WindowsCommandLine__EveryArgumentSplitsBackToItself{"WindowsCommandLine.EveryArgumentSplitsBackToItself", tag{"area:platform"}, clause{"SHIM-ARGV-INTACT"}, [] {
    for (const auto& arg : kHard)
        expect(eq(split_like_windows(p::windows_quote_arg(arg)), V{arg})) << p::windows_quote_arg(arg);
    V argv{"C:\\tools\\prog.exe"};
    argv.insert(argv.end(), kHard.begin(), kHard.end());
    const auto line = p::windows_command_line(argv);
    auto split = split_like_windows(line);
    expect(eq(split, argv)) << line;
}};

Suite WindowsCommandLine__QuotesOnlyWhatTheSplitterReads{"WindowsCommandLine.QuotesOnlyWhatTheSplitterReads", tag{"area:platform"}, clause{"SHIM-ARGV-INTACT"}, [] {
    expect(eq(p::windows_quote_arg("plain"), "plain"));
    expect(eq(p::windows_quote_arg(""), "\"\""));
    expect(eq(p::windows_quote_arg("a b"), "\"a b\""));
    expect(eq(p::windows_quote_arg("a\\b"), "a\\b")) << "a backslash not before a quote is literal";
    expect(eq(p::windows_quote_arg("a b\\"), "\"a b\\\\\"")) << "doubled before the closing quote";
    expect(eq(p::windows_quote_arg("say \"hi\""), "\"say \\\"hi\\\"\""));
    expect(eq(p::windows_quote_arg("x&y%z^"), "x&y%z^")) << "no interpreter reads a directly created command line";
}};

Suite WindowsCommandLine__ACommandScriptRefusesWhatItsInterpreterReads{"WindowsCommandLine.ACommandScriptRefusesWhatItsInterpreterReads", tag{"area:platform"}, clause{"SHIM-SCRIPT-ARGV"}, [] {
    expect(static_cast<bool>(p::is_command_script("C:\\x\\run.bat")));
    expect(static_cast<bool>(p::is_command_script("C:\\x\\RUN.CMD")));
    expect(!static_cast<bool>(p::is_command_script("C:\\x\\run.exe")));
    expect(!static_cast<bool>(p::is_command_script("run")));
    expect(eq(p::command_script_problem(V{"C:\\x\\run.exe", "a&b", "%x%"}), "")) << "a program is not a script";
    expect(eq(p::command_script_problem(V{"C:\\x\\run.bat", "two words", "a=b", "trail\\", "!x!"}), ""));
    for (const auto* bad : {"a&b", "50%", "x^y", "a|b", "a<b", "a>b", "say \"hi\"", "line\nbreak", "cr\rx"}) {
        const auto problem = p::command_script_problem(V{"C:\\x\\run.cmd", "fine", bad});
        expect(ne(problem.find("argument 2"), std::string::npos)) << bad << ": " << problem;
        expect(ne(problem.find("run.cmd"), std::string::npos)) << problem;
    }
    expect(ne(p::command_interpreter_problem(V{"ok", "a&b"}).find("`&`"), std::string::npos));
    expect(eq(p::command_interpreter_problem(V{"ok", "two words"}), ""));
}};

Suite WindowsCommandLine__ACommandScriptLineIsWhatCmdReads{"WindowsCommandLine.ACommandScriptLineIsWhatCmdReads", tag{"area:platform"}, clause{"SHIM-SCRIPT-ARGV"}, [] {
    expect(eq(p::windows_script_command_line(V{"C:\\x y\\run.bat", "a", "b c", "d=e", "t\\", ""}), "/d /v:off /s /c \"\"C:\\x y\\run.bat\" a \"b c\" \"d=e\" t\\ \"\"\""));
}};
