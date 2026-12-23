module xlings.terminal.prose;

import std;
import xlings.terminal.glyph;
import xlings.terminal.palette;

namespace xlings::prose {

namespace {

struct Character {
    char32_t code { 0 };
    std::size_t bytes { 1 };
};

Character decode_(std::string_view s) {
    const auto c = static_cast<unsigned char>(s.front());
    const std::size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    if (n == 1 || n > s.size()) return {c, 1};
    char32_t code = c & (0x7Fu >> n);
    for (std::size_t i = 1; i < n; ++i) code = (code << 6) | (static_cast<unsigned char>(s[i]) & 0x3Fu);
    return {code, n};
}

bool wide_(char32_t c) {
    constexpr std::array<std::pair<char32_t, char32_t>, 8> kWide{{{0x1100, 0x115F}, {0x2E80, 0x303E}, {0x3041, 0xA4CF}, {0xAC00, 0xD7A3},
                                                                  {0xF900, 0xFAFF}, {0xFE30, 0xFE6F}, {0xFF00, 0xFF60}, {0x1F300, 0x3FFFD}}};
    return std::ranges::any_of(kWide, [c](const auto& r) { return c >= r.first && c <= r.second; });
}

int width_of_(char32_t c) {
    if (c < 0x20 || c == 0x7F || (c >= 0x300 && c <= 0x36F) || (c >= 0x200B && c <= 0x200F) || (c >= 0xFE00 && c <= 0xFE0F)) return 0;
    return wide_(c) ? 2 : 1;
}

// What does not begin a row, and what does not end one, in Chinese text.
bool closes_(char32_t c) { return std::u32string_view(U"，。、；：！？）】》」』”’…").contains(c); }
bool opens_(char32_t c) { return std::u32string_view(U"（【《「『“‘").contains(c); }

// What stays together on a row, with the spaces before it.
struct Word {
    int gap { 0 };
    Text parts;
    int width { 0 };
    bool ends { false };    // no word: the text says that the row ends here
};

void append_(Word& word, std::string_view text, const Span& like) {
    if (!word.parts.empty() && word.parts.back().role == like.role && word.parts.back().strong == like.strong)
        word.parts.back().text += text;
    else
        word.parts.push_back({std::string(text), like.role, like.strong, like.keep});
    word.width += columns(text);
}

std::vector<Word> words_(const Text& text) {
    std::vector<Word> words;
    int gap = 0;
    bool open = false;        // the next character may go on in the last word
    char32_t before = 0;
    for (const auto& span : text) {
        for (std::size_t i = 0; i < span.text.size();) {
            const auto c = decode_(std::string_view(span.text).substr(i));
            const auto piece = std::string_view(span.text).substr(i, c.bytes);
            i += c.bytes;
            if (c.code == '\n') {
                words.push_back({.ends = true});
                gap = 0;
                open = false;
                before = ' ';
                continue;
            }
            if (c.code == ' ' && !span.keep) {
                ++gap;
                open = false;
                before = ' ';
                continue;
            }
            const bool between = (wide_(c.code) || wide_(before)) && !closes_(c.code) && !opens_(before) && !span.keep;
            if (!open || between) words.push_back({.gap = std::exchange(gap, 0)});
            append_(words.back(), piece, span);
            open = true;
            before = c.code;
        }
    }
    return words;
}

bool path_(const Word& word) {
    if (word.parts.size() != 1 || word.parts.front().keep) return false;
    const std::string_view t = word.parts.front().text;
    return t.contains('/') && !t.contains("://");
}

// A path wider than a row, in pieces that end after a `/`.
std::vector<Word> pieces_(const Word& word, int first, int rest) {
    std::vector<Word> out;
    std::string_view left = word.parts.front().text;
    int room = first, gap = word.gap;
    while (!left.empty() && columns(left) > room) {
        std::size_t cut = 0;
        for (auto at = left.find('/'); at != std::string_view::npos && columns(left.substr(0, at + 1)) <= room; at = left.find('/', at + 1)) cut = at + 1;
        if (cut == 0 && room < rest) { room = rest; gap = std::max(gap, 1); continue; }   // not one component here: a row of its own
        if (cut == 0) cut = std::min(left.find('/', 1), left.size() - 1) + 1;             // a component wider than a row
        Word piece{.gap = std::exchange(gap, 0)};
        append_(piece, left.substr(0, cut), word.parts.front());
        out.push_back(std::move(piece));
        left.remove_prefix(cut);
        room = rest;
    }
    if (!left.empty()) {
        Word piece{.gap = gap};
        append_(piece, left, word.parts.front());
        out.push_back(std::move(piece));
    }
    return out;
}

palette::Rgb colour_(Role role) {
    switch (role) {
        case Role::Accent:  return palette::cyan();
        case Role::Success: return palette::green();
        case Role::Warn:    return palette::amber();
        case Role::Error:   return palette::red();
        default:            return palette::dim();
    }
}

// `ns:name@version`, as it can be given back to a command.
bool coordinate_(std::string_view w) {
    const auto colon = w.find(':'), at = w.find('@');
    if (colon == std::string_view::npos || at == std::string_view::npos || colon == 0 || at < colon + 2 || at + 1 >= w.size()) return false;
    return std::ranges::all_of(w, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || std::string_view(":@._+-").contains(c); });
}

}  // namespace

int columns(std::string_view text) {
    int total = 0;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '\x1b') {
            const auto end = text.find_first_of("mKJAhl", i + 1);
            i = end == std::string_view::npos ? text.size() : end + 1;
            continue;
        }
        const auto c = decode_(text.substr(i));
        total += width_of_(c.code);
        i += c.bytes;
    }
    return total;
}

int columns(const Text& text) {
    int total = 0;
    for (const auto& span : text) total += columns(span.text);
    return total;
}

std::size_t character(std::string_view text) { return text.empty() ? 0 : decode_(text).bytes; }

std::string elide(std::string_view text, int width) {
    if (width <= 0) return {};
    if (columns(text) <= width) return std::string(text);
    std::size_t i = 0;
    for (int used = 0; i < text.size();) {
        const auto c = decode_(text.substr(i));
        used += width_of_(c.code);
        if (used > width - 1) break;
        i += c.bytes;
    }
    auto shown = text.substr(0, i);
    while (shown.ends_with(' ')) shown.remove_suffix(1);
    return std::string(shown) + glyph::ellipsis;
}

std::string pad(std::string text, int width) {
    if (const int w = columns(text); w < width) text.append(static_cast<std::size_t>(width - w), ' ');
    return text;
}

std::vector<Text> wrap(const Text& text, int first, int rest) {
    std::vector<Text> rows(1);
    int limit = first, at = 0;
    const auto begin = [&] {
        rows.emplace_back();
        limit = rest;
        at = 0;
    };
    const auto put = [&](const Word& word) {
        const bool fresh = rows.back().empty();
        const int gap = fresh && rows.size() > 1 ? 0 : word.gap;
        if (limit > 0 && !fresh && at + gap + word.width > limit) {
            begin();
        } else if (gap > 0) {
            rows.back().push_back({std::string(static_cast<std::size_t>(gap), ' ')});
            at += gap;
        }
        rows.back().append_range(word.parts);
        at += word.width;
    };
    for (const auto& word : words_(text)) {
        if (word.ends) { begin(); continue; }
        if (limit > 0 && word.width > rest && path_(word)) {
            for (const auto& piece : pieces_(word, std::max(limit - at - word.gap, 1), rest)) put(piece);
            continue;
        }
        put(word);
    }
    return rows;
}

int widest(const Text& text) {
    int most = 0;
    for (const auto& word : words_(text))
        if (!path_(word)) most = std::max(most, word.width);
    return most;
}

std::vector<std::string> wrap(std::string_view text, int width) {
    std::vector<std::string> out;
    for (const auto line : std::views::split(text, '\n'))
        for (const auto& row : wrap(Text{{std::string(std::string_view(line))}}, width, width)) out.push_back(paint(row, false));
    return out;
}

Text coordinate(std::string_view text) {
    const auto at = text.rfind('@'), colon = text.find(':');
    const auto from = colon == std::string_view::npos ? 0 : colon + 1;
    const auto to = at == std::string_view::npos || at < from ? text.size() : at;
    Text out;
    if (from > 0) out.push_back({std::string(text.substr(0, from)), Role::Muted, false, true});
    out.push_back({std::string(text.substr(from, to - from)), Role::Plain, true, true});
    if (to < text.size()) out.push_back({std::string(text.substr(to)), Role::Muted, false, true});
    return out;
}

Text read(std::string_view sentence, Role base) {
    Text out;
    const auto put = [&](std::string_view text, Role role, bool keep) {
        if (text.empty()) return;
        if (!out.empty() && out.back().role == role && out.back().keep == keep) out.back().text += text;
        else out.push_back({std::string(text), role, false, keep});
    };
    for (std::size_t i = 0; i < sentence.size();) {
        if (sentence[i] == '`')
            if (const auto close = sentence.find('`', i + 1); close != std::string_view::npos) {
                put(sentence.substr(i, close - i + 1), Role::Accent, true);
                i = close + 1;
                continue;
            }
        const auto end = std::min(sentence.find_first_of(" `", i + 1), sentence.size());
        const auto word = sentence.substr(i, end - i);
        const auto from = word.find_first_not_of(" (["), last = word.find_last_not_of(" ,;:.)]");
        const auto lead = from == std::string_view::npos ? word.size() : from;
        const auto bare = last == std::string_view::npos || last < lead ? std::string_view{} : word.substr(lead, last + 1 - lead);
        if (coordinate_(bare)) {
            put(word.substr(0, lead), base, false);
            out.append_range(coordinate(bare));
            put(word.substr(lead + bare.size()), base, false);
        } else {
            put(word, base, false);
        }
        i = end;
    }
    return out;
}

std::string paint(const Span& s, bool color) {
    if (!color || s.text.empty() || (s.role == Role::Plain && !s.strong)) return s.text;
    std::string out = s.strong ? palette::bold : "";
    if (s.role != Role::Plain) out += palette::sgr_fg(colour_(s.role));
    return out + s.text + palette::reset;
}

std::string paint(const Text& text, bool color) {
    std::string out;
    for (const auto& span : text) out += paint(span, color);
    return out;
}

}  // namespace xlings::prose
