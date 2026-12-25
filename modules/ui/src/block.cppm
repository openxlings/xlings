// What a person sees is made of these blocks and of nothing else (docs/specs/terminal-output.md §3).
// A block is data; `draw` is a pure function of the block and the room it is drawn in. The screen
// writes it.
//
// Rows of every block begin at the same two places on a terminal: an icon after the empty first column, and
// text at column 4. The window's width is the only limit a row has.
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

enum class Mark { None, Done, Failed, Warn, Current, Next };

// The column text begins at; plain text keeps the three spaces it has had.
[[nodiscard]] inline int text_column(const Room& room) { return room.terminal ? screen::kText : 3; }

// What a command did, or one statement: a mark, a sentence, the lines under it.
struct Result {
    Mark mark { Mark::None };
    Text text;
    std::vector<Text> details;
};

// A label and its value, or its values. They stand in one column; in a narrow window, a value that does not
// fit beside its label stands under it. `list` is for facts there are many of (versions, SubOSes): `folded`
// shows one row of them and counts the rest, else they stand in columns.
struct Field {
    std::string label;
    Text value;
    Mark mark { Mark::None };
    std::vector<Text> list;
    bool folded { false };
    Text remark;                             // quiet, beside the value where the row holds both, else under it
};
struct Fields {
    Text title;                              // the object these are about, on a row of its own
    Text about;                              // what it is, in a paragraph
    std::vector<std::vector<Field>> groups;  // a blank line between two
};

// Rows of one shape. A column that does not fit moves to a line of its own under the row, with those
// after it, in every row alike; `Cut` is for a description, which `info` gives in full; `Shorten` is cut
// too, but takes a line of its own rather than be left out.
enum class Overflow { Keep, Wrap, Cut, Shorten };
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
