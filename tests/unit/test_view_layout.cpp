// What a person sees of the events of the common commands at five widths of a window. How a block is drawn is
// mcpplibs.cliui's to test; which of a list's columns a narrow window is without is xlings' choice.
import std;
import nlohmann.json;
import xlings.ui;
import xlings.runtime.event;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cliui = mcpplibs::cliui;
namespace screen = cliui::screen;
using nlohmann::json;

namespace {

constexpr std::array kWidths{40, 60, 80, 100, 120};

// The rows a person is shown for an event in a window of `columns`, without the escapes.
std::vector<std::string> rows(int columns, const char* event, const json& data) {
    std::string text;
    screen::release();
    screen::set_up({.readers = {.out = true, .err = true, .ask = true}, .icons = cliui::glyph::Set::Line,
                    .size = [columns] { return std::pair{columns, 24}; },
                    .write = [&text](screen::Stream, std::string_view piece) { text += piece; }});
    expect(xlings::ui::show_event(xlings::DataEvent{event, data.dump()}, {}));
    if (std::string_view(event) == "install_plan") xlings::ui::before_question();
    screen::live_end();
    screen::release();
    screen::set_up({});
    std::vector<std::string> out;
    for (const auto row : std::views::split(std::regex_replace(text, std::regex("\x1b\\[[0-9;?]*[A-Za-z]"), ""), '\n'))
        if (std::string line(std::string_view{row}); line.find_first_not_of(" \r") != std::string::npos) out.push_back(std::move(line));
    return out;
}

// One word wider than the window stays whole: it can be copied. Any other row fits.
void fits(int columns, const std::vector<std::string>& shown) {
    for (const auto& row : shown) {
        const auto first = row.find_first_not_of(' ');
        const bool one_word = row.find(' ', first) == std::string::npos;
        expect(one_word || cliui::prose::columns(row) < columns) << columns << " columns: " << row;
    }
}

int naming(const std::vector<std::string>& shown, std::string_view what) {
    return static_cast<int>(std::ranges::count_if(shown, [&](const auto& row) { return row.contains(what); }));
}

const json kEntries = {{"entries", json::array({{{"name", "default"}, {"dir", "/home/user/.xlings/subos/default"}, {"commands", 412}, {"packages", 87}, {"active", true}},
                                                {{"name", "work-with-llvm"}, {"dir", "/home/user/.xlings/subos/work-with-llvm"}, {"commands", 96}, {"packages", 3}}})}};

const json kLog = {{"headers", {"started", "trace", "exit", "command"}}, {"spare", {"started", "exit"}},
                   {"rows", json::array({{"2026-12-29T17:59:47Z", "f3a91c27", "0", "install node@22.17.1 mdbook gale"},
                                         {"2026-12-29T18:04:10Z", "0b77e6d4", "1", "remove node"}})}};

const json kSnapshots = {{"headers", {"snapshot", "published", "xlings", ""}}, {"spare", {"xlings", "published"}},
                         {"rows", json::array({{"xim@20261230-ef2ab5c", "2026-12-30", ">= 2026.12.28.1", "in use"},
                                               {"xim@20261229-90c1d1e", "2026-12-29", ">= 2026.12.28.1", ""}})}};

}  // namespace

// Each of these at every width: no row is wider than the window.
UTest ViewLayout__NoRowIsWiderThanTheWindow{"ViewLayout.NoRowIsWiderThanTheWindow", [] {
    const std::vector<std::pair<const char*, json>> events{
        {"subos_list", kEntries},
        {"table", kLog},
        {"table", kSnapshots},
        {"styled_list", {{"title", ""}, {"numbered", true}, {"items", json::array({json::array({"xim:node", "Node.js is a JavaScript runtime built on the V8 engine of Chrome", "installed"}),
                                                                                  json::array({"xim:mdbook", "Create books from Markdown files", ""})})}}},
        {"info_panel", {{"title", "xlings config"}, {"fields", json::array({{{"label", "home"}, {"value", "/home/user/.xlings"}}, {{"label", "mirror"}, {"value", "GLOBAL"}},
                                                                             {{"label", "active SubOS"}, {"value", "default"}}})}}},
        {"install_plan", {{"packages", json::array({json::array({"xim:node@22.17.1", "Node.js is a JavaScript runtime built on the V8 engine of Chrome"}),
                                                    json::array({"xim:mdbook@0.4.52", "Create books from Markdown files"})})}}},
    };
    for (const auto& [event, data] : events)
        for (const int columns : kWidths) {
            const auto shown = rows(columns, event, data);
            expect(!shown.empty()) << event << " at " << columns;
            fits(columns, shown);
        }
}};

// A list has a row for each item at every width: a narrow window is without the column that identifies nothing,
// a wide one has them all.
UTest ViewLayout__AListHasOneRowForEachItem{"ViewLayout.AListHasOneRowForEachItem", [] {
    for (const int columns : kWidths) {
        const auto places = rows(columns, "subos_list", kEntries);
        expect(eq(places.size(), 2uz)) << columns;
        expect(eq(naming(places, "87 packages"), 1)) << columns;
        expect(eq(naming(places, "work-with-llvm"), 1)) << columns;
        const auto log = rows(columns, "table", kLog);
        expect(eq(naming(log, "f3a91c27"), 1)) << columns;
        expect(eq(naming(log, "remove node"), 1)) << columns;
        const auto snapshots = rows(columns, "table", kSnapshots);
        expect(eq(snapshots.size(), 3uz)) << columns;   // the names of the columns, then the two
        expect(eq(naming(snapshots, "in use"), 1)) << columns;
    }
    expect(eq(naming(rows(40, "subos_list", kEntries), "/subos/default"), 0));
    expect(eq(naming(rows(120, "subos_list", kEntries), "/subos/default"), 1));
    expect(eq(naming(rows(40, "table", kLog), "started"), 0));
    expect(eq(naming(rows(120, "table", kLog), "started"), 1));
    expect(eq(naming(rows(40, "table", kSnapshots), ">= 2026.12.28.1"), 0));
    expect(eq(naming(rows(120, "table", kSnapshots), ">= 2026.12.28.1"), 2));
}};
