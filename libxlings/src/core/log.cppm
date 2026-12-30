export module xlings.core.log;

import std;
import mcpplibs.mwrap.libc.macros;
import luban.platform;
import mcpplibs.cliui.prose;

using mcpplibs::mwrap::libc::macros::stderr;
using mcpplibs::mwrap::libc::macros::stdout;

namespace xlings::log {

export enum class Level {
    Debug,
    Info,
    Warn,
    Error
};

extern Level gLevel_;
extern std::string gContext_;
// Terminal output is suppressed when platform::is_tui_mode() is true

// ─── What a line is, and who shows it ──────────────────────
//
// The library says what a line is and never how it looks. A program that shows its lines to a person
// installs a front (xlings does, in src/front.cpp); a line the front does not take -- the destination
// is a pipe, a file, an agent -- and every line without a front is written as plain text, whose form
// is the table in log.cpp. The log file gets the plain text either way.
export enum class Form {
    Log,      // info, warn, error, debug: by its level; one that begins with two spaces goes on
    Text,     // a line of a report, laid out by its call
    Detail,   // belongs to the line above it
    Result,   // what was done, as a statement (`lang = en`)
    Done, Failed, Caution,   // the same with its verdict, which plain text says with a symbol
    Current,  // the one in effect, among lines alike
    Next,     // a command to run; `note` says what for
    Total,    // the line that closes a report
    Pulse,    // still working: a person's terminal shows the last one only
    Step,     // one of several alike is done: `text` is it, `note` what was done, `step` of `of`
};

export struct Line {
    Form form { Form::Text };
    Level level { Level::Info };
    bool err { false };            // stderr's
    std::string_view context;
    std::string_view text;
    std::string_view note;
    std::size_t step { 0 }, of { 0 };
    std::optional<std::chrono::steady_clock::time_point> since {};   // of a Pulse: what is waited for began then
    std::string_view shown;        // `text` in a person's words, where programs read `text`; `note` is quiet after it
};

export using Front = std::function<bool(const Line&)>;   // true: shown
export void set_front(Front front);

// Where the lines go instead of the terminal (a program that uses xlings as a library: libxlings): each
// line, and its plain text. An empty sink puts the terminal back. The log file, when one is set, is
// written either way.
export using Sink = std::function<void(const Line&, std::string_view plain)>;
export void set_sink(Sink sink);

export void set_level(Level level);

export void set_level(const std::string& level);

export Level get_level();

export std::string_view level_string();

export void set_file(const std::filesystem::path& path);

export void set_context(std::string ctx);

export void clear_context();

export void enable_color(bool enabled);

// A command whose stdout is its record (`--json`), and a program that uses xlings as a library: what
// would be written to stdout -- progress, status lines -- goes to stderr instead.
export void reserve_stdout(bool on);
std::FILE* out_();

void write_to_file_(std::string_view prefix, std::string_view msg);

// One line, one write, under the terminal lock. See log.cpp for the three
// separate defects that collapsing these into a single call fixes.
//
// The templates below stay templates because `std::format_string` has to see
// the arguments; everything after the formatting is here, out of line, so
// there is exactly one implementation of what a log line looks like.
void emit_line_(std::FILE* stream, std::string_view tag, mcpplibs::cliui::prose::Role role,
                bool bold, std::string_view msg);

// The same line for whom it is for: the sink, the front, or plain text; then the log file.
void say_(const Line& line, std::string_view fileTag);

// A record with a form of its own (a diagnostic): `shown` draws it, or says it did not.
export void record(Level level, std::string_view plain, const std::function<bool()>& shown);

export template<typename... Args>
void debug(std::format_string<Args...> fmt, Args&&... args) {
    if (gLevel_ > Level::Debug) return;
    say_({.form = Form::Log, .level = Level::Debug, .err = false, .text = std::format(fmt, std::forward<Args>(args)...)}, "[debug] ");
}

export template<typename... Args>
void info(std::format_string<Args...> fmt, Args&&... args) {
    if (gLevel_ > Level::Info) return;
    say_({.form = Form::Log, .level = Level::Info, .err = false, .text = std::format(fmt, std::forward<Args>(args)...)}, "[xlings] ");
}

export template<typename... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) {
    if (gLevel_ > Level::Warn) return;
    say_({.form = Form::Log, .level = Level::Warn, .err = true, .text = std::format(fmt, std::forward<Args>(args)...)}, "[warn] ");
}

export template<typename... Args>
void error(std::format_string<Args...> fmt, Args&&... args) {
    say_({.form = Form::Log, .level = Level::Error, .err = true, .text = std::format(fmt, std::forward<Args>(args)...)}, "[error] ");
}

// An `info` for stderr: said beside another program's output, which has stdout.
export template<typename... Args>
void aside(std::format_string<Args...> fmt, Args&&... args) {
    if (gLevel_ > Level::Info) return;
    say_({.form = Form::Log, .level = Level::Info, .err = true, .text = std::format(fmt, std::forward<Args>(args)...)}, "[xlings] ");
}

// Status lines, quiet under `-q`. `text` never starts with a space, a symbol or a newline: the form
// says where it stands.
export void status(Form form, std::string_view text, std::string_view note = {});

export template<typename... Args>
void println(std::format_string<Args...> fmt, Args&&... args) { status(Form::Text, std::format(fmt, std::forward<Args>(args)...)); }
export template<typename... Args>
void detail(std::format_string<Args...> fmt, Args&&... args) { status(Form::Detail, std::format(fmt, std::forward<Args>(args)...)); }
export template<typename... Args>
void result(std::format_string<Args...> fmt, Args&&... args) { status(Form::Result, std::format(fmt, std::forward<Args>(args)...)); }
export template<typename... Args>
void done(std::format_string<Args...> fmt, Args&&... args) { status(Form::Done, std::format(fmt, std::forward<Args>(args)...)); }
export template<typename... Args>
void failed(std::format_string<Args...> fmt, Args&&... args) { status(Form::Failed, std::format(fmt, std::forward<Args>(args)...)); }
export template<typename... Args>
void caution(std::format_string<Args...> fmt, Args&&... args) { status(Form::Caution, std::format(fmt, std::forward<Args>(args)...)); }
export template<typename... Args>
void total(std::format_string<Args...> fmt, Args&&... args) { status(Form::Total, std::format(fmt, std::forward<Args>(args)...)); }
// What is waited for since then: a person's terminal counts the seconds, plain text says how many it has been. A
// window without room for `text` has `brief`.
export void waiting(std::string_view text, std::string_view brief, std::chrono::steady_clock::time_point since);

export template<typename... Args>
void pulse(std::format_string<Args...> fmt, Args&&... args) { status(Form::Pulse, std::format(fmt, std::forward<Args>(args)...)); }
export void step(std::size_t n, std::size_t of, std::string_view verb, std::string_view what);
// The command that follows, whole as it is typed, and what it is for.
export inline void next(std::string_view command, std::string_view why = {}) { status(Form::Next, command, why); }

// What a change came to: `plain` is the form programs read (`mcpp -> 1.2.0  (...)`), `now` and `remark` what
// a person is shown (`mcpp 1.2.0   was 1.1.0`).
export void changed(std::string_view plain, std::string_view now, std::string_view remark, Form form = Form::Result);

// A line that is the command's whole answer (`self log`, `subos status`): said whatever the level.
export template<typename... Args>
void report(std::format_string<Args...> fmt, Args&&... args) {
    say_({.form = Form::Text, .err = false, .text = std::format(fmt, std::forward<Args>(args)...)}, "[status] ");
}

} // namespace xlings::log
