// What a person sees is made of blocks, and a block is a pure function of the room it is drawn in
// (docs/specs/terminal-output.md §3, design 2026-12-22 V121 to V124 and V128, 2026-12-23 V132 to V135).
import std;
import xlings.ui;
import xlings.terminal.glyph;
import xlings.terminal.prose;
import xlings.terminal.screen;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using namespace xlings;
using ui::Mark;
using ui::Overflow;

namespace {

constexpr std::array<int, 5> kWidths{24, 40, 60, 80, 120};

screen::Room window(int width, glyph::Set icons = glyph::Set::Line, bool color = false) {
    return {.width = width, .height = 24, .terminal = true, .color = color, .icons = icons};
}

std::vector<std::string> lines(std::string_view text) {
    std::vector<std::string> out;
    for (const auto part : std::views::split(text, '\n')) out.emplace_back(std::string_view(part));
    if (!out.empty() && out.back().empty()) out.pop_back();
    return out;
}

// The words of a drawing, without where it breaks: what must be the same at every width.
std::string words(std::string_view drawn) {
    std::string out;
    for (const char c : drawn) if (c != ' ' && c != '\n') out += c;
    return out;
}

std::string uncoloured(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\033') { i = text.find('m', i); continue; }
        out += text[i];
    }
    return out;
}

ui::Message refusal() {
    return {.mark = Mark::Failed,
            .summary = "ninja is 1.12.1 in this SubOS's declaration, so 9.9 would not run here",
            .facts = {{"from", {{"@xlings/subos/default/xlings.toml"}}}, {"to switch", {{"xlings install writes the new version into the declaration"}}}},
            .next = {{"xlings install ninja@9.9", "change the declaration and install it"}},
            .remarks = {"nothing was changed"}};
}

ui::Fields panel() {
    return {.title = prose::coordinate("xim:ninja"),
            .about = {{"a small build system with a focus on speed"}},
            .groups = {{{"description", {{"what it is, in a sentence of its own"}}}, {"repo", {{"https://github.com/ninja-build/ninja"}}}, {"status", {{"stable"}}}},
                       {{.label = "active", .value = {{"1.12.1", prose::Role::Plain, true}}, .mark = Mark::Current, .remark = {{"from @xlings/subos/default/xlings.toml", prose::Role::Muted}}},
                        {"xpkg path", {{"@xlings/data/xpkgs/xim-x-ninja"}}}}}};
}

ui::Fields versions(bool folded) {
    std::vector<ui::Text> all;
    for (int i = 40; i > 0; --i) all.push_back({{std::format("1.{}.0", i), prose::Role::Plain, false, true}});
    return {.groups = {{{.label = "available", .list = std::move(all), .folded = folded}}}};
}

ui::Rows listing() {
    ui::Rows rows{.columns = {{Overflow::Keep}, {Overflow::Keep}, {Overflow::Cut}}};
    rows.rows.push_back({.cells = {{{"xim:glibc@2.44.3"}}, {{"inactive"}}, {{"the GNU C library, as the toolchains of this index link it"}}}});
    rows.rows.push_back({.cells = {{{"xim:jq@1.8.2"}}, {{"declared"}}, {{"a command line JSON processor"}}}});
    return rows;
}

}  // namespace

// A word or a command that is wider than the window by itself.
bool stands_alone(std::string_view row) {
    if (const auto text = row.find("xlings "); text != row.npos && prose::columns(row.substr(0, text)) <= screen::kText) return true;
    const auto from = row.find_first_not_of(' ');
    return from != row.npos && !row.substr(from).contains(' ');
}

// V121, V122: a narrow window moves words to other rows. It takes none away, and only a word with no
// place to break is wider than the window.
UTest UiBlocks__AWindowMovesWordsAndTakesNone{"UiBlocks.AWindowMovesWordsAndTakesNone", [] {
    const auto wide = words(ui::draw(refusal(), window(120))), wide_panel = words(ui::draw(panel(), window(120)));
    for (const int width : kWidths) {
        for (const auto& drawn : {ui::draw(refusal(), window(width)), ui::draw(panel(), window(width))})
            for (const auto& row : lines(drawn))
                expect(prose::columns(row) <= width || stands_alone(row)) << width << ": " << row;
        expect(eq(words(ui::draw(refusal(), window(width))), wide)) << "at " << width;
        expect(eq(words(ui::draw(panel(), window(width))), wide_panel)) << "at " << width;
    }
}};

// A command is copied from the screen: it is never cut, and never broken by us.
UTest UiBlocks__ACommandStaysOnOneRow{"UiBlocks.ACommandStaysOnOneRow", [] {
    for (const int width : kWidths) {
        const auto rows = lines(ui::draw(refusal(), window(width)));
        expect(std::ranges::any_of(rows, [](const auto& r) { return r.contains("xlings install ninja@9.9"); })) << "at " << width;
    }
}};

// Only a description is shortened, it says so, and every identifier is whole.
UTest UiBlocks__OnlyADescriptionIsShortened{"UiBlocks.OnlyADescriptionIsShortened", [] {
    for (const int width : kWidths) {
        const auto drawn = ui::draw(listing(), window(width));
        for (std::string_view whole : {"xim:glibc@2.44.3", "xim:jq@1.8.2", "inactive", "declared"}) expect(drawn.contains(whole)) << width << ": " << drawn;
        for (const auto& row : lines(drawn)) expect(le(prose::columns(row), width)) << width << ": " << row;
    }
    expect(ui::draw(listing(), window(60)).contains("…"));
    expect(!ui::draw(listing(), window(120)).contains("…"));
}};

// The text of a row begins at one column, whatever stands before it and whatever set draws it.
UTest UiBlocks__TextBeginsAtOneColumn{"UiBlocks.TextBeginsAtOneColumn", [] {
    for (const auto set : {glyph::Set::Line, glyph::Set::Block, glyph::Set::Ascii})
        for (const auto mark : {Mark::None, Mark::Done, Mark::Failed, Mark::Warn, Mark::Current, Mark::Next}) {
            const auto lead = ui::lead(mark, window(80, set));
            expect(eq(prose::columns(lead), screen::kText)) << glyph::name(set);
            expect(prose::paint(lead, false).starts_with(' ')) << glyph::name(set) << ": the first column is empty";
        }
}};

// V128: every icon is two columns, a set's icons differ, a frame of `Busy` is no other state's icon,
// and `ascii` is ASCII.
UTest UiBlocks__TheIconsOfASet{"UiBlocks.TheIconsOfASet", [] {
    using enum glyph::Icon;
    for (const auto set : {glyph::Set::Line, glyph::Set::Block, glyph::Set::Ascii}) {
        std::set<std::string_view> still;
        for (const auto icon : {Wait, Done, Failed, Warn, Current, Next}) {
            const auto drawn = glyph::icon(set, icon);
            expect(eq(prose::columns(drawn), 2)) << glyph::name(set);
            expect(still.insert(drawn).second) << glyph::name(set) << ": two states look alike";
            if (set == glyph::Set::Ascii) expect(std::ranges::all_of(drawn, [](unsigned char c) { return c < 0x80; }));
        }
        for (std::uint64_t tick = 0; tick < 24; ++tick) {
            const auto frame = glyph::icon(set, Busy, tick);
            expect(eq(prose::columns(frame), 2));
            expect(!still.contains(frame)) << glyph::name(set) << " tick " << tick;
        }
    }
}};

// V123: a block has no blank line at its ends, none doubled, and nothing after a row's last word.
UTest UiBlocks__ABlockKeepsNoSpaceOfItsOwn{"UiBlocks.ABlockKeepsNoSpaceOfItsOwn", [] {
    for (const int width : kWidths)
        for (const auto& drawn : {ui::draw(refusal(), window(width)), ui::draw(panel(), window(width)), ui::draw(listing(), window(width))}) {
            expect(!drawn.starts_with('\n'));
            expect(drawn.ends_with('\n') && !drawn.ends_with("\n\n"));
            expect(!drawn.contains("\n\n\n"));
            for (const auto& row : lines(drawn)) expect(row.empty() || !row.ends_with(' ')) << "[" << row << "]";
        }
}};

// V124: colour is beside the text, never instead of it.
UTest UiBlocks__ColourSaysNothingByItself{"UiBlocks.ColourSaysNothingByItself", [] {
    for (const int width : kWidths) {
        expect(eq(uncoloured(ui::draw(refusal(), window(width, glyph::Set::Block, true))), ui::draw(refusal(), window(width, glyph::Set::Block))));
        expect(eq(uncoloured(ui::draw(panel(), window(width, glyph::Set::Line, true))), ui::draw(panel(), window(width))));
    }
}};

// The values of a panel stand in one column; in a narrow window the ones that do not fit stand under
// their label, and the others stay.
UTest UiBlocks__AValueThatFitsStaysInItsColumn{"UiBlocks.AValueThatFitsStaysInItsColumn", [] {
    const auto rows = lines(ui::draw(panel(), window(32)));
    const auto has = [&](std::string_view row) { return std::ranges::contains(rows, row); };
    expect(has("    status        stable")) << ui::draw(panel(), window(32));
    expect(has("    description"));
}};

// V133: what qualifies a value stands beside it where the row holds both, and whole under it where it does not.
UTest UiBlocks__ARemarkStaysTogether{"UiBlocks.ARemarkStaysTogether", [] {
    expect(ui::draw(panel(), window(80)).contains("1.12.1   from @xlings/subos/default/xlings.toml\n")) << ui::draw(panel(), window(80));
    const auto rows = lines(ui::draw(panel(), window(60)));
    expect(std::ranges::any_of(rows, [](const auto& r) { return r.ends_with("1.12.1"); }));
    expect(std::ranges::any_of(rows, [](const auto& r) { return r.ends_with("  from @xlings/subos/default/xlings.toml"); })) << ui::draw(panel(), window(60));
}};

// V134: many values alike are one row that counts the rest, or all of them in columns.
UTest UiBlocks__AListIsOneRowOrAllOfIt{"UiBlocks.AListIsOneRowOrAllOfIt", [] {
    for (const int width : kWidths) {
        // Beside its label, or under it where the window holds not even one value and the count.
        const auto rows = lines(ui::draw(versions(true), window(width)));
        expect(fatal(eq(rows.size(), width < 40 ? std::size_t{2} : std::size_t{1}))) << width << ": " << rows.front();
        const auto& row = rows.back();
        expect(le(prose::columns(row), width)) << width << ": " << row;
        expect(row.contains("1.40.0") && row.ends_with(" more")) << row;
        const auto more = std::string_view(row).substr(row.find("… ") + 4);
        const auto shown = std::ranges::count(row, '.') / 2;
        expect(eq(shown + std::stoi(std::string(more)), 40)) << "what is shown and what is counted are all of them: " << row;
        const auto all = ui::draw(versions(false), window(width));
        for (int i = 1; i <= 40; ++i) expect(all.contains(std::format(" 1.{}.0", i))) << width << ": " << i;
        for (const auto& row : lines(all)) expect(le(prose::columns(row), width)) << width << ": " << row;
    }
}};

// V132: the window's width is the only limit a row has.
UTest UiBlocks__AWideWindowIsUsed{"UiBlocks.AWideWindowIsUsed", [] {
    const std::string sentence = "a sentence of more than one hundred and twenty columns stands on one row of a window that is wide enough for all of its many words";
    expect(eq(lines(ui::draw(ui::Result{.mark = Mark::Done, .text = {{sentence}}}, window(200))).size(), std::size_t{1}));
    expect(eq(lines(ui::draw(ui::Fields{.groups = {{{"what", {{sentence}}}}}}, window(200))).size(), std::size_t{1}));
}};

UTest UiBlocks__AMessageKeepsTheIndentOfItsLines{"UiBlocks.AMessageKeepsTheIndentOfItsLines", [] {
    const auto drawn = ui::draw(ui::Message{.mark = Mark::Warn, .summary = "two sources failed\n  the first of them, whose reason takes more than one row of this window\n  the second"}, window(40));
    const auto rows = lines(drawn);
    for (std::size_t i = 1; i < rows.size(); ++i) expect(rows[i].starts_with("      ") && rows[i][6] != ' ') << drawn;
}};

// V135: a package is named one way wherever it is named: its name stands out, its index and version do not.
UTest UiBlocks__APackageIsNamedOneWay{"UiBlocks.APackageIsNamedOneWay", [] {
    const auto name = prose::paint(prose::Span{"gcc", prose::Role::Plain, true}, true);
    const auto sentence = ui::draw(ui::Result{.mark = Mark::Done, .text = prose::read("xim:gcc@16.1.0 is already installed")}, window(80, glyph::Set::Line, true));
    const auto row = ui::draw(ui::Rows{.columns = {{Overflow::Keep}}, .rows = {{.cells = {prose::coordinate("xim:gcc@16.1.0")}}}}, window(80, glyph::Set::Line, true));
    const auto candidates = ui::draw(ui::Message{.mark = Mark::Failed, .summary = "two", .facts = {{"candidates", prose::read("xim:gcc@16.1.0, xim:gcc-runtime@16.1.0")}}}, window(80, glyph::Set::Line, true));
    for (const auto& drawn : {sentence, row, candidates}) expect(drawn.contains(name)) << drawn;
}};

// V130's plain side: where nobody looks at a terminal, the panel is the text it has been.
UTest UiBlocks__OffATerminalAPanelIsPlain{"UiBlocks.OffATerminalAPanelIsPlain", [] {
    const auto drawn = ui::draw(panel(), screen::Room{});
    for (const char c : drawn) expect(c != '\033');
    expect(drawn.contains("repo          https://github.com/ninja-build/ninja") || drawn.contains("repo         https://github.com/ninja-build/ninja")) << drawn;
}};
