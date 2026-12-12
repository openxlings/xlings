module luban.diag;

import std;
import nlohmann.json;

namespace luban::diag {

namespace {

// Two-column detail block, aligned on the widest label.
//
// The width is computed here rather than fixed, because the alternative --
// a hardcoded indent -- is what `xvm::render()` did: it padded to 10 columns
// while `log::emit_line_` was already indenting continuations by the tag
// width (8 for "[error] "), so every detail line landed at column 18 and the
// block looked detached from its summary.
//
// Labels are compared by byte length on purpose: they are ASCII by
// construction (see the invariant test), and reaching for a display-width
// function here would put `core` in debt to a module it must not depend on.
std::size_t label_width_(const std::vector<Fact>& facts,
                         const std::vector<Action>& actions,
                         bool hasSource) {
    std::size_t w = hasSource ? std::string_view{"from"}.size() : 0;
    for (const auto& f : facts)   w = std::max(w, f.label.size());
    for (const auto& a : actions) w = std::max(w, a.label.size());
    return w;
}

void append_row_(std::string& out, std::string_view label,
                 std::string_view value, std::size_t width) {
    out += '\n';
    out += "  ";
    out += label;
    for (std::size_t i = label.size(); i < width; ++i) out += ' ';
    out += "   ";
    out += value;
}

}  // namespace

[[nodiscard]] std::string render(const Diagnostic& d) {
    std::string out = d.summary;

    const bool hasSource = !d.source.empty();
    const auto width = label_width_(d.facts, d.actions, hasSource);

    if (hasSource) append_row_(out, "from", d.source, width);
    for (const auto& f : d.facts)   append_row_(out, f.label, f.value, width);
    for (const auto& a : d.actions) {
        append_row_(out, a.label,
                    a.command.empty() ? std::string_view{} : std::string_view{a.command},
                    width);
    }
    if (d.nothingChanged) {
        // Its own line at the block indent, NOT a two-column row: it is a
        // statement about the whole diagnostic, not a labelled detail, and
        // padding it into the value column made it look like the value of an
        // unnamed field.
        out += "\n  nothing was changed";
    }
    return out;
}

std::string_view to_string(Level level) {
    switch (level) {
        case Level::Note: return "note";
        case Level::Warn: return "warn";
        case Level::Error: return "error";
    }
    return "error";
}

nlohmann::json to_json(const Diagnostic& d) {
    nlohmann::json j = {{"level", std::string(to_string(d.level))}, {"code", d.code}, {"summary", d.summary}};
    if (!d.source.empty()) j["source"] = d.source;
    j["facts"] = nlohmann::json::array();
    for (const auto& f : d.facts) j["facts"].push_back({{"label", f.label}, {"value", f.value}});
    j["actions"] = nlohmann::json::array();
    for (const auto& a : d.actions) j["actions"].push_back({{"label", a.label}, {"command", a.command}});
    j["nothingChanged"] = d.nothingChanged;
    return j;
}

[[nodiscard]] std::optional<std::string> validate(const Diagnostic& d) {
    if (d.summary.empty()) return "summary is empty";
    if (d.code.empty())    return "code is empty";
    if (d.summary.front() == '[') {
        return "summary starts with '[' -- the marker belongs to the renderer, "
               "not the message";
    }
    if (d.summary.back() == '.') return "summary ends with a period";
    if (d.summary.contains('\n')) {
        return "summary spans lines -- put the rest in facts/actions";
    }
    // A Note is a courtesy and may legitimately have nothing to do about it.
    // A Warn or an Error without a way out is the shape this module exists to
    // outlaw.
    if (d.level != Level::Note && d.actions.empty()) {
        return "no actions -- a problem with no way out is not ready to be shown";
    }
    for (const auto& a : d.actions) {
        if (a.label.empty()) return "action with an empty label";
    }
    // The two-column layout pads labels by BYTE length, which is only correct
    // while they are ASCII. Checked rather than assumed: `render()` cites this
    // invariant as its reason for not reaching for a display-width function,
    // and an unchecked invariant is just a comment. (Values and summaries are
    // free to be anything -- they are never padded.)
    const auto ascii = [](std::string_view s) {
        return std::ranges::all_of(s, [](unsigned char c) { return c < 0x80; });
    };
    for (const auto& f : d.facts) {
        if (!ascii(f.label)) return "fact label is not ASCII; column padding "
                                    "measures bytes, so it would misalign";
    }
    for (const auto& a : d.actions) {
        if (!ascii(a.label)) return "action label is not ASCII; column padding "
                                    "measures bytes, so it would misalign";
    }
    return std::nullopt;
}

bool matches(std::string_view shape, std::string_view command) {
    // Split the shape into its literal parts; a hole stands for at least one character.
    std::vector<std::string_view> parts;
    std::size_t at = 0;
    while (true) {
        const auto open = shape.find('{', at);
        if (open == std::string_view::npos) { parts.push_back(shape.substr(at)); break; }
        const auto close = shape.find('}', open);
        if (close == std::string_view::npos) return false;
        parts.push_back(shape.substr(at, open - at));
        at = close + 1;
    }
    if (parts.size() == 1) return command == parts.front();
    if (!command.starts_with(parts.front()) || !command.ends_with(parts.back())) return false;
    if (command.size() < parts.front().size() + parts.back().size() + (parts.size() - 1)) return false;
    // Each hole takes at least one character; the literal parts between are found in order.
    std::size_t pos = parts.front().size();
    const auto end = command.size() - parts.back().size();
    for (std::size_t i = 1; i + 1 < parts.size(); ++i) {
        const auto found = command.find(parts[i], pos + 1);
        if (found == std::string_view::npos || found + parts[i].size() > end) return false;
        pos = found + parts[i].size();
    }
    return pos < end;
}

const Way* way_of(const Row& row, const Action& action) {
    // Of the ways a command fits, the one whose shape says the most of it (`... --force -y` over
    // `... -y`, whose hole would take `--force` too).
    const auto literal = [](std::string_view shape) {
        std::size_t n = 0;
        bool hole = false;
        for (const char c : shape) {
            if (c == '{') hole = true;
            else if (c == '}') hole = false;
            else if (!hole) ++n;
        }
        return n;
    };
    const Way* best = nullptr;
    for (const auto& w : row.ways)
        if (w.label == action.label && matches(w.shape, action.command)
            && (!best || literal(w.shape) > literal(best->shape)))
            best = &w;
    return best;
}

std::optional<std::string> check(std::span<const Row> table, const Diagnostic& d) {
    const auto row = std::ranges::find(table, std::string_view{d.code}, &Row::code);
    if (row == table.end()) return std::format("'{}' is not in the code table", d.code);
    if (std::ranges::find(row->levels, d.level) == row->levels.end())
        return std::format("'{}' is emitted as {}, which its row does not have", d.code, to_string(d.level));
    for (const auto& a : d.actions) {
        if (a.command.contains('<') && a.command.contains('>'))
            return std::format("'{}': the way '{}' has a placeholder: {}", d.code, a.label, a.command);
        if (!way_of(*row, a))
            return std::format("'{}': '{}' -> '{}' is not a way of its row", d.code, a.label, a.command);
    }
    return std::nullopt;
}

std::string_view to_string(Reach reach) { return reach == Reach::Here ? "here" : "elsewhere"; }

nlohmann::json to_json(std::span<const Row> table) {
    nlohmann::json rows = nlohmann::json::array();
    for (const auto& r : table) {
        nlohmann::json levels = nlohmann::json::array();
        for (const auto l : r.levels) levels.push_back(std::string(to_string(l)));
        nlohmann::json ways = nlohmann::json::array();
        for (const auto& w : r.ways)
            ways.push_back({{"label", std::string(w.label)}, {"shape", std::string(w.shape)},
                            {"reach", std::string(to_string(w.reach))}});
        rows.push_back({{"code", std::string(r.code)}, {"levels", std::move(levels)},
                        {"meaning", std::string(r.meaning)}, {"ways", std::move(ways)},
                        {"proof", std::string(r.proof)}});
    }
    return rows;
}

}  // namespace luban::diag
