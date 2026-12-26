// The one writer of a person's terminal: whole blocks, the space around and between them, and the
// region at the bottom that is drawn again (docs/specs/terminal-output.md §5). A caller says what a
// block is; where it stands and whether a blank line precedes it is decided here.
//
// A destination that is not a person's terminal -- a pipe, a file, CI, an agent -- gets the text as it
// is given: no spacing, no region.
export module xlings.terminal.screen;

import std;
import xlings.terminal.glyph;

export namespace xlings::screen {

enum class Stream { Out, Err };

// Everything drawing a block depends on. The functions that draw read nothing else, so they are
// tested at any width without a terminal.
struct Room {
    int width { 0 };                              // columns a row may take: the window's; 0: no limit
    int height { 0 };
    bool terminal { false };                      // a person reads it
    bool color { false };
    glyph::Set icons { glyph::Set::Symbols };
};

inline constexpr int kNarrowest = 24;             // a window under this is drawn as this

// A row begins with an empty column; an icon stands in the next two, and text begins at `kText`.
inline constexpr int kMargin = 1;
inline constexpr int kText = 4;

[[nodiscard]] Room room(Stream stream = Stream::Out);

// What a block is, for the space around it. A `Step` is a row of a list that the region goes on with; a
// `Detail` belongs to the block above it.
enum class Kind { Result, Step, Detail, Rows, Fields, Text, Message, Total };

// `text`: whole lines.
void write(Stream stream, Kind kind, std::string_view text);

// A question, answered on the row it ends on: written without a newline, the region gone before it.
// Without a text: what follows is drawn by someone else (a menu).
void ask(Stream stream, std::string_view text = {});

// ─── The region that is drawn again ────────────────────────
//
// `draw` gives its lines for a room and a tick (tenths of a second); it runs on the screen's own
// thread, so it owns what it shows. The region appears once `delay` has passed, is composed ten times a
// second, and stands under everything written meanwhile. Only a terminal has one. A composed frame reaches
// the terminal as the rows that differ from the one before (`rewrite`).
using Draw = std::function<std::string(const Room&, std::uint64_t tick)>;
void live(Draw draw, std::chrono::milliseconds delay = std::chrono::milliseconds(300));
void live_end();

// The bytes that bring a region standing just above the cursor from `shown` to `frame`, both whole
// lines: a row that did not change gets none, neither text nor an erase, so what a person has selected
// in it stays selected.
[[nodiscard]] std::string rewrite(std::string_view shown, std::string_view frame);

// One line of what is waited on: a region that the next output ends.
void status(std::string text);

// Before another program takes the terminal, and at the end: the region is gone, nothing draws, and what
// was said is set off from what follows.
void release();

// The program was asked to end (Ctrl-C): the region is gone and none comes again.
void close();

// ─── What the program states once ──────────────────────────

void set_size(std::function<std::pair<int, int>()> probe);   // columns, rows
void set_icons(std::optional<glyph::Set> chosen);            // nullopt: the theme's, where it can be shown

// Whether the terminal of this process shows more than ASCII, as far as its environment says.
[[nodiscard]] bool shows_unicode();

}  // namespace xlings::screen
