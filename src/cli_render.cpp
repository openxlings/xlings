// The command line's renderers: data events to the terminal, questions through the Asker, the
// upgrade and update notices (split from cli.cpp by responsibility).
module xlings.cli;

import xlings.core.xim.lua_boundary;
import luban.subos.door.worker;
import xlings.core.xim.hook_context;
import std;
import ftxui;
import mcpplibs.mwrap.libc.macros;
import mcpplibs.cmdline;
import mcpplibs.capi.lua;
import mcpplibs.xpkg.executor;
import xlings.core.config;
import xlings.core.home;
import xlings.core.home_identity;
import xlings.core.abi;
import xlings.core.home.domain_producer;
import xlings.core.notice;
import xlings.core.update_notice;
import xlings.core.xself.upgrade;
import xlings.core.home_health;
import xlings.core.home_config;
import nlohmann.json;
import xlings.core.log;
import xlings.core.diag;
import xlings.core.diag.codes;
import xlings.ui.uimode;
import xlings.core.owner_commands;
import xlings.theme;
import xlings.runtime;
import xlings.ui;
import xlings.i18n;
import luban.platform;
import luban.subos.door;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import xlings.core.subos.ports;
import luban.journal;
import xlings.home.format;
import luban.subos.broker;
import luban.subos.policy;
import xlings.core.subos.sandbox;
import xlings.capabilities;
import xlings.agent.text_renderer;
import xlings.interface;
import xlings.core.subos;
import xlings.core.subos.root;
import luban.subos.roles;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import luban.subos.home_view;
import xlings.core.xself;
import xlings.core.xself.init;
import xlings.core.xim.commands;
import xlings.core.xim.bundle;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.commands;
import xlings.core.profile;
import xlings.core.utf8;
import xlings.cli.spec;
import luban.climodel.cmdline;
import mcpplibs.cmdline.agent_skills;
import xlings.skills;
import xlings.cli.completion;
import xlings.core.xim.index_cmd;
import xlings.core.xim.repo;
import xlings.ui.palette;
import xlings.ui.glyph;

using mcpplibs::mwrap::libc::macros::stdout;
using mcpplibs::mwrap::libc::macros::stderr;

namespace xlings::cli {

// ─── EventStream consumer: dispatch DataEvent to ui:: functions ───
// Kinds that reach the wire but deliberately have no terminal renderer.
//
// Two different reasons, both legitimate, and the difference has to be written
// down or the check below cannot tell either of them from "somebody forgot":
//
//   * capability-only -- emitted from `capabilities.cpp`, which the CLI does
//     not route through. They exist for `xlings interface` / MCP, where the
//     NDJSON writer serialises any kind generically.
//   * wire duplicate -- emitted on a CLI path, but the terminal output for
//     that path already comes from `log::` right next to the emit. The event
//     carries the same facts in structured form for programmatic consumers.
//     These are the ones that should eventually become `View::Document` and
//     lose their `log::` twin; until then they are duplicated on purpose, not
//     dropped.
//
// Anything NOT on this list and NOT rendered above is a screen the user never
// sees. `subos new --from` shipped in exactly that state.
// `subos upgrade`'s plan (root_cmd.cpp emits it; luban renders its own).
void render_upgrade_plan_(const nlohmann::json& j) {
    const auto name = j.value("name", "");
    log::println("{}: {} -> {}", name, j.value("from", ""), j.value("to", ""));
    for (const auto& r : j.value("upgrade", nlohmann::json::array()))
        log::println("  upgrade  {} {} -> {}", r.value("key", ""), r.value("from", "").empty() ? "?" : r.value("from", ""),
                     r.value("to", ""));
    for (const auto& a : j.value("add", nlohmann::json::array()))
        if (a.is_string()) log::println("  add      {}", a.get<std::string>());
    for (const auto& k : j.value("keep", nlohmann::json::array())) {
        if (k.value("dropped", false))
            log::println("  keep     {} (the edition no longer has it; `xlings remove` drops it)", k.value("key", ""));
        else
            log::println("  keep     {} {} (yours; the edition has {})", k.value("key", ""), k.value("from", ""),
                         k.value("edition", ""));
    }
    if (const auto p = j.find("policy"); p != j.end() && p->is_object()) {
        const auto from = p->value("from", ""), to = p->value("to", "");
        if (p->value("applied", false)) {
            log::println("  policy   {} -> {}", from.empty() ? "(none)" : from, to);
        } else {
            std::string what;
            for (const auto& l : p->value("loosened", nlohmann::json::array()))
                if (l.is_string()) what += (what.empty() ? "" : ", ") + l.get<std::string>();
            log::println("  policy   {} kept: {} allows more ({})", from, to, what);
            log::println("           to switch: xlings subos config {} --sandbox {}", name, to);
        }
    }
    if (j.value("up_to_date", false))
        log::println("{} is up to date (as this home's index has it; `xlings update` refreshes the index)", name);
}

bool kind_is_interface_only_(std::string_view kind) {
    static constexpr std::string_view kCapabilityOnly[] = {
        "system_info", "index_versions", "subos_shims", "repo_list", "env",
    };
    static constexpr std::string_view kWireDuplicate[] = {
        "remove_blocked", "update_plan", "update_summary",
        // What each request of an install resolved to (protocol 1.1); the
        // terminal already shows the plan, the progress and the summary.
        "install_targets",
        // `subos __boot` with no name prints the entries itself (for luban).
        "subos_boot",
        // What a search found, as data (design 2026-10-18 §5.3); the terminal
        // shows the list. What `subos new --dry-run` read, said as lines too.
        // Why an older version was taken, logged where it was chosen.
        "packages", "subos_plan", "passed_over",
        // A node not installed because a dependency failed: the terminal
        // says it once, at the end, for every node of that dependency.
        "install_skipped",
        // What the hooks said, and a newer xlings (protocol 1.20): the
        // terminal prints the notes after the summary, and the newer
        // release once a day at the end of the command.
        "install_notices", "update_available", "index_synced",
        // The nodes with no artifact for this machine: the terminal says it
        // per request, and -v each chain (protocol 1.20).
        "install_unsupported",
        // A read's record (protocol 1.21): the panel or list emitted beside it is its rendering.
        "installed_packages", "package_info", "installed_versions", "resolutions", "home_config",
        "profile_generations",
        // What a write did to its scope (protocol 1.21): the terminal says the steps and the
        // summary; what is not in effect is said as its error.
        "scope_change",
        // What a command wrote into the declaration and the lock (protocol 1.21): the terminal says it in its
        // own lines; an agent's text and the interface carry the record.
        "declaration",
    };
    return std::ranges::contains(kCapabilityOnly, kind)
        || std::ranges::contains(kWireDuplicate, kind);
}

// THE RENDERER OWNS ITS FRAMES (protocol 1.3).
//
// A `download_progress` event is data: the files, their bytes, the elapsed
// time and the stream it belongs to. How it is drawn is decided here and kept
// here, per stream: how many lines the last frame took (so the next one is
// drawn over it), when it was drawn (so a terminal gets at most one frame per
// `kDownloadFrameInterval`), and which items have been announced (so a
// destination that cannot be rewritten gets one line per item start and one
// per item finish). Protocol 1.2 put the line count on the wire; the index
// download never filled it in, and every one of its events became a new frame.
// A 1.2 producer's `prevLines` is ignored; its events share one stream.
constexpr auto kDownloadFrameInterval = std::chrono::milliseconds(100);

struct DownloadStreamView_ {
    int lines = 0;
    bool drawn = false;
    bool cursorHidden = false;
    std::chrono::steady_clock::time_point lastDraw{};
    std::set<std::string> started;
    std::set<std::string> finished;
};

std::map<std::string, DownloadStreamView_>& download_streams_() {
    static std::map<std::string, DownloadStreamView_> streams;
    return streams;
}

void render_download_event_(const nlohmann::json& json) {
    auto nameWidth = json.value("nameWidth", std::size_t{20});
    auto elapsedSec = json.value("elapsedSec", 0.0);
    auto sizesReady = json.value("sizesReady", false);
    std::vector<ui::DownloadProgressEntry> entries;
    if (json.contains("files") && json["files"].is_array()) {
        for (auto& f : json["files"]) {
            entries.push_back({
                f.value("name", std::string{}),
                f.value("totalBytes", 0.0),
                f.value("downloadedBytes", 0.0),
                f.value("started", false),
                f.value("finished", false),
                f.value("success", false)
            });
        }
    }
    const auto streamId = json.value("stream", std::string{});
    auto& streams = download_streams_();
    auto& view = streams[streamId];
    const bool final = !entries.empty()
        && std::ranges::all_of(entries, [](auto const& f) { return f.finished; });

    // Who may redraw: the frontend's one answer (terminal, not `--agent`, not
    // `--ui-mode cli`). This used to ask palette::cursor_rewrite_allowed(),
    // which never looked at the UI mode, so `--ui-mode cli` -- documented as
    // plain text -- still drew bars on a terminal.
    //
    // And never for an index artifact (`index:<name>`): a few kilobytes, one
    // per sub-index, each announced again by "[index] updated from artifact"
    // right after. A frame for each was noise between two lines that say the
    // same thing; the start and finish lines below still show what a slow
    // mirror is waiting on.
    const bool frames = ui::current_capabilities().cursorRewrite
        && !streamId.starts_with("index:");

    if (frames) {
        const auto now = std::chrono::steady_clock::now();
        if (view.drawn && !final && now - view.lastDraw < kDownloadFrameInterval) return;
        if (!view.cursorHidden) {
            // A cancelled batch may never send an all-finished event, so the
            // cursor is also restored at exit, once per process.
            static const bool restoreAtExit = [] {
                std::atexit([] { std::fputs("\033[?25h", stdout()); std::fflush(stdout()); });
                return true;
            }();
            (void)restoreAtExit;
            std::fputs("\033[?25l", stdout());
            view.cursorHidden = true;
        }
        view.lines = ui::render_download_progress(entries, nameWidth, elapsedSec,
                                                  sizesReady, view.drawn ? view.lines : 0);
        view.drawn = true;
        view.lastDraw = now;
        if (final) {
            // One blank line under the last frame: whatever follows -- a hook's
            // log, a configure warning -- starts a paragraph of its own instead
            // of reading as another row of the progress block.
            std::fputs("\033[?25h\n", stdout());
            std::fflush(stdout());
            streams.erase(streamId);
        }
        return;
    }

    for (auto const& f : entries) {
        if ((f.started || f.finished) && !view.started.contains(f.name)) {
            view.started.insert(f.name);
            ui::print_download_milestone(f, /*finished=*/false, elapsedSec);
        }
        if (f.finished && !view.finished.contains(f.name)) {
            view.finished.insert(f.name);
            ui::print_download_milestone(f, /*finished=*/true, elapsedSec);
        }
    }
    if (final) streams.erase(streamId);
}

void dispatch_data_event(const DataEvent& e) {
    auto json = nlohmann::json::parse(e.json, nullptr, false);
    if (json.is_discarded()) {
        log::warn("invalid JSON in DataEvent kind={}", e.kind);
        return;
    }

    if (e.kind == "info_panel") {
        std::string title = json.value("title", "");
        std::vector<ui::InfoField> fields;
        if (json.contains("fields") && json["fields"].is_array()) {
            for (auto& f : json["fields"]) {
                fields.push_back({
                    f.value("label", ""),
                    f.value("value", ""),
                    f.value("highlight", false),
                    f.value("alert", false)
                });
            }
        }
        std::vector<ui::InfoField> extra;
        if (json.contains("extra_fields") && json["extra_fields"].is_array()) {
            for (auto& f : json["extra_fields"]) {
                extra.push_back({
                    f.value("label", ""),
                    f.value("value", ""),
                    f.value("highlight", false),
                    f.value("alert", false)
                });
            }
        }
        ui::print_info_panel(title, fields, extra);
    }
    else if (e.kind == "help") {
        std::string name = json.value("name", "");
        std::string desc = json.value("description", "");
        std::vector<ui::HelpArg> args;
        if (json.contains("args") && json["args"].is_array()) {
            for (auto& a : json["args"]) {
                args.push_back({
                    a.value("name", ""),
                    a.value("desc", ""),
                    a.value("required", false)
                });
            }
        }
        std::vector<ui::HelpOpt> opts;
        if (json.contains("opts") && json["opts"].is_array()) {
            for (auto& o : json["opts"]) {
                opts.push_back({
                    o.value("name", ""),
                    o.value("desc", "")
                });
            }
        }
        ui::print_subcommand_help(name, desc, args, opts);
    }
    else if (e.kind == "tip") {
        ui::print_tip(json.value("message", ""));
    }
    else if (e.kind == "styled_list") {
        std::string title = json.value("title", "");
        bool numbered = json.value("numbered", false);
        std::vector<ui::ListRow> items;
        if (json.contains("items") && json["items"].is_array()) {
            for (auto& item : json["items"]) {
                if (item.is_array() && item.size() >= 2) {
                    items.push_back({
                        item[0].get<std::string>(),
                        item[1].get<std::string>(),
                        item.size() >= 3 ? item[2].get<std::string>()
                                         : std::string{},
                    });
                } else if (item.is_string()) {
                    items.push_back({item.get<std::string>(), "", ""});
                }
            }
        }
        ui::print_styled_list(title, items, numbered);
    }
    else if (e.kind == "install_plan") {
        std::vector<std::pair<std::string, std::string>> packages;
        if (json.contains("packages") && json["packages"].is_array()) {
            for (auto& p : json["packages"]) {
                if (p.is_array() && p.size() >= 2) {
                    packages.emplace_back(p[0].get<std::string>(), p[1].get<std::string>());
                }
            }
        }
        ui::print_install_plan(packages);
    }
    else if (e.kind == "install_summary") {
        ui::print_install_summary(json.value("success", 0), json.value("failed", 0), json.value("refused", 0),
                                  json.value("scope_phrase", std::string()), json.value("declaration_follows", false));
    }
    else if (e.kind == "remove_plan") {
        ui::print_remove_plan(
            json.value("subos", ""),
            json.value("name", ""),
            json.value("version", ""));
    }
    else if (e.kind == "remove_summary") {
        // Tolerate the legacy "target" key (older interface clients) by
        // falling back when name/version were not provided.
        auto name = json.value("name", json.value("target", ""));
        std::vector<std::string> pinnedBy;
        if (json.contains("pinned_by") && json["pinned_by"].is_array()) {
            for (auto& n : json["pinned_by"]) {
                if (n.is_string()) pinnedBy.push_back(n.get<std::string>());
            }
        }
        ui::print_remove_summary(
            json.value("subos", ""),
            name,
            json.value("version", ""),
            json.value("detached", false),
            pinnedBy);
    }
    else if (e.kind == "subos_candidates") {
        std::vector<std::tuple<std::string, std::string, int, int, bool>> entries;
        if (json.contains("candidates") && json["candidates"].is_array()) {
            for (auto& candidate : json["candidates"]) {
                entries.emplace_back(
                    candidate.value("name", ""),
                    candidate.value("dir", ""),
                    candidate.value("commands", candidate.value("pkgCount", 0)),
                    candidate.value("packages", -1),
                    candidate.value("active", false));
            }
        }
        if (json.value("auto_selected", false)) {
            ui::print_subos_resolved(
                json.value("query", ""), json.value("selected", ""));
        } else {
            ui::print_subos_list(entries);
            auto hint = json.value("hint", "");
            if (!hint.empty()) ui::print_tip(hint);
        }
    }
    else if (e.kind == "subos_list") {
        std::vector<std::tuple<std::string, std::string, int, int, bool>> entries;
        const bool all = json.value("all", false);
        int systems = 0;
        if (json.contains("entries") && json["entries"].is_array()) {
            for (auto& e : json["entries"]) {
                // Another Luban system is luban's (part 3 §3.2): counted, not listed.
                if (!all && e.value("kind", "view") == "rootfs" && !e.value("active", false)
                    && !e.value("host", false)) {
                    ++systems;
                    continue;
                }
                // A root says so, and what it is to this machine (part 2 §3.4).
                std::string name = e.value("name", "");
                if (e.value("kind", "view") == "rootfs") {
                    name += e.value("host", false) ? " (root, /)" : " (root)";
                    if (e.value("boot_entry", false)) name += " [boot]";
                }
                entries.emplace_back(
                    name,
                    e.value("dir", ""),
                    e.value("commands", e.value("pkgCount", 0)),
                    e.value("packages", -1),
                    e.value("active", false)
                );
            }
        }
        ui::print_subos_list(entries);
        // A project's own SubOSes: `xlings.toml`, and `xlings.<name>.toml` beside it (D123).
        if (const auto project = json.find("project"); project != json.end() && !(*project)["variants"].empty()) {
            std::string names;
            for (const auto& v : (*project)["variants"])
                names += std::format("{}{}{}", names.empty() ? "" : ", ", v.value("name", ""), v.value("active", false) ? " (this one)" : "");
            ui::print_tip(std::format("this project's SubOSes: {} and {} (xlings subos use <name>)",
                                      project->value("default_active", false) ? "the default (this one)" : "the default", names));
        }
        if (systems > 0)
            ui::print_tip(std::format("{} Luban system{}: luban ls (or xlings subos list --all)",
                                      systems, systems == 1 ? "" : "s"));
    }
    else if (e.kind == "subos_created") {
        ui::print_subos_created(
            json.value("name", ""), json.value("dir", ""),
            json.value("adopted", false));
    }
    else if (e.kind == "subos_forked") {
        ui::print_subos_forked(json.value("name", ""), json.value("from", ""),
                               json.value("dir", json.value("base", "")));
    }
    else if (e.kind == "subos_switched") {
        ui::print_subos_switched(
            json.value("name", ""), json.value("dir", ""));
    }
    else if (e.kind == "subos_entering") {
        // A frontend that greets for itself (luban: its welcome) asks for no
        // line of ours with XLINGS_ENTER_QUIET=1.
        const char* quiet = std::getenv("XLINGS_ENTER_QUIET");
        if (!(quiet && std::string_view(quiet) == "1"))
            ui::print_subos_entering(json.value("name", ""), json.value("edition", ""),
                                     owner::command("status", json.value("name", "")));
    }
    else if (e.kind == "subos_already_in") {
        ui::print_subos_already_in(json.value("name", ""));
    }
    else if (e.kind == "subos_nesting") {
        ui::print_subos_nesting(
            json.value("from", ""), json.value("to", ""));
    }
    else if (e.kind == "subos_removed") {
        ui::print_subos_removed(json.value("name", ""));
    }
    else if (e.kind == "subos_upgrade_plan") {
        render_upgrade_plan_(json);
    }
    else if (e.kind == "search_results") {
        std::vector<std::pair<std::string, std::string>> results;
        if (json.contains("results") && json["results"].is_array()) {
            for (auto& r : json["results"]) {
                if (r.is_array() && r.size() >= 2) {
                    results.emplace_back(r[0].get<std::string>(), r[1].get<std::string>());
                }
            }
        }
        ui::print_search_results(results);
    }
    else if (e.kind == "table") {
        std::vector<std::string> headers;
        if (json.contains("headers") && json["headers"].is_array()) {
            for (auto& h : json["headers"]) {
                headers.push_back(h.get<std::string>());
            }
        }
        std::vector<std::vector<std::string>> rows;
        if (json.contains("rows") && json["rows"].is_array()) {
            for (auto& r : json["rows"]) {
                std::vector<std::string> row;
                if (r.is_array()) {
                    for (auto& c : r) row.push_back(c.get<std::string>());
                }
                rows.push_back(std::move(row));
            }
        }
        ui::print_table(headers, rows);
    }
    else if (e.kind == "download_progress") {
        // Skip CLI rendering in TUI mode (agent TUI handles progress separately)
        if (luban::platform::is_tui_mode()) return;
        render_download_event_(json);
    }
    else if (!kind_is_interface_only_(e.kind)) {
        // A screen with no renderer is a screen the user never sees, and at
        // `debug` nobody finds out. `subos new --from` shipped in exactly this
        // state: one emit, zero consumers, no other output on the success
        // path -- it simply printed nothing and exited 0.
        //
        // Warn rather than error: an unrendered event is a gap in this
        // frontend, not a failed command, and failing the command would be a
        // worse bug than the one being reported.
        log::warn("no renderer for '{}' -- this screen was dropped; "
                  "please report it", e.kind);
    }
}

// ─── EventStream consumer: handle PromptEvent via ui:: interactive functions ───
// Told once, ever.
//
// Interactive prompts are ON by default for terminals, so the first one a user
// meets is unannounced -- they typed `xlings use gcc` and got a widget. One
// line the first time says what the keys are and how to turn it off for good;
// after that it would be nagging.
//
// Persisted in the home config rather than a process-local flag: the
// equivalent helper in `xself::repair` is a `static bool`, which means "once
// per run" and would print this on every single invocation.
void show_interactive_hint_once_() {
    constexpr std::string_view kId = "tui.interactive.first-run";
    if (Config::hint_seen(kId)) return;
    Config::mark_hint_seen(kId);
    diag::emit({
        .level   = diag::Level::Note,
        .code    = "ui.interactive_first_run",
        .summary = "xlings can ask instead of printing a list",
        .facts   = { { "keys", "up/down to move, enter to pick, esc to skip" } },
        .actions = { { "turn it off", "xlings config --interactive false" } },
    });
}

// ─── Upgrade notice: told once per version, not once per command ───
//
// Four call sites used to print "run xlings self doctor --fix" on every
// command whenever the home's recorded version differed from the running
// one -- because none of them had cross-process memory. `notice::notice_once`
// is the memory; this is the one caller that fires on an ordinary command
// rather than from inside `self doctor`/`self update` (which report the same
// fact as part of their own output, not as an interruption).
//
// TTY-gated for the same reason as `show_interactive_hint_once_`: a script
// piping `xlings list` output must see only what it asked for. Excluded on
// `self`/`interface`: `self doctor`/`self update` already say this as part of
// their job, and `interface` is a machine's NDJSON stream.
// At the end of a command whose index sync read the pointer (design 2026-12-17 D151, D152): an
// advisory for this client once a day, whatever the setting; a newer xlings every time `update` is
// run, and otherwise at most once in seven days unless the home turned it off (`xlings config
// --update-notice false`). Remembered in state/notices.json, never in the home config.
void show_update_notice_once_(bool agent, bool asked) {
    if (agent || !palette::stdout_is_terminal()) return;
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    const auto day = std::format("{:%F}", today);
    for (const auto& a : update_notice::advisories()) {
        if (Config::advisory_said(a.id) == day) continue;
        log::println("{}", glyph::mark(glyph::warn, std::format("xlings {}: {}{} · xlings self update", Info::VERSION, a.summary,
                                                               a.fixed_in.empty() ? std::string{} : " · fixed in " + a.fixed_in)));
        Config::mark_advisory_said(a.id, day);
    }
    const auto newer = update_notice::pending();
    if (!newer) return;
    if (!asked) {
        if (!Config::update_notice()) return;
        // `<day>`, or an older client's `<version>@<day>`.
        auto said = Config::update_notice_said();
        if (const auto at = said.find('@'); at != std::string::npos) said = said.substr(at + 1);
        int y = 0;
        unsigned m = 0, d = 0;
        if (said.size() == 10 && said[4] == '-' && said[7] == '-') {
            std::from_chars(said.data(), said.data() + 4, y);
            std::from_chars(said.data() + 5, said.data() + 7, m);
            std::from_chars(said.data() + 8, said.data() + 10, d);
        }
        if (const std::chrono::year_month_day last{std::chrono::year(y), std::chrono::month(m), std::chrono::day(d)};
            last.ok() && today - std::chrono::sys_days(last) < std::chrono::days(7))
            return;
        Config::mark_update_notice_said(day);
        log::println("");
    }
    log::println("{}", glyph::mark(glyph::arrow, std::format("xlings {} is available (this is {}) · xlings self update",
                                                            *newer, Info::VERSION)));
}

void show_upgrade_notice_once_() {
    // The upgrade itself (xself::upgrade): its steps run here, by the first
    // command of a new version, and are recorded. Silent when they all did
    // what they had to -- that is what an upgrade nobody notices looks like.
    // What they could not do is said now, once, each with its command.
    const auto outcome = xself::upgrade::on_first_command();
    if (!outcome) return;
    if (outcome->downgrade) {
        notice::notice_once("client.downgraded", Info::VERSION, {
            .code    = "self.downgraded",
            .summary = std::format("this home was last upgraded by xlings {}; this is {}, which "
                                   "leaves what it does not know as it is", outcome->from, outcome->to),
            .actions = { outcome->canGoBack
                             ? diag::Action{ "back to it", std::format("xlings use xlings {}", outcome->from) }
                             : diag::Action{ "the newest", "xlings self update" } },
        });
        return;
    }
    if (outcome->pending.empty()) return;
    // Said in three lines: how many root causes, the one command that repairs
    // them (`--fix` runs the right step for each), where the details are.
    // Every item, with its own command, is in logs/upgrade.ndjson and in
    // `self doctor`; `-v` prints the first of them here too.
    const auto problems = outcome->problems();
    diag::Diagnostic d {
        .level   = diag::Level::Warn,
        .code    = "self.upgrade_pending",
        .summary = outcome->firstRecord
            ? std::format("xlings {}: this home has {} problem(s) it could not fix by itself "
                          "(already there before this version)", outcome->to, problems)
            : std::format("xlings {} (from {}): {} problem(s) in this home it could not fix by itself",
                          outcome->to, outcome->from, problems),
    };
    if (log::get_level() == log::Level::Debug) {
        std::set<std::string> shown;
        for (const auto& p : outcome->pending) {
            const auto& key = p.group.empty() ? p.what : p.group;
            if (!shown.insert(key).second) continue;
            if (shown.size() > 10) break;
            d.facts.push_back({ "needs", p.what.size() > 160 ? p.what.substr(0, 157) + "..." : p.what });
        }
    }
    d.actions.push_back({ "fix", "xlings self doctor --fix" });
    d.facts.push_back({ "log", Config::display_path(Config::paths().homeDir / "logs" / "upgrade.ndjson") });
    d.actions.push_back({ "details", "xlings self doctor" });
    if (outcome->canGoBack && !outcome->firstRecord)
        d.actions.push_back({ "or go back", std::format("xlings use xlings {}", outcome->from) });
    diag::emit(d);
}

void handle_prompt(EventStream& stream, const PromptEvent& p) {
    // Binary yes/no → confirm dialog
    if (p.options.size() == 2 && p.options[0] == "y" && p.options[1] == "n") {
        bool defaultYes = (p.defaultValue == "y");
        auto result = ui::confirm(p.question, defaultYes);
        // No answer -> respond with "", which EventStream reports as
        // `Cancelled`. Every confirmation's caller already handles that by
        // doing nothing and saying so.
        stream.respond(p.id, !result ? "" : (*result ? "y" : "n"));
        return;
    }

    // Multiple options → inline picker
    if (!p.options.empty()) {
        std::vector<std::pair<std::string, std::string>> items;
        int preselect = 0;
        for (auto& opt : p.options) {
            // Mark the current one. Without it the list is a set of equally
            // plausible strings and the user has to remember which they are
            // already on -- which is the question that sent them here.
            if (opt == p.defaultValue) preselect = static_cast<int>(items.size());
            items.emplace_back(opt, opt == p.defaultValue ? "(current)" : "");
        }
        show_interactive_hint_once_();
        // The question, not a fixed "Select a package:" -- the caller knows
        // what it is asking and the widget should not overwrite it.
        auto idx = ui::select_option(p.question, items, "", preselect);
        stream.respond(p.id, idx ? p.options[static_cast<std::size_t>(*idx)]
                                 : std::string{});
        return;
    }

    // Free input — use default
    stream.respond(p.id, p.defaultValue);
}

}  // namespace xlings::cli
