// The agent contract (C13 + T4, design §13.3): with the audience declared as
// an agent, no command waits for input -- on a pseudo-terminal where nobody
// types, every command finishes. A command that needs an answer it was not
// given refuses with exit 2 and says which flag gives it.
//
// The scan walks the CLI's own spec (`--command-reference-json`), so a
// command added later is scanned without anyone remembering to add it here.
import xlings.test.support;
import std;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

namespace {

// Commands that reach the network (the index, a download) are out of a
// hermetic scan; they get the same treatment on the network lane.
const std::set<std::string> kNetwork{
    "install", "update", "search", "info", "why", "self install", "self update", "self init",
    "index list", "index use", "self doctor", "subos runtime", "use"};

std::vector<std::pair<std::string, std::vector<std::string>>> leaf_commands(const tk::Home& home) {
    auto r = home.xlings({"--command-reference-json"});
    auto root = nlohmann::json::parse(r.out, nullptr, false);
    std::vector<std::pair<std::string, std::vector<std::string>>> out;
    std::function<void(const nlohmann::json&, std::vector<std::string>)> walk =
        [&](const nlohmann::json& n, std::vector<std::string> path) {
            if (n["name"] != "xlings") path.push_back(n["name"].get<std::string>());
            const auto kids = n.value("subcommands", nlohmann::json::array());
            if (kids.empty()) {
                std::vector<std::string> args = path;
                for (auto& a : n["arguments"]) {
                    if (!a.value("required", false)) continue;
                    // Instance names get the instance that exists; the rest a placeholder.
                    args.push_back(path.front() == "subos" && a["name"] == "name" ? "box" : "x");
                }
                std::string joined;
                for (auto& p : path) joined += (joined.empty() ? "" : " ") + p;
                out.emplace_back(joined, args);
            }
            for (auto& k : kids) walk(k, path);
        };
    if (!root.is_discarded()) walk(root, {});
    return out;
}

tk::RunResult agent_on_pty(const tk::Home& home, std::vector<std::string> args,
                           std::map<std::string, std::string> extra = {}) {
    tk::RunOptions o;
    o.argv = std::move(args);
    o.env = std::move(extra);
    o.env["XLINGS_AGENT_MODE"] = "1";
    o.pty = true;                       // a terminal, and nobody at it
    o.timeout = std::chrono::seconds(30);
    return home.xlings(o);
}

}  // namespace

Suite AgentContract__NoCommandWaitsForInput{"AgentContract.NoCommandWaitsForInput", tag{"area:cli"}, tag{"slow"}, clause{"AGENT-NO-PROMPT"}, cap::pty, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("agent-scan");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    // Without a backend, `subos start` would go and fetch one -- the network,
    // not a question. Seeded, it runs here; not seedable, it is skipped.
    const bool backend = home.seed_sandbox_backend() && !tk::probe("sandbox");
    auto commands = leaf_commands(home);
    expect(fatal(gt(commands.size(), 20u))) << "the spec walk found too little";
    std::size_t scanned = 0;
    for (auto& [path, args] : commands) {
        if (kNetwork.contains(path)) continue;
        if (path == "subos remove" || path == "self uninstall") continue;   // below, on purpose
        if (path == "subos start" && !backend) continue;
        auto r = agent_on_pty(home, args);
        if (path == "subos start") (void)home.xlings({"subos", "stop", "box"});
        expect(!static_cast<bool>(r.timed_out)) << "`xlings " << path << "` waited for input in agent mode\n"
                                  << r.transcript();
        ++scanned;
    }
    expect(gt(scanned, 15u));
}};

Suite AgentContract__AMissingConfirmationRefusesWithExit2AndDeletesNothing{"AgentContract.AMissingConfirmationRefusesWithExit2AndDeletesNothing", tag{"area:cli"}, tag{"medium"}, clause{"EXIT-2-CONFIRM"}, clause{"AGENT-NO-PROMPT"}, clause{"UX-AGENT-NO-PROMPT"}, cap::pty, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("agent-confirm");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto r = agent_on_pty(home, {"subos", "remove", "box"});
    expect(!static_cast<bool>(r.timed_out)) << r.transcript();
    expect(eq(r.exit_code, 2)) << r.transcript();
    // The answer is spelled: the flag that gives it.
    expect(ne(r.transcript().find("-y"), std::string::npos)) << r.transcript();
    expect(static_cast<bool>(fs::exists(home.dir() / "subos" / "box")));
    expect(eq(agent_on_pty(home, {"subos", "remove", "box", "-y"}).exit_code, 0));
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos" / "box")));
}};

Suite AgentContract__TheAudienceIsDeclaredByTheEnvironmentToo{"AgentContract.TheAudienceIsDeclaredByTheEnvironmentToo", tag{"area:cli"}, tag{"medium"}, clause{"AGENT-DECLARED"}, cap::pty, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("agent-declared");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    // An interactive shell is the one entry that waits by design: an agent is
    // told what to run instead, and nothing starts.
    auto r = agent_on_pty(home, {"subos", "use", "box"});
    expect(!static_cast<bool>(r.timed_out));
    expect(eq(r.exit_code, 2)) << r.transcript();
    expect(ne(r.out.find("subos exec box"), std::string::npos)) << r.transcript();
    // XLINGS_AGENT_MODE=0 declares a human: the same command is not refused
    // for being interactive (it fails later, here, for having no terminal
    // shell -- what matters is the refusal above is gone).
    tk::RunOptions human;
    human.argv = {"subos", "use", "box", "--cmd", "true"};
    human.env = {{"XLINGS_AGENT_MODE", "0"}};
    expect(eq(home.xlings(human).exit_code, 0));
}};

Suite AgentContract__AChoiceWithoutADefaultIsAnErrorWithCandidates{"AgentContract.AChoiceWithoutADefaultIsAnErrorWithCandidates", tag{"area:cli"}, tag{"medium"}, clause{"AGENT-CANDIDATES"}, cap::pty, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("agent-candidates");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "new", "box-a"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "box-b"}).exit_code, 0)));
    auto r = agent_on_pty(home, {"subos", "exec", "box", "--", "true"});
    expect(!static_cast<bool>(r.timed_out));
    expect(eq(r.exit_code, 125)) << r.transcript();
    expect(ne(r.out.find("box-a"), std::string::npos)) << r.transcript();
    expect(ne(r.out.find("box-b"), std::string::npos)) << r.transcript();
}};

Suite AgentContract__TheDeclarationReachesTheXlingsInsideASandbox{"AgentContract.TheDeclarationReachesTheXlingsInsideASandbox", tag{"area:cli"}, tag{"medium"}, clause{"AGENT-ENV-PROPAGATES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("agent-inside");
    home.seed_sandbox_backend();
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto r = home.xlings({"--agent", "subos", "exec", "box", "--sandbox", "--",
                          "/bin/sh", "-c", "echo mode=$XLINGS_AGENT_MODE"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(ne(r.out.find("mode=1"), std::string::npos)) << r.transcript();
}};
