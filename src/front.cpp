// What the library says, shown to a person: its lines, its diagnostics and its errors become the
// blocks of xlings.ui here, and nowhere else (docs/specs/terminal-output.md §3). A destination that is
// no person's terminal is not taken: the library writes its plain text there.
module xlings.cli;

import std;
import mcpplibs.cmdline;
import xlings.core.config;
import xlings.core.diag;
import xlings.core.log;
import luban.journal;
import xlings.runtime;
import xlings.terminal;
import xlings.ui;
import mcpplibs.cliui;

namespace xlings::cli {

namespace {

namespace cliui = mcpplibs::cliui;
namespace glyph = cliui::glyph;
namespace prose = cliui::prose;
namespace screen = cliui::screen;
using cliui::Mark;
using cliui::Message;
using screen::Stream;

// A tool's shim speaks seldom: reading the home's theme and icons is left until it does.
bool gLookDue_ = false;

bool drawn_(Stream stream) {
    const auto readers = ui::frontend().readers;
    if (gLookDue_ && (readers.out || readers.err)) load_configured_look_();
    return stream == Stream::Out ? readers.out : readers.err;
}

// `[xlings:store] gc refused` -- the tag names the program to a log; on its own terminal it is noise.
std::string_view untagged_(std::string_view text) {
    if (!text.starts_with("[xlings")) return text;
    const auto end = text.find("] ");
    return end == std::string_view::npos ? text : text.substr(end + 2);
}

bool show_line_(const log::Line& line) {
    const auto stream = line.err ? Stream::Err : Stream::Out;
    if (!drawn_(stream)) return false;
    using enum log::Form;
    const auto text = untagged_(line.text);
    const auto marked = [&](Mark mark) { ui::show_result(stream, mark, line.context.empty() ? std::string(text) : std::format("{}: {}", line.context, text)); };
    if (!line.shown.empty()) { ui::show_result(stream, Mark::Done, line.shown, line.note); return true; }
    switch (line.form) {
        case Log:
            if (text.starts_with("  ")) { ui::show_detail(stream, text.substr(2)); break; }   // goes on
            switch (line.level) {
                case log::Level::Debug: ui::show_detail(stream, std::format("[debug] {}", text)); break;
                case log::Level::Info:  marked(Mark::None); break;
                case log::Level::Warn:  marked(Mark::Warn); break;
                case log::Level::Error: marked(Mark::Failed); break;
            }
            break;
        case Text:    if (!text.empty()) ui::show_report_line(stream, text); break;
        case Detail:  ui::show_detail(stream, text); break;
        case Result:
        case Done:    ui::show_result(stream, Mark::Done, text); break;
        case Failed:  ui::show_result(stream, Mark::Failed, text); break;
        case Caution: ui::show_result(stream, Mark::Warn, text); break;
        case Current: ui::show_result(stream, Mark::Current, text); break;
        case Next:    ui::show_next(stream, text, line.note); break;
        case Total:   ui::show_total(stream, text); break;
        case Pulse: {
            constexpr int kAround = 12;   // the icon, and the seconds
            const bool narrow = !line.note.empty() && cliui::prose::columns(text) + kAround > screen::room().width;
            screen::status(std::string(narrow ? line.note : text), line.since);
            break;
        }
        case Step:    ui::show_step(text, line.note, line.step, line.of); break;
    }
    return true;
}

bool show_diagnostic_(const diag::Diagnostic& d) {
    const auto stream = d.level == diag::Level::Note ? Stream::Out : Stream::Err;
    if (!drawn_(stream)) return false;
    Message m{.mark = d.level == diag::Level::Error ? Mark::Failed : d.level == diag::Level::Warn ? Mark::Warn : Mark::None,
                  .summary = d.summary};
    if (!d.source.empty()) m.facts.push_back({"from", {{d.source}}});
    for (const auto& f : d.facts) m.facts.push_back({f.label, prose::read(f.value)});
    for (const auto& a : d.actions) m.next.push_back({a.command, a.label});
    if (d.nothingChanged) m.remarks.emplace_back("nothing was changed");
    ui::show_message(stream, m);
    return true;
}

}  // namespace

void show_error_(const ErrorEvent& e) {
    log::record(log::Level::Error, e.hint.empty() ? e.message : std::format("{}\n  {}", e.message, e.hint), [&] {
        if (!drawn_(Stream::Err)) return false;
        Message m{.mark = Mark::Failed, .summary = e.summary.empty() ? e.message : e.summary};
        for (const auto& [command, why] : e.next) m.next.push_back({command, why});
        for (const auto& [label, value] : e.facts) m.facts.push_back({label, prose::read(value)});
        if (e.facts.empty() && e.next.empty() && !e.hint.empty()) m.next.push_back({{}, e.hint});
        ui::show_message(Stream::Err, m);
        return true;
    });
}

void show_log_(const LogEvent& e) {
    if (e.passing && drawn_(Stream::Out)) { screen::status(e.message); return; }
    switch (e.level) {
        case LogLevel::debug: log::debug("{}", e.message); break;
        case LogLevel::info:  log::info("{}", e.message); break;
        case LogLevel::warn:  log::warn("{}", e.message); break;
        case LogLevel::error: log::error("{}", e.message); break;
    }
}

int say_usage_error_(const std::string& message, const std::string& command) {
    if (drawn_(Stream::Err)) ui::show_message(Stream::Err, {.mark = Mark::Failed, .summary = message, .next = {{command + " --help", "how it is used"}}});
    else screen::write(Stream::Err, screen::Kind::Message, std::format("{}{}\nxlings: see '{} --help'", message.starts_with("xlings") ? "" : "xlings: ", message, command));
    return 2;
}

// `xlings subos`: a command that only holds others, named without one of them.
int say_group_alone_(const spec::CommandSpec& group, const std::string& typed) {
    if (drawn_(Stream::Err)) {
        std::vector<ui::HelpOpt> commands;
        for (const auto& child : group.children) commands.push_back({child.name, child.description});
        ui::show_commands_of(typed, commands);
        return 2;
    }
    std::string message = std::format("{}: a subcommand is required", typed);
    std::size_t width = 0;
    for (const auto& child : group.children) width = std::max(width, child.name.size());
    for (const auto& child : group.children) message += std::format("\n  {:<{}}  {}", child.name, width, child.description);
    return say_usage_error_(message, typed);
}

std::optional<int> show_parse_error_(const mcpplibs::cmdline::ParseError& e) {
    if (!drawn_(Stream::Err)) return std::nullopt;
    const auto command = e.command.empty() ? std::string("xlings") : e.command;
    Message m{.mark = Mark::Failed, .summary = e.message};
    if (!e.hint.empty()) m.next.push_back({e.hint, "does that"});
    else for (const auto& name : e.suggestions) m.next.push_back({e.code == "unknown-option" ? name : std::format("{} {}", command, name), "the closest name"});
    m.next.push_back({command + " --help", "how it is used"});
    ui::show_message(Stream::Err, m);
    return 2;
}

// Resolve the frontend ONCE, here, from flag > config > auto -- the same precedence `mirror` uses:
// `home` false is the moment before the home is read, when only the flags and the terminal are known.
// An exit code when the flag names no mode.
std::optional<int> resolve_frontend_(const std::string& uiModeFlag, bool agent_mode, bool home) {
    std::optional<ui::UiMode> preferred;
    auto origin = ui::PreferenceOrigin::Config;
    if (!uiModeFlag.empty() && uiModeFlag != "auto") {
        origin = ui::PreferenceOrigin::Flag;
        preferred = ui::parse_mode(uiModeFlag);
        if (!preferred && home) {
            diag::emit({
                .code    = "cli.bad_ui_mode",
                .summary = std::format("'{}' is not a UI mode", uiModeFlag),
                .facts   = { { "valid", "cli, tui, auto" } },
                .actions = { { "set one", "xlings config --ui-mode tui" },
                             { "for one command", "xlings --ui-mode tui list" } },
            });
            return 2;
        }
    } else if (home && uiModeFlag.empty()) {
        preferred = ui::parse_mode(Config::ui_mode());
    }

    auto facts = cliui::mode::detect({.program = agent_mode});
    // Interactive prompting is OPT-IN (E2E-48, N3): a terminal is no sign that anybody is there, agents and
    // automation allocate one, and a choice blocks. `xlings config --interactive true` is the promise that
    // somebody will be at the keyboard, made once, by the person who would be.
    auto frontend = ui::resolve(preferred, origin, home && Config::tui_interactive().value_or(false), facts);
    // Degrading in silence is how a user concludes a setting does nothing.
    if (home && !frontend.degraded.empty()) {
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "ui.mode_degraded",
            .summary = std::format("using the {} frontend instead of {}", ui::to_string(frontend.mode()), ui::to_string(*preferred)),
            .facts   = { { "why", frontend.degraded } },
        });
    }
    ui::set_frontend(std::move(frontend));
    return std::nullopt;
}

void load_configured_look_() {
    gLookDue_ = false;
    load_configured_theme_();
    ui::set_icons(glyph::set_from_name(Config::icons()));   // `auto`, or a word it does not know: the theme's
}

void prepare_tool_front() {
    install_front_();
    const char* agent = std::getenv("XLINGS_AGENT_MODE");
    (void)resolve_frontend_({}, agent && std::string_view(agent) == "1", false);
    gLookDue_ = true;
}

void install_front_() {
    log::set_front(show_line_);
    diag::set_front(show_diagnostic_);
    // A phase that goes on is the region's; elsewhere it is said beside the command's output.
    luban::journal::set_announcer([](std::string_view text) {
        if (drawn_(Stream::Out)) screen::status(std::string(text));
        else log::aside("{}...", text);
    });
}

}  // namespace xlings::cli
