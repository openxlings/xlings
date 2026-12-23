module xlings.entry.loose_json;

import std;
import nlohmann.json;

namespace xlings::entry::loose_json {

namespace {

using nlohmann::json;

constexpr auto npos = std::string_view::npos;
constexpr std::string_view kBlank = " \t\r\n";

// "line 5, column 3" of the `byte`th byte, counted from one.
std::string place_of(std::string_view text, std::size_t byte) {
    const auto before = text.substr(0, byte == 0 ? 0 : byte - 1);
    const auto line = before.rfind('\n');
    return std::format("line {}, column {}", std::ranges::count(before, '\n') + 1,
                       before.size() - (line == npos ? 0 : line + 1) + 1);
}

// The length of the string `text` begins with, its quotes included. One without an end ends with its line: JSON
// has no line break in a string, and what follows it is not swallowed.
std::size_t string_length(std::string_view text) {
    for (std::size_t i = 1; i < text.size(); ++i) {
        if (text[i] == '"') return i + 1;
        if (text[i] == '\n') return i;
        if (text[i] == '\\' && !text.substr(i + 1).starts_with('\n')) ++i;
    }
    return text.size();
}

std::size_t comment_length(std::string_view text) {
    if (text.starts_with("//")) return std::min(text.find('\n'), text.size());
    if (!text.starts_with("/*")) return 0;
    const auto end = text.find("*/", 2);
    return end == npos ? text.size() : end + 2;
}

// The length of the value `text` begins with: a string, what its brackets enclose, or the word up to a blank.
std::size_t value_length(std::string_view text) {
    int depth = 0;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (depth == 0 && (kBlank.contains(c) || c == ',' || c == '}' || c == ']')) return i;
        i += c == '"' ? string_length(text.substr(i)) : 1;
        if (c == '{' || c == '[') ++depth;
        if (c == '}' || c == ']') --depth;
        if (depth == 0 && std::string_view("\"}]").contains(c)) return i;
    }
    return text.size();
}

// The text without its comments, and with a blank for a comma that nothing follows.
std::string without_extras(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    auto comma = npos;   // in `out`: the last comma, while only blanks have followed it
    for (std::size_t i = 0; i < text.size();) {
        const auto rest = text.substr(i);
        if (const auto comment = comment_length(rest); comment > 0) {
            i += comment;
            continue;
        }
        const char c = rest.front();
        if ((c == '}' || c == ']') && comma != npos) out[comma] = ' ';
        if (c == ',') comma = out.size();
        else if (!kBlank.contains(c)) comma = npos;
        const auto taken = c == '"' ? string_length(rest) : 1;
        out += rest.substr(0, taken);
        i += taken;
    }
    return out;
}

struct Member {
    std::string_view name;       // with its quotes
    std::size_t at { 0 };        // where the name begins
    std::size_t value { 0 };     // what follows its colon
};

// The members of the outermost object: a name and a colon at its depth. Where the brackets do not pair the depth
// says nothing after the slip; there the lines do: one that begins with a name, as far in as the first such line.
std::vector<Member> members_of(std::string_view text, bool by_lines = false) {
    std::vector<Member> out;
    std::optional<std::string_view> indent;   // of the first line that begins with a name
    std::size_t line = 0;                     // where the line begins
    int depth = 0;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (c == '\n') line = i + 1;
        if (c == '{' || c == '[') ++depth;
        if (c == '}' || c == ']') --depth;
        if (c != '"') {
            ++i;
            continue;
        }
        const auto name = text.substr(i, string_length(text.substr(i)));
        const auto colon = text.find_first_not_of(kBlank, i + name.size());
        const auto before = text.substr(line, i - line);
        const bool begins = before.find_first_not_of(" \t") == npos;
        const bool named = colon != npos && text[colon] == ':';
        if (named && (by_lines && begins ? !indent || indent == before : depth == 1)) {
            if (begins) indent = before;
            out.push_back({name, i, colon + 1});
            depth = 1;
        }
        i += name.size();
    }
    return depth == 0 || by_lines ? out : members_of(text, true);
}

// The value `text` begins with, unless something else stands behind it on its line.
json value_of(std::string_view text) {
    text.remove_prefix(std::min(text.find_first_not_of(kBlank), text.size()));
    const auto length = value_length(text);
    const auto next = text.find_first_not_of(" \t\r", length);
    if (next != npos && !std::string_view("\n,}]").contains(text[next])) return json(json::value_t::discarded);
    return json::parse(text.substr(0, length), nullptr, false);
}

}  // namespace

Reading read(std::string_view text) {
    Reading out;
    try {
        out.doc = json::parse(text);
        out.object = out.doc.is_object();
        if (!out.object) out.doc = json::object();
        return out;
    } catch (const json::parse_error& e) {
        out.slip = place_of(text, e.byte);
    } catch (const json::exception&) {
        out.slip = "a number too large";
    }
    const auto plain = without_extras(text);
    if (auto whole = json::parse(plain, nullptr, false); whole.is_object()) {
        out.doc = std::move(whole);
        return out;
    }
    const auto members = members_of(plain);
    out.object = !members.empty();
    for (std::size_t i = 0; i < members.size(); ++i) {
        const auto& [quoted, at, begin] = members[i];
        const auto end = i + 1 < members.size() ? members[i + 1].at : plain.size();
        const auto name = json::parse(quoted, nullptr, false);
        if (!name.is_string()) continue;
        if (auto value = value_of(std::string_view(plain).substr(begin, end - begin)); value.is_discarded())
            out.lost.push_back(name.get<std::string>());
        else
            out.doc[name.get<std::string>()] = std::move(value);
    }
    return out;
}

}  // namespace xlings::entry::loose_json
