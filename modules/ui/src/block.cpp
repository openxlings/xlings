module xlings.ui;

import std;
import xlings.terminal.glyph;
import xlings.terminal.prose;

namespace xlings::ui {

namespace {

constexpr int kGap = 2;             // between two columns
constexpr int kLabelGap = 3;        // between a label and its value
constexpr int kValue = 24;          // a value that does not fit in a column under this stands under its label
constexpr int kDescription = 12;    // a description cut to less says nothing

Text spaces_(int n) { return {{std::string(static_cast<std::size_t>(std::max(n, 0)), ' ')}}; }

std::string row_(Text text, const Room& room) {
    while (!text.empty() && text.back().text.find_first_not_of(' ') == std::string::npos) text.pop_back();
    if (!text.empty()) text.back().text.erase(text.back().text.find_last_not_of(' ') + 1);
    return prose::paint(text, room.color) + "\n";
}

// `text` behind `lead`, its later rows at `hang`.
std::string hung_(Text lead, const Text& text, int hang, const Room& room) {
    const int at = prose::columns(lead), limit = room.width;
    std::string out;
    for (auto& cells : prose::wrap(text, limit > 0 ? std::max(limit - at, 1) : 0, limit > 0 ? std::max(limit - hang, 1) : 0)) {
        lead.append_range(cells);
        out += row_(std::exchange(lead, spaces_(hang)), room);
    }
    return out;
}

glyph::Icon icon_(Mark m) {
    switch (m) {
        case Mark::Done:    return glyph::Icon::Done;
        case Mark::Failed:  return glyph::Icon::Failed;
        case Mark::Warn:    return glyph::Icon::Warn;
        case Mark::Current: return glyph::Icon::Current;
        default:            return glyph::Icon::Next;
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

// One row of a list, and how many of it are not shown.
Text folded_(std::span<const Text> list, int width) {
    Text row;
    std::size_t shown = 0;
    const auto rest = [&](std::size_t after) { return after < list.size() ? std::format("  … {} more", list.size() - after) : std::string(); };
    for (int used = 0; shown < list.size(); ++shown) {
        used += prose::columns(list[shown]) + (shown > 0 ? kGap : 0);
        if (shown > 0 && width > 0 && used + prose::columns(rest(shown + 1)) > width) break;
        if (shown > 0) row.append_range(spaces_(kGap));
        row.append_range(list[shown]);
    }
    if (shown < list.size()) row.push_back({rest(shown), Role::Muted, false, true});
    return row;
}

// All of a list in columns, which are read along the rows.
std::vector<Text> columns_(std::span<const Text> list, int width) {
    int widest = 0;
    for (const auto& item : list) widest = std::max(widest, prose::columns(item));
    const auto across = static_cast<std::size_t>(width > 0 ? std::max((width + kGap) / (widest + kGap), 1) : static_cast<int>(list.size()));
    std::vector<Text> rows;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (i % across == 0) rows.emplace_back();
        rows.back().append_range(list[i]);
        if ((i + 1) % across != 0) rows.back().append_range(spaces_(widest - prose::columns(list[i]) + kGap));
    }
    return rows;
}

std::string field_(const Field& f, int labels, const Room& room) {
    const int text = text_column(room), column = text + labels + (room.terminal ? kLabelGap : kGap);
    const int left = room.width > 0 ? room.width - column : 0;
    auto head = lead(f.mark, room);
    const Text first = f.list.empty() ? f.value : f.folded ? folded_(f.list, std::max(left, 1)) : f.list.front();
    const bool beside = room.width == 0 || prose::columns(first) <= left || (left >= kValue && prose::widest(first) <= left);
    const int at = beside ? column : text + kGap;
    std::string out;
    if (beside) head.push_back({prose::pad(f.label, column - text), Role::Muted});
    else { out = hung_(std::move(head), {{f.label, Role::Muted}}, text, room); head = spaces_(at); }
    if (f.list.empty()) {
        const int both = at + prose::columns(f.value) + kLabelGap + prose::columns(f.remark);
        if (f.remark.empty()) return out + hung_(std::move(head), f.value, at, room);
        if (room.width > 0 && both > room.width) return out + hung_(std::move(head), f.value, at, room) + hung_(spaces_(at), f.remark, at, room);
        auto value = f.value;
        value.append_range(spaces_(kLabelGap));
        value.append_range(f.remark);
        return out + hung_(std::move(head), value, at, room);
    }
    const int width = room.width > 0 ? std::max(room.width - at, 1) : 0;
    for (auto& row : f.folded ? std::vector<Text>(1, folded_(f.list, width)) : columns_(f.list, width)) {
        head.append_range(row);
        out += row_(std::exchange(head, spaces_(at)), room);
    }
    return out;
}

}  // namespace

Text lead(Mark mark, const Room& room) {
    const int text = text_column(room), margin = room.terminal ? screen::kMargin : 0;
    if (mark == Mark::None) return spaces_(text);
    const std::string icon(glyph::icon(room.icons, icon_(mark)));
    auto out = spaces_(margin);
    out.push_back({icon, role_(mark), mark != Mark::Next && mark != Mark::Current});
    out.append_range(spaces_(std::max(text - margin - prose::columns(icon), 1)));
    return out;
}

std::string line(Text lead, const Text& text, const Room& room, int hang) { return hung_(std::move(lead), text, text_column(room) + hang, room); }

std::string draw(const Result& block, const Room& room) {
    std::string out = line(lead(block.mark, room), block.text, room);
    for (const auto& detail : block.details) out += line(lead(Mark::None, room), detail, room);
    return out;
}

std::string draw(const Fields& block, const Room& room) {
    const auto indent = lead(Mark::None, room);
    std::string out;
    if (!block.title.empty()) out += line(indent, block.title, room);
    if (!block.about.empty()) out += (out.empty() ? "" : "\n") + line(indent, block.about, room);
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
    const auto indent = lead(Mark::None, room);
    std::string out;
    auto head = lead(block.mark, room);
    for (const auto part : std::views::split(block.summary, '\n')) {
        std::string_view text(part);
        const auto hang = static_cast<int>(std::min(text.find_first_not_of(' '), text.size()));
        text.remove_prefix(static_cast<std::size_t>(hang));
        head.append_range(spaces_(hang));
        out += line(std::exchange(head, indent), prose::read(text), room, hang);
    }
    const int labels = labels_(block.facts);
    for (const auto& f : block.facts) out += field_(f, labels, room);
    for (const auto& r : block.remarks) out += line(indent, {{r, Role::Muted}}, room);

    // What to do about it stands apart from what is known. What a command is for stands beside it, in one
    // column, or under it where a row has no room for both.
    if (!block.next.empty() && !out.empty() && !(block.facts.empty() && block.remarks.empty())) out += '\n';
    int commands = 0, reasons = 0;
    for (const auto& [command, why] : block.next) {
        if (!command.empty() && !why.empty()) commands = std::max(commands, prose::columns(command));
        if (!command.empty()) reasons = std::max(reasons, prose::columns(why));
    }
    const bool beside = room.width == 0 || text_column(room) + commands + kLabelGap + reasons <= room.width;
    for (const auto& [command, why] : block.next) {
        if (command.empty()) { out += line(lead(Mark::Next, room), prose::read(why), room); continue; }
        Text text{{command, Role::Accent, false, true}};
        if (beside && !why.empty()) text.append_range(Text{{std::string(static_cast<std::size_t>(commands - prose::columns(command) + kLabelGap), ' ')}, {why, Role::Muted}});
        out += line(lead(Mark::Next, room), text, room);
        if (!beside && !why.empty()) out += line(indent, {{why, Role::Muted}}, room);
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
    const int limit = room.width, text_at = text_column(room);
    std::vector<Place> place(n);
    const bool symbols = block.symbols && !room.terminal;
    const int begin = symbols ? 4 : text_at;
    int line = 0, at = begin;
    for (std::size_t c = 0; c < n; ++c) {
        if (natural[c] == 0) continue;
        const int left = limit == 0 ? natural[c] : limit - at;
        if (block.columns[c].overflow == Overflow::Cut) {
            place[c] = {line, at, left >= std::min(natural[c], kDescription) ? std::min(natural[c], left) : 0};
            continue;
        }
        const int least = block.columns[c].overflow == Overflow::Wrap ? std::min(natural[c], kValue)
                        : block.columns[c].overflow == Overflow::Shorten ? std::min(natural[c], kDescription) : natural[c];
        if (left < least && at > begin) { ++line; at = begin; }
        place[c] = {line, at, limit == 0 ? natural[c] : std::min(natural[c], limit - at)};
        at += place[c].width + kGap;
    }

    std::string out;
    for (const auto& row : block.rows) {
        if (!row.heading.empty()) {
            if (!out.empty()) out += '\n';
            out += xlings::ui::line(spaces_(text_at), {{row.heading, Role::Plain, true}}, room);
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
            if (p.line != on && wrote) { end(); text = spaces_(text_at); column = text_at; }
            on = p.line;
            const int to = std::max(p.at + (block.columns[c].right ? p.width - width : 0), wrote ? column + kGap : column);
            text.append_range(spaces_(to - column));
            column = to;
            if (block.columns[c].overflow == Overflow::Cut || block.columns[c].overflow == Overflow::Shorten) {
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
