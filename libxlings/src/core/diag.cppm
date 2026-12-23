export module xlings.core.diag;

import std;
export import luban.diag;

// The shape is luban.diag's (base's libs/diag: the type, its text, its record, its contract); here
// is what xlings does with one: a log line at its level, codes shown on request, and the version
// candidates a fact lists.
export namespace xlings::diag {

using luban::diag::Level;
using luban::diag::Fact;
using luban::diag::Action;
using luban::diag::Diagnostic;
using luban::diag::render;
using luban::diag::validate;
using luban::diag::to_json;


// Who shows a diagnostic to a person, as the object it is (xlings: src/front.cpp); false, or none:
// its text is written as a log line of its level.
void set_front(std::function<bool(const Diagnostic&)> front);

// Render and hand to `log::` at the matching level; the observer, when one is set, is given the
// object itself.
void emit(const Diagnostic& d);

// Who else hears every diagnostic emitted, as the object (the interface: a `diagnostic` data event
// carrying the whole record, X2d). One at a time; an empty function removes it.
void set_observer(std::function<void(const Diagnostic&)> observer);

// Agent mode (design 2026-11-27 §22.3 item 5): the first line starts with the
// diagnostic's code (`xim.subos_absent: no subos named ...`), a stable word
// a program can branch on; the lines under it are unchanged.
void show_codes(bool shown);

// ─── Candidate lists ───────────────────────────────────────
//
// Three call sites rendered "here are the versions you could have" by
// concatenating whatever order `std::map` produced, with no cap:
// `shim.cpp`, and twice in `xvm/commands.cpp`. Measured on a real home that
// produced ONE 877-character line listing 94 versions in lexicographic order
// -- `0.0.100` before `0.0.24`, `local:` builds mixed in with released ones.
// `version_order::sort_desc` was right there and used by exactly one of the
// four places that needed it.
//
// Sorted newest-first, capped, with the remainder named rather than dropped
// silently. `more` is the command that shows the rest.
[[nodiscard]] Fact candidates(std::string label,
                              std::vector<std::string> versions,
                              std::size_t cap = 6,
                              std::string_view more = {});

// The same for values whose order says something already: names, nearest first.
[[nodiscard]] Fact listed(std::string label, std::span<const std::string> values,
                          std::size_t cap = 6, std::string_view more = {});

}  // namespace xlings::diag
