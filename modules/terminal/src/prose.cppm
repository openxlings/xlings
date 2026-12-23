// Text for a terminal: how wide it is, where it breaks, what it is coloured as. Pure functions; who
// writes, and when, is xlings.terminal.screen's (docs/specs/terminal-output.md).
export module xlings.terminal.prose;

import std;

export namespace xlings::prose {

// What a piece of text is, by the slots of a theme. `Plain` is the terminal's own colour.
enum class Role { Plain, Accent, Success, Warn, Error, Muted };

struct Span {
    std::string text;
    Role role { Role::Plain };
    bool strong { false };
    bool keep { false };    // stays on one row: a command, a version
};

using Text = std::vector<Span>;

// The columns `text` takes: SGR escapes take none, East Asian wide characters two.
[[nodiscard]] int columns(std::string_view text);
[[nodiscard]] int columns(const Text& text);

// The bytes of the character that starts `text`; 1 for a byte that starts none.
[[nodiscard]] std::size_t character(std::string_view text);

// At most `width` columns of `text`, a cut said with `…`.
[[nodiscard]] std::string elide(std::string_view text, int width);

// `text` with spaces after it up to `width` columns.
[[nodiscard]] std::string pad(std::string text, int width);

// `text` as rows of at most `first` columns, then `rest` (0: no limit). A break falls at a newline, between words,
// between two Chinese characters where their punctuation allows it, and after a `/` of a path that
// is wider than a row. A word that is wider and is no path stays whole, so that it can be copied.
[[nodiscard]] std::vector<Text> wrap(const Text& text, int first, int rest);

// The columns of the widest word that `wrap` would keep whole.
[[nodiscard]] int widest(const Text& text);

// `wrap` for plain text.
[[nodiscard]] std::vector<std::string> wrap(std::string_view text, int width);

// `ns:name@version`: the name stands out, what is around it is quiet. The same wherever a package is named.
[[nodiscard]] Text coordinate(std::string_view text);

// A sentence with its parts named: a package coordinate and what stands in backticks. Everything else is
// `base`.
[[nodiscard]] Text read(std::string_view sentence, Role base = Role::Plain);

// The text with its colours, or without any.
[[nodiscard]] std::string paint(const Text& text, bool color);
[[nodiscard]] std::string paint(const Span& span, bool color);

}  // namespace xlings::prose
