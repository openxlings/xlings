import std;
import xlings.ui;
import xlings.runtime.event;
import xlings.terminal.glyph;
import xlings.terminal.prose;
import xlings.terminal.screen;
import xlings.terminal.palette;
import xlings.terminal.uimode;
import luban.platform;
import xlings.core.xim.downloader;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace {

// What the frontend resolves to and whether it may redraw, asked the way the
// CLI asks it at startup: resolve the mode, then its capabilities.
bool redraws(std::optional<xlings::ui::UiMode> preferred, bool agent,
             const xlings::ui::Detected& env) {
    const auto mode = xlings::ui::resolve(
        preferred, xlings::ui::PreferenceOrigin::Flag, agent, env).mode;
    return xlings::ui::capabilities_of(mode, false, agent, env).cursorRewrite;
}

constexpr xlings::ui::Detected kTerminal{
    .stdoutIsTerminal = true, .stdinIsTerminal = true, .colorAllowed = true };

} // namespace

// One answer to "may this run redraw in place": the frontend's capability.
// The download renderer used to ask a second predicate that never looked at
// the UI mode, so `--ui-mode cli` -- documented as plain text -- still drew
// progress bars on a terminal. `self update` relies on that flag to keep the
// bars out of its child installs.
UTest ProgressOutput__AgentRedirectionAndCliModeDisableTtyRewrite{"ProgressOutput.AgentRedirectionAndCliModeDisableTtyRewrite", [] {
    expect(static_cast<bool>(redraws(std::nullopt, false, kTerminal)));
    expect(!static_cast<bool>(redraws(std::nullopt, true, kTerminal)));              // --agent
    expect(!static_cast<bool>(redraws(std::nullopt, false, xlings::ui::Detected{}))); // redirected
    expect(!static_cast<bool>(redraws(xlings::ui::UiMode::Cli, false, kTerminal)));  // --ui-mode cli
    expect(static_cast<bool>(redraws(xlings::ui::UiMode::Tui, false, kTerminal)));
}};

// NO_COLOR asks for no colour. Folding it into the cursor-rewrite decision
// left `NO_COLOR=1 xlings install llvm` on a real terminal with no feedback at
// all until the download finished -- a multi-minute silence that reads as a
// hang. The two questions are answered by two predicates.
UTest ProgressOutput__NoColorSuppressesColourButNotProgress{"ProgressOutput.NoColorSuppressesColourButNotProgress", [] {
    const auto* previous_term = std::getenv("TERM");
    const std::string saved_term = previous_term ? previous_term : "";
    luban::platform::set_env_variable("TERM", "xterm-256color");
    const auto* previous = std::getenv("NO_COLOR");
    const std::string saved = previous ? previous : "";

    luban::platform::set_env_variable("NO_COLOR", "1");
    expect(static_cast<bool>(xlings::palette::opted_out_()));
    // A terminal whose colour is opted out still redraws in place.
    xlings::ui::Detected noColour = kTerminal;
    noColour.colorAllowed = false;
    expect(static_cast<bool>(redraws(std::nullopt, false, noColour)));
    expect(!static_cast<bool>(xlings::ui::capabilities_of(
        xlings::ui::UiMode::Tui, false, false, noColour).color));

    // Present but empty is how a wrapper clears an inherited value; treating
    // it as an opt-out would make colour impossible to turn back on.
    luban::platform::set_env_variable("NO_COLOR", "");
    expect(!static_cast<bool>(xlings::palette::opted_out_()));

    // `--agent` does opt out of colour: that output is parsed by a machine.
    xlings::palette::set_plain(true);
    expect(static_cast<bool>(xlings::palette::opted_out_()));
    xlings::palette::set_plain(false);

    luban::platform::set_env_variable("NO_COLOR", saved);
    luban::platform::set_env_variable("TERM", saved_term);
}};

// Protocol 1.3: the producer bounds what it sends. The first event and then at
// most one per interval, the final event always and exactly once, nothing
// after it. Measured against a clock the test controls, not the wall clock.
UTest ProgressOutput__CoalescerSendsTheFirstOnePerIntervalAndTheFinalOnce{"ProgressOutput.CoalescerSendsTheFirstOnePerIntervalAndTheFinalOnce", [] {
    using namespace std::chrono_literals;
    xlings::xim::ProgressCoalescer c;
    const auto t0 = std::chrono::steady_clock::time_point{} + 1h;
    expect(static_cast<bool>(c.admit(false, t0)));
    expect(!static_cast<bool>(c.admit(false, t0 + 10ms)));
    expect(!static_cast<bool>(c.admit(false, t0 + 99ms)));
    expect(static_cast<bool>(c.admit(false, t0 + 100ms)));
    expect(!static_cast<bool>(c.admit(false, t0 + 150ms)));
    // The final one is never held back by the interval.
    expect(static_cast<bool>(c.admit(true, t0 + 151ms)));
    // A stream has one end: a second final, or anything later, is not sent.
    expect(!static_cast<bool>(c.admit(true, t0 + 152ms)));
    expect(!static_cast<bool>(c.admit(false, t0 + 1s)));
}};

// A thousand chunk reports in one second become at most eleven events: one per
// 100 ms and the final one. This is the index download's shape, which sent all
// thousand before 1.3.
UTest ProgressOutput__CoalescerBoundsAChunkStorm{"ProgressOutput.CoalescerBoundsAChunkStorm", [] {
    using namespace std::chrono_literals;
    xlings::xim::ProgressCoalescer c;
    const auto t0 = std::chrono::steady_clock::time_point{} + 1h;
    int sent = 0;
    for (int i = 0; i < 1000; ++i)
        if (c.admit(false, t0 + std::chrono::milliseconds(i))) ++sent;
    if (c.admit(true, t0 + 1000ms)) ++sent;
    expect(le(sent, 11));
    expect(ge(sent, 2));
}};

UTest ProgressOutput__BytesAreFormattedWithOneDecimal{"ProgressOutput.BytesAreFormattedWithOneDecimal", [] {
    expect(eq(xlings::ui::size_text(0), "0 B"));
    expect(eq(xlings::ui::size_text(512), "512 B"));
    expect(eq(xlings::ui::size_text(1536), "1.5 KB"));
    expect(eq(xlings::ui::size_text(6291456), "6.0 MB"));
    expect(eq(xlings::ui::size_text(3.5 * 1024 * 1024 * 1024), "3.5 GB"));
}};

// A destination that is no person's terminal gets plain lines: no cursor control and no carriage
// return, one line when a download starts and one when it ends, however many events tell of it.
UTest ProgressOutput__MilestonesArePlainLines{"ProgressOutput.MilestonesArePlainLines", [] {
    const auto event = [](int have, bool finished, double seconds) {
        return xlings::DataEvent{"download_progress", std::format(
            R"({{"stream":"packages","elapsedSec":{},"files":[{{"name":"fixture","totalBytes":2048,"downloadedBytes":{},"started":true,"finished":{},"success":{}}}]}})",
            seconds, have, finished, finished)};
    };
    luban::testkit::capture_stdout();
    for (const auto& e : {event(0, false, 0.0), event(512, false, 0.5), event(1024, false, 0.8), event(2048, true, 1.25)})
        expect(xlings::ui::show_event(e, {}));
    const auto output = luban::testkit::captured_stdout();
    expect(eq(output.find('\033'), std::string::npos));
    expect(eq(output.find('\r'), std::string::npos));
    expect(eq(std::ranges::count(output, '\n'), 2)) << output;
    expect(ne(output.find("fixture  2.0 KB\n"), std::string::npos)) << output;
    expect(ne(output.find("fixture  2.0 KB  1.2s\n"), std::string::npos)) << output;
}};

// The region a terminal draws again counts its own lines to take them away, so none may be wider
// than the window, and they may not be more than it has (design 2026-12-22 V126).
UTest ProgressOutput__TheRegionFitsTheWindow{"ProgressOutput.TheRegionFitsTheWindow", [] {
    using namespace xlings;
    std::vector<ui::Download> items;
    for (int i = 0; i < 90; ++i)
        items.push_back({.name = std::format("xim:package-with-a-long-name-{}@2026.12.22.{}", i, i), .total = 40e6, .have = i * 4e5, .started = i < 40, .finished = i < 7, .success = true});
    for (const auto set : {glyph::Set::Line, glyph::Set::Block, glyph::Set::Ascii})
        for (const auto [width, height] : {std::pair{24, 12}, {40, 12}, {60, 24}, {80, 24}, {120, 50}, {80, 4}}) {
            const screen::Room room{.width = width, .height = height, .terminal = true, .icons = set};
            const auto drawn = ui::draw_downloads(items, 12.0, room, 7);
            const auto lines = std::ranges::count(drawn, '\n');
            expect(le(lines, std::max(height - 2, 2))) << width << "x" << height;
            for (const auto part : std::views::split(drawn, '\n'))
                expect(le(prose::columns(std::string_view(part)), width)) << width << "x" << height << ": " << std::string_view(part);
            expect(drawn.contains("7/90")) << drawn;
        }
}};
