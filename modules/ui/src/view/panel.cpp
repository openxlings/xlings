// Panels of labels and values, lists, tables: what `info`, `config`, `self doctor`, `list` and
// `search` show.
module xlings.ui;

import std;
import nlohmann.json;

namespace xlings::ui {

using namespace mcpplibs::cliui;

namespace {

using nlohmann::json;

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
        const bool notable = f.value("highlight", false);
        auto [mark, text] = terminal ? marked_(label) : std::pair{Mark::None, label};
        if (f.value("alert", false)) mark = Mark::Warn;
        else if (!terminal && notable && mark == Mark::None) mark = Mark::Next;   // plain text has no weight to say it with
        const bool command = terminal && mark == Mark::Next;
        out.push_back({.label = text, .value = {{value, command ? Role::Accent : Role::Plain, notable, command}}, .mark = mark});
        if (const auto remark = value_(f.value("remark", "")); !remark.empty()) out.back().remark = {{remark, Role::Muted}};
    }
    return out;
}

// The object a screen is about: its name is what stands out on it.
Text title_(std::string_view coordinate) {
    auto text = prose::qualified_name(coordinate);
    text[1].role = Role::Accent;
    return text;
}

std::vector<Text> list_(const json& facts, std::string_view key) {
    std::vector<Text> out;
    for (const auto& item : facts.value(key, json::array()))
        if (item.is_string()) out.push_back({{item.get<std::string>(), Role::Plain, false, true}});
    return out;
}

std::string joined_(const json& facts, std::string_view key) {
    std::string out;
    for (const auto& item : facts.value(key, json::array())) out += (out.empty() ? "" : ", ") + item.get<std::string>();
    return out;
}

using Next = std::vector<Command>;

// What is here of a package: the version in effect and where that is said, the others, who uses them; or what
// to do about it.
std::vector<Field> here_(const json& facts, bool all, Next& next) {
    const auto coordinate = facts.value("coordinate", ""), active = facts.value("active", "");
    std::vector<Field> out;
    if (!active.empty()) {
        out.push_back({.label = "active", .value = {{active, Role::Plain, true, true}}});
        if (const auto place = facts.value("place", ""); !place.empty()) out.back().remark = {{"in " + place, Role::Muted}};
    }
    if (const auto packaged = facts.find("packaged"); packaged != facts.end()) {
        const auto available = packaged->value("available", 0);
        out.push_back({.label = "revision", .value = {{std::to_string(packaged->value("installed", 0))}},
                       .mark = packaged->value("usable", true) ? Mark::None : Mark::Warn, .remark = {{std::format("the index has {}", available), Role::Muted}}});
        next.push_back({std::format("xlings install {}@{}", coordinate, packaged->value("version", "")), std::format("its files as packaged in revision {}", available)});
    }
    if (auto installed = list_(facts, "installed"); !installed.empty()) out.push_back({.label = "installed", .list = std::move(installed), .folded = !all});
    // The SubOSes that have it, the shell's first; with `--all`, each with the version it uses.
    if (auto names = list_(facts, "used_by"); !names.empty()) {
        if (const auto uses = facts.find("used_versions"); all && uses != facts.end())
            for (auto& name : names)
                if (const auto version = uses->value(name.front().text, ""); !version.empty())
                    name.push_back({" " + version, Role::Muted, false, true});
        out.push_back({.label = "subos", .list = std::move(names), .folded = !all});
    }
    if (const auto version = facts.value("incomplete", ""); !version.empty()) {
        out.push_back({.label = "incomplete", .value = {{version + ": its files are here, its registration is not"}}, .mark = Mark::Warn});
        next.push_back({std::format("xlings install {}@{}", coordinate, version), "register it"});
    }
    if (const auto missing = facts.find("no_runner"); missing != facts.end()) {
        out.push_back({.label = "runner", .value = {{missing->value("message", "")}}, .mark = Mark::Warn});
        if (const auto install = missing->value("install", ""); !install.empty()) next.push_back({install, "the program that starts it"});
    }
    if (out.empty()) next.push_back({"xlings install " + coordinate, "it is not installed"});
    return out;
}

// `info`: what a package is, what there is of it, and what is here. The rows most questions are about; `--all`
// has every other one, which the last row says.
void show_package_(const json& j) {
    const auto& facts = j.at("facts");
    const auto room = screen::room();
    const bool all = facts.value("all", false);
    const auto coordinate = facts.value("coordinate", "");
    Next next;
    std::vector<Field> what, more;
    const auto add = [](std::vector<Field>& to, std::string label, std::string value) { if (!value.empty()) to.push_back({.label = std::move(label), .value = {{std::move(value)}}}); };
    const auto many = [&](std::vector<Field>& to, std::string label, std::string_view key, bool whole) {
        if (auto list = list_(facts, key); !list.empty()) to.push_back({.label = std::move(label), .list = std::move(list), .folded = !whole});
    };
    const auto homepage = facts.value("homepage", ""), repo = facts.value("repo", "");
    add(what, "homepage", homepage.empty() ? repo : homepage);
    if (all && repo != homepage) add(what, "repo", repo);
    add(what, "license", joined_(facts, "licenses"));
    // Where programs of several platforms start here, a version that not all of them have says which do.
    if (auto versions = list_(facts, "available"); !versions.empty()) {
        if (const auto on = facts.find("available_on"); on != facts.end())
            for (auto& version : versions)
                if (const auto which = joined_(*on, version.front().text); !which.empty()) version.push_back({std::format(" ({})", which), Role::Muted, false, true});
        what.push_back({.label = "available", .list = std::move(versions), .folded = !facts.value("all_versions", false)});
    }
    if (const auto why = facts.value("platform_why", ""); !why.empty())
        what.push_back({.label = "platform", .value = {{facts.value("platform", "")}}, .remark = {{why, Role::Muted}}});
    if (all) many(what, "aliases", "aliases", true);
    many(what, "requires", "runtime_deps", all);
    if (all) many(what, "to build", "build_deps", true);
    if (all) {
        // The rows without a place of their own above.
        constexpr std::array<std::string_view, 19> placed{"description", "homepage", "repo", "licenses", "available", "aliases", "deps", "runtime deps", "build deps", "selected platform",
                                                          "selected version", "selected installed", "repair", "active", "from", "revision", "installed", "subos", "extensions"};
        for (const char* part : {"fields", "extra_fields"})
            for (auto& f : fields_(j.value(part, json::array()), true))
                if (!std::ranges::contains(placed, f.label)) more.push_back(std::move(f));
    }
    auto here = here_(facts, all, next);
    if (!all) next.push_back({std::format("xlings info {} --all", coordinate.substr(coordinate.find(':') + 1)), "all versions, paths and bindings"});
    const Fields block{.title = title_(coordinate), .about = {{facts.value("description", "")}}, .groups = {std::move(what), std::move(here), std::move(more)}};
    auto text = draw(block, room);
    if (!next.empty()) text += "\n" + draw(Message{.next = std::move(next)}, room);
    screen::write(Stream::Out, screen::Kind::Fields, text);
}

// `use <program>`: its versions here, newest first, the one in effect marked.
void show_versions_(const json& j) {
    Rows block{.columns = {{Overflow::Keep}, {Overflow::Wrap}}};
    for (const auto& f : j.value("fields", json::array())) {
        const bool active = f.value("highlight", false);
        block.rows.push_back({.cells = {{{f.value("label", ""), Role::Plain, active, true}}, {{f.value("value", ""), Role::Muted}}}, .mark = active ? Mark::Current : Mark::None});
    }
    show(block, screen::Kind::Rows);
}

// `self doctor`: what was found or repaired, each with its command; then the verdict of a home that needs
// nothing, or the command that repairs the rest. The sums of the plain text are not repeated.
void show_doctor_(const json& j) {
    const auto notes = j.value("notes", ""), verdict = j.value("verdict", ""), repairs = j.value("repairs", "");
    auto list = json::array();
    for (const auto& f : j.value("fields", json::array())) {
        const auto label = f.value("label", "");
        const bool said = f.value("count", false) || label == "hint" || label.ends_with("nothing to do") || (label == "status" && !verdict.empty());
        if (!said) list.push_back(f);
    }
    // The command that answers a finding stands under it.
    std::vector<Field> found;
    for (auto& f : fields_(list, true)) {
        if (f.mark == Mark::Next && !found.empty() && found.back().remark.empty()) found.back().remark = std::move(f.value);
        else found.push_back(std::move(f));
    }
    if (!found.empty()) show(Fields{.groups = {std::move(found)}}, screen::Kind::Fields);
    if (verdict.empty()) {
        if (!notes.empty()) show_detail(Stream::Out, notes);
        if (!repairs.empty()) show(Message{.next = {{repairs, "repairs what it can"}}}, screen::Kind::Message);
        return;
    }
    Result shown{.mark = Mark::Done, .text = {{verdict}}};
    if (!notes.empty()) shown.details.push_back({{notes, Role::Muted}});
    show(shown, screen::Kind::Result);
}

}  // namespace

void show_panel_(const json& j) {
    const auto room = screen::room();
    if (room.terminal && j.contains("facts")) { show_package_(j); return; }
    if (room.terminal && j.contains("program")) { show_versions_(j); return; }
    if (room.terminal && j.value("title", "") == "xlings self doctor") { show_doctor_(j); return; }
    auto title = j.value("title", "");
    if (room.terminal && title.starts_with("xlings ")) title.clear();   // the command just typed
    Text heading;
    if (!title.empty()) heading = {{title, room.terminal ? Role::Accent : Role::Plain, true}};
    const Fields block{.title = std::move(heading),
                       .groups = {fields_(j.value("fields", json::array()), room.terminal),
                                  fields_(j.value("extra_fields", json::array()), room.terminal)}};
    auto text = draw(block, room);
    Next next;
    for (const auto& c : j.value("next", json::array())) next.push_back({c.value("command", ""), c.value("why", "")});
    if (!next.empty()) text += "\n" + draw(Message{.next = std::move(next)}, room);
    screen::write(Stream::Out, screen::Kind::Fields, text);
}

// Rows of a package, what qualifies it, its description. No title: the command just typed says it.
void show_list_(const json& j) {
    Rows block{.columns = {{Overflow::Keep}, {Overflow::Shorten}, {Overflow::Cut}}, .sign = j.value("numbered", false) ? sign::package : ""};
    for (const auto& item : j.value("items", json::array())) {
        const auto cell = [&](std::size_t i) { return item.is_array() && item.size() > i ? item[i].get<std::string>() : std::string(); };
        const auto name = item.is_string() ? item.get<std::string>() : cell(0);
        const auto status = cell(2);
        const bool wanting = status.starts_with("degraded") || status.starts_with("not installed");
        block.rows.push_back({.cells = {prose::qualified_name(name), {{status, wanting ? Role::Warn : Role::Muted}}, {{cell(1), Role::Muted}}}});
    }
    show(block, screen::Kind::Rows);
}

namespace {

// A time a program wrote (`2026-12-29T17:59:47Z`) as how long ago that was; any other text as it is. Read by
// hand: libc++ has no `std::chrono::parse`.
std::string ago_(const std::string& text) {
    constexpr std::string_view form = "0000-00-00T00:00:00";
    if (text.size() < form.size()) return text;
    std::array<int, 6> part{};
    for (std::size_t i = 0, n = 0; i < form.size(); ++i) {
        const bool digit = text[i] >= '0' && text[i] <= '9';
        if (digit != (form[i] == '0') || (!digit && text[i] != form[i])) return text;
        if (digit) part[n] = part[n] * 10 + (text[i] - '0');
        else ++n;
    }
    const std::chrono::year_month_day day{std::chrono::year{part[0]}, std::chrono::month(unsigned(part[1])), std::chrono::day(unsigned(part[2]))};
    if (!day.ok()) return text;
    const auto at = std::chrono::sys_days{day} + std::chrono::hours{part[3]} + std::chrono::minutes{part[4]} + std::chrono::seconds{part[5]};
    const auto past = std::max<long long>((std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) - at).count(), 0);
    if (past < 90) return std::format("{} s ago", past);
    if (past < 5400) return std::format("{} min ago", past / 60);
    if (past < 172800) return std::format("{} h ago", past / 3600);
    return std::format("{} days ago", past / 86400);
}

}  // namespace

// A table under its `title`, the row in effect marked (`current`). A person reads how long ago a time was, a
// program the time. The last column goes on under itself; a window too narrow for all of them is without those
// `spare` names, the first of them first.
void show_table_(const json& j) {
    const auto headers = j.value("headers", json::array()), rows = j.value("rows", json::array());
    const bool person = screen::room().terminal;
    const auto current = j.value("current", -1);
    Rows block;
    block.columns.resize(headers.size(), {Overflow::Keep});
    if (!block.columns.empty()) block.columns.back().overflow = Overflow::Wrap;
    const auto spare = j.value("spare", json::array());
    for (std::size_t c = 0; c < headers.size(); ++c) {
        block.header.push_back(headers[c].get<std::string>());
        block.columns[c].rank = static_cast<int>(spare.end() - std::ranges::find(spare, headers[c]));
    }
    for (int n = 0; const auto& r : rows) {
        Row row{.mark = person && n++ == current ? Mark::Current : Mark::None};
        for (const auto& c : r) row.cells.push_back({{person ? ago_(c.get<std::string>()) : c.get<std::string>()}});
        block.rows.push_back(std::move(row));
    }
    const auto title = j.value("title", "");
    const auto room = screen::room();
    screen::write(Stream::Out, screen::Kind::Rows, (title.empty() ? std::string() : heading({{title}}, room)) + draw(block, room));
}

}  // namespace xlings::ui
