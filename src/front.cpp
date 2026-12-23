// What the library says, shown to a person: its lines, its diagnostics and its errors become the
// blocks of xlings.ui here, and nowhere else (docs/specs/terminal-output.md §3). A destination that is
// no person's terminal is not taken: the library writes its plain text there.
module xlings.cli;

import std;
import ftxui;
import mcpplibs.cmdline;
import xlings.core.config;
import xlings.core.diag;
import xlings.core.log;
import luban.journal;
import xlings.runtime;
import xlings.terminal.palette;
import xlings.terminal.screen;
import xlings.terminal.glyph;
import xlings.terminal.theme;
import xlings.terminal.uimode;
import xlings.ui;

namespace xlings::cli {

namespace {

using screen::Stream;

// A tool's shim speaks seldom: reading the home's theme and icons is left until it does.
bool gLookDue_ = false;

bool drawn_(Stream stream) {
    const auto& caps = ui::current_capabilities();
    if (gLookDue_ && (caps.drawOut || caps.drawErr)) load_configured_look_();
    return stream == Stream::Out ? caps.drawOut : caps.drawErr;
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
    const auto marked = [&](ui::Mark mark) { ui::show_result(stream, mark, line.context.empty() ? std::string(text) : std::format("{}: {}", line.context, text)); };
    if (!line.shown.empty()) { ui::show_result(stream, ui::Mark::Done, line.shown, line.note); return true; }
    switch (line.form) {
        case Log:
            if (text.starts_with("  ")) { ui::show_detail(stream, text.substr(2)); break; }   // goes on
            switch (line.level) {
                case log::Level::Debug: ui::show_detail(stream, std::format("[debug] {}", text)); break;
                case log::Level::Info:  marked(ui::Mark::None); break;
                case log::Level::Warn:  marked(ui::Mark::Warn); break;
                case log::Level::Error: marked(ui::Mark::Failed); break;
            }
            break;
        case Text:    if (!text.empty()) ui::show_line(stream, text); break;
        case Detail:  ui::show_detail(stream, text); break;
        case Result:
        case Done:    ui::show_result(stream, ui::Mark::Done, text); break;
        case Failed:  ui::show_result(stream, ui::Mark::Failed, text); break;
        case Caution: ui::show_result(stream, ui::Mark::Warn, text); break;
        case Current: ui::show_result(stream, ui::Mark::Next, text); break;
        case Next:    ui::show_next(stream, text, line.note); break;
        case Total:   ui::show_total(stream, text); break;
        case Pulse:   screen::status(std::string(text)); break;
        case Step:    ui::show_step(text, line.note, line.step, line.of); break;
    }
    return true;
}

bool show_diagnostic_(const diag::Diagnostic& d) {
    const auto stream = d.level == diag::Level::Note ? Stream::Out : Stream::Err;
    if (!drawn_(stream)) return false;
    ui::Message m{.mark = d.level == diag::Level::Error ? ui::Mark::Failed : d.level == diag::Level::Warn ? ui::Mark::Warn : ui::Mark::None,
                  .summary = d.summary};
    if (!d.source.empty()) m.facts.push_back({"from", {{d.source}}});
    for (const auto& f : d.facts) m.facts.push_back({f.label, prose::read(f.value)});
    for (const auto& a : d.actions) m.next.emplace_back(a.command, a.label);
    if (d.nothingChanged) m.remarks.emplace_back("nothing was changed");
    ui::show_message(stream, m);
    return true;
}

}  // namespace

void show_error_(const ErrorEvent& e) {
    log::record(log::Level::Error, e.hint.empty() ? e.message : std::format("{}\n  {}", e.message, e.hint), [&] {
        if (!drawn_(Stream::Err)) return false;
        ui::Message m{.mark = ui::Mark::Failed, .summary = e.summary.empty() ? e.message : e.summary, .next = e.next};
        for (const auto& [label, value] : e.facts) m.facts.push_back({label, prose::read(value)});
        if (e.facts.empty() && e.next.empty() && !e.hint.empty()) m.next.emplace_back(std::string(), e.hint);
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
    if (drawn_(Stream::Err)) ui::show_message(Stream::Err, {.mark = ui::Mark::Failed, .summary = message, .next = {{command + " --help", "how it is used"}}});
    else screen::write(Stream::Err, screen::Kind::Message, std::format("{}{}\nxlings: see '{} --help'", message.starts_with("xlings") ? "" : "xlings: ", message, command));
    return 2;
}

std::optional<int> show_parse_error_(const mcpplibs::cmdline::ParseError& e) {
    if (!drawn_(Stream::Err)) return std::nullopt;
    const auto command = e.command.empty() ? std::string("xlings") : e.command;
    ui::Message m{.mark = ui::Mark::Failed, .summary = e.message};
    if (!e.hint.empty()) m.next.emplace_back(e.hint, "does that");
    else for (const auto& name : e.suggestions) m.next.emplace_back(e.code == "unknown-option" ? name : std::format("{} {}", command, name), "the closest name");
    m.next.emplace_back(command + " --help", "how it is used");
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

    const auto env = ui::detect();
    if (env.byAgent && !preferred) palette::set_plain(true);
    const auto resolved = ui::resolve(preferred, origin, agent_mode, env);
    // Degrading in silence is how a user concludes a setting does nothing.
    if (home && !resolved.degradedReason.empty()) {
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "ui.mode_degraded",
            .summary = std::format("using the {} frontend instead of {}",
                                   ui::to_string(resolved.mode),
                                   preferred ? ui::to_string(*preferred)
                                             : "tui"),
            .facts   = { { "why", resolved.degradedReason } },
        });
    }
    // Interactive prompting is OPT-IN, not on by default.
    //
    // The obvious default is "on for terminals", and it is wrong. E2E-48
    // (non_interactive_contract_test.sh, N3) locks down the reason: a pty
    // is not evidence that a human is there. Agents and automation
    // routinely allocate one, so "is this a terminal" selects the
    // BLOCKING branch for exactly the callers that cannot answer. That
    // picker was removed on purpose in 2026.7.30 and `--pick`, its
    // explicit door, was removed with it.
    //
    // A stored preference is different in kind: `xlings config
    // --interactive true` is a promise that somebody will be at the
    // keyboard, made once, by the person who would be. That is the signal
    // a tty never was.
    ui::set_current(resolved.mode,
                    ui::capabilities_of(resolved.mode,
                                        home && Config::tui_interactive().value_or(false),
                                        agent_mode, env));
    return std::nullopt;
}

void load_configured_look_() {
    gLookDue_ = false;
    load_configured_theme_();
    screen::set_icons(glyph::set_from_name(Config::icons()));   // `auto`, or a word it does not know: the theme's
}

void prepare_tool_front() {
    install_front_();
    const char* agent = std::getenv("XLINGS_AGENT_MODE");
    (void)resolve_frontend_({}, agent && std::string_view(agent) == "1", false);
    gLookDue_ = true;
}

void install_front_() {
    screen::set_size([] {
        const auto size = ftxui::Terminal::Size();
        return std::pair{size.dimx, size.dimy};
    });
    log::set_front(show_line_);
    diag::set_front(show_diagnostic_);
    // A phase that goes on is the region's; elsewhere it is said beside the command's output.
    luban::journal::set_announcer([](std::string_view text) {
        if (drawn_(Stream::Out)) screen::status(std::string(text));
        else log::aside("{}...", text);
    });
}

}  // namespace xlings::cli
