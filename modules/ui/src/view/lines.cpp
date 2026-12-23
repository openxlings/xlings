// The single lines and the diagnostics.
module xlings.ui;

import std;
import xlings.terminal.glyph;
import xlings.terminal.prose;

namespace xlings::ui {

namespace {

using screen::Kind;
using screen::Stream;

// A report's line keeps the columns its call laid out: what does not fit goes on under its last
// column, when that stands in the first half of the row.
int hang_(std::string_view text, const Room& room) {
    std::size_t at = 0;
    for (auto run = text.find("  "); run != std::string_view::npos; run = text.find("  ", at)) {
        const auto next = text.find_first_not_of(' ', run);
        if (next == std::string_view::npos) break;
        at = next;
    }
    const int column = prose::columns(text.substr(0, at));
    return room.width > 0 && column * 2 <= room.width ? column : 0;
}

void put_(Stream stream, Kind kind, Mark mark, std::string_view text, Role role) {
    const auto room = screen::room(stream);
    std::string out;
    auto head = lead(mark, room);
    for (const auto part : std::views::split(text, '\n')) {
        const std::string_view row(part);
        out += line(std::exchange(head, lead(Mark::None, room)), prose::read(row, role), room, hang_(row, room));
    }
    screen::write(stream, kind, out);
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
