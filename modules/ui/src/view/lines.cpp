// The single lines and the diagnostics.
module xlings.ui;

import std;

namespace xlings::ui {

using namespace mcpplibs::cliui;

namespace {

using screen::Kind;

void put_(Stream stream, Kind kind, Mark mark, std::string_view text, Role role) {
    screen::write(stream, kind, draw_lines(mark, text, screen::room(stream), role));
}

}  // namespace

void show_result(Stream stream, Mark mark, std::string_view text, std::string_view remark) {
    if (remark.empty()) { put_(stream, Kind::Result, mark, text, Role::Plain); return; }
    auto shown = prose::read(text);
    shown.push_back({std::format("   {}", remark), Role::Muted});
    show(Result{.mark = mark, .text = std::move(shown)}, Kind::Result, stream);
}
void show_detail(Stream stream, std::string_view text) { put_(stream, Kind::Detail, Mark::None, text, Role::Muted); }
void show_line(Stream stream, std::string_view text) { put_(stream, Kind::Result, Mark::None, text, Role::Plain); }
void show_total(Stream stream, std::string_view text) { put_(stream, Kind::Total, Mark::None, text, Role::Muted); }

void show_next(Stream stream, std::string_view command, std::string_view why) {
    const auto room = screen::room(stream);
    screen::write(stream, Kind::Result, draw(Message{.next = {{std::string(command), std::string(why)}}}, room));
}

// A problem of one line stands among the results; one with its facts and commands stands apart.
void show_message(Stream stream, const Message& message) {
    const bool lone = message.facts.empty() && message.next.empty() && message.remarks.empty() && !message.summary.contains('\n');
    show(message, lone ? Kind::Result : Kind::Message, stream);
}

void print_note(std::string_view message) {
    const auto room = screen::room();
    if (room.terminal) show_detail(Stream::Out, message);
    else screen::write(Stream::Out, Kind::Total, std::format("  {}", message));
}

void print_tip(std::string_view message) {
    const auto room = screen::room();
    if (!room.terminal) screen::write(Stream::Out, Kind::Result, std::format("  {} {}", glyph::info, message));
    else if (message.starts_with("xlings ") && !message.contains(':')) show_next(Stream::Out, message, {});
    else show_detail(Stream::Out, message);
}

void print_usage(std::string_view usage) {
    const auto room = screen::room();
    if (!room.terminal) screen::write(Stream::Out, Kind::Text, std::format("  Usage: {}", usage));
    else screen::write(Stream::Out, Kind::Text, draw(Fields{.groups = {{{.label = "Usage", .value = {{std::string(usage)}}}}}}, room));
}

}  // namespace xlings::ui
