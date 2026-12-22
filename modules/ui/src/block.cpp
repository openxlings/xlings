module xlings.ui;

import std;
import xlings.terminal.glyph;
import xlings.terminal.prose;

namespace xlings::ui {

namespace {

constexpr int kGap = 2;             // between two columns
constexpr int kValue = 24;          // a value that does not fit in a column under this stands under its label
constexpr int kDescription = 12;    // a description cut to less says nothing

int limit_(const Room& room, int most) { return room.width == 0 ? 0 : std::min(room.width, most); }

Text spaces_(int n) { return {{std::string(static_cast<std::size_t>(std::max(n, 0)), ' ')}}; }

std::string row_(Text text, const Room& room) {
    while (!text.empty() && text.back().text.find_first_not_of(' ') == std::string::npos) text.pop_back();
    if (!text.empty()) text.back().text.erase(text.back().text.find_last_not_of(' ') + 1);
    return prose::paint(text, room.color) + "\n";
}

// `text` behind `lead`, its later rows at `hang`.
std::string hung_(Text lead, const Text& text, int hang, int limit, const Room& room) {
    const int at = prose::columns(lead);
    std::string out;
    for (auto& cells : prose::wrap(text, limit > 0 ? std::max(limit - at, 1) : 0, limit > 0 ? std::max(limit - hang, 1) : 0)) {
        lead.append_range(cells);
        out += row_(std::exchange(lead, spaces_(hang)), room);
    }
    return out;
}

glyph::Icon icon_(Mark m) {
    switch (m) {
        case Mark::Done:   return glyph::Icon::Done;
        case Mark::Failed: return glyph::Icon::Failed;
        case Mark::Warn:   return glyph::Icon::Warn;
        default:           return glyph::Icon::Next;
    }
}

Role role_(Mark m) {
    switch (m) {
        case Mark::Done:   return Role::Success;
        case Mark::Failed: return Role::Error;
        case Mark::Warn:   return Role::Warn;
        default:           return Role::Accent;
    }
}

int labels_(std::span<const Field> fields) {
    int w = 0;
    for (const auto& f : fields) w = std::max(w, prose::columns(f.label));
    return w;
}

std::string field_(const Field& f, int labels, const Room& room) {
    const int limit = limit_(room, screen::kProse), column = kText + labels + kGap, left = limit - column;
    auto head = lead(f.mark, room);
    if (limit > 0 && prose::columns(f.value) > left && (left < kValue || prose::widest(f.value) > left)) {
        std::string out = hung_(std::move(head), {{f.label, Role::Muted}}, kText, limit, room);
        return out + hung_(spaces_(kText + kGap), f.value, kText + kGap, limit, room);
    }
    head.push_back({prose::pad(f.label, labels) + std::string(kGap, ' '), Role::Muted});
    return hung_(std::move(head), f.value, column, limit, room);
}

}  // namespace

Text lead(Mark mark, const Room& room) {
    if (mark == Mark::None) return spaces_(kText);
    const std::string icon(glyph::icon(room.icons, icon_(mark)));
    return {{icon, role_(mark), mark != Mark::Next}, {std::string(static_cast<std::size_t>(std::max(kText - prose::columns(icon), 1)), ' ')}};
}

std::string line(Text lead, const Text& text, const Room& room, int hang) {
    return hung_(std::move(lead), text, kText + hang, limit_(room, screen::kProse), room);
}

std::string draw(const Result& block, const Room& room) {
    std::string out = line(lead(block.mark, room), block.text, room);
    for (const auto& detail : block.details) out += line(spaces_(kText), detail, room);
    return out;
}

std::string draw(const Fields& block, const Room& room) {
    std::string out;
    if (!block.title.empty()) out += line(spaces_(kText), {{block.title, Role::Plain, true}}, room);
    int labels = 0;
    for (const auto& group : block.groups) labels = std::max(labels, labels_(group));
    if (!room.terminal) labels = std::max(labels, 12);
    for (const auto& group : block.groups) {
        if (group.empty()) continue;
        if (!out.empty()) out += '\n';
        for (const auto& f : group) out += field_(f, labels, room);
    }
    return out;
}

std::string draw(const Message& block, const Room& room) {
    std::string out;
    auto head = lead(block.mark, room);
    for (const auto part : std::views::split(block.summary, '\n')) {
        std::string_view text(part);
        const auto indent = static_cast<int>(std::min(text.find_first_not_of(' '), text.size()));
        text.remove_prefix(static_cast<std::size_t>(indent));
        head.append_range(spaces_(indent));
        out += line(std::exchange(head, spaces_(kText)), prose::read(text), room, indent);
    }
    const int labels = labels_(block.facts);
    for (const auto& f : block.facts) out += field_(f, labels, room);
    for (const auto& r : block.remarks) out += line(spaces_(kText), {{r, Role::Muted}}, room);
    for (const auto& [command, why] : block.next) {
        const Span typed{command, Role::Accent, false, true};
        if (command.empty()) { out += line(lead(Mark::Next, room), prose::read(why), room); continue; }
        // What the command is for stands beside it, or under it where the row has no room for both.
        const int both = kText + prose::columns(command) + 3 + prose::columns(why), limit = limit_(room, screen::kProse);
        if (why.empty() || (limit > 0 && both > limit)) {
            out += line(lead(Mark::Next, room), {typed}, room);
            if (!why.empty()) out += line(spaces_(kText), {{why, Role::Muted}}, room);
        } else {
            out += line(lead(Mark::Next, room), {typed, {"   "}, {why, Role::Muted}}, room);
        }
    }
    return out;
}

std::string draw(const Rows& block, const Room& room) {
    const auto n = block.columns.size();
    std::vector<int> natural(n, 0);
    for (const auto& row : block.rows)
        for (std::size_t c = 0; c < n && c < row.cells.size(); ++c) natural[c] = std::max(natural[c], prose::columns(row.cells[c]));

    // Where each column stands, the same in every row: beside the one before it, or on a new line.
    struct Place { int line { 0 }, at { 0 }, width { 0 }; };
    const int limit = limit_(room, screen::kTable);
    std::vector<Place> place(n);
    const bool symbols = block.symbols && !room.terminal;
    const int begin = symbols ? 4 : kText;
    int line = 0, at = begin;
    for (std::size_t c = 0; c < n; ++c) {
        if (natural[c] == 0) continue;
        const int left = limit == 0 ? natural[c] : limit - at;
        if (block.columns[c].overflow == Overflow::Cut) {
            place[c] = {line, at, left >= std::min(natural[c], kDescription) ? std::min(natural[c], left) : 0};
            continue;
        }
        const int least = block.columns[c].overflow == Overflow::Wrap ? std::min(natural[c], kValue) : natural[c];
        if (left < least && at > begin) { ++line; at = begin; }
        place[c] = {line, at, limit == 0 ? natural[c] : std::min(natural[c], limit - at)};
        at += place[c].width + kGap;
    }

    std::string out;
    for (const auto& row : block.rows) {
        if (!row.heading.empty()) {
            if (!out.empty()) out += '\n';
            out += xlings::ui::line(spaces_(kText), {{row.heading, Role::Plain, true}}, room);
            continue;
        }
        auto text = lead(row.mark, room);
        if (symbols && row.mark == Mark::None) text = {{std::string("  ") + glyph::package + " "}};
        int on = 0, column = prose::columns(text);
        bool wrote = false;
        const auto end = [&] { if (wrote) out += row_(std::exchange(text, {}), room); wrote = false; };
        for (std::size_t c = 0; c < n && c < row.cells.size(); ++c) {
            const auto& p = place[c];
            const int width = prose::columns(row.cells[c]);
            if (p.width == 0 || width == 0) continue;
            if (p.line != on && wrote) { end(); text = spaces_(kText); column = kText; }
            on = p.line;
            const int to = std::max(p.at + (block.columns[c].right ? p.width - width : 0), wrote ? column + kGap : column);
            text.append_range(spaces_(to - column));
            column = to;
            if (block.columns[c].overflow == Overflow::Cut) {
                const auto& cell = row.cells[c].front();
                text.push_back({prose::elide(cell.text, p.width), cell.role, cell.strong});
                column += std::min(width, p.width);
            } else {
                auto rows = prose::wrap(row.cells[c], std::max(p.width, 1), std::max(p.width, 1));
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (i > 0) { wrote = true; end(); text = spaces_(p.at); column = p.at; }
                    column += prose::columns(rows[i]);
                    text.append_range(rows[i]);
                }
            }
            wrote = true;
        }
        end();
    }
    return out;
}

}  // namespace xlings::ui
