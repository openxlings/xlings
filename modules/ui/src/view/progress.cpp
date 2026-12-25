// What is under way: the packages of a command, each on a row, and under them one row for all of them.
module xlings.ui;

import std;
import xlings.dots;
import xlings.terminal.glyph;
import xlings.terminal.palette;
import xlings.terminal.prose;

namespace xlings::ui {

namespace {

using State = Work::State;

constexpr dots::Size kPicture{40, 4};   // one row of text of 20 characters
constexpr int kPictureWidth = kPicture.width / 2;

// The dots of the bar: a cell that is finished, the one the work is at, one that waits. An ASCII
// terminal has `#` and `-`.
constexpr std::string_view kDone = "⣿", kCurrent = "⡇", kWaiting = "⠄";

struct Unit { double bytes; std::string_view name; };

Unit unit_(double bytes) {
    constexpr std::array<std::string_view, 4> names{"B", "KB", "MB", "GB"};
    std::size_t u = 0;
    double of = 1;
    for (; bytes / of >= 1024.0 && u + 1 < names.size(); ++u) of *= 1024.0;
    return {of, names[u]};
}

// Cut, not rounded: a download is not said to have what it has not.
std::string number_(double bytes, const Unit& unit) {
    if (unit.bytes == 1) return std::format("{}", static_cast<long long>(bytes));
    const auto tenths = static_cast<long long>(bytes / unit.bytes * 10.0);
    return std::format("{}.{}", tenths / 10, tenths % 10);
}

std::string percent_(double fraction) { return std::format("{}%", static_cast<int>(std::clamp(fraction, 0.0, 1.0) * 100)); }

std::size_t count_(const Work& work, std::initializer_list<State> states) {
    return static_cast<std::size_t>(std::ranges::count_if(work.items, [&](const auto& i) { return std::ranges::contains(states, i.state); }));
}

bool fetching_(const Work& work) { return count_(work, {State::Fetching}) > 0 || (work.seconds > 0 && count_(work, {State::Waiting}) > 0); }

bool here_(const Work::Item& i) { return i.state == State::Fetched || i.state == State::Busy || i.state == State::Done; }

// The items a window has room for: those something happens to, then those that wait, then those that are
// fetched; in the order they were given.
std::vector<const Work::Item*> shown_(const Work& work, std::size_t room) {
    const auto rank = [](State s) { return s == State::Busy || s == State::Fetching ? 0 : s == State::Failed ? 1 : s == State::Waiting ? 2 : 3; };
    std::vector<const Work::Item*> out;
    for (int r = 0; r <= 3; ++r)
        for (const auto& item : work.items)
            if (item.state != State::Done && rank(item.state) == r && out.size() < room) out.push_back(&item);
    std::ranges::sort(out);
    return out;
}

// One item: its icon and its name, its size or how much of it is here, and what happens to it. A row keeps
// its columns from the first to the last state, and the result that replaces it stands in the same ones.
std::string item_(const Work::Item& item, int names, const Room& room, std::uint64_t tick) {
    const bool quiet = item.state == State::Waiting || item.state == State::Fetched, fetching = item.state == State::Fetching;
    const auto icon = item.state == State::Waiting ? glyph::Icon::Wait : item.state == State::Fetched ? glyph::Icon::Done
                    : item.state == State::Failed ? glyph::Icon::Failed : glyph::Icon::Busy;
    Text text{{std::string(screen::kMargin, ' ') + std::string(glyph::icon(room.icons, icon, tick)) + " ",
               item.state == State::Failed ? Role::Error : quiet ? Role::Muted : Role::Accent}};
    if (quiet || prose::columns(item.name) > names) text.push_back({prose::elide(item.name, names), quiet ? Role::Muted : Role::Plain});
    else text.append_range(prose::coordinate(item.name));
    text.push_back({std::string(static_cast<std::size_t>(std::max(screen::kText + names - prose::columns(text), 0)), ' ')});
    const auto add = [&](std::string more, Role role) {
        if (prose::columns(text) + prose::columns(more) <= room.width) text.push_back({std::move(more), role});
    };
    const auto size = fetching ? (item.total > 0 ? percent_(item.have / item.total) : "") : item.total > 0 ? size_text(item.total) : "";
    add(size_column(size), fetching ? Role::Plain : Role::Muted);
    if (item.state == State::Busy) add("   " + (item.doing.empty() ? std::string("installing") : item.doing), Role::Muted);
    if (item.state == State::Failed) add("   failed", Role::Muted);
    if (fetching && item.have > 0) add("   " + (item.total > 0 ? size_text(item.have, item.total) : size_text(item.have)), Role::Muted);
    if (fetching && item.have <= 0) add("   connecting" + (item.doing.empty() ? "" : " to " + item.doing), Role::Muted);
    while (!text.empty() && text.back().text.find_first_not_of(' ') == std::string::npos) text.pop_back();
    return prose::paint(text, room.color) + "\n";
}

// The parts of a row that fit, the last of them leaving first.
Text fitting_(std::vector<Span> parts, int width) {
    Text row;
    int used = 0;
    for (auto& part : parts) {
        if (part.text.empty()) continue;
        const int gap = row.empty() ? 0 : 2, more = prose::columns(part.text);
        if (used + gap + more > width) break;
        if (gap > 0) row.push_back({std::string(static_cast<std::size_t>(gap), ' ')});
        used += gap + more;
        row.push_back(std::move(part));
    }
    return row;
}

// The numbers of the row for all of them. While something is fetched: the share of the bytes, how many
// packages are here, how much of what is fetched, how fast, how long still; then: how many are installed,
// and for how long it has gone on. One package is named where several are counted, its name cut to fit.
std::vector<Text> numbers_(const Work& work, std::uint64_t tick, int width) {
    const auto n = work.items.size();
    const auto lone = n == 1 ? std::optional(work.items.front()) : std::nullopt;
    const auto named = [&](int room) {
        const auto text = prose::coordinate(lone->name);
        return prose::columns(text) <= room ? text : Text{{prose::elide(lone->name, std::max(room, 8)), Role::Plain, true}};
    };
    const auto quiet = [](std::string text) { return Text{{std::move(text), Role::Muted}}; };
    if (!fetching_(work)) {
        const auto elapsed = time_text(std::chrono::seconds(tick / 10));
        if (!lone) return {{{std::format("{} of {} installed", count_(work, {State::Done}), n)}}, quiet(elapsed)};
        const auto doing = lone->doing.empty() ? std::string("installing") : lone->doing;
        return {named(width - prose::columns(doing) - prose::columns(elapsed) - 4), quiet(doing), quiet(elapsed)};
    }
    double total = 0, have = 0;
    bool sized = true;
    for (const auto& i : work.items) {
        if (i.cached) continue;
        total += i.total;
        have += here_(i) ? i.total : i.have;
        sized = sized && (i.total > 0 || here_(i));
    }
    const double speed = work.seconds > 0.5 ? have / work.seconds : 0;
    const Text share{{percent_(work.fetched()), Role::Plain, true}};
    const auto counted = lone ? named(width - prose::columns(share) - 2)
                              : Text{{std::format("{} of {}", std::ranges::count_if(work.items, here_), n)}};
    return {share, counted,
            quiet(sized && total > 0 ? size_text(have, total) : have > 0 ? size_text(have) : ""),
            quiet(speed > 0 ? size_text(speed) + "/s" : ""),
            quiet(sized && speed > 0 && have < total ? time_text(std::chrono::seconds(static_cast<long long>((total - have) / speed))) + " left" : "")};
}

// The parts of the row that fit, two columns apart, the last of them leaving first.
Text fitting_(std::span<const Text> parts, int width) {
    Text row;
    int used = 0;
    for (const auto& part : parts) {
        const int more = prose::columns(part);
        if (more == 0) continue;
        const int gap = row.empty() ? 0 : 2;
        if (used + gap + more > width) break;
        if (gap > 0) row.push_back({std::string(static_cast<std::size_t>(gap), ' ')});
        used += gap + more;
        row.append_range(part);
    }
    return row;
}

palette::Rgb between_(palette::Rgb a, palette::Rgb b) {
    const auto mid = [](int x, int y) { return static_cast<unsigned char>((x + y) / 2); };
    return {mid(a.r, b.r), mid(a.g, b.g), mid(a.b, b.b)};
}

// The dots in the colours of the theme. Red is a failure's: a piece that is red elsewhere is between two others.
std::string paint_(dots::Colour c) {
    using enum dots::Colour;
    switch (c) {
        case Dark:  return palette::sgr_fg(palette::border());
        case Grey:  return palette::sgr_fg(palette::dim());
        case Cyan:
        case BrightCyan: return palette::sgr_fg(palette::cyan());
        case Blue:  return palette::sgr_fg(between_(palette::cyan(), palette::magenta()));
        case Magenta: return palette::sgr_fg(palette::magenta());
        case Red:   return palette::sgr_fg(between_(palette::magenta(), palette::red()));
        case Yellow: return palette::sgr_fg(palette::amber());
        case Green:
        case BrightGreen: return palette::sgr_fg(palette::green());
        case Failed: return palette::sgr_fg(palette::red());
        default:    return palette::sgr_fg(palette::text());
    }
}

// A line under what is empty yet, so that the picture has its extent from the first frame.
void ground_(dots::Screen& screen) {
    const auto size = screen.size();
    for (int x = 0; x < size.width; x += 2) {
        bool empty = true;
        for (int y = 0; y < 8; ++y) empty = empty && screen.at(x + y / 4, size.height - 4 + y % 4) == dots::Colour::None;
        if (empty) screen.set(x, size.height - 1, dots::Colour::Dark);
    }
}

// The bar: the cells finished, the one the work is at, and those that wait.
std::string bar_(const Work& work, const Room& room) {
    const bool ascii = room.icons == glyph::Set::Ascii;
    const auto filled = static_cast<int>(std::clamp(work.fetched(), 0.0, 1.0) * kPictureWidth);
    const auto cells = [](std::string_view cell, int n) {
        std::string out;
        for (int i = 0; i < n; ++i) out += cell;
        return out;
    };
    const auto role = work.failed ? Role::Error : Role::Accent;
    const int current = !ascii && filled < kPictureWidth ? 1 : 0;
    return prose::paint({{cells(ascii ? "#" : kDone, filled), role}, {cells(kCurrent, current), role},
                         {cells(ascii ? "-" : kWaiting, kPictureWidth - filled - current), Role::Muted}}, room.color);
}

}  // namespace

double Work::done() const { return items.empty() ? 0 : static_cast<double>(count_(*this, {State::Done})) / static_cast<double>(items.size()); }

double Work::fetched() const {
    double total = 0, have = 0, parts = 0;
    std::size_t n = 0;
    bool sized = true;
    for (const auto& i : items) {
        if (i.cached) continue;   // it was here: nothing of it is fetched
        ++n;
        total += i.total;
        have += here_(i) ? i.total : i.have;
        parts += here_(i) ? 1 : i.total > 0 ? std::min(i.have / i.total, 1.0) : 0;
        sized = sized && (i.total > 0 || here_(i));
    }
    if (seconds <= 0 || n == 0) return std::max(said, done());
    return std::max(said, sized && total > 0 ? have / total : parts / static_cast<double>(n));
}

std::string size_text(double bytes) {
    const auto unit = unit_(bytes);
    return std::format("{} {}", number_(bytes, unit), unit.name);
}

std::string size_column(std::string_view size) { return std::format("   {:>9}", size); }

std::string size_text(double have, double total) {
    const auto unit = unit_(total);
    return std::format("{} / {} {}", number_(std::min(have, total), unit), number_(total, unit), unit.name);
}

std::string draw_work(const Work& work, const Room& room, std::span<const std::string> picture, std::uint64_t tick) {
    std::string out;
    // One item is said by the row for all of them.
    if (work.items.size() > 1) {
        const auto items = shown_(work, static_cast<std::size_t>(std::clamp(room.height - 7, 1, 7)));
        int names = 0;
        for (const auto& i : work.items) names = std::max(names, prose::columns(i.name));
        names = std::min(names, room.width - screen::kText - prose::columns(size_column("")));
        for (const auto* item : items) out += item_(*item, names, room, tick);
        if (!items.empty()) out += '\n';
    }
    const bool beside = !picture.empty() && room.width >= screen::kText + kPictureWidth + 2 + 24;
    const int at = screen::kText + (beside ? kPictureWidth + 2 : 0);
    const auto numbers = fitting_(numbers_(work, tick, room.width - at), room.width - at);
    out += std::string(screen::kText, ' ') + (beside ? picture.front() + "  " : "") + prose::paint(numbers, room.color) + "\n";
    return out;
}

const Work& Picture::paced(const Work& work, std::uint64_t tick) {
    constexpr std::uint64_t kPace = 5;   // ticks: half a second
    const bool same = read_ && read_->failed == work.failed
                      && std::ranges::equal(read_->items, work.items, [](const Work::Item& a, const Work::Item& b) {
                             return a.name == b.name && a.state == b.state && (a.total > 0) == (b.total > 0);
                         });
    if (!same || tick < read_at_ || tick - read_at_ >= kPace) {
        read_ = work;
        read_at_ = tick;
    }
    return *read_;
}

Picture::Picture(std::string_view name, std::uint64_t seed) : name_(name) {
    if (std::ranges::contains(std::array<std::string_view, 3>{"chomp", "stack", "ions"}, name_))
        animation_ = dots::make(name_, seed, kPicture);
}

std::vector<std::string> Picture::next(const Work& work, const Room& room, std::uint64_t tick) {
    if (name_ == "plain" || room.height < 6) return {};
    if (!animation_ || room.icons == glyph::Set::Ascii) return {bar_(paced(work, tick), room)};
    dots::Screen screen(kPicture);
    // What arrived since the last frame, and of which item the most: what is laid down has its colour, one
    // of those that are no verdict's.
    constexpr std::array<dots::Colour, 5> kParts{dots::Colour::Cyan, dots::Colour::Magenta, dots::Colour::Blue, dots::Colour::White, dots::Colour::Red};
    have_.resize(work.items.size());
    double arrived = 0, most = 0;
    for (std::size_t i = 0; i < have_.size(); ++i) {
        const double more = work.items[i].have - std::exchange(have_[i], work.items[i].have);
        arrived += std::max(more, 0.0);
        if (more > most) { most = more; animation_->part(kParts[i % kParts.size()]); }
    }
    animation_->update({.dt = static_cast<double>(tick - std::min(tick_, tick)) / 10.0,
                        .finished = arrived > 0 ? static_cast<std::size_t>(std::clamp(arrived / (64.0 * 1024.0), 1.0, 40.0)) : 0,
                        .fraction = work.fetched(), .failed = work.failed});
    tick_ = tick;
    animation_->draw(screen);
    ground_(screen);
    return screen.lines(room.color ? dots::Paint(paint_) : dots::Paint{});
}

}  // namespace xlings::ui
