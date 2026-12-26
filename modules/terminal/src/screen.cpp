module xlings.terminal.screen;

import std;
import mcpplibs.mwrap.libc.macros;
import xlings.terminal.console;
import xlings.terminal.palette;
import xlings.terminal.prose;
import xlings.terminal.theme;
import xlings.terminal.uimode;

using mcpplibs::mwrap::libc::macros::stderr;
using mcpplibs::mwrap::libc::macros::stdout;

namespace xlings::screen {

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kFrame = std::chrono::milliseconds(100);

struct State {
    std::function<std::pair<int, int>()> size;
    std::optional<glyph::Set> icons;
    std::optional<Kind> before;          // the last block on the terminal
    // Output of more than one row is set off from the prompts by a blank line above and below it; one row
    // is not. Whether a second comes is not known when the first is written: `alone` is that first row,
    // which then moves one down.
    bool page { false };
    std::string alone;
    std::uint64_t alone_epoch { 0 };
    // The region. Its lines are held so that a block written above it does not wait for a frame.
    Draw draw;
    bool transient { false };            // the next output ends it (`status`)
    bool closed { false };               // none comes again (`close`)
    Clock::time_point since {}, due {};
    std::string shown;                   // the frame on the terminal; empty: none
    int widest { 0 };
    std::pair<int, int> drawn_for {};    // the window it was drawn for: columns, rows
    std::uint64_t epoch { 0 };           // console's count of what others wrote, when it was drawn
    std::condition_variable_any wake;
    std::jthread ticker;                 // last: joined before what it reads is gone
};

// Never destroyed: the region's thread may outlive the statics.
State& state_() {
    static State& state = *new State;
    return state;
}

std::FILE* file_(Stream s) { return s == Stream::Out ? stdout() : stderr(); }

void put_(std::FILE* f, std::string_view text) {
    if (text.empty()) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fflush(f);
}

// Takes the region off the terminal, where that is known to be possible: nobody else wrote since, and
// no line of it is wider than the window is now (what a terminal does with those differs).
std::string erased_(State& s, const Room& r) {
    const auto frame = std::exchange(s.shown, {});
    if (frame.empty() || s.epoch != console::foreign_output_epoch() || (r.width > 0 && s.widest > r.width)) return {};
    return std::format("\033[{}A\r\033[J", std::ranges::count(frame, '\n'));
}

// The blank line above the output, once it is known to be more than a row. The row that was alone is drawn
// again under it, unless something else wrote since or the window has broken it.
std::string opened_(State& s, const Room& r) {
    if (std::exchange(s.page, true)) return {};
    const auto alone = std::exchange(s.alone, {});
    if (!s.before) return "\n";
    if (alone.empty() || s.alone_epoch != console::foreign_output_epoch() || (r.width > 0 && prose::columns(alone) > r.width)) return {};
    return "\033[1A\r\033[J\n" + alone;
}

// The region's next frame, and what has to stand before it. Empty: there is none to draw.
struct Composed { std::string opened, frame; };

Composed composed_(State& s, const Room& r) {
    if (!s.draw || Clock::now() < s.due) return {};
    auto frame = s.draw(r, static_cast<std::uint64_t>((Clock::now() - s.since) / kFrame));
    if (frame.empty()) return {};
    if (!frame.ends_with('\n')) frame += '\n';
    // Apart from what was said above it. A wait is one row, and is replaced by a result that may be alone.
    std::string opened;
    if (!s.transient) opened = opened_(s, r);
    if (s.before && s.page && *s.before != Kind::Step) frame.insert(0, "\n");
    s.widest = 0;
    for (const auto line : std::views::split(frame, '\n')) s.widest = std::max(s.widest, prose::columns(std::string_view(line)));
    s.epoch = console::foreign_output_epoch();
    s.drawn_for = {r.width, r.height};
    s.shown = frame;
    return {std::move(opened), std::move(frame)};
}

std::string drawn_(State& s, const Room& r) {
    const auto next = composed_(s, r);
    return next.opened + next.frame;
}

// The region brought to its next frame: row by row where it stands as it was left, else erased and drawn
// again -- after other output, in a window of another size, or one too low to reach its first row.
std::string redrawn_(State& s, const Room& r) {
    const auto shown = s.shown;
    const bool intact = !shown.empty() && s.epoch == console::foreign_output_epoch()
                        && s.drawn_for == std::pair{r.width, r.height} && (r.width <= 0 || s.widest <= r.width)
                        && std::ranges::count(shown, '\n') < r.height;
    if (!intact) {
        const auto erase = erased_(s, r);
        return erase + drawn_(s, r);
    }
    const auto next = composed_(s, r);
    if (next.frame.empty()) return erased_(s, r);
    if (next.opened.empty()) return rewrite(shown, next.frame);
    return std::format("\033[{}A\r\033[J", std::ranges::count(shown, '\n')) + next.opened + next.frame;
}

void tick_(std::stop_token stop) {
    auto& s = state_();
    std::unique_lock lock(console::output_mutex());
    while (!stop.stop_requested()) {
        if (!s.draw) { s.wake.wait(lock, stop, [&] { return static_cast<bool>(s.draw); }); continue; }
        const auto r = room();
        if (Clock::now() >= s.due) put_(stdout(), redrawn_(s, r));
        s.wake.wait_for(lock, stop, kFrame, [] { return false; });
    }
}

bool apart_(std::optional<Kind> before, Kind kind) {
    if (!before || kind == Kind::Detail) return false;
    return *before != kind || kind == Kind::Rows || kind == Kind::Fields || kind == Kind::Message;
}

// A width stated for this run (0: no limit), whatever the destination: a terminal that reports its own
// wrongly, and the tests' way to see a layout.
std::optional<int> stated_width_() {
    const char* v = std::getenv("XLINGS_TERM_WIDTH");
    if (!v) return std::nullopt;
    const std::string_view text(v);
    int w = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), w);
    if (ec != std::errc{} || end != text.data() + text.size() || w < 0) return std::nullopt;
    return w == 0 ? 0 : std::max(w, kNarrowest);
}

glyph::Set icons_() {
    const auto& chosen = state_().icons;
    if (chosen) return *chosen;
    return shows_unicode() ? theme::current().icons : glyph::Set::Ascii;
}

void live_(Draw draw, std::chrono::milliseconds delay, bool transient) {
    auto& s = state_();
    if (!ui::current_capabilities().drawOut) return;
    std::lock_guard guard(console::output_mutex());
    if (s.closed) return;
    if (!s.draw) {
        s.since = Clock::now();
        s.due = s.since + delay;
    }
    s.draw = std::move(draw);
    s.transient = transient;
    if (!s.ticker.joinable()) {
        static const bool once = std::atexit(release) == 0;
        (void)once;
        s.ticker = std::jthread(tick_);
    }
    s.wake.notify_all();
}

// Under the lock.
std::string ended_(State& s) {
    s.draw = nullptr;
    return erased_(s, room());
}

}  // namespace

bool shows_unicode() {
    const auto value = [](const char* name) { const char* v = std::getenv(name); return std::string_view(v ? v : ""); };
    if (value("TERM") == "linux") return false;   // the kernel's console: 512 glyphs, no braille
    for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        const auto locale = value(name);
        if (locale.empty()) continue;
        const auto dot = locale.find('.');
        if (dot == std::string_view::npos) return true;   // no code set named (C, POSIX, en_US)
        std::string set(locale.substr(dot + 1, locale.find('@') - dot - 1));
        std::ranges::transform(set, set.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return set == "utf-8" || set == "utf8";
    }
    return true;
}

Room room(Stream stream) {
    const auto& caps = ui::current_capabilities();
    const bool out = stream == Stream::Out;
    Room r;
    r.terminal = out ? caps.drawOut : caps.drawErr;
    const auto stated = stated_width_();
    if (!r.terminal) { r.width = stated.value_or(0); return r; }
    const auto [columns, rows] = state_().size ? state_().size() : std::pair{80, 24};
    r.width = stated.value_or(std::max(columns, kNarrowest));
    r.height = rows;
    r.color = out ? palette::colors_enabled() : palette::colors_enabled_err();
    r.icons = icons_();
    return r;
}

// The cursor stands below the last row before and after. It goes to the first row and down from there, so
// that only the rows that differ are written; a row is erased as it is written, from its first column,
// because the cursor after a row as wide as the window stands on its last cell.
std::string rewrite(std::string_view shown, std::string_view frame) {
    const auto rows = [](std::string_view text) {
        std::vector<std::string_view> out;
        for (std::size_t end; (end = text.find('\n')) != std::string_view::npos; text.remove_prefix(end + 1))
            out.push_back(text.substr(0, end));
        return out;
    };
    const auto before = rows(shown), after = rows(frame);
    if (before == after) return {};
    std::string out = before.empty() ? std::string() : std::format("\033[{}A", before.size());
    std::size_t at = 0;
    const auto down = [&](std::size_t to) {
        if (to > at) out += std::format("\033[{}B", to - at);
        at = to;
        out += '\r';
    };
    for (std::size_t i = 0; i < std::min(before.size(), after.size()); ++i) {
        if (before[i] == after[i]) continue;
        down(i);
        out += "\033[K";
        out += after[i];
    }
    if (after.size() > before.size()) {
        down(before.size());
        for (std::size_t i = before.size(); i < after.size(); ++i) out += std::format("\033[K{}\n", after[i]);
    } else if (after.size() < before.size()) {
        down(after.size());
        out += "\033[J";
    } else {
        down(before.size());
    }
    return out;
}

void write(Stream stream, Kind kind, std::string_view text) {
    if (text.empty()) return;
    const auto& caps = ui::current_capabilities();
    std::string block(text);
    if (!block.ends_with('\n')) block += '\n';
    std::lock_guard guard(console::output_mutex());
    auto& s = state_();
    if (!(stream == Stream::Out ? caps.drawOut : caps.drawErr)) {
        put_(file_(stream), block);
        return;
    }
    const auto r = room(stream);
    // The region is stdout's, and both streams end at the one terminal.
    if (caps.drawOut) put_(stdout(), s.transient ? ended_(s) : erased_(s, r));
    const bool row = kind == Kind::Result || kind == Kind::Step || kind == Kind::Detail;
    if (!s.before && !s.page && row && std::ranges::count(block, '\n') == 1) {
        s.alone = block;
        s.alone_epoch = console::foreign_output_epoch();
    } else {
        block.insert(0, opened_(s, r) + (apart_(s.before, kind) ? "\n" : ""));
    }
    put_(file_(stream), block);
    if (kind != Kind::Detail) s.before = kind;
    else if (!s.before) s.before = Kind::Result;
    if (caps.drawOut) put_(stdout(), drawn_(s, room()));
}

void ask(Stream stream, std::string_view text) {
    std::lock_guard guard(console::output_mutex());
    auto& s = state_();
    put_(stdout(), ended_(s));
    const auto r = room(stream);
    put_(file_(stream), (r.terminal ? opened_(s, r) + (s.before ? "\n" : "") : std::string()) + std::string(text));
    s.before = Kind::Text;
}

void live(Draw draw, std::chrono::milliseconds delay) { live_(std::move(draw), delay, false); }

void live_end() {
    std::lock_guard guard(console::output_mutex());
    put_(stdout(), ended_(state_()));
}

void status(std::string text) {
    live_([text = std::move(text)](const Room& r, std::uint64_t tick) {
        const std::string elapsed = tick >= 30 ? std::format("  {} s", tick / 10) : "";
        const auto shown = prose::elide(text, r.width - kText - 1 - prose::columns(elapsed));
        return prose::paint({{std::string(kMargin, ' ') + std::string(glyph::icon(r.icons, glyph::Icon::Busy, tick)), prose::Role::Accent},
                             {" " + shown}, {elapsed, prose::Role::Muted}}, r.color);
    }, std::chrono::milliseconds(300), true);
}

void release() {
    auto& s = state_();
    {
        std::lock_guard guard(console::output_mutex());
        put_(stdout(), ended_(s));
        if (s.page && s.before) put_(file_(ui::current_capabilities().drawOut ? Stream::Out : Stream::Err), "\n");
        s.page = false;
        s.before.reset();
        s.alone.clear();
    }
    if (s.ticker.joinable()) {
        s.ticker.request_stop();
        s.ticker.join();
        s.ticker = {};
    }
}

void close() {
    std::lock_guard guard(console::output_mutex());
    auto& s = state_();
    s.closed = true;
    put_(stdout(), ended_(s));
}

void set_size(std::function<std::pair<int, int>()> probe) { state_().size = std::move(probe); }
void set_icons(std::optional<glyph::Set> chosen) { state_().icons = chosen; }

}  // namespace xlings::screen
