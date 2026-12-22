export module xlings.terminal.glyph;

import std;

// The glyph table. This is the ONLY place a glyph is chosen.
//
// Two things are kept here. The SYMBOLS (✓ ✗ ⚠ ▸ ...) are what a pipe, a file, a log and an agent
// read: they are in the text itself, and stay what they have been. The ICONS are what a person sees
// on a terminal: three sets that say the same six things (docs/specs/terminal-output.md §4), each
// icon two columns wide, so that a line's text never moves when its state changes.
//
// The dot sets are drawn with braille patterns (U+2800..U+28FF): one icon is a grid of four by four
// dots over two characters. Their East Asian width is N, one column everywhere, where `↓ ○ █` are A
// and take two in a terminal set up for Chinese, and `⚠` may come out as a colour picture. Whether a
// font has them cannot be asked, so a person can choose `ascii` (`xlings config --icons`).
export namespace xlings::glyph {

inline constexpr auto pending     = "\xe2\x97\x8b";   // ○ U+25CB
inline constexpr auto downloading = "\xe2\x86\x93";   // ↓ U+2193
inline constexpr auto extracting  = "\xe2\x96\xbe";   // ▾ U+25BE
inline constexpr auto installing  = "\xe2\x8a\x95";   // ⊕ U+2295
inline constexpr auto configuring = "\xe2\x8a\x95";   // ⊕ U+2295
inline constexpr auto done        = "\xe2\x9c\x93";   // ✓ U+2713
inline constexpr auto failed      = "\xe2\x9c\x97";   // ✗ U+2717
inline constexpr auto info        = "\xe2\x80\xba";   // › U+203A
inline constexpr auto arrow       = "\xe2\x96\xb8";   // ▸ U+25B8
inline constexpr auto package     = "\xe2\x97\x86";   // ◆ U+25C6
inline constexpr auto warn        = "\xe2\x9a\xa0";   // ⚠ U+26A0
inline constexpr auto note        = "\xe2\x80\xa2";   // • U+2022
inline constexpr auto bullet      = "\xc2\xb7";       // · U+00B7
inline constexpr auto remedy      = "\xe2\x86\x92";   // → U+2192
inline constexpr auto ellipsis    = "\xe2\x80\xa6";   // … U+2026
inline constexpr auto divider     = "\xe2\x94\x80";   // ─ U+2500 (one unit)

// The marker that means "this is the active one". It exists so that state is
// never carried by color alone: `xlings use <t>` used to paint the active
// version green and nothing else, so NO_COLOR, a pipe, or a colorblind
// reader lost the single fact the command is asked for.
inline constexpr auto active      = "\xe2\x96\xb8";   // ▸ U+25B8

// `<glyph> <text>` — how a marked label is built. Callers never concatenate
// a glyph literal themselves.
inline auto mark(std::string_view g, std::string_view text) -> std::string {
    return std::string(g) + " " + std::string(text);
}

// ─── Icons for a terminal ──────────────────────────────────

enum class Set { Line, Block, Ascii, Symbols };   // Symbols: the plain text's own, off a terminal
enum class Icon { Wait, Busy, Done, Failed, Warn, Next };

[[nodiscard]] constexpr std::string_view name(Set s) {
    return s == Set::Line ? "line" : s == Set::Block ? "block" : s == Set::Ascii ? "ascii" : "symbols";
}

[[nodiscard]] constexpr std::optional<Set> set_from_name(std::string_view n) {
    for (const auto s : {Set::Line, Set::Block, Set::Ascii})
        if (n == name(s)) return s;
    return std::nullopt;
}

// The frames of `Busy`; none of them is the icon of another state, so a still picture says the same.
inline constexpr std::array<std::string_view, 8> line_busy{"⢆⡱", "⢎⡰", "⢎⡡", "⢎⡑", "⢎⠱", "⠎⡱", "⢊⡱", "⢌⡱"};
inline constexpr std::array<std::string_view, 6> block_busy{"⣤⣀", "⣶⣤", "⣿⣶", "⣶⣿", "⣤⣶", "⣀⣤"};

// `tick` counts tenths of a second.
[[nodiscard]] constexpr std::string_view icon(Set set, Icon what, std::uint64_t tick = 0) {
    if (what == Icon::Busy && set == Set::Line) return line_busy[tick % line_busy.size()];
    if (what == Icon::Busy && set == Set::Block) return block_busy[tick % block_busy.size()];
    constexpr std::array<std::array<std::string_view, 6>, 4> table{{
        // wait   busy  done  failed warn  next
        {"⢎⡱", "⢎⡡", "⢄⠎", "⡱⢎", "⢘⡃", "⡷ "},
        {"⣀⣀", "⣿⣶", "⣿⣿", "⡱⢎", "⢘⡃", "⡇ "},
        {"..", "->", "ok", "xx", "!!", "> "},
        {pending, downloading, done, failed, warn, arrow},
    }};
    return table[static_cast<std::size_t>(set)][static_cast<std::size_t>(what)];
}

// A bar of `width` columns: what is done and what is left, which are coloured apart.
struct Bar { std::string done, left; };
[[nodiscard]] inline Bar bar(Set set, double fraction, int width) {
    struct Parts { std::string_view full, left; std::array<std::string_view, 7> steps; std::size_t count; };
    constexpr std::array<Parts, 3> table{{
        {"⠶", "⠤", {"⠦"}, 1},
        {"⣿", "⣀", {"⡀", "⡄", "⡆", "⡇", "⣇", "⣧", "⣷"}, 7},
        {"#", "-", {}, 0},
    }};
    const auto& p = table[std::min<std::size_t>(static_cast<std::size_t>(set), 2)];
    const double filled = std::clamp(fraction, 0.0, 1.0) * width;
    const int whole = static_cast<int>(filled);
    Bar out;
    for (int i = 0; i < whole; ++i) out.done += p.full;
    int used = whole;
    if (const auto step = static_cast<std::size_t>((filled - whole) * static_cast<double>(p.count + 1)); step > 0 && used < width) {
        out.done += p.steps[step - 1];
        ++used;
    }
    for (; used < width; ++used) out.left += p.left;
    return out;
}

} // namespace xlings::glyph
