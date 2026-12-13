// The programs the desktop started (server.cppm; design 2026-10-24 §6.1): a
// thread of its own reads what each says -- never the loop -- within a budget
// (1 MiB a second each; past it, dropped and counted, the program never
// held back), into its log (8 MiB at most) and its last mebibyte, and to
// whoever follows its log on the bus. The loop reaps them: an end is an
// event (app-exit: its code or signal, how long it ran, its log, its last
// lines), and an unexpected one -- a signal, or failing within ten seconds --
// is said on the desktop.
module xdesk.compositor;

import std;
import mcpplibs.os;
import xdesk.native.descriptors;
import xdesk.words;
import openbus;
import luban.xbus.node;
import :server;

namespace xdesk::compositor {

namespace os = mcpplibs::os;
namespace nd = xdesk::native::descriptor;

namespace {

constexpr std::size_t kTail = 1u << 20;
constexpr double kBudget = 1u << 20;           // bytes a second
constexpr std::uint64_t kLogLimit = 8u << 20;

std::string last_lines_(std::string_view text, int n) {
    std::size_t at = text.size();
    while (n-- > 0 && at > 0) {
        const auto nl = text.rfind('\n', at > 1 ? at - 2 : 0);
        if (nl == std::string_view::npos) { at = 0; break; }
        at = nl + 1;
    }
    return std::string(text.substr(at));
}

}  // namespace

// On the program's own thread: what it says, within its budget, until its output ends; then its end.
// Its output through the readers' queue (the record stays until its end is reported, apps_reap).
void Server::apps_read(AppRun& a) {
    auto out = std::make_shared<os::channel::stream>(a.process->output_view());
    if (!*out) { apps_output_ended(a); return; }
    read_through(out, [this, &a](std::string chunk) { apps_chunk(a, chunk); }, [this, &a] { apps_output_ended(a); });
}

void Server::apps_chunk(AppRun& a, std::string_view got) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard l(apps_m);
    // The budget, refilled with the time that passed.
    a.budget = std::min(kBudget, a.budget + kBudget * std::chrono::duration<double>(now - a.refilled).count());
    a.refilled = now;
    if (got.size() > a.budget) {
        a.dropped += got.size() - static_cast<std::size_t>(a.budget);
        got = got.substr(0, static_cast<std::size_t>(a.budget));
    }
    a.budget -= static_cast<double>(got.size());
    if (got.empty()) return;
    if (a.log_file && a.logged < kLogLimit) {
        const auto room = std::min<std::uint64_t>(got.size(), kLogLimit - a.logged);
        (void)a.log_file->write(got.substr(0, room));
        a.logged += room;
        if (a.logged >= kLogLimit) (void)a.log_file->write("\n[xdesk: its log stops at 8 MiB]\n");
    }
    a.tail.append(got);
    if (a.tail.size() > kTail) a.tail.erase(0, a.tail.size() - kTail);
    std::erase_if(a.followers, [&](luban::xbus::Stream& f) { return !f.write(got, std::chrono::milliseconds(200)); });
}

// Its output ended: the program is waited for through the queue, and its end is the loop's to say.
void Server::apps_output_ended(AppRun& a) {
    {
        std::lock_guard l(apps_m);
        a.reading = false;
        if (a.dropped && a.log_file)
            (void)a.log_file->write(std::format("\n[xdesk: {} bytes it said past 1 MiB a second were dropped]\n", a.dropped));
        for (auto& f : a.followers) f.close();
        a.followers.clear();
    }
    auto ended = [this, &a](os::result<os::process::exit_status> st) {
        std::lock_guard l(apps_m);
        a.code = st ? st->shell_code() : 255;
        a.ended = true;   // the loop may reap it from here on
    };
    if (!readers || !readers->wait(*a.process, ended)) ended(std::unexpected(os::error{os::errc::closed, "no queue"}));
}

bool Server::running(std::uint64_t pid) {
    std::lock_guard l(apps_m);
    const auto it = std::ranges::find(app_runs, pid, &AppRun::pid);
    return it != app_runs.end() && !it->ended;
}

void Server::end_program(std::uint64_t pid) {
    std::lock_guard l(apps_m);
    if (auto it = std::ranges::find(app_runs, pid, &AppRun::pid); it != app_runs.end() && !it->ended) it->process->terminate();
}

// On the loop: each end said once (app-exit), and the last 32 that ended kept for who asks.
void Server::apps_reap() {
    std::vector<AppRun> ended;
    {
        std::lock_guard l(apps_m);
        for (auto& a : app_runs)
            if (a.ended && !a.reported) {
                a.reported = true;
                a.log_file.reset();
                ended.push_back(AppRun{.pid = a.pid, .id = a.id, .name = a.name, .log = a.log, .started = a.started,
                                       .tail = a.tail, .code = a.code});
            }
        std::size_t ended_count = 0;
        for (const auto& a : app_runs) ended_count += a.ended && a.reported ? 1 : 0;
        for (auto it = app_runs.begin(); ended_count > 32 && it != app_runs.end();) {
            if (it->ended && it->reported && it->followers.empty()) { it = app_runs.erase(it); --ended_count; }
            else ++it;
        }
    }
    for (const auto& e : ended) {
        const int code = e.code.value_or(255);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - e.started).count();
        const bool signal = code > 128;
        publish("app-exit", {{"id", e.id}, {"pid", std::to_string(e.pid)}, {"code", std::to_string(code)},
                             {"signal", signal ? std::to_string(code - 128) : std::string("0")}, {"ms", std::to_string(ms)},
                             {"log", e.log.string()}, {"last", last_lines_(e.tail, 20)}});
        if (bus) bus->withdraw(std::format("service/xdesk/apps/{}/log", e.pid));
        // Unexpected: a signal, or failing soon -- said, with where its log is.
        if (crash_notice && (signal || (code != 0 && ms < 10000))) {
            const auto how = signal ? std::format("{} {}", luban::i18n::tr("signal"), code - 128) : std::format("{} {}", luban::i18n::tr("exit"), code);
            show_hint(std::format("{} {} ({}) -- {}", e.name, luban::i18n::tr("ended unexpectedly"), how, e.log.string()), 8000);
            log(std::format("{} ended unexpectedly ({}), its log: {}", e.name, how, e.log.string()));
        }
    }
}

std::string Server::apps_json() {
    std::lock_guard l(apps_m);
    std::string out = "[";
    for (const auto& a : app_runs) {
        auto q = [](std::string_view s) {
            std::string o = "\"";
            for (char c : s) {
                if (c == '"' || c == '\\') o += '\\';
                if (static_cast<unsigned char>(c) < 0x20) { o += std::format("\\u{:04x}", static_cast<unsigned char>(c)); continue; }
                o += c;
            }
            return o + "\"";
        };
        out += std::format("{}{{\"pid\":{},\"id\":{},\"name\":{},\"log\":{},\"running\":{},\"dropped\":{},\"code\":{}}}",
                           out.size() > 1 ? "," : "", a.pid, q(a.id), q(a.name), q(a.log.string()), a.ended ? "false" : "true", a.dropped,
                           a.code ? std::to_string(*a.code) : std::string("null"));
    }
    return out + "]";
}

}  // namespace xdesk::compositor
