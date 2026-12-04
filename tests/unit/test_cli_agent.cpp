// The command line as an agent meets it (design 2026-11-27 §22): one declared
// tree is the parser's, every visible command states its effect and scope,
// and the sheets `--agent-skill-doc` prints agree with the binary.
#include <gtest/gtest.h>
import xlings.testkit;
#include "xlings/xtest.hpp"

import std;
import mcpplibs.cmdline;
import mcpplibs.cmdline.agent_skills;
import xlings.cli.spec;
import xlings.cli.cmdline;
import xlings.skills;

namespace cl = mcpplibs::cmdline;
namespace spec = xlings::cli::spec;

namespace {

cl::App app_() {
    auto app = xlings::cli::to_cmdline(spec::root(), "0.0.0");
    cl::agent_skills::install_default(app, xlings::skills::sheets);
    return app;
}

cl::ParseResult parse_(const cl::App& app, std::vector<std::string> words) {
    words.insert(words.begin(), "xlings");
    return app.parse_silent(std::span<const std::string>(words));
}

std::size_t passthrough_(std::vector<std::string_view> words) {
    return spec::passthrough_from(spec::root(), words);
}

}  // namespace

XTEST(CliAgent, TheSheetsAgreeWithTheTreeAndEveryCommandStatesItsEffectAndScope,
      .area = "cli", .covers = {"CLI-AGENT-SKILLS"}) {
    const auto app = app_();
    const auto problems = cl::agent_skills::check(app, xlings::skills::sheets,
        {.ascii_only = true, .max_lines = 100, .required_annotations = {"effect", "scope"}});
    for (const auto& line : problems) ADD_FAILURE() << line;
}

XTEST(CliAgent, TheDeclaredTreeIsTheParsersAndAUsageErrorNamesTheWayOn,
      .area = "cli", .covers = {"CLI-ONE-TREE"}) {
    const auto app = app_();
    // Every declared command parses, an alias included.
    ASSERT_TRUE(parse_(app, {"install", "jq", "-g", "-y"}));
    ASSERT_TRUE(parse_(app, {"subos", "ls"}));
    EXPECT_EQ(parse_(app, {"subos", "ls"})->command_path(), "subos.list");
    // `interface --version` is the command's, not the program's version.
    const auto iface = parse_(app, {"interface", "--version"});
    ASSERT_TRUE(iface);
    EXPECT_EQ(iface->command_path(), "interface");
    // A typo names the closest name; another manager's verb the command to type.
    const auto typo = parse_(app, {"subos", "lst"});
    ASSERT_FALSE(typo);
    EXPECT_EQ(typo.error().code, "unknown-command");
    EXPECT_EQ(typo.error().suggestions, (std::vector<std::string>{"list"}));
    const auto verb = parse_(app, {"uninstall", "jq"});
    ASSERT_FALSE(verb);
    EXPECT_EQ(verb.error().hint, "xlings remove");
    const auto agent = parse_(app, {"agent"});
    ASSERT_FALSE(agent);
    EXPECT_EQ(agent.error().hint, "xlings --agent-skill-doc");
    const auto option = parse_(app, {"install", "jq", "--globl"});
    ASSERT_FALSE(option);
    EXPECT_EQ(option.error().suggestions, (std::vector<std::string>{"--global"}));
    // The sheet stands in for the arguments, as --help does.
    EXPECT_TRUE(parse_(app, {"remove", "--agent-skill-doc"}));
}

XTEST(CliAgent, WhatFollowsATrailingArgumentIsTheProgramsOwn,
      .area = "cli", .covers = {"CLI-ONE-TREE"}) {
    const auto app = app_();
    // `script x.lua --help` hands --help to the script, in the parse and in
    // the words xlings reads as its own.
    const auto script = parse_(app, {"script", "x.lua", "--help", "-v"});
    ASSERT_TRUE(script) << script.error().message;
    EXPECT_EQ(passthrough_({"script", "x.lua", "--help", "-v"}), 2u);
    EXPECT_EQ(passthrough_({"-v", "script", "x.lua"}), 3u);
    EXPECT_EQ(passthrough_({"subos", "exec", "box", "grep", "-v", "x"}), 4u);
    EXPECT_EQ(passthrough_({"subos", "exec", "box", "--", "ls"}), 3u);
    EXPECT_EQ(passthrough_({"--ui-mode", "cli", "install", "jq"}), 4u);
    EXPECT_TRUE(parse_(app, {"subos", "exec", "box", "grep", "--color", "x"}));
}

XTEST(CliAgent, TheReferenceCarriesEffectAndScope, .area = "cli", .covers = {"CLI-AGENT-SKILLS"}) {
    const auto reference = spec::reference_json();
    for (const auto& command : reference["subcommands"]) {
        EXPECT_TRUE(command.contains("effect")) << command["name"];
        EXPECT_TRUE(command.contains("scope")) << command["name"];
    }
}

XTEST(CliAgent, TheExitStatusTableOfTheDocsIsTheRootSheets, .area = "cli", .covers = {"CLI-AGENT-SKILLS"}) {
    const auto statuses = [](std::string_view text) {
        std::vector<std::string> out;
        for (const auto line : std::views::split(text, '\n')) {
            const std::string_view row(line.begin(), line.end());
            if (!row.starts_with("| ") || row.size() < 3 || !std::isdigit(static_cast<unsigned char>(row[2]))) continue;
            out.emplace_back(row.substr(2, row.find(' ', 2) - 2));
        }
        return out;
    };
    std::string root;
    for (const auto& sheet : xlings::skills::sheets)
        if (std::string_view(sheet.key) == "root") root.assign(reinterpret_cast<const char*>(sheet.data), sheet.size);
    ASSERT_FALSE(root.empty());
    for (const auto* doc : {"docs/50-agents-and-machine-interface.md", "docs/zh/50-agents-and-machine-interface.md"}) {
        std::ifstream in(doc);
        ASSERT_TRUE(in) << doc << " (run from the repository root)";
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        EXPECT_EQ(statuses(text), statuses(root)) << doc;
    }
}

XTEST(CliAgent, TheRelatedCommandsOfEverySheetExist, .area = "cli", .covers = {"CLI-AGENT-SKILLS"}) {
    // The command network: what a sheet's `Related` names is a command of the
    // tree (or an option), so following a link never ends at nothing.
    for (const auto& sheet : xlings::skills::sheets) {
        const std::string_view text(reinterpret_cast<const char*>(sheet.data), sheet.size);
        const auto at = text.find("## Related");
        if (std::string_view(sheet.key) != "root") EXPECT_NE(at, std::string_view::npos) << sheet.key << " has no Related";
        if (at == std::string_view::npos) continue;
        const auto related = text.substr(at);
        for (std::size_t open = related.find('`'); open != std::string_view::npos;
             open = related.find('`', related.find('`', open + 1) + 1)) {
            const auto close = related.find('`', open + 1);
            if (close == std::string_view::npos) break;
            auto words = related.substr(open + 1, close - open - 1);
            if (words.starts_with("xlings ")) words.remove_prefix(7);
            const auto first = words.substr(0, words.find(' '));
            if (first.starts_with('-')) continue;
            const std::array<std::string_view, 1> path{first};
            EXPECT_NE(spec::find(path), nullptr) << "sheet " << sheet.key << " relates to `" << words << "`";
        }
    }
}
