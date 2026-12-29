// What each screen of xlings says, as blocks: an event in, blocks on the terminal out. One place per
// screen (view/<screen>.cpp), so that how a list, a plan or a result reads is decided once
// (docs/specs/terminal-output.md §6).
export module xlings.ui:view;

import std;
export import mcpplibs.cliui;
import xlings.runtime.event;

export namespace xlings::ui {

namespace cliui = mcpplibs::cliui;
using Stream = cliui::screen::Stream;

// The signs of xlings' own plain text, beside those the library has for a verdict.
namespace sign {
inline constexpr auto package = "\xe2\x97\x86";   // ◆ U+25C6
inline constexpr auto inside  = "\xe2\x96\xbe";   // ▾ U+25BE, one environment entered from another
}  // namespace sign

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
void show_result(Stream stream, cliui::Mark mark, std::string_view text, std::string_view remark = {});
void show_detail(Stream stream, std::string_view text);
void show_line(Stream stream, std::string_view text);
void show_report_line(Stream stream, std::string_view text);
void show_total(Stream stream, std::string_view text);
void show_next(Stream stream, std::string_view command, std::string_view why);
void show_message(Stream stream, const cliui::Message& message);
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
// A command that only holds others, named alone: they are listed, on standard error.
void show_commands_of(std::string_view command, std::span<const HelpOpt> subcmds);
// The root's: its commands and options as the declared tree has them, `more` the commands left for `--all`.
void print_help(std::string_view version, std::span<const HelpOpt> commands, std::span<const HelpOpt> options, std::size_t more = 0);

// The words of a run's progress.
[[nodiscard]] cliui::progress::Words progress_words();

}  // namespace xlings::ui
