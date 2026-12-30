// The help of xlings and of each command, as pages of mcpplibs.cliui. What a person can type (a command's name,
// a flag, the placeholders of the usage line) is never translated; the headings and the sentences are.
module xlings.ui;

import std;
import xlings.i18n;

namespace xlings::ui {

using namespace mcpplibs::cliui;

namespace {

std::string word_(std::string_view key) { return std::string(i18n::tr(key)); }

help::Group group_(std::string_view heading, std::span<const HelpOpt> entries) {
    help::Group group{.heading = word_(heading)};
    for (const auto& e : entries) group.entries.push_back({.syntax = e.flag, .text = e.desc});
    return group;
}

}  // namespace

void print_subcommand_help(std::string_view name, std::string_view description, std::span<const HelpArg> args,
                           std::span<const HelpOpt> opts, std::span<const HelpOpt> subcmds) {
    std::vector<HelpOpt> arguments;
    for (const auto& a : args)
        if (!a.desc.empty()) arguments.push_back({"<" + a.name + ">", a.desc});
    std::string usage = "xlings " + std::string(name);
    if (!subcmds.empty()) usage += " [SUBCOMMAND]";
    if (!opts.empty()) usage += " [OPTIONS]";
    for (const auto& a : args) usage += a.required ? " <" + a.name + ">" : " [" + a.name + "]";
    show(help::Page{.title = "xlings " + std::string(name), .about = std::string(description),
                    .usage_heading = word_("help.usage"), .usage = {usage},
                    .groups = {group_("help.subcommands", subcmds), group_("help.args", arguments)},
                    .options = {group_("help.options", opts)}},
         screen::Kind::Text);
}

void show_commands_of(std::string_view command, std::span<const HelpOpt> subcmds) {
    show(Message{.mark = Mark::Failed, .summary = std::format("{} takes a command", command)}, screen::Kind::Message, screen::Stream::Err);
    show(help::Page{.groups = {group_("help.subcommands", subcmds)},
                    .next = {{std::format("{} <command> --help", command), "what one takes"}}},
         screen::Kind::Text, screen::Stream::Err);
}

void print_help(std::string_view version, std::span<const HelpOpt> commands, std::span<const HelpOpt> options, std::size_t more) {
    std::vector<Command> next;
    if (more > 0) next.push_back({"xlings --help --all", prose::fill(i18n::tr("help.more_commands"), {std::to_string(more)})});
    // Where an agent learns to use xlings stands last (design 2026-11-27 §22.3 item 4).
    next.push_back({"xlings --agent-skill-doc", word_("help.agent_hint")});
    show(help::Page{.title = "xlings", .version = std::string(version), .about = word_("help.tagline"),
                    .usage_heading = word_("help.usage"), .usage = {"xlings [OPTIONS] [SUBCOMMAND]"},
                    .groups = {group_("help.subcommands", commands)}, .options = {group_("help.options", options)},
                    .next = std::move(next)},
         screen::Kind::Text);
}

}  // namespace xlings::ui
