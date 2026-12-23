module xlings.ui;

import std;
import ftxui;
import xlings.terminal.glyph;
import xlings.terminal.prose;
import xlings.terminal.screen;
import xlings.i18n;

namespace xlings::ui {

// The block around the rows, per theme. See theme::SelectorStyle.
//
// `Framed` is the one case where a border is not noise: on a projector or in
// sunlight the boundary is what keeps the widget legible, which is the whole
// premise of `high-contrast`. It is drawn in `accent`, never in `border` --
// that slot is #334155 on the dark palette, about 1.6:1 against the surface,
// and painting the frame with it was the original complaint.
ftxui::Element selector_frame_(std::string_view title, ftxui::Element rows) {
    using namespace ftxui;
    const auto style = theme::selector();

    if (style == theme::SelectorStyle::Framed) {
        return vbox({
            text(" " + std::string(title)) | bold | color(theme::accent()),
            separator() | color(theme::accent()),
            std::move(rows),
        }) | borderHeavy | color(theme::accent())
           | size(WIDTH, LESS_THAN, 72);
    }

    if (style == theme::SelectorStyle::Plain) {
        // No glyph in the title either: `mono` is asking for text.
        return vbox({
            text("    " + std::string(title)) | bold,
            std::move(rows),
            text("    " + std::string(i18n::tr("ui.select_keys"))),
        });
    }

    return vbox({
        text("    " + std::string(title)) | bold,
        std::move(rows),
        text("    " + std::string(i18n::tr("ui.select_keys"))) | color(theme::muted()),
    });
}

std::optional<int>
select_option(std::string_view title, std::span<const std::pair<std::string, std::string>> items, std::string_view done_label, int default_idx) {
    using namespace ftxui;

    if (items.empty()) return std::nullopt;
    screen::ask(screen::Stream::Out);

    int selected = (default_idx >= 0 && default_idx < static_cast<int>(items.size()))
        ? default_idx : 0;
    bool confirmed { false };

    // Build labels: "name   description"
    std::vector<std::string> labels;
    labels.reserve(items.size() + (done_label.empty() ? 0 : 1));
    int nameW = 24;
    for (auto& [name, desc] : items) {
        nameW = std::max(nameW, prose::columns(name));
    }
    for (auto& [name, desc] : items) {
        labels.push_back(prose::pad(name, nameW) + desc);
    }
    if (!done_label.empty()) {
        labels.push_back(std::string(done_label));
    }

    MenuOption menu_opt;
    // ftxui tracks the SELECTED entry and the FOCUSED one separately; the
    // marker below draws from `focused`, which starts at 0 regardless of what
    // `selected` was initialised to. Without this the cursor opens on the
    // newest version while "(current)" sits two rows down -- the picker would
    // be pointing away from where the user is.
    menu_opt.focused_entry = selected;
    menu_opt.entries_option.transform = [](const EntryState& state) {
        // Three shapes, chosen by the active theme -- see
        // theme::SelectorStyle for why decoration belongs to the theme and
        // not to this widget.
        switch (theme::selector()) {
            case theme::SelectorStyle::Plain: {
                // No glyph, no accent: on a monochrome terminal neither
                // survives, and `mono` exists precisely for those.
                auto e = text((state.focused ? "  > " : "    ") + state.label);
                return state.focused ? (e | bold) : e;
            }
            case theme::SelectorStyle::Framed: {
                // Inverted, which paints the full row -- deliberately, here:
                // a bar is exactly what stays legible on a projector.
                auto e = text("   " + state.label + " ");
                return state.focused ? (e | bold | inverted) : (e | color(theme::text()));
            }
            case theme::SelectorStyle::Inline:
            default: {
                const auto here = " " + std::string(glyph::icon(screen::room().icons, glyph::Icon::Next)) + " ";
                auto e = text((state.focused ? here : "    ") + state.label);
                return state.focused ? (e | bold | color(theme::accent()))
                                     : (e | color(theme::text()));
            }
        }
    };
    auto menu = Menu(&labels, &selected, menu_opt);
    // Inline, NOT full-screen.
    //
    // A widget that takes over the terminal cannot appear in a CI log, cannot
    // be piped, and has to restore the screen on every exit path including a
    // signal. Staying in the scrollback removes all of that: the block is
    // drawn, answered, collapsed to its result, and the history above it is
    // untouched.
    auto screen = ScreenInteractive::TerminalOutput();

    auto component = CatchEvent(menu, [&](ftxui::Event event) {
        if (event == ftxui::Event::Return) {
            confirmed = true;
            screen.Exit();
            return true;
        }
        if (event == ftxui::Event::Escape || event == ftxui::Event::Character('q')) {
            screen.Exit();
            return true;
        }
        return false;
    });

    screen.Loop(Renderer(component, [&] {
        return selector_frame_(title,
            component->Render() | vscroll_indicator | frame
                | size(HEIGHT, LESS_THAN, 15));
    }));

    if (!confirmed) return std::nullopt;

    // "done" item selected
    if (!done_label.empty() && selected == static_cast<int>(items.size())) {
        return -1; // sentinel for "done"
    }

    if (selected >= 0 && selected < static_cast<int>(items.size())) {
        return selected;
    }
    return std::nullopt;
}

std::optional<bool> confirm(std::string_view message, bool defaultYes) {
    // stderr, not stdout: a question is not output. In `xlings install foo > log` it would stand in the
    // file, and the terminal would show a process that appears to hang.
    using screen::Stream;
    const auto room = screen::room(Stream::Err);
    const std::string choice = defaultYes ? " [Y/n] " : " [y/N] ";
    screen::ask(Stream::Err, prose::paint(lead(Mark::Next, room), room.color)
                                 + prose::paint({{std::string(message)}, {choice, Role::Muted}}, room.color));
    std::string input;
    // The end of input is not the default: nobody said anything, and answering for them would install
    // or refuse something in silence. The caller reports that nothing happened.
    if (!std::getline(std::cin, input)) return std::nullopt;
    if (input.empty()) return defaultYes;
    return input[0] == 'y' || input[0] == 'Y';
}

}
