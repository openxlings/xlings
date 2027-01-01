// What a program is told, in the words of the person who reads it: the platform of a release is beside its version and not
// in it (`platforms::said`). Lines and diagnostics are said so where they are written; here are the events.
export module xlings.core.said;

import std;
import xlings.runtime;

export namespace xlings {

// The texts of an event. What it has for a program, the record of a data event, is as it was.
[[nodiscard]] Event said(Event event);

// An event for a screen: its record too, whose words a person reads there.
[[nodiscard]] Event said_on_screen(Event event);

}  // namespace xlings

module :private;

import nlohmann.json;
import xlings.core.platforms;

namespace xlings {

namespace {
void say_(std::string& words) { words = platforms::said(words); }

void say_(nlohmann::json& value) {
    if (value.is_string()) say_(value.get_ref<std::string&>());
    else if (value.is_structured())
        for (auto& one : value) say_(one);
}
}  // namespace

Event said(Event event) {
    std::visit([](auto& one) {
        if constexpr (requires { one.message; }) say_(one.message);
        if constexpr (requires { one.summary; }) say_(one.summary);
        if constexpr (requires { one.question; }) say_(one.question);
        if constexpr (requires { one.facts; }) {
            say_(one.hint);
            for (auto* list : {&one.facts, &one.next})
                for (auto& [first, second] : *list) say_(first), say_(second);
        }
    }, event);
    return event;
}

Event said_on_screen(Event event) {
    if (auto* data = std::get_if<DataEvent>(&event)) {
        if (!data->json.contains('+')) return event;
        if (auto record = nlohmann::json::parse(data->json, nullptr, false); !record.is_discarded()) {
            say_(record);
            data->json = record.dump();
        }
        return event;
    }
    return said(std::move(event));
}

}  // namespace xlings
