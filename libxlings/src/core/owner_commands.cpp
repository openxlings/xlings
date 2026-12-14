module xlings.core.owner_commands;

import std;

namespace xlings::owner {

std::string_view program() { return "luban"; }

std::string command(std::string_view verb, std::string_view target, std::string_view rest) {
    std::string out(program());
    out += ' ';
    out += verb;
    if (!target.empty()) {
        out += ' ';
        out += target;
    }
    out += rest;
    return out;
}

}  // namespace xlings::owner
