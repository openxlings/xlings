module xlings.core.log;

import std;
import mcpplibs.mwrap.libc.macros;
import luban.platform;
import xlings.core.platforms;
import mcpplibs.cliui.glyph;
import mcpplibs.cliui.prose;
import mcpplibs.cliui.screen;
import mcpplibs.cliui.theme;

using mcpplibs::mwrap::libc::macros::stderr;
using mcpplibs::mwrap::libc::macros::stdout;

namespace xlings::log {

namespace glyph = mcpplibs::cliui::glyph;
namespace screen = mcpplibs::cliui::screen;
using mcpplibs::cliui::prose::Role;

Level gLevel_{ Level::Info };

std::string gContext_;

std::ofstream gFile_;

bool gColor_{ true };

bool gStdoutReserved_{ false };

// Read by every thread that logs, set by the one call that runs an operation as a library.
std::mutex gSinkMutex_;
Sink gSink_;
Front gFront_;   // set once, by the program, before any thread

Sink current_sink_() {
    std::lock_guard guard(gSinkMutex_);
    return gSink_;
}

void set_sink(Sink sink) {
    std::lock_guard guard(gSinkMutex_);
    gSink_ = std::move(sink);
}

void set_front(Front front) { gFront_ = std::move(front); }

void reserve_stdout(bool on) { gStdoutReserved_ = on; }

std::FILE* out_() { return gStdoutReserved_ ? stderr() : stdout(); }

void set_level(Level level) {
    gLevel_ = level;
}

void set_level(const std::string& level) {
    if (level == "debug") gLevel_ = Level::Debug;
    else if (level == "info") gLevel_ = Level::Info;
    else if (level == "warn") gLevel_ = Level::Warn;
    else if (level == "error") gLevel_ = Level::Error;
}

Level get_level() {
    return gLevel_;
}

std::string_view level_string() {
    switch (gLevel_) {
        case Level::Debug: return "debug";
        case Level::Info:  return "info";
        case Level::Warn:  return "warn";
        case Level::Error: return "error";
    }
    return "info";
}

void set_file(const std::filesystem::path& path) {
    if (gFile_.is_open()) gFile_.close();
    if (!path.empty()) gFile_.open(path, std::ios::app);
}

void set_context(std::string ctx) {
    gContext_ = std::move(ctx);
}

void clear_context() {
    gContext_.clear();
}

void enable_color(bool enabled) {
    gColor_ = enabled;
}

std::string timestamp_() {
    auto now = std::chrono::system_clock::now();
    auto tt = std::chrono::system_clock::to_time_t(now);
    const std::tm tm = luban::platform::local_time(tt);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

void write_to_file_(std::string_view prefix, std::string_view msg) {
    if (gFile_.is_open()) {
        gFile_ << timestamp_() << " " << prefix;
        if (!gContext_.empty()) {
            gFile_ << "[" << gContext_ << "] ";
        }
        gFile_ << msg << "\n";
        gFile_.flush();
    }
}

void emit_raw_(std::FILE* stream, std::string_view text, bool newline) {
    std::lock_guard guard(screen::output_mutex());
    std::fwrite(text.data(), 1, text.size(), stream);
    if (newline) std::fputc('\n', stream);
    std::fflush(stream);
    // Whoever draws a region again learns that its lines moved.
    screen::wrote_elsewhere();
}

// One line is composed in memory and written with a single call, under the terminal's lock: download
// workers, a region drawn again and the main thread share one terminal, and a line written in parts
// was cut in the middle by the others. The width of the tag is that of its text, not of its colours.
void emit_line_(std::FILE* stream, std::string_view tag, Role role, bool bold, std::string_view msg) {
    const auto palette = gColor_ ? screen::room(stream == stderr() ? screen::Stream::Err : screen::Stream::Out).palette
                                 : mcpplibs::cliui::theme::Palette{};
    std::string line;
    std::size_t width = 0;
    const auto tagged = [&](std::string_view text) {
        line += mcpplibs::cliui::theme::paint({std::string(text), role, bold}, palette) + " ";
        width += text.size() + 1;
    };
    tagged(tag);
    if (!gContext_.empty()) tagged(std::format("[{}]", gContext_));

    // The lines after the first stand under the first; the end of a message is not one of them.
    const std::string indent(width, ' ');
    for (std::size_t i = 0; i < msg.size(); ++i) {
        line += msg[i];
        if (msg[i] == '\n' && i + 1 < msg.size()) line += indent;
    }
    emit_raw_(stream, line, !line.ends_with('\n'));
}

// What a line is without a front: the words of its call, and what its form adds to them.
std::string plain_(const Line& line) {
    switch (line.form) {
        case Form::Detail:  return std::format("  {}", line.text);
        case Form::Done:    return glyph::mark(glyph::done, line.text);
        case Form::Failed:  return glyph::mark(glyph::failed, line.text);
        case Form::Caution: return glyph::mark(glyph::warn, line.text);
        case Form::Current: return glyph::mark(glyph::active, line.text);
        case Form::Pulse:
            return line.since ? std::format("  … {}, {} s", line.text, std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - *line.since).count())
                              : std::format("  … {}", line.text);
        case Form::Step:    return std::format("  [{}/{}] {} {}", line.step, line.of, line.note, line.text);
        case Form::Next:    return line.note.empty() ? std::format("  {} {}", glyph::remedy, line.text)
                                                     : std::format("  {}: {}", line.note, line.text);
        default:            return std::string(line.text);
    }
}

void write_plain_(const Line& line, std::string_view plain) {
    if (line.form != Form::Log) { emit_raw_(line.err ? stderr() : out_(), plain, true); return; }
    switch (line.level) {
        case Level::Debug: emit_line_(line.err ? stderr() : out_(), "[debug]", Role::Muted, false, plain); break;
        case Level::Info:  emit_line_(line.err ? stderr() : out_(), "[xlings]", Role::Accent, false, plain); break;
        case Level::Warn:  emit_line_(stderr(), "[warn]", Role::Warn, false, plain); break;
        case Level::Error: emit_line_(stderr(), "[error]", Role::Error, true, plain); break;
    }
}

void say_(const Line& given, std::string_view fileTag) {
    // Said as a person reads it: a release's platform beside its version, and not in it.
    const auto text = platforms::said(given.text), note = platforms::said(given.note), shown = platforms::said(given.shown);
    Line line = given;
    line.text = text, line.note = note, line.shown = shown;
    line.context = gContext_;
    line.err = given.err || gStdoutReserved_;
    const auto plain = plain_(line);
    if (!luban::platform::is_tui_mode()) {
        if (const auto sink = current_sink_()) sink(line, plain);
        else if (!gFront_ || !gFront_(line)) write_plain_(line, plain);
    }
    write_to_file_(fileTag, plain);
}

void record(Level level, std::string_view given, const std::function<bool()>& shown) {
    if (level < gLevel_ && level != Level::Error) return;
    const auto plain = platforms::said(given);
    if (!luban::platform::is_tui_mode()) {
        const Line line{.form = Form::Log, .level = level, .text = plain};
        if (const auto sink = current_sink_()) sink(line, plain);
        else if (!shown || !shown()) write_plain_(line, plain);
    }
    write_to_file_(level == Level::Error ? "[error] " : level == Level::Warn ? "[warn] " : "[xlings] ", plain);
}

void status(Form form, std::string_view text, std::string_view note) {
    if (gLevel_ <= Level::Info) say_({.form = form, .text = text, .note = note}, "[status] ");
}

void waiting(std::string_view text, std::string_view brief, std::chrono::steady_clock::time_point since) {
    if (gLevel_ <= Level::Info) say_({.form = Form::Pulse, .text = text, .note = brief, .since = since}, "[status] ");
}

void changed(std::string_view plain, std::string_view now, std::string_view remark, Form form) {
    if (gLevel_ <= Level::Info) say_({.form = form, .text = plain, .note = remark, .shown = now}, form == Form::Log ? "[xlings] " : "[status] ");
}

void step(std::size_t n, std::size_t of, std::string_view verb, std::string_view what) {
    if (gLevel_ <= Level::Info) say_({.form = Form::Step, .text = what, .note = verb, .step = n, .of = of}, "[status] ");
}

}  // namespace xlings::log
