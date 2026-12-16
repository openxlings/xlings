module xlings.ui;

import std;
import ftxui;
import xlings.i18n;

namespace xlings::ui {

void help_section_(ftxui::Elements& rows, std::string_view heading,
                   std::span<const std::pair<std::string, std::string>> entries,
                   const layout::ColumnPlan& P, ftxui::Decorator nameStyle) {
    using namespace ftxui;
    if (entries.empty()) return;

    rows.push_back(text("  " + std::string(heading)) | bold | color(theme::text()));
    for (auto& [name, desc] : entries) {
        if (P.stacked) {
            for (auto& part : layout::wrap_to_width(
                     name, std::max(1, P.width - kHelpIndent))) {
                rows.push_back(text(std::string(kHelpIndent, ' ') + part) | nameStyle);
            }
            if (P.descW > 0 && !desc.empty()) {
                rows.push_back(text(std::string(kHelpIndent + kHelpGap, ' ')
                                    + layout::truncate_to_width(desc, P.descW))
                               | color(theme::text()));
            }
            continue;
        }
        Elements cells;
        cells.push_back(text(std::string(kHelpIndent, ' ')));
        cells.push_back(text(layout::pad_to_width(name, P.nameW)) | nameStyle);
        if (P.descW > 0 && !desc.empty()) {
            cells.push_back(text(std::string(kHelpGap, ' ')));
            cells.push_back(text(layout::truncate_to_width(desc, P.descW))
                            | color(theme::text()));
        }
        rows.push_back(hbox(std::move(cells)));
    }
    rows.push_back(text(""));
}

layout::ColumnPlan plan_help_(
        std::span<const std::span<const std::pair<std::string, std::string>>> sections,
        int titleW) {
    int nameMax = 0, descMax = 0;
    for (auto& sec : sections) {
        for (auto& [name, desc] : sec) {
            nameMax = std::max(nameMax, layout::display_width(name));
            descMax = std::max(descMax, layout::display_width(desc));
        }
    }
    return layout::plan_two_column(kHelpIndent, kHelpGap, nameMax, descMax, titleW);
}

void print_subcommand_help(std::string_view name, std::string_view description, std::span<const HelpArg> args, std::span<const HelpOpt> opts, std::span<const HelpOpt> subcmds) {
    using namespace ftxui;

    using Pair = std::pair<std::string, std::string>;

    std::vector<Pair> subEntries;
    for (auto& s : subcmds) subEntries.emplace_back(s.flag, s.desc);

    std::vector<Pair> argEntries;
    for (auto& a : args) {
        if (a.desc.empty()) continue;
        argEntries.emplace_back("<" + a.name + ">", a.desc);
    }

    std::vector<Pair> optEntries;
    for (auto& o : opts) optEntries.emplace_back(o.flag, o.desc);

    std::string usage = "    xlings " + std::string(name);
    if (!subcmds.empty()) usage += " [SUBCOMMAND]";
    if (!opts.empty()) usage += " [OPTIONS]";
    for (auto& a : args) {
        usage += a.required ? " <" + a.name + ">" : " [" + a.name + "]";
    }

    std::span<const Pair> sections[] = { subEntries, argEntries, optEntries };
    auto P = plan_help_(sections,
                        std::max({ layout::display_width(usage) + 2,
                                   layout::display_width(description) + 4,
                                   40 }));

    Elements rows;
    rows.push_back(text(""));

    // Title
    rows.push_back(hbox({
        text("  xlings ") | color(theme::muted()),
        text(std::string(name)) | theme::style::title(),
    }));
    rows.push_back(text(""));

    // Description
    if (!description.empty()) {
        for (auto& line : layout::wrap_to_width(description, std::max(1, P.width - 2))) {
            rows.push_back(text("  " + line) | color(theme::text()));
        }
        rows.push_back(text(""));
    }

    // USAGE
    rows.push_back(text("  " + std::string(i18n::tr("help.usage")))
                   | bold | color(theme::text()));
    rows.push_back(text(usage) | color(theme::muted()));
    rows.push_back(text(""));

    help_section_(rows, std::string(i18n::tr("help.subcommands")), subEntries, P,
                  bold | color(theme::alt()));
    help_section_(rows, std::string(i18n::tr("help.args")), argEntries, P,
                  bold | color(theme::alt()));
    help_section_(rows, std::string(i18n::tr("help.options")), optEntries, P,
                  color(theme::muted()));

    layout::print_rows(std::move(rows), P.width);
}

void print_help(std::string_view version, std::span<const HelpOpt> commands,
                std::span<const HelpOpt> options, std::size_t more) {
    using namespace ftxui;

    using Pair = std::pair<std::string, std::string>;
    // Names are literal, descriptions translated by the caller: `install` is
    // what you type, "Install packages" is what we say about it.
    std::vector<Pair> cmdEntries;
    for (const auto& c : commands) cmdEntries.emplace_back(c.flag, c.desc);
    std::vector<Pair> optEntries;
    for (const auto& o : options)
        optEntries.emplace_back(o.flag.starts_with("--") ? "    " + o.flag : o.flag, o.desc);

    // Section headings and prose go through `tr`; the command names, flag
    // names and the usage line's placeholders do not. What a reader can type
    // stays as it is -- translating `install` or `[OPTIONS]` would produce
    // help that does not describe this program.
    const std::string tagline(i18n::tr("help.tagline"));
    // Where an agent learns to use xlings (design 2026-11-27 §22.3 item 4):
    // the last line, in every language naming the same flag.
    const std::string agentLine(i18n::tr("help.agent_hint"));
    const std::string moreLine = more == 0 ? std::string()
        : std::format("{} {}", more, i18n::tr("help.more_commands"));
    const std::string_view kTagline = tagline;

    std::span<const Pair> sections[] = { cmdEntries, optEntries };
    auto P = plan_help_(sections,
                        std::max({ layout::display_width(kTagline) + 4,
                                   layout::display_width(agentLine) + 4,
                                   40 }));

    Elements rows;
    rows.push_back(text(""));
    rows.push_back(hbox({
        text("  xlings") | theme::style::title(),
        text(" " + std::string(version)) | color(theme::muted()),
    }));
    rows.push_back(text(""));
    for (auto& line : layout::wrap_to_width(kTagline, std::max(1, P.width - 2))) {
        rows.push_back(text("  " + line) | color(theme::text()));
    }
    rows.push_back(text(""));

    // USAGE
    rows.push_back(text("  " + std::string(i18n::tr("help.usage")))
                   | bold | color(theme::text()));
    rows.push_back(
        text("    xlings [OPTIONS] [SUBCOMMAND]") | color(theme::muted()));
    rows.push_back(text(""));

    help_section_(rows, std::string(i18n::tr("help.subcommands")), cmdEntries, P,
                  bold | color(theme::alt()));
    if (!moreLine.empty()) {
        for (auto& line : layout::wrap_to_width(moreLine, std::max(1, P.width - 4)))
            rows.push_back(text("    " + line) | color(theme::muted()));
        rows.push_back(text(""));
    }
    help_section_(rows, std::string(i18n::tr("help.options")), optEntries, P,
                  color(theme::muted()));

    for (auto& line : layout::wrap_to_width(agentLine, std::max(1, P.width - 2))) {
        rows.push_back(text("  " + line) | color(theme::text()));
    }
    rows.push_back(text(""));

    layout::print_rows(std::move(rows), P.width);
}

void print_tip(std::string_view message) {
    using namespace ftxui;
    int width = layout::fit_width(layout::display_width(message) + 6);
    Elements rows;
    auto lines = layout::wrap_to_width(message, std::max(1, width - 4));
    for (std::size_t i = 0; i < lines.size(); ++i) {
        rows.push_back(hbox({
            i == 0 ? (text("  " + std::string(theme::icon::info) + " ")
                      | color(theme::accent()))
                   : text("    "),
            text(lines[i]) | color(theme::muted()),
        }));
    }
    layout::print_rows(std::move(rows), width);
}

void print_note(std::string_view message) {
    using namespace ftxui;
    int width = layout::fit_width(layout::display_width(message) + 4);
    Elements rows;
    for (const auto& line : layout::wrap_to_width(message, std::max(1, width - 2)))
        rows.push_back(hbox({text("  "), text(line) | color(theme::muted())}));
    layout::print_rows(std::move(rows), width);
}

void print_usage(std::string_view usage) {
    using namespace ftxui;
    constexpr std::string_view kPrefix = "  Usage: ";
    int lead = static_cast<int>(kPrefix.size());
    int width = layout::fit_width(lead + layout::display_width(usage));
    Elements rows;
    auto lines = layout::wrap_to_width(usage, std::max(1, width - lead));
    for (std::size_t i = 0; i < lines.size(); ++i) {
        rows.push_back(hbox({
            i == 0 ? (text(std::string(kPrefix)) | color(theme::muted()))
                   : text(std::string(static_cast<std::size_t>(lead), ' ')),
            text(lines[i]) | color(theme::text()),
        }));
    }
    layout::print_rows(std::move(rows), width);
}

}
