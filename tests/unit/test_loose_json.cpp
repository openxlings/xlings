import std;
import mcpplibs.mtest;
import nlohmann.json;
import xlings.entry.loose_json;

using namespace mcpplibs::mtest;
namespace loose = xlings::entry::loose_json;
using nlohmann::json;

namespace {

// A home's configuration as xlings writes it.
const json& config() {
    static const json value = {
        {"activeSubos", "work"},
        {"index_repos", json::array({{{"name", "ros2"}, {"url", "https://example.test/ros2.git"}}, {{"name", "own"}, {"url", "file:///srv/own"}}})},
        {"knownProjects", {{"/home/a/one", {{"lastSeen", "2026-12-01T00:00:00Z"}}}}},
        {"lang", "zh"},
        {"mirror", "CN"},
        {"subos", {{"default", {{"dir", ""}}}, {"work", {{"dir", ""}}}}},
        {"verifiedBy", "2026.12.22.2"},
        {"versions", {{"node", {{"versions", {{"22.0.0", {{"path", "C:\\x\\\"q\""}}}}}}}}}};
    return value;
}

std::string replaced(std::string text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    expect(fatal(ne(at, std::string::npos))) << from;
    return text.replace(at, from.size(), to);
}

}  // namespace

UTest LooseJson__TextThatIsJsonIsReadAsItIs{"LooseJson.TextThatIsJsonIsReadAsItIs", [] {
    const auto r = loose::read(config().dump(2));
    expect(r.object && r.slip.empty() && r.lost.empty());
    expect(r.doc == config());
    expect(loose::read("{}").object);
}};

// What people write by hand and JSON has not: nothing is lost to it.
UTest LooseJson__CommentsAndACommaTooManyCostNothing{"LooseJson.CommentsAndACommaTooManyCostNothing", [] {
    const auto whole = config().dump(2);
    for (const auto& text : {replaced(whole, "\"zh\",", "\"zh\",   // the language, \"quoted\""),
                             replaced(whole, "\"lang\"", "/* two\n lines */ \"lang\""),
                             replaced(whole, "\"file:///srv/own\"\n    }\n  ]", "\"file:///srv/own\",\n    },\n  ]"),
                             whole.substr(0, whole.size() - 2) + ",\n}"}) {
        const auto r = loose::read(text);
        expect(!r.slip.empty()) << "the place is told";
        expect(r.object && r.lost.empty()) << text;
        expect(r.doc == config()) << text;
    }
}};

// One slip costs the member it is in; its name and its place are told.
UTest LooseJson__ASlipCostsTheMemberItIsIn{"LooseJson.ASlipCostsTheMemberItIsIn", [] {
    const auto whole = config().dump(2);
    const std::vector<std::tuple<std::string, std::string, std::string>> slips{
        {replaced(whole, "\"CN\"", "CN"), "mirror", "line 19, column 13"},                 // no quotes
        {replaced(whole, "\"zh\"", "\"zh"), "lang", "line 18, column 15"},                 // one quote: ends with its line
        {replaced(whole, "    }\n  ],", "    },\n"), "index_repos", ""},                   // a bracket that is not closed
        {replaced(whole, "      \"dir\": \"\"\n    }\n  },", "      \"dir\": \"\"\n    }\n  ,"), "subos", ""},
        {replaced(whole, "\"https://example.test/ros2.git\"", "\"https://example.test/ros2.git\" x"), "index_repos", ""}};
    for (const auto& [text, name, place] : slips) {
        const auto r = loose::read(text);
        expect(eq(r.lost, std::vector<std::string>{name})) << text;
        if (!place.empty()) expect(eq(r.slip, place));
        auto rest = config();
        rest.erase(name);
        expect(r.doc == rest) << "lost beside `" << name << "`: " << json::diff(rest, r.doc).dump();
    }
    // A comma left out costs nothing, nor does a line that is no member.
    for (const auto* text : {"\"zh\"", "\"zh\"\n  mirror = CN", "\"zh\",\n  'theme': 'dark',"}) {
        const auto r = loose::read(replaced(whole, "\"zh\",", text));
        expect(!r.slip.empty() && r.lost.empty() && r.doc == config()) << text;
    }
}};

// Of a text that ends early, and of one without lines, what stands before the slip.
UTest LooseJson__WhatStandsBeforeTheSlipIsRead{"LooseJson.WhatStandsBeforeTheSlipIsRead", [] {
    const auto r = loose::read(R"({"mirror": "GLOBAL", oops)");
    expect(eq(r.doc.dump(), std::string(R"({"mirror":"GLOBAL"})")));
    expect(eq(r.slip, std::string("line 1, column 22")));
    expect(eq(loose::read(R"({"a": [1, 2], "b": nope, "c": {"d": 3}})").doc.dump(), std::string(R"({"a":[1,2],"c":{"d":3}})")));
    const auto whole = config().dump(2);
    const auto cut = loose::read(std::string_view(whole).substr(0, whole.find("\"verifiedBy\"")));
    expect(eq(cut.doc.value("mirror", ""), std::string("CN")));
    expect(cut.doc["subos"] == config()["subos"]);
    expect(!cut.doc.contains("versions"));
}};

UTest LooseJson__NoObjectIsNothingKnown{"LooseJson.NoObjectIsNothingKnown", [] {
    for (const std::string_view text : {"", "  \n", "[1, 2]", "\"text\"", "oops", "{", "\xff\xfe{\0\"\0"}) {
        const auto r = loose::read(text);
        expect(r.doc.is_object() && r.doc.empty()) << text;
        expect(!r.object || text == "{") << text;
    }
}};

// Whatever single character is dropped, doubled or replaced, a member away from it is read as it was.
UTest LooseJson__AMemberAwayFromTheSlipIsNeverLost{"LooseJson.AMemberAwayFromTheSlipIsNeverLost", [] {
    const auto whole = config().dump(2);
    std::vector<std::pair<std::string, std::size_t>> starts;   // each member, and where its line begins
    for (auto it = config().begin(); it != config().end(); ++it) starts.emplace_back(it.key(), whole.find(std::format("\n  \"{}\"", it.key())));
    std::ranges::sort(starts, {}, &std::pair<std::string, std::size_t>::second);
    const auto check = [&](const std::string& text, std::size_t at, std::string_view what) {
        const auto next = std::ranges::upper_bound(starts, at, {}, &std::pair<std::string, std::size_t>::second);
        const auto in = static_cast<std::size_t>(next - starts.begin());   // the member with the slip is the one before `in`
        const auto r = loose::read(text);
        for (std::size_t k = 0; k < starts.size(); ++k) {
            if (k + 1 >= in && k <= in) continue;                           // its own, and its neighbour's border
            const auto& name = starts[k].first;
            if (r.doc.contains(name) && r.doc[name] == config()[name]) continue;
            expect(fatal(false)) << what << " at " << at << " cost `" << name << "`:\n" << text.substr(at < 30 ? 0 : at - 30, 60);
        }
    };
    for (std::size_t at = 1; at < whole.size(); ++at) {
        auto dropped = whole; dropped.erase(at, 1);
        check(dropped, at, "a character dropped");
        auto doubled = whole; doubled.insert(at, 1, whole[at]);
        check(doubled, at, "a character doubled");
        for (const char c : {'"', '{', '}', '[', ']', ',', 'x'}) {
            auto other = whole; other[at] = c;
            check(other, at, "a character replaced");
        }
    }
}};
