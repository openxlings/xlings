module xlings.ui;

import std;
import xlings.i18n;
import xlings.terminal.prose;

namespace xlings::ui {

namespace {

// The long names stand under each other: one without a short name is set in by the width of one.
std::vector<HelpOpt> flags_(std::span<const HelpOpt> options) {
    const bool shorts = std::ranges::any_of(options, [](const HelpOpt& o) { return o.flag.starts_with('-') && !o.flag.starts_with("--"); });
    std::vector<HelpOpt> out(options.begin(), options.end());
    for (auto& o : out)
        if (shorts && o.flag.starts_with("--")) o.flag.insert(0, 4, ' ');
    return out;
}

}  // namespace

std::string help_text(std::string_view title, std::string_view version, std::string_view description, std::string_view usage,
                      std::span<const std::pair<std::string, std::vector<HelpOpt>>> sections, std::string_view closing, const Room& room) {
    const auto indent = lead(Mark::None, room);
    std::string out = line(indent, {{std::string(title), Role::Plain, true}, {version.empty() ? "" : " " + std::string(version), Role::Muted}}, room);
    if (!description.empty()) out += line(indent, {{std::string(description)}}, room);
    out += "\n" + line(indent, {{std::string(i18n::tr("help.usage")), Role::Plain, true}}, room);
    out += line(indent, {{std::string(usage), Role::Accent}}, room);
    // One name column for the page, so that the descriptions of every section stand under each other.
    Rows page{.columns = {{Overflow::Keep}, {Overflow::Wrap}}};
    for (const auto& [heading, entries] : sections) {
        if (entries.empty()) continue;
        page.rows.push_back({.heading = heading});
        for (const auto& e : entries) page.rows.push_back({.cells = {{{e.flag, Role::Accent}}, {{e.desc}}}});
    }
    if (!page.rows.empty()) out += "\n" + draw(page, room);
    if (!closing.empty()) out += "\n" + line(indent, {{std::string(closing), Role::Muted}}, room);
    return out;
}

void print_subcommand_help(std::string_view name, std::string_view description, std::span<const HelpArg> args,
                           std::span<const HelpOpt> opts, std::span<const HelpOpt> subcmds) {
    std::vector<HelpOpt> arguments;
    for (const auto& a : args)
        if (!a.desc.empty()) arguments.push_back({"<" + a.name + ">", a.desc});
    std::string usage = "xlings " + std::string(name);
    if (!subcmds.empty()) usage += " [SUBCOMMAND]";
    if (!opts.empty()) usage += " [OPTIONS]";
    for (const auto& a : args) usage += a.required ? " <" + a.name + ">" : " [" + a.name + "]";
    const std::array<std::pair<std::string, std::vector<HelpOpt>>, 3> sections{{
        {std::string(i18n::tr("help.subcommands")), {subcmds.begin(), subcmds.end()}},
        {std::string(i18n::tr("help.args")), std::move(arguments)},
        {std::string(i18n::tr("help.options")), flags_(opts)},
    }};
    screen::write(screen::Stream::Out, screen::Kind::Text,
                  help_text("xlings " + std::string(name), {}, description, usage, sections, {}, screen::room()));
}

// What a person can type -- a command's name, a flag, the placeholders of the usage line -- is never
// translated; the headings and the sentences are.
void print_help(std::string_view version, std::span<const HelpOpt> commands, std::span<const HelpOpt> options, std::size_t more) {
    const std::array<std::pair<std::string, std::vector<HelpOpt>>, 2> sections{{
        {std::string(i18n::tr("help.subcommands")), {commands.begin(), commands.end()}},
        {std::string(i18n::tr("help.options")), flags_(options)},
    }};
    // Where an agent learns to use xlings stands last (design 2026-11-27 §22.3 item 4).
    std::string closing(i18n::tr("help.agent_hint"));
    if (more > 0) closing = std::format("{} {}\n{}", more, i18n::tr("help.more_commands"), closing);
    screen::write(screen::Stream::Out, screen::Kind::Text,
                  help_text("xlings", version, i18n::tr("help.tagline"), "xlings [OPTIONS] [SUBCOMMAND]", sections, closing, screen::room()));
}

}  // namespace xlings::ui
