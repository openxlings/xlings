// A JSON OBJECT A PERSON EDITED, AND WHAT CAN BE READ OF IT.
//
// xlings writes a home's `.xlings.json` and a person may edit it: a comment, a comma after the last member, a
// quote left out. A strict reader answers such a text with nothing at all, so one slip cost the mirror, the
// indexes and every record in the file (#797). Here it costs the member it is in: the others are read, the
// ones that cannot be are named, and the slip has a place. Text that is JSON is read once, strictly.
//
// Read by the door and by xlings alike, so that both see the same home.
export module xlings.entry.loose_json;

import std;
import nlohmann.json;

export namespace xlings::entry::loose_json {

struct Reading {
    nlohmann::json doc = nlohmann::json::object();   // the members that were read
    std::string slip;                                // where strict reading ends, "line 5, column 3"; empty: it is JSON
    std::vector<std::string> lost;                   // the members whose value could not be read
    bool object { true };                            // false: no object was found, and nothing is known
};

Reading read(std::string_view text);

}  // namespace xlings::entry::loose_json
