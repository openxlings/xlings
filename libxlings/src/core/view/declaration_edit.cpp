module xlings.core.view.declaration;

import std;
import tomlplusplus;
import xlings.core.platforms;

namespace xlings::view::edit {

namespace {

struct Line {
    std::string_view body;   // without its line ending
    std::string_view eol;    // "\n", "\r\n" or "" (the last line of a file may have none)
};

std::vector<Line> lines_of(std::string_view text) {
    std::vector<Line> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const auto nl = text.find('\n', at);
        if (nl == std::string_view::npos) {
            out.push_back({text.substr(at), {}});
            break;
        }
        const bool cr = nl > at && text[nl - 1] == '\r';
        out.push_back({text.substr(at, nl - at - (cr ? 1 : 0)), text.substr(nl - (cr ? 1 : 0), cr ? 2 : 1)});
        at = nl + 1;
    }
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// `[name]` (not `[[name]]`), with an optional comment after it.
bool is_header(std::string_view line, std::string_view name) {
    auto t = trim(line);
    if (!t.starts_with('[') || t.starts_with("[[")) return false;
    const auto close = t.find(']');
    if (close == std::string_view::npos) return false;
    if (trim(t.substr(1, close - 1)) != name) return false;
    const auto rest = trim(t.substr(close + 1));
    return rest.empty() || rest.starts_with('#');
}

// Any table header, `[x]` or `[[x]]`, ends the table before it.
bool is_any_header(std::string_view line) {
    const auto t = trim(line);
    return t.starts_with('[');
}

bool is_blank_or_comment(std::string_view line) {
    const auto t = trim(line);
    return t.empty() || t.starts_with('#');
}

struct Key {
    std::string name;
    std::size_t end { 0 };   // the index just after the key in the line
    bool ok { false };
};

// The key at the start of an entry line: bare, "basic" or 'literal' (no dotted keys: a dotted key is
// another table, and the reader refuses it).
Key key_of(std::string_view line) {
    Key k;
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i >= line.size()) return k;
    if (line[i] == '"') {
        std::size_t j = i + 1;
        std::string name;
        while (j < line.size() && line[j] != '"') {
            if (line[j] == '\\' && j + 1 < line.size()) { name += line[j + 1]; j += 2; continue; }
            name += line[j++];
        }
        if (j >= line.size()) return k;
        k.name = name;
        k.end = j + 1;
    } else if (line[i] == '\'') {
        const auto close = line.find('\'', i + 1);
        if (close == std::string_view::npos) return k;
        k.name = std::string(line.substr(i + 1, close - i - 1));
        k.end = close + 1;
    } else {
        std::size_t j = i;
        while (j < line.size() && (std::isalnum(static_cast<unsigned char>(line[j])) || line[j] == '_' || line[j] == '-')) ++j;
        if (j == i) return k;
        k.name = std::string(line.substr(i, j - i));
        k.end = j;
    }
    k.ok = true;
    return k;
}

// The index just after the value that starts at `i`; npos when the value spans lines or is one this
// editor does not read.
std::size_t value_end(std::string_view s, std::size_t i) {
    if (i >= s.size()) return std::string_view::npos;
    if (s[i] == '"') {
        if (s.substr(i).starts_with("\"\"\"")) return std::string_view::npos;
        for (std::size_t j = i + 1; j < s.size(); ++j) {
            if (s[j] == '\\') { ++j; continue; }
            if (s[j] == '"') return j + 1;
        }
        return std::string_view::npos;
    }
    if (s[i] == '\'') {
        if (s.substr(i).starts_with("'''")) return std::string_view::npos;
        const auto close = s.find('\'', i + 1);
        return close == std::string_view::npos ? close : close + 1;
    }
    if (s[i] == '{') {
        int depth = 0;
        for (std::size_t j = i; j < s.size(); ++j) {
            if (s[j] == '"' || s[j] == '\'') {
                const char q = s[j];
                for (++j; j < s.size() && s[j] != q; ++j)
                    if (q == '"' && s[j] == '\\') ++j;
                continue;
            }
            if (s[j] == '{') ++depth;
            else if (s[j] == '}' && --depth == 0) return j + 1;
        }
        return std::string_view::npos;
    }
    std::size_t j = i;
    while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s[j] != '#' && s[j] != ',') ++j;
    return j;
}

std::string quote(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

// A value as the file has it: a constraint, or one with its platform (`^23+openkal`) as the table of both.
std::string written(std::string_view value) {
    const auto platform = platforms::word(value);
    return platform.empty() ? quote(value) : std::format("{{ version = {}, platform = {} }}", quote(platforms::bare(value)), quote(platform));
}

toml::table table_of(std::string_view value) {
    return toml::table{{"version", platforms::bare(value)}, {"platform", platforms::word(value)}};
}

// `{ version = "^23", platform = "openkal" }` as the one text it is; nothing for a table by platform.
std::optional<std::string> with_platform(std::string_view value) {
    try {
        const auto parsed = toml::parse(std::format("v = {}", value));
        const auto* table = parsed["v"].as_table();
        const auto version = table ? (*table)["version"].value<std::string>() : std::nullopt;
        if (!version) return std::nullopt;
        const auto platform = (*table)["platform"].value<std::string>();
        return platforms::with(*version, platform.value_or(""));
    } catch (const toml::parse_error&) {
        return std::nullopt;
    }
}

// The string a basic or literal string value holds; empty when the value is not a string.
std::string string_of(std::string_view value) {
    if (value.size() < 2 || (value.front() != '"' && value.front() != '\'')) return {};
    std::string out;
    for (std::size_t i = 1; i + 1 < value.size(); ++i) {
        if (value.front() == '"' && value[i] == '\\' && i + 2 < value.size()) { out += value[++i]; continue; }
        out += value[i];
    }
    return out;
}

// Every other table and key of the text says what it said, and `[dependencies]` says it with exactly the
// change made: the editor's own check that it kept the file.
bool kept(std::string_view before, std::string_view after, const Change& change, const std::vector<std::string>& spellings) {
    toml::table a, b;
    try {
        a = toml::parse(before);
        b = toml::parse(after);
    } catch (const toml::parse_error&) {
        return false;
    }
    const auto text = [](const toml::node& n) {
        std::ostringstream s;
        s << toml::json_formatter{n};
        return s.str();
    };
    // The expected table: the old one, with the change.
    toml::table expected;
    const auto* old = a.get_as<toml::table>("dependencies");
    if (old) expected = *old;
    std::string existing;
    for (const auto& name : spellings)
        if (old && old->contains(name)) { existing = name; break; }
    const auto name = existing.empty() ? change.key : existing;
    if (change.kind == Change::Kind::Set && !platforms::word(change.value).empty())
        expected.insert_or_assign(name, table_of(change.value));
    else if (change.kind == Change::Kind::Set) expected.insert_or_assign(name, change.value);
    else for (const auto& name : spellings) expected.erase(name);
    const auto* got = b.get_as<toml::table>("dependencies");
    if (!got && !expected.empty()) return false;
    if (got && text(*got) != text(expected)) return false;
    for (auto&& [key, value] : a) {
        if (key == "dependencies") continue;
        const auto* other = b.get(key.str());
        if (!other || text(*other) != text(value)) return false;
    }
    for (auto&& [key, value] : b)
        if (key != "dependencies" && !a.contains(key.str())) return false;
    return true;
}

}  // namespace

std::string spell_key(std::string_view key) {
    const bool bare = !key.empty() && std::ranges::all_of(key, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
    });
    return bare ? std::string(key) : quote(key);
}

std::expected<Edited, std::string> apply(std::string_view text, const Change& change) {
    std::vector<std::string> spellings{change.key};
    spellings.insert(spellings.end(), change.aliases.begin(), change.aliases.end());
    const auto refuse = [&](std::string_view why) -> std::expected<Edited, std::string> {
        return std::unexpected(std::format("{}; to do it by hand, {}", why,
                                           change.kind == Change::Kind::Set
                                               ? std::format("write `{} = {}` under [dependencies]", spell_key(change.key), written(change.value))
                                               : std::format("delete the `{}` entry of [dependencies]", spell_key(change.key))));
    };
    try {
        (void)toml::parse(text);
    } catch (const toml::parse_error& e) {
        return refuse(std::format("the file is not TOML (line {}: {})", e.source().begin.line, e.description()));
    }
    auto lines = lines_of(text);
    std::string eol = "\n";
    for (const auto& l : lines)
        if (!l.eol.empty()) { eol = std::string(l.eol); break; }

    // The `[dependencies]` table: its header and the lines up to the next header.
    std::size_t header = lines.size();
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (is_header(lines[i].body, "dependencies")) { header = i; break; }
    std::size_t end = lines.size();
    if (header < lines.size())
        for (std::size_t i = header + 1; i < lines.size(); ++i)
            if (is_any_header(lines[i].body)) { end = i; break; }

    // The entry, if the table has one.
    std::size_t entry = lines.size();
    std::size_t valueFrom = 0, valueTo = 0;
    std::size_t lastEntry = header;
    if (header < lines.size()) {
        for (std::size_t i = header + 1; i < end; ++i) {
            if (is_blank_or_comment(lines[i].body)) continue;
            lastEntry = i;
            const auto k = key_of(lines[i].body);
            if (!k.ok || std::ranges::find(spellings, k.name) == spellings.end()) continue;
            auto rest = lines[i].body.substr(k.end);
            std::size_t p = 0;
            while (p < rest.size() && (rest[p] == ' ' || rest[p] == '\t')) ++p;
            if (p >= rest.size() || rest[p] != '=') continue;
            ++p;
            while (p < rest.size() && (rest[p] == ' ' || rest[p] == '\t')) ++p;
            const auto to = value_end(rest, p);
            if (to == std::string_view::npos)
                return refuse(std::format("line {}'s value is not one this editor reads (it spans lines or is a multi-line string)", i + 1));
            entry = i;
            valueFrom = k.end + p;
            valueTo = k.end + to;
            break;
        }
    }

    Edited out;
    std::string result;
    const auto join = [&](std::size_t upto) {
        for (std::size_t i = 0; i < upto && i < lines.size(); ++i) { result += lines[i].body; result += lines[i].eol; }
    };
    if (entry < lines.size()) {
        const auto value = std::string(lines[entry].body.substr(valueFrom, valueTo - valueFrom));
        const auto stated = value.front() == '{' ? with_platform(value) : std::nullopt;
        out.outcome.before = value.front() == '{' ? stated.value_or(value) : string_of(value);
        if (change.kind == Change::Kind::Remove) {
            join(entry);
            for (std::size_t i = entry + 1; i < lines.size(); ++i) { result += lines[i].body; result += lines[i].eol; }
            out.outcome.kind = Outcome::Kind::Removed;
        } else if (value.front() == '{' && !stated) {
            return refuse(std::format("{} is declared by platform on line {}, which a command does not rewrite", spell_key(change.key), entry + 1));
        } else if (out.outcome.before == change.value) {
            out.text = std::string(text);
            out.outcome.kind = Outcome::Kind::Unchanged;
            out.outcome.line = static_cast<int>(entry + 1);
            return out;
        } else {
            join(entry);
            result += lines[entry].body.substr(0, valueFrom);
            result += written(change.value);
            result += lines[entry].body.substr(valueTo);
            result += lines[entry].eol;
            for (std::size_t i = entry + 1; i < lines.size(); ++i) { result += lines[i].body; result += lines[i].eol; }
            out.outcome.kind = Outcome::Kind::Replaced;
            out.outcome.line = static_cast<int>(entry + 1);
        }
    } else if (change.kind == Change::Kind::Remove) {
        out.text = std::string(text);
        return out;   // nothing to remove
    } else {
        const auto added = std::format("{} = {}", spell_key(change.key), written(change.value));
        if (header < lines.size()) {
            // After the table's last entry, or its header when it has none.
            const std::size_t at = lastEntry + 1;
            join(at);
            if (at > 0 && lines[at - 1].eol.empty()) result += eol;
            result += added;
            result += eol;
            for (std::size_t i = at; i < lines.size(); ++i) { result += lines[i].body; result += lines[i].eol; }
            out.outcome.line = static_cast<int>(at + 1);
        } else {
            join(lines.size());
            if (!result.empty() && !result.ends_with('\n')) result += eol;
            if (!result.empty()) result += eol;
            result += "[dependencies]" + eol + added + eol;
            out.outcome.line = static_cast<int>(std::ranges::count(result, '\n'));
        }
        out.outcome.kind = Outcome::Kind::Added;
    }
    if (!kept(text, result, change, spellings))
        return refuse("the change would alter more of the file than the entry (the table is written in a form this editor does not read)");
    out.text = std::move(result);
    return out;
}

}  // namespace xlings::view::edit
