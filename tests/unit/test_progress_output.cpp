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

namespace {

using namespace xlings;
using State = ui::Work::State;

// A run of `count` packages: the first `done` are fetched, the next four on their way, the rest wait.
ui::Work run_of(int count, int done) {
    ui::Work work{.seconds = 12.0};
    for (int i = 0; i < count; ++i)
        work.items.push_back({.name = std::format("xim:package-with-a-long-name-{}@2026.12.22.{}", i, i),
                              .state = i < done ? State::Fetched : i < done + 4 ? State::Fetching : State::Waiting,
                              .total = 40e6, .have = i < done ? 40e6 : i < done + 4 ? 1e7 : 0,
                              .doing = i < done + 4 ? "github.com" : ""});
    return work;
}

std::vector<std::string> picture(const ui::Work& work, const screen::Room& room, std::string_view name) {
    return ui::Picture(name, 7).next(work, room, 1);
}

}  // namespace

// The region a terminal draws again counts its own lines to take them away, so none may be wider
// than the window, and they may not be more than it has (design 2026-12-22 V126).
UTest ProgressOutput__TheRegionFitsTheWindow{"ProgressOutput.TheRegionFitsTheWindow", [] {
    const auto work = run_of(90, 7);
    for (const auto set : {glyph::Set::Line, glyph::Set::Block, glyph::Set::Ascii})
        for (const auto [width, height] : {std::pair{24, 12}, {40, 12}, {60, 24}, {80, 24}, {120, 50}, {80, 5}})
            for (const std::string_view name : {"chomp", "stack", "ions", "bar", "plain"}) {
                const screen::Room room{.width = width, .height = height, .terminal = true, .icons = set};
                const auto drawn = ui::draw_work(work, room, picture(work, room, name), 7);
                expect(le(std::ranges::count(drawn, '\n'), std::max(height - 1, 2))) << width << "x" << height << " " << name << "\n" << drawn;
                for (const auto part : std::views::split(drawn, '\n'))
                    expect(le(prose::columns(std::string_view(part)), width)) << width << "x" << height << " " << name << ": " << std::string_view(part);
                if (width >= 40) expect(drawn.contains("7 of 90")) << drawn;
            }
}};

// A row keeps its place and its columns while its package goes from waiting to fetched (design 2026-12-23 D207).
UTest ProgressOutput__ARowKeepsItsColumns{"ProgressOutput.ARowKeepsItsColumns", [] {
    const screen::Room room{.width = 100, .height = 24, .terminal = true};
    const auto row = [&](State state, double have) {
        ui::Work work{.items = {{.name = "xim:one@1.0", .state = state, .total = 40e6, .have = have, .doing = "github.com"}, {.name = "xim:the-longer-name@1.0"}}, .seconds = 2.0};
        const auto drawn = ui::draw_work(work, room, {}, 0);
        return drawn.substr(drawn.find("xim:one"), drawn.find('\n', drawn.find("xim:one")) - drawn.find("xim:one"));
    };
    const auto half = row(State::Fetching, 2e7), full = row(State::Fetching, 4e7), fetched = row(State::Fetched, 4e7);
    expect(half.contains("50%")) << half;
    expect(eq(half.find("50%") + 3, full.find("100%") + 4)) << "a number grows to the left:\n" << half << "\n" << full;
    expect(eq(fetched.find("38.1 MB") + 7, half.find("50%") + 3)) << "the size stands where the percentage did:\n" << half << "\n" << fetched;
}};

// The share that is fetched, which the picture is, never goes back (design 2026-12-23 D206).
UTest ProgressOutput__TheWholeIsCountedInBytesOnceTheyAreKnown{"ProgressOutput.TheWholeIsCountedInBytesOnceTheyAreKnown", [] {
    ui::Work work{.items = {{.name = "a", .state = State::Fetched, .total = 30e6, .have = 30e6}, {.name = "b", .state = State::Fetching, .total = 10e6, .have = 0}}, .seconds = 1.0};
    expect(le(std::abs(work.fetched() - 0.75), 1e-9));
    work.items.push_back({.name = "c", .state = State::Waiting});   // of a size that is not known
    expect(le(std::abs(work.fetched() - 1.0 / 3), 1e-9)) << "until every size is known, the packages count alike";
    work.said = 0.5;
    expect(eq(work.fetched(), 0.5)) << "a share that was shown is kept until the work has passed it";
}};

// Without a word the picture is the bar of finished, current and waiting cells; `XLINGS_PROGRESS` names an
// animation, or `plain` for none. All of them are one row of one width, and an ASCII terminal has a bar of its own.
UTest ProgressOutput__APictureIsTheBarOrNamed{"ProgressOutput.APictureIsTheBarOrNamed", [] {
    const auto work = run_of(4, 2);
    const screen::Room dots{.width = 100, .height = 24, .terminal = true}, ascii{.width = 100, .height = 24, .terminal = true, .icons = glyph::Set::Ascii};
    const auto bar = picture(work, dots, "");
    expect(fatal(eq(bar.size(), std::size_t{1})));
    expect(eq(bar[0], std::string("⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄")));
    expect(eq(picture(work, dots, "bar"), bar));
    expect(eq(picture(work, dots, "another"), bar)) << "a word that names nothing is the bar, never chance";
    for (const std::string_view name : {"", "chomp", "stack", "ions"}) {
        const auto rows = picture(work, dots, name);
        expect(fatal(eq(rows.size(), std::size_t{1}))) << name;
        expect(eq(prose::columns(rows[0]), 20)) << name << ": " << rows[0];
        for (const auto& row : picture(work, ascii, name)) expect(std::ranges::all_of(row, [](unsigned char c) { return c < 0x80; })) << name << ": " << row;
    }
    expect(eq(picture(work, ascii, "").front(), std::string("############--------")));
    expect(picture(work, dots, "plain").empty());
    const screen::Room narrow{.width = 40, .height = 24, .terminal = true};
    expect(eq(ui::draw_work(work, narrow, picture(work, narrow, ""), 1), ui::draw_work(work, narrow, {}, 1))) << "a window without the room for both has the numbers";
}};

// The share counts what is fetched: an archive that was here already is no part of it (design 2026-12-25 §12.1).
UTest ProgressOutput__ACachedArchiveIsNoPartOfTheShare{"ProgressOutput.ACachedArchiveIsNoPartOfTheShare", [] {
    ui::Work work{.items = {{.name = "a", .state = State::Fetched, .cached = true},
                            {.name = "b", .state = State::Fetching, .total = 10e6, .have = 0},
                            {.name = "c", .state = State::Waiting}}, .seconds = 1.0};
    expect(eq(work.fetched(), 0.0)) << "one of three was here, and nothing is fetched yet";
    work.items[1].have = 5e6;
    work.items[2] = {.name = "c", .state = State::Fetching, .total = 10e6, .have = 0};
    expect(le(std::abs(work.fetched() - 0.25), 1e-9));
    const screen::Room room{.width = 120, .height = 24, .terminal = true};
    const auto drawn = ui::draw_work(work, room, {}, 1);
    expect(drawn.contains("25%  1 of 3  4.7 / 19.0 MB")) << drawn;
    // Nothing at all to fetch: the share is of the packages installed.
    ui::Work here{.items = {{.name = "a", .state = State::Done, .cached = true}, {.name = "b", .state = State::Busy, .cached = true}}, .seconds = 1.0};
    expect(eq(here.fetched(), 0.5));
}};

namespace {

constexpr double kMiB = 1024.0 * 1024.0;

// What the region shows at `width` columns without colour, `seconds` into the downloads.
std::string region_(const ui::Work& work, int width, std::uint64_t tick = 64) {
    const screen::Room room{.width = width, .height = 24, .terminal = true, .icons = glyph::Set::Line};
    return ui::draw_work(work, room, ui::Picture("", 7).next(work, room, tick), tick);
}

ui::Work one_() {
    return {.items = {{.name = "xim:gcc@16.1.0", .state = State::Fetching, .total = 75.4 * kMiB, .have = 39.4 * kMiB, .doing = "github.com"}}, .seconds = 6.4};
}

ui::Work five_() {
    return {.items = {{.name = "xim:binutils@2.45", .state = State::Done, .total = 10 * kMiB, .have = 10 * kMiB},
                      {.name = "xim:glibc@2.44", .state = State::Busy, .total = 20 * kMiB, .have = 20 * kMiB, .doing = "extracting 40%"},
                      {.name = "xim:linux-headers@6.17", .state = State::Fetched, .total = 5.4 * kMiB, .have = 5.4 * kMiB},
                      {.name = "xim:gcc@16.1.0", .state = State::Fetching, .total = 30 * kMiB, .have = 4 * kMiB, .doing = "github.com"},
                      {.name = "xim:gcc-runtime@16.1.0", .state = State::Waiting, .total = 10 * kMiB}},
            .seconds = 6.4};
}

}  // namespace

// The screens of a run, recorded: one package, several and one that failed, at four widths, on a terminal
// without colour (design 2026-12-25 §12.1, V15). The rows of the packages, and one row for all of them; the
// package that is installed is among the results above them.
UTest ProgressOutput__TheRecordedScreensOfARun{"ProgressOutput.TheRecordedScreensOfARun", [] {
    struct Screen { int width; std::string_view one, five, failing; };
    constexpr std::array<Screen, 4> kRecorded{{
        {40,
R"(    52%  xim:gcc@16.1.0  39.4 / 75.4 MB
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠈⠕ xim:gcc@16.1.0                 13%
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    52%  3 of 5  39.4 / 75.4 MB
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠕⠅ xim:gcc@16.1.0             30.0 MB
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    52%  3 of 5  39.4 / 75.4 MB
)"},
        {80,
R"(    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  xim:gcc@16.1.0  39.4 / 75.4 MB  6.1 MB/s
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB   extracting 40%
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠈⠕ xim:gcc@16.1.0                 13%   4.0 / 30.0 MB
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  5 s left
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB   extracting 40%
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠕⠅ xim:gcc@16.1.0             30.0 MB   failed
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  5 s left
)"},
        {120,
R"(    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  xim:gcc@16.1.0  39.4 / 75.4 MB  6.1 MB/s  5 s left
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB   extracting 40%
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠈⠕ xim:gcc@16.1.0                 13%   4.0 / 30.0 MB
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  5 s left
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB   extracting 40%
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠕⠅ xim:gcc@16.1.0             30.0 MB   failed
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  5 s left
)"},
        {200,
R"(    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  xim:gcc@16.1.0  39.4 / 75.4 MB  6.1 MB/s  5 s left
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB   extracting 40%
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠈⠕ xim:gcc@16.1.0                 13%   4.0 / 30.0 MB
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  5 s left
)",
R"( ⠈⠕ xim:glibc@2.44             20.0 MB   extracting 40%
 ⠢⠊ xim:linux-headers@6.17      5.4 MB
 ⠕⠅ xim:gcc@16.1.0             30.0 MB   failed
 ⠐⠂ xim:gcc-runtime@16.1.0     10.0 MB

    ⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  5 s left
)"},
    }};
    auto failing = five_();
    failing.items[3].state = State::Failed;
    failing.failed = true;
    for (const auto& screen : kRecorded) {
        expect(eq(region_(one_(), screen.width), std::string(screen.one))) << screen.width;
        expect(eq(region_(five_(), screen.width), std::string(screen.five))) << screen.width;
        expect(eq(region_(failing, screen.width), std::string(screen.failing))) << screen.width;
    }
}};

// Only the rows that differ are written: a terminal drops a selection whose cells are written, so a row
// that did not change gets no bytes at all.
UTest ProgressOutput__OnlyChangedRowsAreWritten{"ProgressOutput.OnlyChangedRowsAreWritten", clause{"PROGRESS-CHANGED-ROWS"}, [] {
    namespace screen = xlings::screen;
    expect(eq(screen::rewrite("a\nb\nc\n", "a\nb\nc\n"), std::string()));
    // Up to the first row, down to the one that changed, and below the region again.
    expect(eq(screen::rewrite("a\nb\nc\n", "a\nB\nc\n"), std::string("\033[3A\033[1B\r\033[KB\033[2B\r")));
    expect(eq(screen::rewrite("a\nb\n", "A\nB\n"), std::string("\033[2A\r\033[KA\033[1B\r\033[KB\033[1B\r")));
    // Rows that come are appended below; rows that go are erased from there on.
    expect(eq(screen::rewrite("a\n", "a\nb\n"), std::string("\033[1A\033[1B\r\033[Kb\n")));
    expect(eq(screen::rewrite("a\nb\n", "a\n"), std::string("\033[2A\033[1B\r\033[J")));
}};

// The numbers of the region are taken twice a second; what an item is, at once.
UTest ProgressOutput__NumbersArePacedAndStatesAreNot{"ProgressOutput.NumbersArePacedAndStatesAreNot", clause{"PROGRESS-CHANGED-ROWS"}, [] {
    namespace ui = xlings::ui;
    using State = ui::Work::State;
    ui::Picture picture("", 1);
    ui::Work work{.items = {{.name = "xim:one@1.0", .state = State::Fetching, .total = 100, .have = 10}}, .seconds = 1.0};
    expect(eq(picture.paced(work, 0).items.front().have, 10.0));
    work.items.front().have = 20;
    for (const std::uint64_t tick : {1, 4}) expect(eq(picture.paced(work, tick).items.front().have, 10.0)) << tick;
    expect(eq(picture.paced(work, 5).items.front().have, 20.0));
    work.items.front().have = 100;
    work.items.front().state = State::Busy;
    expect(eq(picture.paced(work, 6).items.front().have, 100.0)) << "a state is shown when it is reached";
    work.items.push_back({.name = "xim:two@1.0"});
    expect(eq(picture.paced(work, 7).items.size(), std::size_t{2}));
    // A region begun again counts its ticks from the start.
    work.items.front().have = 50;
    expect(eq(picture.paced(work, 0).items.front().have, 50.0));
}};
