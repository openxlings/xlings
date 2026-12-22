// What a person sees is made of these blocks and of nothing else (docs/specs/terminal-output.md §3).
// A block is data; `draw` is a pure function of the block and the room it is drawn in. The screen
// writes it.
//
// Rows of every block begin at the same two places: an icon at column 0, text at column 3.
export module xlings.ui:block;

import std;
export import xlings.terminal.prose;
export import xlings.terminal.screen;
import xlings.terminal.glyph;

export namespace xlings::ui {

using prose::Role;
using prose::Span;
using prose::Text;
using screen::Room;

enum class Mark { None, Done, Failed, Warn, Next };

inline constexpr int kText = 3;   // the column text begins at

// What a command did, or one statement: a mark, a sentence, the lines under it.
struct Result {
    Mark mark { Mark::None };
    Text text;
    std::vector<Text> details;
};

// A label and its value. The values stand in one column; in a narrow window, one that does not fit
// beside its label stands under it.
struct Field {
    std::string label;
    Text value;
    Mark mark { Mark::None };
};
struct Fields {
    std::string title;                       // the object these are about; empty: none
    std::vector<std::vector<Field>> groups;  // a blank line between two
};

// Rows of one shape. A column that does not fit moves to a line of its own under the row, with those
// after it, in every row alike; `Cut` is for a description, which `info` gives in full.
enum class Overflow { Keep, Wrap, Cut };
struct Column {
    Overflow overflow { Overflow::Keep };
    bool right { false };
};
struct Row {
    std::vector<Text> cells;
    Mark mark { Mark::None };
    std::string heading;                     // a section's name instead of cells; its rows share the columns
};
struct Rows {
    std::vector<Column> columns;
    std::vector<Row> rows;
    bool symbols { false };                  // in plain text every row starts with the package symbol
};

// A problem or a remark: what, where, the facts, and the commands that follow from it.
struct Message {
    Mark mark { Mark::None };
    std::string summary;
    std::vector<Field> facts;
    std::vector<std::pair<std::string, std::string>> next;   // the command, what it is for
    std::vector<std::string> remarks;                        // sentences about the whole of it
};

[[nodiscard]] std::string draw(const Result& block, const Room& room);
[[nodiscard]] std::string draw(const Fields& block, const Room& room);
[[nodiscard]] std::string draw(const Rows& block, const Room& room);
[[nodiscard]] std::string draw(const Message& block, const Room& room);

// The icon of `mark` with what brings the text to its column; spaces for none.
[[nodiscard]] Text lead(Mark mark, const Room& room);

// One line of text at column 3, its continuation under it (`hang` columns further in).
[[nodiscard]] std::string line(Text lead, const Text& text, const Room& room, int hang = 0);

// Drawn for `stream` and written to it.
template<typename Block>
void show(const Block& block, screen::Kind kind, screen::Stream stream = screen::Stream::Out) {
    screen::write(stream, kind, draw(block, screen::room(stream)));
}

}  // namespace xlings::ui
