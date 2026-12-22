// What each screen of xlings says, as blocks: an event in, blocks on the terminal out. One place per
// screen (view/<screen>.cpp), so that how a list, a plan or a result reads is decided once
// (docs/specs/terminal-output.md §6).
export module xlings.ui:view;

import std;
import :block;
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

void show_result(screen::Stream stream, Mark mark, std::string_view text);
void show_detail(screen::Stream stream, std::string_view text);
void show_line(screen::Stream stream, std::string_view text);
void show_total(screen::Stream stream, std::string_view text);
void show_next(screen::Stream stream, std::string_view command, std::string_view why);
void show_message(screen::Stream stream, const Message& message);
// One of several alike is done: a line of its own, or, among many, a count that is drawn again.
void show_step(std::string_view what, std::string_view verb, std::size_t n, std::size_t of);

void print_note(std::string_view message);     // besides the conclusion: the file a command wrote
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

struct Download {
    std::string name;
    double total { 0 }, have { 0 };
    bool started { false }, finished { false }, success { false };
};
[[nodiscard]] std::string draw_downloads(std::span<const Download> items, double seconds, const Room& room, std::uint64_t tick);
[[nodiscard]] std::string help_text(std::string_view title, std::string_view version, std::string_view description, std::string_view usage,
                                    std::span<const std::pair<std::string, std::vector<HelpOpt>>> sections, std::string_view closing,
                                    const Room& room);

// "512 B", "12.3 KB"; "6 s", "1 m 05 s".
[[nodiscard]] std::string size_text(double bytes);
[[nodiscard]] std::string time_text(std::chrono::seconds t);

}  // namespace xlings::ui
