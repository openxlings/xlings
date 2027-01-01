export module xlings.core.view.declaration:edit;

import std;

// The one writer of `xlings.toml` that a command uses (design 2026-12-15 D118, V64): `install` adds or
// changes an entry of `[dependencies]`, `remove` deletes it, and every other byte of the file stays as
// the person wrote it -- comments, order, quoting, blank lines, line endings. The text is edited by line,
// since a TOML library that reads and prints a table does not keep any of that; the result is read again
// and must say what the file said before, with exactly that entry changed, or nothing is written.
export namespace xlings::view::edit {

// What is done to the `[dependencies]` table of a file's text.
struct Change {
    enum class Kind { Set, Remove };
    Kind kind { Kind::Set };
    std::string key;      // the package as a new entry spells it: `gcc`, or `ns:name` (written quoted)
    std::vector<std::string> aliases;   // other spellings of the same package (`xim:gcc` for `gcc`): an entry under one is the entry
    std::string value;    // Set: the constraint, with the platform it is for where it states one (`^23+openkal`)
};

// What happened to the entry: `Added`, `Replaced` (with the value it had) or `Removed`; `Unchanged`
// when Set wrote the value that was there, or Remove found nothing.
struct Outcome {
    enum class Kind { Added, Replaced, Removed, Unchanged };
    Kind kind { Kind::Unchanged };
    std::string before;   // the value text the entry had (a string's contents, or a table's text), when it had one
    int line { 0 };       // 1-based line of the entry after the change; 0 for a removed one
};

struct Edited {
    std::string text;     // the whole file, changed
    Outcome outcome;
};

// The text with the change made; or why this edit cannot be made without risking the file, with the
// line the person adds by hand (`<key> = "<value>"` under `[dependencies]`). A value that is a table
// (declared by platform) is not replaced by `Set`: that is the person's to write.
std::expected<Edited, std::string> apply(std::string_view text, const Change& change);

// The entry's key as written in the table: bare when it is a bare key, quoted otherwise.
std::string spell_key(std::string_view key);

}  // namespace xlings::view::edit
