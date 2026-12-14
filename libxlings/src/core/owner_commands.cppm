export module xlings.core.owner_commands;

import std;

// An instance's owner is the program that does to a system what xlings does not: makes it, enters it,
// boots it, exports it, rolls it back (design 2026-12-14 D98). xlings names that program in what it
// tells a person to run and nowhere else; this is the one table of those words
// (tools/lint_no_owner_names.sh).
export namespace xlings::owner {

// The owner's program, as a person types it.
std::string_view program();

// `<program> <verb> [<target>]<rest>`: the command that does `verb` to `target`; `rest` is appended as
// written (it begins with a space when it is not empty).
std::string command(std::string_view verb, std::string_view target = {}, std::string_view rest = {});

}  // namespace xlings::owner
