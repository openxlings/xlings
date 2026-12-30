// The progress of a run as xlings says it: which frontend speaks, how often the producer sends, what the lines
// and the region hold. How a region is drawn is mcpplibs.cliui's to test.
import std;
import xlings.ui;
import xlings.runtime.event;
import xlings.terminal;
import luban.platform;
import xlings.core.xim.downloader;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace cliui = mcpplibs::cliui;
namespace screen = cliui::screen;

namespace {

using xlings::ui::PreferenceOrigin;
using xlings::ui::UiMode;

constexpr cliui::mode::Facts kTerminal{.in = true, .out = true, .err = true};

xlings::ui::Frontend resolved(std::optional<UiMode> preferred, cliui::mode::Facts facts, bool interactive = false,
                              PreferenceOrigin origin = PreferenceOrigin::Flag) {
    return xlings::ui::resolve(preferred, origin, interactive, facts);
}

cliui::mode::Facts agent() { auto facts = kTerminal; facts.program = true; return facts; }
cliui::mode::Facts piped() { auto facts = kTerminal; facts.out = false; return facts; }

}  // namespace

// `--ui-mode cli`, documented as plain text, once drew progress bars on a terminal: who draws is one answer.
UTest Frontend__WhoDraws{"Frontend.WhoDraws", [] {
    expect(resolved({}, kTerminal).mode() == UiMode::Tui);
    expect(resolved({}, agent()).mode() == UiMode::Cli);
    expect(resolved({}, piped()).mode() == UiMode::Cli);
    expect(resolved(UiMode::Cli, kTerminal).mode() == UiMode::Cli);
    auto by_agent = kTerminal;
    by_agent.by_agent = true;
    expect(resolved({}, by_agent).mode() == UiMode::Cli);
    expect(resolved(UiMode::Tui, by_agent).mode() == UiMode::Tui) << "what is asked for outranks who started it";
}};

// A demand that is not met is said; a stored preference that a pipe leaves aside is not news.
UTest Frontend__ADemandThatIsNotMetIsSaid{"Frontend.ADemandThatIsNotMetIsSaid", [] {
    expect(eq(resolved(UiMode::Tui, piped()).degraded, std::string("stdout is not a terminal")));
    expect(resolved(UiMode::Tui, agent()).degraded.starts_with("--agent"));
    expect(resolved(UiMode::Tui, piped(), false, PreferenceOrigin::Config).degraded.empty());
    expect(resolved(UiMode::Tui, kTerminal).degraded.empty());
    expect(resolved(UiMode::Cli, piped()).degraded.empty());
}};

// A confirmation has a default and is asked wherever it can be answered; a choice blocks, and is asked where a
// person promised to be there (E2E-48).
UTest Frontend__WhatMayBeAsked{"Frontend.WhatMayBeAsked", [] {
    expect(resolved({}, kTerminal).readers.ask);
    expect(resolved({}, piped()).readers.ask) << "`xlings install foo | tee log` has a person at the keyboard";
    expect(!resolved({}, agent()).readers.ask);
    expect(!resolved({}, kTerminal).select);
    expect(resolved({}, kTerminal, true).select);
    expect(!resolved({}, agent(), true).select);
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

namespace {

// What show_event writes for a person at a terminal of 80 columns.
struct Shown {
    std::string text;
    Shown() {
        screen::release();
        screen::set_up({.readers = {.out = true, .err = true, .ask = true}, .icons = cliui::glyph::Set::Line,
                        .size = [] { return std::pair{80, 24}; },
                        .write = [this](screen::Stream, std::string_view piece) { text += piece; }});
    }
    ~Shown() { screen::live_end(); screen::release(); screen::set_up({}); }
    std::string now() { std::lock_guard guard(screen::output_mutex()); return text; }
    bool eventually(std::string_view piece) {
        for (int i = 0; i < 4000; ++i, std::this_thread::sleep_for(std::chrono::milliseconds(5)))
            if (now().contains(piece)) return true;
        return false;
    }
};

xlings::DataEvent downloads(int have) {
    return {"download_progress", std::format(
        R"({{"stream":"packages","elapsedSec":2.0,"files":[{{"name":"xim:one@1.0","totalBytes":4194304,"downloadedBytes":{},"started":true,"sourceHost":"github.com"}},{{"name":"xim:two@2.0","totalBytes":4194304,"downloadedBytes":0,"started":true,"sourceHost":"github.com"}}]}})", have)};
}

}  // namespace

// On a terminal the same events are the region: a row for each package and one for all of them, in xlings' words.
// A row that did not change gets no bytes, so what a person has selected in it stays selected.
UTest ProgressOutput__ARowThatDidNotChangeIsNotWritten{"ProgressOutput.ARowThatDidNotChangeIsNotWritten", clause{"PROGRESS-CHANGED-ROWS"}, [] {
    Shown shown;
    expect(xlings::ui::show_event(downloads(1048576), {}));
    expect(fatal(shown.eventually("0 of 2"))) << shown.now();
    const auto first = shown.now();
    expect(first.contains("xim:one@1.0")) << first;
    expect(first.contains("connecting to github.com")) << first;
    expect(xlings::ui::show_event(downloads(3145728), {}));
    expect(fatal(shown.eventually("75%"))) << shown.now();
    const auto later = shown.now().substr(first.size());
    expect(!later.contains("\033[J")) << "the region is not erased whole";
}};
