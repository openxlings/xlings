// The guest agent on a relay's standard input and output (luban
// __agent-stdio), reached through luban.vm's Client over a child process:
// the path a PC's Luban OS window takes to the host machine's sandboxes.
import xlings.test.support;
import std;
import xlings.libs.json;
import luban.vm;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {
std::optional<fs::path> luban_binary() {
    if (const char* forced = std::getenv("LUBAN_BIN"); forced && *forced) return fs::path(forced);
    const auto xlings = tk::xlings_binary();
    if (xlings.empty()) return std::nullopt;
    for (const auto& candidate : {xlings.parent_path() / "luban", xlings.parent_path() / "luban-tool" / "luban"})
        if (fs::is_regular_file(candidate)) return candidate;
    return std::nullopt;
}
}  // namespace

// What a PC's Luban OS window reaches the host machine's sandboxes through
// (part 4 §8.2): luban's agent on a relay's standard input and output, a
// command on pipes (its bytes as written) and one on a terminal, each with
// its exit code -- here with luban itself as the relay, as wsl.exe runs it there.
Suite LubanRelay__TheAgentOnARelaysStdioRunsCommandsOnPipesAndOnATerminal{"LubanRelay.TheAgentOnARelaysStdioRunsCommandsOnPipesAndOnATerminal", tag{"luban"}, tag{"area:luban"}, clause{"CARRIER-WSL2-LUBAN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto bin = luban_binary();
    if (!bin) skip((std::ostringstream{} << "no luban beside the xlings under test (mcpp build -p luban-tool, or LUBAN_BIN)").str());
    auto client = luban::vm::Client::through({bin->string(), "__agent-stdio"});
    expect(fatal(static_cast<bool>(client))) << client.error();
    std::map<std::uint32_t, std::string> out;
    std::map<std::uint32_t, int> code;
    bool up = false;
    const auto pump = [&](std::uint32_t until) {
        for (int i = 0; i < 200 && !(until ? code.contains(until) : up); ++i) {
            auto frames = client->poll(100);
            expect(fatal(static_cast<bool>(frames))) << "the relay ended";
            for (const auto& [type, body] : *frames) {
                if (type == 'H') up = true;
                if (type == 'D') out[body.first] += body.second;
                if (type == 'X') code[body.first] = Json::parse(body.second, nullptr, false).value("code", -1);
            }
        }
    };
    pump(0);
    expect(fatal(static_cast<bool>(up))) << "the agent did not say hello";
    expect(fatal(static_cast<bool>(client->open_command(1, {"/bin/sh", "-c", "printf 'first\\n'; cat; exit 5"}, 0, 0, Json::object(), true))));
    expect(fatal(static_cast<bool>(client->send(1, "typed\n"))));
    expect(fatal(static_cast<bool>(client->end_input(1))));
    pump(1);
    expect(fatal(static_cast<bool>(code.contains(1))));
    expect(eq(code[1], 5));
    expect(eq(out[1], "first\ntyped\n"));
    expect(fatal(static_cast<bool>(client->open_command(2, {"/bin/sh", "-c", "tty >/dev/null && echo on-a-terminal; exit 3"}, 24, 80, Json::object(), false))));
    pump(2);
    expect(fatal(static_cast<bool>(code.contains(2))));
    expect(eq(code[2], 3));
    expect(ne(out[2].find("on-a-terminal"), std::string::npos)) << out[2];
}};

