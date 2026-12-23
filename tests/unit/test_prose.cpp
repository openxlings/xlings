// Text for a terminal: how wide it is, where it breaks, what it is coloured as
// (docs/specs/terminal-output.md §4). Nothing here needs a terminal.
import std;
import xlings.terminal.prose;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using namespace xlings;
using prose::Role;

namespace {

std::string plain(const prose::Text& text) { return prose::paint(text, false); }

std::string joined(const std::vector<std::string>& rows) {
    std::string out;
    for (const auto& r : rows) out += r;
    return out;
}

// True when every byte of `s` belongs to a complete UTF-8 sequence.
bool whole_utf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

}  // namespace

UTest Prose__ColumnsAreWhatATerminalShows{"Prose.ColumnsAreWhatATerminalShows", [] {
    expect(eq(prose::columns("gcc@15.1.0"), 10));
    expect(eq(prose::columns(""), 0));
    expect(eq(prose::columns("中文"), 4));                      // six bytes
    expect(eq(prose::columns("\033[38;2;1;2;3mred\033[0m"), 3));
    expect(eq(prose::columns("⢄⠎"), 2));                        // an icon: one column a character
    expect(eq(prose::columns("e\u0301"), 1));                   // a combining accent
}};

UTest Prose__PadsToColumnsAndNeverShrinks{"Prose.PadsToColumnsAndNeverShrinks", [] {
    expect(eq(prose::columns(prose::pad("ab", 6)), 6));
    expect(eq(prose::columns(prose::pad("中文", 6)), 6));
    expect(eq(prose::pad("abcdef", 3), std::string("abcdef")));
}};

UTest Prose__ACutIsSaidAndSplitsNoCharacter{"Prose.ACutIsSaidAndSplitsNoCharacter", [] {
    expect(eq(prose::elide("abcdef", 6), std::string("abcdef")));
    expect(eq(prose::elide("abcdefgh", 5), std::string("abcd…")));
    for (int width = 0; width <= 10; ++width) {
        const auto cut = prose::elide("中文中文", width);
        expect(whole_utf8(cut)) << "width " << width;
        expect(le(prose::columns(cut), width));
    }
}};

UTest Prose__BreaksBetweenWords{"Prose.BreaksBetweenWords", [] {
    const auto rows = prose::wrap("one two three four", 9);
    expect(rows == std::vector<std::string>{"one two", "three", "four"});
    expect(prose::wrap("first\nsecond", 40) == std::vector<std::string>{"first", "second"});
    expect(prose::wrap("one two three four", 0) == std::vector<std::string>{"one two three four"});
}};

UTest Prose__APathBreaksAfterASlashAndLosesNothing{"Prose.APathBreaksAfterASlashAndLosesNothing", [] {
    const std::string path = "@xlings/data/xpkgs/xim-x-gcc/16.1.0/bin";
    const auto rows = prose::wrap(path, 20);
    expect(fatal(ge(rows.size(), std::size_t{2})));
    for (std::size_t i = 0; i + 1 < rows.size(); ++i) expect(rows[i].ends_with('/')) << rows[i];
    expect(eq(joined(rows), path));
}};

// A name with no place to break is not broken: a row that is too long can still be copied, and a
// coordinate cut in two cannot.
UTest Prose__AWordThatIsNoPathStaysWhole{"Prose.AWordThatIsNoPathStaysWhole", [] {
    expect(prose::wrap("see xim:fontconfig@2.15.0.1 now", 12) == std::vector<std::string>{"see", "xim:fontconfig@2.15.0.1", "now"});
}};

UTest Prose__ChineseBreaksWhereItsPunctuationAllows{"Prose.ChineseBreaksWhereItsPunctuationAllows", [] {
    const std::string text = "索引已是最新，不需要更新（检查于 3 秒前）。";
    for (int width = 6; width <= 30; ++width) {
        const auto rows = prose::wrap(text, width);
        for (const auto& row : rows) {
            expect(le(prose::columns(row), width + 2)) << width << ": " << row;   // a closing mark may stand past the edge
            for (std::string_view mark : {"，", "。", "）"}) expect(!row.starts_with(mark)) << width << ": " << row;
            expect(!row.ends_with("（")) << width << ": " << row;
        }
    }
}};

UTest Prose__ASentenceNamesItsCoordinatesAndCommands{"Prose.ASentenceNamesItsCoordinatesAndCommands", [] {
    const auto text = prose::read("xim:gcc@16.1.0 is not here; run `xlings install gcc`");
    expect(eq(plain(text), std::string("xim:gcc@16.1.0 is not here; run `xlings install gcc`"))) << "reading changes no character";
    // The name stands out, what is around it is quiet, and the three stay on one row.
    const auto name = std::ranges::find(text, std::string("gcc"), &prose::Span::text);
    expect(fatal(name != text.end() && name != text.begin() && name->strong && name->keep));
    expect(eq(std::prev(name)->text, std::string("xim:")) && std::prev(name)->role == Role::Muted);
    expect(eq(std::next(name)->text, std::string("@16.1.0")) && std::next(name)->role == Role::Muted);
    expect(std::ranges::any_of(text, [](const auto& s) { return s.text.contains("xlings install gcc") && s.role == Role::Accent && s.keep; }));
    // A time, a URL and a drive are no coordinates.
    for (std::string_view plainly : {"at 12:30:01", "https://example.org/a@b", "C:\\Users\\x"})
        for (const auto& s : prose::read(plainly)) expect(s.role == Role::Plain) << plainly << ": " << s.text;
}};

UTest Prose__ColourAddsNothingToTheText{"Prose.ColourAddsNothingToTheText", [] {
    const prose::Text text{{"ok ", Role::Success, true}, {"done", Role::Muted}, {" end"}};
    const auto coloured = prose::paint(text, true);
    expect(coloured.contains("\033["));
    expect(coloured.ends_with(" end")) << "the terminal's own colour is not stated";
    std::string stripped;
    for (std::size_t i = 0; i < coloured.size(); ++i) {
        if (coloured[i] == '\033') { i = coloured.find('m', i); continue; }
        stripped += coloured[i];
    }
    expect(eq(stripped, prose::paint(text, false)));
}};
