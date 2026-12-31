// The SubOS screens. Off a terminal each keeps the line it has always been.
module xlings.ui;

import std;
import nlohmann.json;

namespace xlings::ui {

using namespace mcpplibs::cliui;

namespace {

using nlohmann::json;
using screen::Kind;

std::string plural_(int n, std::string_view one) { return std::format("{} {}{}", n, one, n == 1 ? "" : "s"); }

Text named_(std::string_view before, std::string_view name, std::string_view after = {}) {
    return {{std::string(before)}, {std::string(name), Role::Plain, true}, {std::string(after)}};
}

// The line of a terminal, or the plain one with what stands under it.
void say_(const Result& shown, std::string_view plain, std::initializer_list<std::string> under = {}) {
    const auto room = screen::room();
    if (room.terminal) { screen::write(Stream::Out, Kind::Result, draw(shown, room)); return; }
    std::string text(plain);
    for (const auto& u : under) text += "\n" + u;
    screen::write(Stream::Out, Kind::Result, text);
}

struct Entry { std::string name, dir; int commands { 0 }, packages { -1 }; bool active { false }; };

Entry entry_(const json& e) {
    return {e.value("name", ""), e.value("dir", ""), e.value("commands", e.value("pkgCount", 0)), e.value("packages", -1), e.value("active", false)};
}

// `commands` is how many names a SubOS routes, `packages` how many releases stand behind them: one
// llvm is one package and about forty commands. A count below zero was not made.
void show_entries_(std::span<const Entry> entries) {
    const auto room = screen::room();
    // A SubOS is one row at any width: its directory is there whole or not at all, and goes before the count of commands.
    Rows block{.columns = {{}, {.right = true}, {.right = true, .rank = 1}, {.rank = 2}}};
    for (const auto& e : entries) {
        Row row{.mark = e.active ? Mark::Current : Mark::None};
        row.cells.push_back({{e.name, Role::Plain, e.active}});
        if (room.terminal) {
            row.cells.push_back({{e.packages < 0 ? "" : plural_(e.packages, "package")}});
            row.cells.push_back({{plural_(e.commands, "command")}});
            row.cells.push_back({{e.dir, Role::Muted}});
        } else {
            row.cells.push_back({{std::format("({}  commands: {}{})", e.dir, e.commands,
                                              e.packages < 0 ? "" : std::format("  packages: {}", e.packages))}});
        }
        block.rows.push_back(std::move(row));
    }
    if (!room.terminal) block.columns = {{Overflow::Keep}, {Overflow::Cut}};
    screen::write(Stream::Out, Kind::Rows, draw(block, room));
}

}  // namespace

void show_subos_candidates_(const json& j) {
    if (j.value("auto_selected", false)) {
        const auto query = j.value("query", ""), selected = j.value("selected", "");
        say_({.text = named_("SubOS ", selected, std::format(" matches '{}'", query))},
             std::format("  {} resolved subos '{}' -> {}", glyph::arrow, query, selected));
        return;
    }
    std::vector<Entry> entries;
    for (const auto& c : j.value("candidates", json::array())) entries.push_back(entry_(c));
    show_entries_(entries);
    if (const auto hint = j.value("hint", ""); !hint.empty()) print_tip(hint);
}

void show_subos_list_(const json& j) {
    const bool all = j.value("all", false);
    std::vector<Entry> entries;
    int systems = 0;
    for (const auto& e : j.value("entries", json::array())) {
        const bool root = e.value("kind", "view") == "rootfs";
        // Another Luban system is luban's: counted, not listed.
        if (!all && root && !e.value("active", false) && !e.value("host", false)) { ++systems; continue; }
        auto entry = entry_(e);
        if (root) entry.name += std::string(e.value("host", false) ? " (root, /)" : " (root)") + (e.value("boot_entry", false) ? " [boot]" : "");
        entries.push_back(std::move(entry));
    }
    show_entries_(entries);
    // A project's own SubOSes: `xlings.toml`, and `xlings.<name>.toml` beside it (D123).
    if (const auto project = j.find("project"); project != j.end() && !(*project)["variants"].empty()) {
        std::string names;
        for (const auto& v : (*project)["variants"])
            names += std::format("{}{}{}", names.empty() ? "" : ", ", v.value("name", ""), v.value("active", false) ? " (this one)" : "");
        print_tip(std::format("this project's SubOSes: {} and {} (xlings subos use <name>)",
                              project->value("default_active", false) ? "the default (this one)" : "the default", names));
    }
    const auto kept = static_cast<int>(j.value("systems", json::array()).size());
    if (const int there = systems + kept; there > 0)
        print_tip(std::format("{} Luban system{}: luban ls{}", there, there == 1 ? "" : "s", systems > 0 ? " (or xlings subos list --all)" : ""));
}

void show_subos_made_(const json& j, bool forked) {
    const auto name = j.value("name", ""), from = j.value("from", "");
    const auto dir = forked ? j.value("dir", j.value("base", "")) : j.value("dir", "");
    const bool adopted = j.value("adopted", false);
    Result shown{.mark = Mark::Done, .text = named_("SubOS ", name, adopted ? " adopted" : from.empty() ? " created" : " created from " + from)};
    if (!dir.empty()) shown.details.push_back({{dir, Role::Muted}});
    std::string plain = std::format("  {} subos {}: {}", glyph::done, adopted ? "adopted" : "created", name);
    if (!from.empty()) plain += "\n    from: " + from;
    if (!dir.empty()) plain += std::format("\n    dir:{} {}", forked ? " " : "", dir);
    say_(shown, plain);
}

void show_subos_switched_(const json& j) {
    const auto name = j.value("name", ""), dir = j.value("dir", "");
    Result shown{.mark = Mark::Done, .text = named_("switched to SubOS ", name, " for every shell")};
    if (!dir.empty()) shown.details.push_back({{dir, Role::Muted}});
    say_(shown, std::format("  {} switched to subos {}  [global]{}", glyph::arrow, name, dir.empty() ? "" : std::format("  ({})", dir)));
}

// An environment made from an edition says which, and where to look.
void show_subos_entering_(const json& j, const Words& words) {
    const auto name = j.value("name", ""), edition = j.value("edition", "");
    const auto more = edition.empty() || !words.more_of ? std::string() : words.more_of(name);
    const auto from = edition.empty() ? std::string() : std::format(" · {}{}{}", edition, more.empty() ? "" : " · ", more);
    say_({.mark = Mark::Next, .text = named_("entering SubOS ", name, from + " (exit to leave)")},
         std::format("  {} entering subos {}{}  (exit to leave)", glyph::arrow, name, from));
}

void show_subos_already_in_(const json& j) {
    const auto name = j.value("name", "");
    say_({.text = named_("already in SubOS ", name)}, std::format("  {} already in subos {}", glyph::info, name));
}

void show_subos_nesting_(const json& j) {
    const auto from = j.value("from", ""), to = j.value("to", "");
    say_({.text = {{"SubOS "}, {to, Role::Plain, true}, {" inside SubOS "}, {from, Role::Plain, true}, {": `exit` returns to it"}}},
         std::format("  {} nesting subos {} -> {}  ('exit' returns to {})", sign::inside, from, to, from));
}

void show_subos_removed_(const json& j) {
    const auto name = j.value("name", "");
    say_({.mark = Mark::Done, .text = named_("SubOS ", name, " removed")}, std::format("  {} subos removed: {}", glyph::done, name));
}

// `subos upgrade`: what the edition moves, adds and leaves.
void show_subos_upgrade_(const json& j) {
    const auto name = j.value("name", "");
    const auto from = j.value("from", "");   // empty: its first edition
    show_line(Stream::Out, std::format("{}: {}{}", name, from.empty() ? from : from + " -> ", j.value("to", "")));
    Rows plan{.columns = {{Overflow::Keep}, {Overflow::Wrap}}};
    const auto add = [&](std::string_view what, std::string text) { plan.rows.push_back({.cells = {{{std::string(what), Role::Muted}}, {{std::move(text)}}}}); };
    for (const auto& r : j.value("upgrade", json::array()))
        add("upgrade", std::format("{} {} -> {}", r.value("key", ""), r.value("from", "").empty() ? "?" : r.value("from", ""), r.value("to", "")));
    for (const auto& a : j.value("add", json::array()))
        if (a.is_string()) add("add", a.get<std::string>());
    for (const auto& k : j.value("keep", json::array()))
        add("keep", k.value("dropped", false)
                ? std::format("{} (the edition no longer has it; `xlings remove` drops it)", k.value("key", ""))
                : std::format("{} {} (yours; the edition has {})", k.value("key", ""), k.value("from", ""), k.value("edition", "")));
    std::string stricter;
    if (const auto p = j.find("policy"); p != j.end() && p->is_object()) {
        const auto from = p->value("from", ""), to = p->value("to", "");
        if (p->value("applied", false)) {
            add("policy", std::format("{} -> {}", from.empty() ? "(none)" : from, to));
        } else {
            std::string what;
            for (const auto& l : p->value("loosened", json::array()))
                if (l.is_string()) what += (what.empty() ? "" : ", ") + l.get<std::string>();
            add("policy", std::format("{} kept: {} allows more ({})", from, to, what));
            stricter = std::format("xlings subos config {} --sandbox {}", name, to);
        }
    }
    if (!plan.rows.empty()) show(plan, Kind::Rows);
    if (!stricter.empty()) {
        if (screen::room().terminal) show_next(Stream::Out, stricter, "switch the policy");
        else screen::write(Stream::Out, Kind::Result, "   to switch: " + stricter);
    }
    if (j.value("up_to_date", false))
        show_line(Stream::Out, std::format("{} is up to date (as this home's index has it; `xlings update` refreshes the index)", name));
}

}  // namespace xlings::ui
