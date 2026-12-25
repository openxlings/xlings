// What each screen of xlings says, as blocks: an event in, blocks on the terminal out. One place per
// screen (view/<screen>.cpp), so that how a list, a plan or a result reads is decided once
// (docs/specs/terminal-output.md §6).
export module xlings.ui:view;

import std;
import :block;
import xlings.dots;
import xlings.runtime.event;

export namespace xlings::ui {

// ─── Events ────────────────────────────────────────────────

// What a view says in another part's words: the command that tells more of a SubOS.
struct Words {
    std::function<std::string(std::string_view subos)> more_of;
};

// Shows a data event; false: no screen has this kind.
[[nodiscard]] bool show_event(const DataEvent& event, const Words& words);
void show_progress(const ProgressEvent& event);

// A question is about to be asked: the plan it is about is shown first. An answered one starts the
// clock of what follows.
void before_question();
void after_question();

// ─── Lines the program and the library say ─────────────────

// `remark` is quiet, on the same row where it fits.
void show_result(screen::Stream stream, Mark mark, std::string_view text, std::string_view remark = {});
void show_detail(screen::Stream stream, std::string_view text);
void show_line(screen::Stream stream, std::string_view text);
void show_total(screen::Stream stream, std::string_view text);
void show_next(screen::Stream stream, std::string_view command, std::string_view why);
void show_message(screen::Stream stream, const Message& message);
// One of several alike is done: a line of its own, or, among many, a count that is drawn again.
void show_step(std::string_view what, std::string_view verb, std::size_t n, std::size_t of);

void print_note(std::string_view message);     // besides the conclusion: the file a command wrote
// A place is said once: whether a conclusion of an install or a removal named it since `forget_place()`.
void forget_place();
bool place_said();
void print_tip(std::string_view message);
void print_usage(std::string_view usage);

// ─── Help ──────────────────────────────────────────────────

struct HelpOpt { std::string flag, desc; };
struct HelpArg { std::string name, desc; bool required { false }; };

void print_subcommand_help(std::string_view name, std::string_view description, std::span<const HelpArg> args,
                           std::span<const HelpOpt> opts, std::span<const HelpOpt> subcmds = {});
// The root's: its commands and options as the declared tree has them, `more` the commands left for `--all`.
void print_help(std::string_view version, std::span<const HelpOpt> commands, std::span<const HelpOpt> options, std::size_t more = 0);

// ─── Drawn without a terminal, for the tests ───────────────

// What a command works on, as the region at the bottom of the terminal shows it.
struct Work {
    enum class State { Waiting, Fetching, Fetched, Busy, Done, Failed };
    struct Item {
        std::string name;
        State state { State::Waiting };
        double total { 0 }, have { 0 };   // bytes; a total of 0 is not known
        std::string doing;                // of a busy one: "extracting 40%"; of one that is fetched: from where
        bool cached { false };            // its file was here already: it is no part of what is fetched
    };
    std::vector<Item> items;
    double seconds { 0 };                 // the downloads have taken
    double said { 0 };                    // the share last shown: one that is shown never goes back
    bool failed { false };

    // Of the bytes to be fetched, once every size is known, until then of the items to be fetched alike;
    // where nothing is fetched, of the items done.
    [[nodiscard]] double fetched() const;
    [[nodiscard]] double done() const;
};

// The rows of the items, and under them one row for all of them: the picture and the numbers. `picture` is one
// row of text of 20 columns, or empty where a window has no room for one.
[[nodiscard]] std::string draw_work(const Work& work, const Room& room, std::span<const std::string> picture, std::uint64_t tick);

// The picture of a run: the bar of finished, current and waiting cells, or the animation (xlings.dots) that
// `XLINGS_PROGRESS` names: `chomp`, `stack`, `ions`; `plain` for none.
class Picture {
public:
    explicit Picture(std::string_view name, std::uint64_t seed);
    [[nodiscard]] std::vector<std::string> next(const Work& work, const Room& room, std::uint64_t tick);
    // The work its numbers are read from: taken at most twice a second, and at once where an item comes,
    // goes or changes its state. A count that changes ten times a second tells a person nothing, and each
    // change writes its row again.
    [[nodiscard]] const Work& paced(const Work& work, std::uint64_t tick);

private:
    std::string name_;
    std::unique_ptr<dots::Animation> animation_;
    std::vector<double> have_;            // of each item, when the last frame was drawn
    std::uint64_t tick_ { 0 };
    std::optional<Work> read_;            // what `paced` gave last, and when it was taken
    std::uint64_t read_at_ { 0 };
};
[[nodiscard]] std::string help_text(std::string_view title, std::string_view version, std::string_view description, std::string_view usage,
                                    std::span<const std::pair<std::string, std::vector<HelpOpt>>> sections, std::string_view closing,
                                    const Room& room);

// "512 B", "12.3 KB"; "3.7 / 66.5 MB", both in the unit of the whole; "6 s", "1 m 05 s".
[[nodiscard]] std::string size_text(double bytes);
[[nodiscard]] std::string size_text(double have, double total);
[[nodiscard]] std::string size_column(std::string_view size);   // behind a name, in the rows of a run and in its results
[[nodiscard]] std::string time_text(std::chrono::seconds t);

}  // namespace xlings::ui
