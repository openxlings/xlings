// Installing and removing: the plan with its question, the downloads, what was done, the conclusion.
module xlings.ui;

import std;
import nlohmann.json;
import xlings.i18n;
import xlings.terminal.glyph;
import xlings.terminal.prose;
import xlings.terminal.uimode;

namespace xlings::ui {

namespace {

using nlohmann::json;
using screen::Kind;
using screen::Stream;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kNamed = 8;   // more packages than this end as a count, not as a line each

// What this command has shown so far. Events may come from a download's thread.
struct Run {
    std::mutex mutex;
    std::string plan;                              // drawn, waiting for its question
    std::size_t planned { 0 };
    Clock::time_point since { Clock::now() };
    std::map<std::string, double> bytes;           // what each download brought
    struct Stream_ { std::set<std::string> started, finished; };
    std::map<std::string, Stream_> streams;        // open downloads, by their stream
};

Run& run_() {
    static Run& run = *new Run;
    return run;
}

Text coordinate_(std::string_view c) { return {{std::string(c), Role::Alt, false, true}}; }

std::vector<Download> downloads_(const json& j) {
    std::vector<Download> out;
    for (const auto& f : j.value("files", json::array()))
        out.push_back({f.value("name", ""), f.value("totalBytes", 0.0), f.value("downloadedBytes", 0.0),
                       f.value("started", false), f.value("finished", false), f.value("success", false)});
    return out;
}

}  // namespace

std::string size_text(double bytes) {
    if (bytes < 1024.0) return std::format("{} B", static_cast<long long>(bytes));
    constexpr std::array<std::string_view, 3> units{"KB", "MB", "GB"};
    double v = bytes / 1024.0;
    std::size_t u = 0;
    while (v >= 1024.0 && u + 1 < units.size()) { v /= 1024.0; ++u; }
    const auto tenths = static_cast<long long>(v * 10.0);
    return std::format("{}.{} {}", tenths / 10, tenths % 10, units[u]);
}

std::string time_text(std::chrono::seconds t) {
    const auto s = t.count();
    return s < 60 ? std::format("{} s", s) : s < 3600 ? std::format("{} m {:02} s", s / 60, s % 60) : std::format("{} h {:02} m", s / 3600, s / 60 % 60);
}

// The items that are under way, as many as the window has room for, over one line for all of them:
// what is done and what waits is counted there. Every line fits the window -- the region is drawn
// again by counting its lines -- so its secondary numbers leave first: the time left, the speed, the
// sizes. They are gone with the region; what stays is said by the result lines.
std::string draw_downloads(std::span<const Download> items, double seconds, const Room& room, std::uint64_t tick) {
    double total = 0, have = 0, parts = 0;   // parts: of each item, how much of it
    std::size_t ended = 0;
    bool sized = true;
    std::vector<const Download*> active;
    for (const auto& d : items) {
        total += d.total;
        have += d.finished ? d.total : d.have;
        ended += d.finished ? 1 : 0;
        parts += d.finished ? 1 : d.total > 0 ? std::min(d.have / d.total, 1.0) : 0;
        sized = sized && (d.total > 0 || d.finished);
        if (d.started && !d.finished) active.push_back(&d);
    }
    const std::size_t rows = static_cast<std::size_t>(std::clamp(room.height - 4, 2, 8)) - 1;
    const std::size_t shown = std::min(rows, active.size());
    int names = 0;
    for (std::size_t i = 0; i < shown; ++i) names = std::max(names, prose::columns(active[i]->name));
    names = std::min(names, room.width - kText - 7);

    std::string out;
    const auto head = [&](glyph::Icon icon) { return Text{{std::string(glyph::icon(room.icons, icon, tick)) + " ", Role::Accent}}; };
    for (std::size_t i = 0; i < shown; ++i) {
        const auto& d = *active[i];
        auto text = head(glyph::Icon::Busy);
        text.push_back({prose::pad(prose::elide(d.name, names), names)});
        const auto percent = d.total > 0 ? std::format("{:>4}%", static_cast<int>(std::min(d.have / d.total, 1.0) * 100)) : std::string();
        text.push_back({"  " + percent});
        if (const auto got = d.have > 0 ? "   " + size_text(d.have) : ""; prose::columns(text) + prose::columns(got) <= room.width) text.push_back({got, Role::Muted});
        out += prose::paint(text, room.color) + "\n";
    }

    // By bytes where every size is known, by items until then.
    const double fraction = sized && total > 0 ? have / total : items.empty() ? 0 : parts / static_cast<double>(items.size());
    const double speed = seconds > 0.5 ? have / seconds : 0;
    const std::string percent = std::format("  {}%", static_cast<int>(std::min(fraction, 1.0) * 100));
    const std::string count = std::format("  {}/{}", ended, items.size());
    std::vector<std::string> more;   // in the order they are said; the last leaves first
    if (sized && total > 0) more.push_back(std::format("  {} / {}", size_text(have), size_text(total)));
    if (speed > 0) more.push_back(std::format("  {}/s", size_text(speed)));
    if (sized && speed > 0 && fraction < 1) more.push_back(std::format("  {} left", time_text(std::chrono::seconds(static_cast<long long>((total - have) / speed)))));
    const auto taken = [&] {
        int w = kText + prose::columns(percent) + prose::columns(count);
        for (const auto& m : more) w += prose::columns(m);
        return w;
    };
    while (!more.empty() && taken() + 10 > room.width) more.pop_back();
    const int width = std::min(room.width - taken(), 30);
    auto line = head(glyph::Icon::Next);
    if (width >= 10) {
        const auto bar = glyph::bar(room.icons, fraction, width);
        line.push_back({bar.done, Role::Accent});
        line.push_back({bar.left, Role::Muted});
    }
    line.push_back({percent, Role::Plain, true});
    line.push_back({count});
    for (const auto& m : more) line.push_back({m, Role::Muted});
    return out + prose::paint(line, room.color) + "\n";
}

void show_downloads_(const json& j) {
    const auto stream = j.value("stream", std::string());
    auto items = downloads_(j);
    if (items.empty()) return;
    const double seconds = j.value("elapsedSec", 0.0);
    const bool index = stream.starts_with("index:");
    const bool over = std::ranges::all_of(items, &Download::finished);
    auto& run = run_();
    std::unique_lock lock(run.mutex);

    if (!screen::room().terminal) {
        // One line when an item starts, one when it finishes: a log grows with the items, not with
        // the time they take (protocol 1.3).
        auto& seen = run.streams[stream];
        std::string text;
        for (const auto& d : items) {
            const auto size = d.total > 0 ? "  " + size_text(d.total) : "";
            if ((d.started || d.finished) && seen.started.insert(d.name).second) text += std::format("    {} {}{}\n", glyph::downloading, d.name, size);
            if (d.finished && seen.finished.insert(d.name).second)
                text += d.success ? std::format("    {} {}{}  {:.1f}s\n", glyph::done, d.name, size, seconds)
                                  : std::format("    {} {}  failed\n", glyph::failed, d.name);
        }
        if (over) run.streams.erase(stream);
        screen::write(Stream::Out, Kind::Result, text);
        return;
    }

    if (index) {   // a few kilobytes: what is waited on, until the result says the version
        if (over) return;
        double have = 0;
        for (const auto& d : items) have += d.have;
        if (run.streams.empty()) screen::status(std::format("index {}{}", stream.substr(6), have > 0 ? "  " + size_text(have) : ""));
        return;
    }
    for (const auto& d : items)
        if (d.finished && d.success) run.bytes[d.name] = d.total;
    if (over) {
        run.streams.erase(stream);
        lock.unlock();
        screen::live_end();
        return;
    }
    run.streams.try_emplace(stream);
    screen::live([items = std::move(items), seconds](const Room& room, std::uint64_t tick) { return draw_downloads(items, seconds, room, tick); });
}

void show_progress(const ProgressEvent& event) {
    if (!screen::room().terminal || event.message.empty() || event.phase == "configure") return;
    auto& run = run_();
    std::lock_guard lock(run.mutex);
    if (run.streams.empty()) screen::status(event.message);
}

void show_step(std::string_view what, std::string_view verb, std::size_t n, std::size_t of) {
    auto& run = run_();
    double bytes = 0;
    {
        std::lock_guard lock(run.mutex);
        if (const auto it = run.bytes.find(std::string(what)); it != run.bytes.end()) bytes = it->second;
    }
    if (of > kNamed) { screen::status(std::format("{} of {} packages  {}", n, of, what)); return; }
    auto text = coordinate_(what);
    text.push_back({std::format(" {}", verb)});
    if (bytes > 0) text.push_back({"  " + size_text(bytes), Role::Muted});
    show(Result{.mark = Mark::Done, .text = std::move(text)}, Kind::Result);
}

void before_question() {
    auto& run = run_();
    std::string plan;
    {
        std::lock_guard lock(run.mutex);
        plan = std::exchange(run.plan, {});
    }
    screen::write(Stream::Out, Kind::Rows, plan);
}

void after_question() {
    auto& run = run_();
    std::lock_guard lock(run.mutex);
    run.since = Clock::now();
}

// What is going to be installed is a question's matter: on a terminal it is shown with the question
// and not without one, where the results say the same names a moment later.
void show_install_plan_(const json& j) {
    const auto room = screen::room();
    Rows plan{.columns = {{Overflow::Keep}, {Overflow::Wrap}}, .symbols = true};
    const auto packages = j.value("packages", json::array());
    for (const auto& p : packages)
        if (p.is_array() && p.size() >= 2) plan.rows.push_back({.cells = {coordinate_(p[0].get<std::string>()), {{p[1].get<std::string>(), Role::Muted}}}});
    const auto title = std::string(i18n::tr("Packages to install"));
    std::string text = room.terminal ? line(lead(Mark::None, room), {{std::format("{} ({})", title, plan.rows.size()), Role::Plain, true}}, room)
                                     : std::format("  {} ({}):\n\n", title, plan.rows.size());
    text += draw(plan, room);
    auto& run = run_();
    {
        std::lock_guard lock(run.mutex);
        run.planned = plan.rows.size();
        run.since = Clock::now();
        if (room.terminal) { run.plan = std::move(text); return; }
    }
    screen::write(Stream::Out, Kind::Rows, text + "\n");
}

void show_install_summary_(const json& j) {
    const int success = j.value("success", 0), failed = j.value("failed", 0), refused = j.value("refused", 0);
    const auto scope = j.value("scope_phrase", std::string());
    const auto room = screen::room();
    if (!room.terminal) {
        std::string text;
        if (success > 0) text += std::format("\n  {} {} package(s) installed{}\n", glyph::done, success, scope.empty() ? "" : " " + scope);
        if (failed > 0) text += std::format("  {} {} package(s) failed\n", glyph::failed, failed);
        if (refused > 0) text += std::format("  {} {} package(s) refused\n", glyph::failed, refused);
        screen::write(Stream::Out, Kind::Total, text);
        return;
    }
    const auto packages = [](int n) { return std::format("{} package{}", n, n == 1 ? "" : "s"); };
    auto& run = run_();
    std::chrono::seconds took;
    std::size_t planned;
    {
        std::lock_guard lock(run.mutex);
        took = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - run.since);
        planned = run.planned;
        run.bytes.clear();
    }
    if (failed > 0) show_result(Stream::Out, Mark::Failed, packages(failed) + " failed");
    if (refused > 0) show_result(Stream::Out, Mark::Failed, packages(refused) + " refused");
    if (success == 0) return;
    const auto said = std::format("{} installed{} in {}", packages(success), scope.empty() ? "" : " " + scope, time_text(took));
    if (planned > kNamed) show_result(Stream::Out, Mark::Done, said);
    else show_total(Stream::Out, said);
}

namespace {

std::string target_(const json& j) {
    const auto name = j.value("name", j.value("target", "")), version = j.value("version", "");
    return version.empty() ? name : name + "@" + version;
}

}  // namespace

void show_remove_plan_(const json& j) {
    const auto room = screen::room();
    if (!room.terminal) {
        screen::write(Stream::Out, Kind::Rows, std::format("\n  {}\n\n    {} {}  (subos: {})\n\n", i18n::tr("Package to remove:"), glyph::package,
                                                           target_(j), j.value("subos", "")));
        return;
    }
    // The question names the package and the SubOS itself.
}

// The two outcomes of a removal: the files are gone, or another SubOS still uses them and they stay
// (#443). Who does is the remedy, so each is named.
void show_remove_summary_(const json& j) {
    const auto label = target_(j), subos = j.value("subos", "");
    const bool detached = j.value("detached", false);
    std::vector<std::string> users;
    for (const auto& n : j.value("pinned_by", json::array()))
        if (n.is_string()) users.push_back(n.get<std::string>());
    std::string names;
    for (const auto& u : users) names += (names.empty() ? "" : ", ") + u;
    const auto room = screen::room();
    if (!room.terminal) {
        const auto suffix = subos.empty() ? std::string() : std::format("  (subos: {})", subos);
        std::string text = std::format("  {} {} {}{}\n", glyph::done, label, detached ? "detached" : "removed", suffix);
        if (detached && users.empty()) text += "    payload kept — another subos still uses it\n";
        else if (detached) text += std::format("    payload kept — still used by {}\n    remove it there too to delete it for good\n", names);
        screen::write(Stream::Out, Kind::Result, text);
        return;
    }
    Result shown{.mark = Mark::Done, .text = coordinate_(label)};
    shown.text.push_back({subos.empty() ? " removed" : std::format(" removed from SubOS {}", subos)});
    if (detached) {
        const auto who = users.empty() ? std::string("another SubOS uses them")
                       : users.size() == 1 ? std::format("SubOS {} uses them", names) : std::format("SubOSes {} use them", names);
        shown.details.push_back({{"its files are kept: " + who, Role::Muted}});
        shown.details.push_back({{"remove it there too to delete them", Role::Muted}});
    }
    show(shown, Kind::Result);
}

}  // namespace xlings::ui
