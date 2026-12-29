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
    std::size_t planned { 0 };                     // packages between a plan and its conclusion; 0: none
    std::string scope;                             // where they go, when that tells the person something
    Clock::time_point since { Clock::now() };
    Work work;
    std::shared_ptr<Picture> picture;              // of this work; read and drawn by the screen alone
    struct Stream_ { std::set<std::string> started, finished; };
    std::map<std::string, Stream_> streams;        // open downloads, by their stream

    void clear() { work = {}; picture = {}; }
};

Run& run_() {
    static Run& run = *new Run;
    return run;
}

Work::Item& item_(Work& work, std::string_view name) {
    const auto it = std::ranges::find(work.items, name, &Work::Item::name);
    return it != work.items.end() ? *it : work.items.emplace_back(Work::Item{.name = std::string(name)});
}

// The region shows a copy of the work: what draws it runs on the screen's thread. Called without the lock.
void show_work_(Work work) {
    auto& run = run_();
    std::shared_ptr<Picture> picture;
    {
        std::lock_guard lock(run.mutex);
        if (!run.picture) {
            const char* named = std::getenv("XLINGS_PROGRESS");
            run.picture = std::make_shared<Picture>(named ? named : "", std::random_device{}());
        }
        picture = run.picture;
    }
    // Between a plan and its conclusion one package after the other is installed: the first that is not.
    screen::live([work = std::move(work), picture = std::move(picture)](const Room& room, std::uint64_t tick) {
        const auto lines = picture->next(work, room, tick);
        return draw_work(picture->paced(work, tick), room, lines, tick);
    });
}

// Once nothing is fetched any more, the first package that is not installed is being installed.
void advance_(Work& work) {
    using enum Work::State;
    if (std::ranges::any_of(work.items, [](const auto& i) { return i.state == Fetching || i.state == Busy; })) return;
    const auto next = std::ranges::find_if(work.items, [](const auto& i) { return i.state == Waiting || i.state == Fetched; });
    if (next != work.items.end()) next->state = Busy;
}

struct Download {
    std::string name, host;
    double total { 0 }, have { 0 };
    bool started { false }, finished { false }, success { false }, cached { false };
};

std::vector<Download> downloads_(const json& j) {
    std::vector<Download> out;
    for (const auto& f : j.value("files", json::array()))
        out.push_back({f.value("name", ""), f.value("sourceHost", ""), f.value("totalBytes", 0.0), f.value("downloadedBytes", 0.0),
                       f.value("started", false), f.value("finished", false), f.value("success", false), f.value("cached", false)});
    return out;
}

bool gPlaceSaid = false;

// A conclusion is one row of a terminal: the time leaves it first, then the size; a place that is no more than
// a name leaves last, since the line that says what was declared names it too.
void fit_(const Text& words, std::string& place, std::string& size, std::string& time, const Room& room) {
    if (!room.terminal) return;
    const auto over = [&] { return screen::kText + prose::columns(words) + prose::columns(place + size + time) > room.width; };
    if (over()) time.clear();
    if (over()) size.clear();
    if (over() && !place.contains('(') && !place.contains(',')) place.clear();
}

}  // namespace

void forget_place() { gPlaceSaid = false; }
bool place_said() { return gPlaceSaid; }

std::string time_text(std::chrono::seconds t) {
    const auto s = t.count();
    return s < 60 ? std::format("{} s", s) : s < 3600 ? std::format("{} m {:02} s", s / 60, s % 60) : std::format("{} h {:02} m", s / 3600, s / 60 % 60);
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
        double have = 0;
        for (const auto& d : items) have += d.have;
        const bool quiet = over || !run.work.items.empty();
        lock.unlock();
        if (!quiet) screen::status(std::format("index {}{}", stream.substr(6), have > 0 ? "  " + size_text(have) : ""));
        return;
    }
    for (const auto& d : items) {
        using enum Work::State;
        auto& item = item_(run.work, d.name);
        if (item.state == Done || item.state == Busy) {
            if (d.total > 0) item.total = item.have = d.total;
            continue;
        }
        item.total = d.total;
        item.have = d.finished && d.success ? d.total : d.have;
        item.state = d.finished ? (d.success ? Fetched : Failed) : d.started ? Fetching : Waiting;
        item.doing = item.state == Fetching ? d.host : "";
        item.cached = d.cached;
        run.work.failed = run.work.failed || item.state == Failed;
    }
    run.work.seconds = std::max(run.work.seconds, seconds);
    run.work.said = run.work.fetched();
    if (over && run.planned > 0) advance_(run.work);
    const bool ends = over && run.planned == 0;   // files alone, with nothing to install after them
    auto work = run.work;
    if (ends) run.clear();
    lock.unlock();
    if (ends) screen::live_end();
    else show_work_(std::move(work));
}

// "xim:gcc@16.1.0 extracting 40%"
void show_progress(const ProgressEvent& event) {
    if (!screen::room().terminal || event.message.empty() || event.phase == "configure") return;
    auto& run = run_();
    std::unique_lock lock(run.mutex);
    const auto space = event.message.find(' ');
    const auto it = std::ranges::find(run.work.items, std::string_view(event.message).substr(0, space), &Work::Item::name);
    if (it == run.work.items.end() || space == std::string::npos) {
        const bool alone = run.work.items.empty();
        lock.unlock();
        if (alone) screen::status(event.message);
        return;
    }
    it->state = Work::State::Busy;
    it->doing = event.message.substr(space + 1);
    // Extracted while others are fetched: it waits as they do, until the installs begin.
    if (it->doing == "extracted") {
        it->state = Work::State::Fetched;
        it->doing.clear();
        advance_(run.work);
    }
    auto work = run.work;
    lock.unlock();
    show_work_(std::move(work));
}

void show_step(std::string_view what, std::string_view verb, std::size_t n, std::size_t of) {
    auto& run = run_();
    std::unique_lock lock(run.mutex);
    const auto it = std::ranges::find(run.work.items, what, &Work::Item::name);
    const bool planned = it != run.work.items.end();
    const double bytes = planned ? it->total : 0;
    const bool named = of <= kNamed;
    int names = 0;
    for (const auto& i : run.work.items) names = std::max(names, prose::columns(i.name));
    const auto took = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - run.since);
    if (planned) {
        it->state = Work::State::Done;
        advance_(run.work);
    }
    auto work = run.work;
    const auto scope = run.scope;
    lock.unlock();
    // The row leaves the region before it stands above it.
    if (planned) show_work_(std::move(work));
    else if (!named) screen::status(std::format("{} of {} packages  {}", n, of, what));
    if (!named) return;
    // One package is a sentence of its own. Of several, each is a row, and the last line says the verb.
    auto text = prose::coordinate(what);
    if (of == 1) {
        text.push_back({std::format(" {}", verb)});
        std::string place = scope.empty() ? "" : " " + scope, size = bytes > 0 ? "   " + size_text(bytes) : "",
                    time = took.count() > 0 ? (bytes > 0 ? " in " : "   in ") + time_text(took) : "";
        fit_(text, place, size, time, screen::room());
        gPlaceSaid = gPlaceSaid || !place.empty();
        text.push_back({std::move(place)});
        text.push_back({std::move(size), Role::Muted});
        text.push_back({std::move(time), Role::Muted});
    } else {
        text.push_back({std::string(static_cast<std::size_t>(std::max(names - prose::columns(text), 0)), ' ') + size_column(bytes > 0 ? size_text(bytes) : ""), Role::Muted});
        if (verb != "installed") text.push_back({std::format("   {}", verb), Role::Muted});
    }
    show(Result{.mark = Mark::Done, .text = std::move(text)}, of == 1 ? Kind::Result : Kind::Step);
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
    // A description gives way; a package's row stays one row at any width.
    Rows plan{.columns = {{Overflow::Keep}, {Overflow::Cut}}, .symbols = true};
    const auto packages = j.value("packages", json::array());
    for (const auto& p : packages)
        if (p.is_array() && p.size() >= 2) plan.rows.push_back({.cells = {prose::coordinate(p[0].get<std::string>()), {{p[1].get<std::string>(), Role::Muted}}}});
    const auto title = std::string(i18n::tr("Packages to install"));
    std::string text = room.terminal ? line(lead(Mark::None, room), {{title, Role::Plain, true}, {std::format("   {}", plan.rows.size()), Role::Muted}}, room) + "\n"
                                     : std::format("  {} ({}):\n\n", title, plan.rows.size());
    text += draw(plan, room);
    auto& run = run_();
    {
        std::lock_guard lock(run.mutex);
        // A package that a hook installs joins the run it is part of.
        const bool nested = j.value("nested", false) && run.planned > 0;
        if (!nested) run.clear();
        for (const auto& p : packages)
            if (p.is_array() && !p.empty()) item_(run.work, p[0].get<std::string>());
        run.planned = run.work.items.size();
        if (!nested) run.scope = j.value("scope", std::string());
        if (!nested) run.since = Clock::now();
        if (room.terminal) { if (!nested) run.plan = std::move(text); return; }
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
        gPlaceSaid = gPlaceSaid || (success > 0 && !scope.empty());
        if (failed > 0) text += std::format("  {} {} package(s) failed\n", glyph::failed, failed);
        if (refused > 0) text += std::format("  {} {} package(s) refused\n", glyph::failed, refused);
        screen::write(Stream::Out, Kind::Total, text);
        return;
    }
    if (j.value("nested", false)) return;
    const auto packages = [](int n) { return std::format("{} package{}", n, n == 1 ? "" : "s"); };
    auto& run = run_();
    std::chrono::seconds took;
    std::size_t planned;
    {
        std::lock_guard lock(run.mutex);
        took = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - run.since);
        planned = std::exchange(run.planned, 0);
        run.clear();
    }
    screen::live_end();
    if (planned == 1) return;   // said by its own line
    if (failed > 0) show_result(Stream::Out, Mark::Failed, packages(failed) + " failed");
    if (refused > 0) show_result(Stream::Out, Mark::Failed, packages(refused) + " refused");
    if (success == 0) return;
    const auto installed = std::format("{} installed", packages(success));
    std::string place = scope.empty() ? "" : " " + scope, size, time = took.count() > 0 ? " in " + time_text(took) : "";
    fit_({{installed}}, place, size, time, room);
    gPlaceSaid = gPlaceSaid || !place.empty();
    const auto said = installed + place + time;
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
    const auto label = target_(j), subos = j.value("subos", ""), place = j.value("place", "");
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
        gPlaceSaid = gPlaceSaid || (!subos.empty() && subos != "_");   // `_` names a project's SubOS to no one
        return;
    }
    gPlaceSaid = gPlaceSaid || !place.empty();
    Result shown{.mark = Mark::Done, .text = prose::coordinate(label)};
    shown.text.push_back({place.empty() ? " removed" : " removed from " + place});
    if (detached) {
        std::string who;   // a project is named as one; any other name is a SubOS's
        for (const auto& u : users) who += (who.empty() ? "" : ", ") + (u.starts_with("project ") ? u : "SubOS " + u);
        who = who.empty() ? "another SubOS uses them" : who + (users.size() == 1 ? " uses them" : " use them");
        shown.details.push_back({{"its files are kept: " + who, Role::Muted}});
        shown.details.push_back({{"remove it there too to delete them", Role::Muted}});
    }
    show(shown, Kind::Result);
}

}  // namespace xlings::ui
