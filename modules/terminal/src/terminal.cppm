// How xlings talks to whoever runs it (docs/specs/terminal-output.md §1): which frontend speaks, what may be
// asked, and the look a person chose. What is drawn, and how, is mcpplibs.cliui's.
export module xlings.terminal;

import std;
export import mcpplibs.cliui.mode;
export import mcpplibs.cliui.glyph;

export namespace xlings::ui {

namespace mode = mcpplibs::cliui::mode;
namespace glyph = mcpplibs::cliui::glyph;

// Two frontends. A graphical one is a program of its own, and `interface` answers a program in records.
enum class UiMode {
    Cli,   // plain text: pipes, CI, --agent
    Tui,   // icons, colours and a region that is drawn again; never the full screen
};

[[nodiscard]] constexpr std::string_view to_string(UiMode m) { return m == UiMode::Tui ? "tui" : "cli"; }

// Nothing for `auto`, for no value and for a word that names no frontend.
[[nodiscard]] std::optional<UiMode> parse_mode(std::string_view s);

// Where a preference came from. `--ui-mode tui` typed for this run is a demand, and a demand that is not met is
// reported. A stored `uiMode` is a preference that every pipe leaves aside, which is no news.
enum class PreferenceOrigin { Flag, Config };

struct Frontend {
    mode::Readers readers {};    // a confirmation has a default and is asked wherever it can be answered (`ask`)
    // A choice blocks until a key is pressed, and a terminal is no sign that anybody is there to press it:
    // agents and CI allocate one. It is asked where the stored preference promises a person.
    bool select { false };
    std::string degraded {};     // why a demand was not met

    [[nodiscard]] UiMode mode() const { return readers.out ? UiMode::Tui : UiMode::Cli; }
};

// `facts.form` is set from `preferred`; `facts.program` is what `--agent` declares.
[[nodiscard]] Frontend resolve(std::optional<UiMode> preferred, PreferenceOrigin origin, bool interactive, mode::Facts facts);

// The process's answer, which the screen draws by (mcpplibs.cliui.screen).
void set_frontend(Frontend frontend);
[[nodiscard]] const Frontend& frontend();

// The icons of `xlings config --icons`; nullopt: the theme's.
void set_icons(std::optional<glyph::Set> icons);

}  // namespace xlings::ui

module :private;

import mcpplibs.cliui.screen;
import mcpplibs.cliui.theme;
import luban.platform;

namespace xlings::ui {

namespace {

namespace screen = mcpplibs::cliui::screen;
namespace theme = mcpplibs::cliui::theme;

// `XLINGS_THEME=dark|light` states the background; else the terminal is asked, then `COLORFGBG`.
theme::Background background_() {
    const auto stated = mode::process_environment("XLINGS_THEME").value_or("");
    if (stated == "dark") return theme::Background::Dark;
    if (stated == "light") return theme::Background::Light;
    if (const auto light = luban::platform::query_terminal_is_light()) return *light ? theme::Background::Light : theme::Background::Dark;
    return screen::background_of().value_or(theme::Background::Dark);
}

screen::Setup setup_() {
    auto setup = screen::detect();
    setup.background = background_;
    // Stated for a run whatever its destination: a test and a script choose the width of the text they compare.
    if (const auto width = mode::process_environment("XLINGS_TERM_WIDTH")) setup.width = screen::width_of(*width);
    return setup;
}

struct State {
    screen::Setup setup { setup_() };
    Frontend frontend {};
};

State& state_() {
    static State& state = *new State;
    return state;
}

}  // namespace

std::optional<UiMode> parse_mode(std::string_view s) {
    if (s == "cli") return UiMode::Cli;
    if (s == "tui") return UiMode::Tui;
    return std::nullopt;
}

Frontend resolve(std::optional<UiMode> preferred, PreferenceOrigin origin, bool interactive, mode::Facts facts) {
    using enum mode::Form;
    facts.form = !preferred ? Auto : *preferred == UiMode::Tui ? Rich : Plain;
    Frontend out{.readers = mode::readers(facts)};
    out.select = out.readers.ask && interactive;
    if (origin == PreferenceOrigin::Flag && preferred == UiMode::Tui && !out.readers.out)
        out.degraded = facts.program ? "--agent was passed, which implies plain text" : "stdout is not a terminal";
    return out;
}

void set_frontend(Frontend frontend) {
    auto& s = state_();
    s.setup.readers = frontend.readers;
    s.frontend = std::move(frontend);
    screen::set_up(s.setup);
}

const Frontend& frontend() { return state_().frontend; }

void set_icons(std::optional<glyph::Set> icons) {
    auto& s = state_();
    s.setup.icons = icons;
    screen::set_up(s.setup);
}

}  // namespace xlings::ui
