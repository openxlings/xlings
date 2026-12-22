// Panels of labels and values, lists, tables: what `info`, `config`, `self doctor`, `list` and
// `search` show.
module xlings.ui;

import std;
import nlohmann.json;
import xlings.terminal.glyph;
import xlings.terminal.prose;

namespace xlings::ui {

namespace {

using nlohmann::json;

// `ns:name@version`: the name is the subject, what is around it is quiet.
Text package_(std::string_view coordinate) {
    const auto at = coordinate.rfind('@'), colon = coordinate.find(':');
    const auto from = colon == std::string_view::npos ? 0 : colon + 1;
    const auto to = at == std::string_view::npos || at < from ? coordinate.size() : at;
    return {{std::string(coordinate.substr(0, from)), Role::Muted, false, true},
            {std::string(coordinate.substr(from, to - from)), Role::Plain, true, true},
            {std::string(coordinate.substr(to)), Role::Muted, false, true}};
}

// A label the library marked (`✗ broken payload`): its symbol is the plain text's; on a terminal the
// icon says it.
std::pair<Mark, std::string> marked_(std::string_view label) {
    while (label.starts_with(' ')) label.remove_prefix(1);
    const std::array<std::pair<std::string_view, Mark>, 6> symbols{{
        {glyph::failed, Mark::Failed}, {glyph::warn, Mark::Warn}, {glyph::done, Mark::Done},
        {glyph::remedy, Mark::Next}, {glyph::note, Mark::None}, {glyph::bullet, Mark::None}}};
    for (const auto& [symbol, mark] : symbols)
        if (label.starts_with(symbol)) {
            label.remove_prefix(symbol.size());
            while (label.starts_with(' ')) label.remove_prefix(1);
            return {mark, std::string(label)};
        }
    return {Mark::None, std::string(label)};
}

// The words of a value stand one space apart, whatever the library put between them.
std::string value_(std::string text) {
    const auto [first, last] = std::ranges::unique(text, [](char a, char b) { return a == ' ' && b == ' '; });
    text.erase(first, last);
    return text;
}

std::vector<Field> fields_(const json& list, bool terminal) {
    std::vector<Field> out;
    if (!list.is_array()) return out;
    for (const auto& f : list) {
        const auto label = f.value("label", ""), value = value_(f.value("value", ""));
        const bool notable = f.value("highlight", false), alert = f.value("alert", false);
        auto [mark, text] = terminal ? marked_(label) : std::pair{Mark::None, label};
        if (alert) mark = Mark::Warn;
        else if (notable && mark == Mark::None) mark = Mark::Next;
        const bool command = terminal && mark == Mark::Next && !notable;
        out.push_back({text, {{value, command ? Role::Accent : Role::Plain, notable, command}}, mark});
    }
    return out;
}

}  // namespace

void show_panel_(const json& j) {
    const auto room = screen::room();
    auto title = j.value("title", "");
    if (room.terminal && title.starts_with("xlings ")) title.clear();   // the command just typed
    Fields block{.title = std::move(title),
                 .groups = {fields_(j.value("fields", json::array()), room.terminal),
                            fields_(j.value("extra_fields", json::array()), room.terminal)}};
    screen::write(screen::Stream::Out, screen::Kind::Fields, draw(block, room));
}

// Rows of a package, what qualifies it, its description. No title: the command just typed says it.
void show_list_(const json& j) {
    Rows block{.columns = {{Overflow::Keep}, {Overflow::Keep}, {Overflow::Cut}}, .symbols = j.value("numbered", false)};
    for (const auto& item : j.value("items", json::array())) {
        const auto cell = [&](std::size_t i) { return item.is_array() && item.size() > i ? item[i].get<std::string>() : std::string(); };
        const auto name = item.is_string() ? item.get<std::string>() : cell(0);
        const auto status = cell(2);
        block.rows.push_back({.cells = {package_(name), {{status, status.starts_with("degraded") ? Role::Warn : Role::Muted}}, {{cell(1), Role::Muted}}}});
    }
    show(block, screen::Kind::Rows);
}

void show_table_(const json& j) {
    const auto headers = j.value("headers", json::array()), rows = j.value("rows", json::array());
    Rows block;
    block.columns.resize(headers.size(), {Overflow::Keep});
    const auto add = [&](const json& cells, Role role) {
        Row row;
        for (const auto& c : cells) row.cells.push_back({{c.get<std::string>(), role}});
        block.rows.push_back(std::move(row));
    };
    if (!headers.empty()) add(headers, Role::Muted);
    for (const auto& r : rows)
        if (r.is_array()) add(r, Role::Plain);
    show(block, screen::Kind::Rows);
}

}  // namespace xlings::ui
