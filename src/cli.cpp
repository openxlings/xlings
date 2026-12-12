module xlings.cli;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import ftxui;
import mcpplibs.mwrap.libc.macros;
import mcpplibs.cmdline;
import mcpplibs.capi.lua;
import mcpplibs.xpkg.executor;
import xlings.core.config;
import xlings.core.home;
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
import xlings.core.uimode;
import xlings.theme;
import xlings.runtime;
import xlings.ui;
import xlings.i18n;
import xlings.platform;
import xlings.subos.door;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import xlings.core.subos.ports;
import luban.journal;
import xlings.home.format;
import xlings.subos.broker;
import xlings.subos.policy;
import xlings.core.subos.sandbox;
import xlings.capabilities;
import xlings.agent.text_renderer;
import xlings.interface;
import xlings.core.subos;
import xlings.core.subos.root;
import xlings.subos.roles;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import xlings.subos.home_view;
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
import xlings.core.palette;

using mcpplibs::mwrap::libc::macros::stdout;
using mcpplibs::mwrap::libc::macros::stderr;

namespace xlings::cli {

// ─── Tab completion: live values for the spec-driven engine ───
//
// The engine in xlings.cli.completion resolves the command, the option or the
// positional argument under the cursor; this turns that context into the
// values only the running home can answer (installed tools, subos names and
// the short enum option values). Deliberately local-only: a Tab press must
// not sync an index or build a package catalog, so remote package names are
// not offered here.
std::vector<completion::Candidate> completion_live_values_(
        const completion::Request& request) {
    using completion::Candidate;
    std::vector<Candidate> out;

    const auto add = [&out](std::string value, std::string description = {}) {
        if (value.empty()) return;
        const bool seen = std::ranges::any_of(out, [&](const Candidate& c) {
            return c.value == value;
        });
        if (!seen) out.push_back({std::move(value), std::move(description)});
    };

    // Option values first: the request names the option whose value is wanted.
    if (!request.option.empty()) {
        const std::string& option = request.option;
        if (option == "--lang") {
            for (auto value : {"auto", "en", "zh"}) add(value);
        } else if (option == "--mirror") {
            for (auto value : {"GLOBAL", "CN"}) add(value);
        } else if (option == "--ui-mode") {
            for (auto value : {"auto", "cli", "tui"}) add(value);
        } else if (option == "--interactive" || option == "--update-notice") {
            for (auto value : {"true", "false"}) add(value);
        } else if (option == "--storage") {
            for (auto value : {"shared", "tmpfs", "image"}) add(value);
        } else if (option == "--sandbox") {
            // `subos config` takes a preset; everywhere else the word after
            // `--sandbox` is a backend (a preset there is `--sandbox=<preset>`).
            if (request.command == "subos config") {
                for (auto value : {"dev", "private", "locked"}) add(value);
            } else {
                for (auto value : {"bwrap", "proot", "landlock"}) add(value);
            }
        } else if (option == "--net") {
            for (auto value : {"host", "nat", "none", "proxy"}) add(value);
        } else if (option == "--fetch") {
            for (auto value : {"auto", "ask", "deny"}) add(value);
        } else if (option == "--index-update") {
            for (auto value : {"auto", "ask", "deny"}) add(value);
        } else if (option == "--observe") {
            for (auto value : {"off", "basic", "standard", "full"}) add(value);
        } else if (option == "--allow" || option == "--disallow") {
            for (auto value : subos::policy::kGrants) add(std::string(value));
        } else if (option == "--shell") {
            // Kept in step with what xvm::parse_shell accepts; aliases are
            // cheap to offer and the parser is the authority.
            for (auto value : {"sh", "bash", "zsh", "fish", "pwsh",
                               "powershell", "ps1", "ps", "nu"}) {
                add(value);
            }
        } else if (option == "--theme") {
            add("default", "built in");
            const auto dir = Config::paths().homeDir / "config" / "themes";
            std::error_code ec;
            if (std::filesystem::is_directory(dir, ec)) {
                for (const auto& entry : platform::dir_entries(dir)) {
                    if (entry.path().extension() == ".json") {
                        add(entry.path().stem().string(), "theme");
                    }
                }
            }
        }
        return out;
    }

    // Installed tool / package names, from the version DB and the effective
    // workspace. Both are already resident in the Config singleton.
    const auto add_installed = [&] {
        for (const auto& entry : Config::versions()) add(entry.first);
        for (const auto& entry : Config::effective_workspace()) add(entry.first);
    };

    const std::string& command = request.command;
    const std::string& argument = request.argument;
    if (argument == "package" || argument == "packages" || argument == "target") {
        add_installed();
    } else if (argument == "filter" && command == "list") {
        add_installed();
    } else if (command.starts_with("subos ") && argument == "name"
               && command != "subos new") {
        // `new` names a subos that does not exist yet; every other `subos`
        // verb takes one that does.
        for (const auto& name : Config::list_subos_names()) add(name);
        add("current", "global current symlink");
    }

    return out;
}

// `xlings __complete <words...>` — the hidden entry point the shell profiles
// in profile_resources.cppm call on Tab. Prints one candidate per line as
// `value<TAB>description`, a shape bash, fish and PowerShell can all read.
// `first` is the argv index of `__complete`; words are everything after it.
int run_completion_(int argc, char* argv[], int first) {
    std::vector<std::string> words;
    for (int i = first + 1; i < argc; ++i) words.emplace_back(argv[i]);
    // fish passes `(commandline -opc)` verbatim, so the program name is the
    // first word. bash/zsh strip it themselves; dropping it here when present
    // makes all three callers agree.
    if (!words.empty()
        && (words.front() == "xlings" || words.front() == "xlings.exe")) {
        words.erase(words.begin());
    }

    for (const auto& candidate :
         completion::complete(words, completion_live_values_)) {
        if (candidate.description.empty()) {
            std::println("{}", candidate.value);
        } else {
            std::println("{}\t{}", candidate.value, candidate.description);
        }
    }
    return 0;
}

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
        "install_notices", "update_available",
        // The nodes with no artifact for this machine: the terminal says it
        // per request, and -v each chain (protocol 1.20).
        "install_unsupported",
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
        ui::print_install_summary(json.value("success", 0), json.value("failed", 0), json.value("refused", 0));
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
            ui::print_subos_entering(json.value("name", ""), json.value("edition", ""));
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
        if (platform::is_tui_mode()) return;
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
// Once a day per newer version, at the end of a command whose index sync saw
// it, unless the home turned it off (`xlings config --update-notice false`).
void show_update_notice_once_(bool agent) {
    const auto newer = update_notice::pending();
    if (!newer || agent || !Config::update_notice() || !palette::stdout_is_terminal()) return;
    const auto key = std::format("{}@{:%F}", *newer,
                                 std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()));
    if (Config::update_notice_said() == key) return;
    log::println("xlings {} is available (this is {}): xlings self update", *newer, Info::VERSION);
    Config::mark_update_notice_said(key);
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

// Parse legacy config.xlings (Lua format) and extract workspace from the xim table.
// Returns empty workspace if file doesn't exist or has no xim/xlings_deps.
xvm::Workspace parse_legacy_config_(const std::filesystem::path& configFile) {
    namespace fs = std::filesystem;
    xvm::Workspace workspace;

    if (!fs::exists(configFile)) return workspace;

    auto* L = lua::L_newstate();
    if (!L) return workspace;
    lua::L_openlibs(L);

    // Provide a no-op is_host() so Lua files with conditionals don't error
    lua::L_dostring(L, "function is_host() return false end");

    if (lua::L_dofile(L, configFile.string().c_str()) != lua::OK) {
        log::warn("failed to parse legacy config: {}", lua::tostring(L, -1));
        lua::close(L);
        return workspace;
    }

    // Read xim table: { pkg_name = "version", ... }
    lua::getglobal(L, "xim");
    if (lua::type(L, -1) == lua::TTABLE) {
        lua::pushnil(L);
        while (lua::next(L, -2)) {
            if (lua::type(L, -2) == lua::TSTRING) {
                std::string key = lua::tostring(L, -2);
                // Skip non-package entries
                if (key != "xppcmds") {
                    std::string version;
                    if (lua::type(L, -1) == lua::TSTRING) {
                        version = lua::tostring(L, -1);
                    }
                    workspace[key] = version;
                }
            }
            lua::pop(L, 1); // pop value, keep key for next iteration
        }
    }
    lua::pop(L, 1); // pop xim

    // Fallback: older format uses xlings_deps = "cpp, vscode, mdbook"
    if (workspace.empty()) {
        lua::getglobal(L, "xlings_deps");
        if (lua::type(L, -1) == lua::TSTRING) {
            std::string deps = lua::tostring(L, -1);
            std::istringstream ss(deps);
            std::string token;
            while (std::getline(ss, token, ',')) {
                auto start = token.find_first_not_of(" \t");
                auto end = token.find_last_not_of(" \t");
                if (start != std::string::npos) {
                    workspace[token.substr(start, end - start + 1)] = "";
                }
            }
        }
        lua::pop(L, 1);
    }

    lua::close(L);
    return workspace;
}

// Generate .xlings.json from a workspace map
void generate_xlings_json_(const std::filesystem::path& dir, const xvm::Workspace& workspace) {
    nlohmann::json ws;
    for (auto& [name, version] : workspace) {
        ws[name] = version;
    }
    nlohmann::json root;
    root["workspace"] = ws;
    auto outPath = dir / ".xlings.json";
    platform::write_string_to_file(outPath.string(), root.dump(2));
}

// Normalize a target-spec from positional args for the single-target
// commands (remove/update/info — `use` has its own list-versions
// semantic and parses inline).
//
// Accepted forms (equivalent):
//   1 positional, contains '@'   →  passed as-is  (e.g. "node@22.17.1")
//   1 positional, no '@'         →  passed as-is  (bare name; the cmd
//                                    decides what to do — typically
//                                    "use the active version")
//   2 positionals                →  folded into "<arg0>@<arg1>"
//
// Rejected:
//   3+ positionals
//   2 positionals where arg0 already contains '@' (ambiguous)
//
// Returns false (with a logged error) on bad input. Caller should
// `return 1` on false.
bool parse_target_spec_(const mcpplibs::cmdline::ParsedArgs& args,
                        std::string& out) {
    auto n = args.positional_count();
    if (n == 0) {
        log::error("missing target argument");
        return false;
    }
    if (n > 2) {
        log::error("too many positional arguments (expected 1 or 2, got {})", n);
        log::error("  hint: use `<name>@<version>` or `<name> <version>`");
        return false;
    }
    auto first = std::string(args.positional(0));
    if (n == 1) {
        out = std::move(first);
        return true;
    }
    // n == 2: "<name> <version>" form. The first arg must be a bare
    // name — if it already includes '@', the user gave us two version
    // hints and we can't reconcile.
    if (first.find('@') != std::string::npos) {
        auto bare = first.substr(0, first.find('@'));
        log::error("ambiguous target: '{}' already includes @<version>, "
                   "but a separate version '{}' was also given",
                   first, std::string(args.positional(1)));
        log::error("  hint: pick one of `{}` or `{} {}`",
                   first, bare, std::string(args.positional(1)));
        return false;
    }
    out = first + "@" + std::string(args.positional(1));
    return true;
}

// Install packages from project .xlings.json workspace
// `install --system` (deployment M, SubOS design part 2 §10): the system
// layer is a home of its own -- root's, /xlings unless XLINGS_SYSTEM_LAYER
// names another -- and the install runs in it. Every user's profile puts its
// programs after their home's own, so a user's version wins and the system's
// is used without a copy; nobody but root can write it.
// A command for a Luban system in a prefix domain runs where it lives (part 3
// §3.4): in its domain's namespace, where /xlings is the home. nullopt: the
// subos is not in one, and the command goes on here.
std::optional<int> run_in_domain_(const std::string& name, const std::vector<std::string>& arguments) {
    auto scope = xlings::home::domain_producer::read_scope(Config::paths().homeDir, name);
    if (!scope) { log::error("{}", scope.error()); return 1; }
    if (!*scope) return std::nullopt;
    auto rc = xlings::home::domain_producer::run((**scope).domain, arguments, std::nullopt, true);
    if (!rc) { log::error("{}", rc.error()); return 1; }
    return *rc;
}

int install_into_system_layer_(const std::vector<std::string>& targets, bool yes, bool reconfig,
                               const std::string& from) {
    namespace fs = std::filesystem;
    const char* named = std::getenv("XLINGS_SYSTEM_LAYER");
    const auto layer = fs::path(named && *named ? named : "/xlings");
    if (targets.empty()) {
        log::error("install --system needs the packages to install");
        return 2;
    }
    if (!subos::door::is_admin()) {
        log::error("the system layer {} is root's: sudo xlings install --system ...", layer.string());
        return 13;
    }
    std::error_code ec;
    fs::create_directories(layer / "bin", ec);
    if (ec) {
        log::error("cannot initialize the system layer {}: {}", layer.string(), ec.message());
        return 1;
    }
    if (!fs::exists(layer / ".xlings-home", ec)) {
        std::ofstream(layer / ".xlings-home") << "{\n  \"layout\": 2,\n  \"mode\": \"multi\"\n}\n";
    }
    // Its entry: this binary when it is a system package's (the package
    // manager updates it), a copy of it otherwise.
    const auto exe = platform::get_executable_path();
    const auto entry = layer / "bin" / "xlings";
    if (!fs::exists(entry, ec)) {
        if (home::describe_entry(exe, layer).system) fs::create_symlink(exe, entry, ec);
        else fs::copy_file(exe, entry, ec);
        if (ec) {
            log::error("cannot place {}: {}", entry.string(), ec.message());
            return 1;
        }
    }
    platform::set_env_variable("XLINGS_HOME", layer.string());
    platform::unset_env_variable("XLINGS_ACTIVE_SUBOS");
    if (int rc = platform::run_argv_with_timeout(std::vector<std::string>{entry.string(), "self", "init"},
                                                 std::chrono::hours(1));
        rc != 0)
        return rc;
    std::vector<std::string> argv{entry.string(), std::string("install")};
    if (yes) argv.push_back("-y");
    if (reconfig) argv.push_back("--reconfig");
    if (!from.empty()) argv.insert(argv.end(), {"--from", from});
    argv.insert(argv.end(), targets.begin(), targets.end());
    const int rc = platform::run_argv_with_timeout(argv, std::chrono::hours(6));
    if (rc == 0)
        log::info("in the system layer {}: every user's shell finds it after their own "
                  "(their profile, from the next shell on)", layer.string());
    return rc;
}

int install_from_project_config_(EventStream& stream, bool reconfig) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto cwd = fs::current_path(ec);
    if (ec) return 1;
    auto homeDir = Config::paths().homeDir;

    // Walk up from cwd looking for the project's declaration (xlings.toml, or .xlings.json)
    fs::path cur = cwd;
    while (!cur.empty()) {
        auto curNorm = fs::weakly_canonical(cur, ec);
        auto homeNorm = fs::weakly_canonical(homeDir, ec);
        // The home and its environments are not projects (an environment's xlings.toml is its own).
        if (curNorm == homeNorm || view::is_home_environment(cur)) {
            auto parent = cur.parent_path();
            if (parent == cur) break;
            cur = parent;
            continue;
        }

        // The declaration a person writes (design 2026-12-11 §5.3): xlings.toml first; a
        // .xlings.json beside it is not read as one (XT-25).
        if (const auto toml = view::ProjectPlace{cur}.declaration(); fs::is_regular_file(toml, ec)) {
            auto declared = view::read(toml);
            if (!declared) {
                log::error("{}", declared.error());
                return 1;
            }
            auto workspace = xvm::workspace_from_json(declared->settings.value("workspace", nlohmann::json::object()));
            auto targets = Config::workspace_install_targets(workspace);
            if (targets.empty()) {
                log::println("{} declares no tools ([workspace] is empty)", toml.string());
                return 0;
            }
            return xim::cmd_install(targets, true, false, stream,
                                    /*forceGlobal=*/false,
                                    /*cancel=*/nullptr,
                                    /*dryRun=*/false,
                                    /*useAfterInstall=*/true,
                                    /*allInStore=*/nullptr,
                                    reconfig);
        }

        // Then a person's .xlings.json (XT-26)
        auto cfg = cur / ".xlings.json";
        if (fs::exists(cfg, ec) && fs::is_regular_file(cfg, ec)) {
            try {
                auto content = platform::read_file_to_string(cfg.string());
                auto json = nlohmann::json::parse(content, nullptr, false);
                if (!json.is_discarded() && json.contains("workspace") && json["workspace"].is_object()) {
                    auto workspace = xvm::workspace_from_json(json["workspace"]);
                    auto targets = Config::workspace_install_targets(workspace);
                    if (!targets.empty()) {
                        // Project-config install: the workspace file declares
                        // which versions should be active in this subos, so
                        // force-activate to keep workspace state in sync with
                        // the config.
                        return xim::cmd_install(targets, true, false, stream,
                                                /*forceGlobal=*/false,
                                                /*cancel=*/nullptr,
                                                /*dryRun=*/false,
                                                /*useAfterInstall=*/true,
                                                /*allInStore=*/nullptr,
                                                reconfig);
                    }
                }
            } catch (...) {
                log::error("failed to parse {}", cfg.string());
                return 1;
            }
        }

        // Fallback: try legacy config.xlings (Lua format)
        auto legacyCfg = cur / "config.xlings";
        if (fs::exists(legacyCfg, ec) && fs::is_regular_file(legacyCfg, ec)) {
            auto workspace = parse_legacy_config_(legacyCfg);
            if (!workspace.empty()) {
                log::println("detected legacy config: {}", legacyCfg.string());
                log::println("generating .xlings.json from config.xlings ...");
                generate_xlings_json_(cur, workspace);
                log::println("generated: {}", (cur / ".xlings.json").string());
                auto targets = Config::workspace_install_targets(workspace);
                return xim::cmd_install(targets, true, false, stream,
                                        /*forceGlobal=*/false,
                                        /*cancel=*/nullptr,
                                        /*dryRun=*/false,
                                        /*useAfterInstall=*/true,
                                        /*allInStore=*/nullptr,
                                        reconfig);
            }
        }

        auto parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }

    // Outside a project: what the environment the shell is in declares (<home>/subos/<n>/xlings.toml,
    // XT-3).
    if (const auto toml = view::environment_declaration(Config::global_subos_dir()); fs::is_regular_file(toml, ec)) {
        auto declared = view::read(toml, view::Declares::Environment);
        if (!declared) {
            log::error("{}", declared.error());
            return 1;
        }
        auto workspace = xvm::workspace_from_json(declared->settings.value("workspace", nlohmann::json::object()));
        if (auto targets = Config::workspace_install_targets(workspace); !targets.empty())
            return xim::cmd_install(targets, true, false, stream,
                                    /*forceGlobal=*/false,
                                    /*cancel=*/nullptr,
                                    /*dryRun=*/false,
                                    /*useAfterInstall=*/true,
                                    /*allInStore=*/nullptr,
                                    reconfig);
        log::println("{} declares no tools ([workspace] is empty)", toml.string());
        return 0;
    }

    ui::print_tip("write the project's tools in <project>/xlings.toml ([workspace]), or run `xlings install <package>`");
    return 0;
}

void apply_global_opts_(const mcpplibs::cmdline::ParsedArgs& args) {
    if (args.is_flag_set("verbose")) log::set_level(log::Level::Debug);
    if (args.is_flag_set("quiet")) log::set_level(log::Level::Error);
}

// A setting whose values are a KNOWN, SHORT list.
//
// `xlings config --theme` with no value used to die in the argument parser
// ("option --theme requires a value") -- which is true and useless: the values
// are `default` plus whatever is in `config/themes/`, and the person asking is
// usually asking precisely because they want to see them. Same for `--lang`
// (two languages), `--mirror` (two), `--ui-mode` (three) and `--interactive`,
// where the whole value space is `true` and `false`.
//
// So: with a value, it is applied and nothing is asked. Without one, the list
// is the answer -- offered as a picker when somebody can answer, printed with
// the values and a non-zero exit when nobody can. Never a bare parse error,
// and never a silent default.
// The sentinel `inject_omitted_values_` puts where a value was left out.
//
// Split across two literals: `\x` eats as many hex digits as follow, so
// "\x01omitted" would read as \x01o + "mitted" -- gcc allows it, clang
// rejects it outright.
constexpr std::string_view kValueOmitted = "\x01" "omitted";

struct EnumSetting {
    std::string_view key;         // config key and flag name
    std::string_view label;       // what to call it in the question
    std::vector<std::string> values;
    std::string current;          // marked in the picker; may be empty
};

// Returns the chosen value, or nullopt when the caller should stop. `*rc`
// carries the exit code in that case.
std::optional<std::string> choose_setting_value_(EventStream& stream,
                                                 const EnumSetting& setting,
                                                 int* rc) {
    if (stream.interactive()) {
        PromptEvent pick;
        pick.id = std::string("select_") + std::string(setting.key);
        pick.question = std::format("Which {} ?", setting.label);
        pick.options = setting.values;
        pick.defaultValue = setting.current;
        pick.kind = PromptEvent::Kind::Select;

        std::optional<std::string> chosen;
        std::visit(EventStream::on{
            [&](EventStream::Chosen&& c) { chosen = std::move(c.value); },
            [&](EventStream::Cancelled&&) { log::println("cancelled"); *rc = 0; },
            // Fall through to the printed list below: it is a complete answer,
            // not an error, and the exit code says nothing was set.
            [&](EventStream::NobodyToAsk&&) {},
        }, stream.prompt(std::move(pick)));
        if (chosen) return chosen;
        if (*rc == 0) return std::nullopt;
    }

    // Joined by hand rather than through `diag::candidates`: that helper sorts
    // by version, descending, which is right for versions and scrambles a list
    // whose order is meaningful ("auto, en, zh" became "zh, en, auto").
    std::string joined;
    for (const auto& v : setting.values) {
        if (!joined.empty()) joined += ", ";
        joined += v;
    }

    std::vector<diag::Action> actions {
        { "set one", std::format("xlings config --{} {}", setting.key,
                                 setting.values.front()) },
    };
    // Suggesting "turn on interactive mode" as the way to choose interactive
    // mode is a loop. Offered for every other setting, where it is the actual
    // shortcut.
    if (setting.key != "interactive") {
        actions.push_back({ "or choose from a list",
                            "xlings config --interactive true" });
    }

    diag::emit({
        .code    = "cli.setting_needs_value",
        .summary = std::format("--{} needs a value", setting.key),
        .facts   = {
            { "values", joined },
            { "currently", setting.current.empty() ? "(unset)" : setting.current },
        },
        .actions = std::move(actions),
        .nothingChanged = true,
    });
    *rc = 2;
    return std::nullopt;
}

// config subcommand handler
int cmd_config_(const mcpplibs::cmdline::ParsedArgs& args, EventStream& stream) {
    // Edits are collected rather than applied, then replayed against the
    // document `update_home_config` re-reads under the state lock. Applying
    // them to a copy read here instead would write back every *other* key as
    // it looked before an install that finished in the meantime -- see
    // core/home_config.cppm. Validation and the user-facing logging stay out
    // here so a rejected argument never reaches the lock.
    std::vector<std::function<void(nlohmann::json&)>> edits;

    // A setting the home's xlings.toml declares comes before the one this would write (XT-3, XT-7):
    // written, it would not take effect, so nothing is.
    for (const auto& [flag, key] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
             {"lang", "lang"}, {"mirror", "mirror"}, {"ui-mode", "uiMode"}, {"theme", "theme"}, {"interactive", "tui"}}) {
        if (!args.value(flag)) continue;
        if (const auto file = Config::home_declares(key)) {
            diag::emit({
                .code    = "cli.setting_declared",
                .summary = std::format("{} is declared in the home's xlings.toml, so a value set here would not take effect", flag),
                .source  = Config::display_path(*file),
                .facts   = { { "to change it", "edit it there" } },
                .actions = { { "see the settings in effect, and the file", "xlings config" } },
                .nothingChanged = true,
            });
            return 1;
        }
    }

    // --lang
    if (auto lang = args.value("lang")) {
        std::string value(*lang);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "lang", .label = "language",
                .values = { "auto", "en", "zh" },
                .current = Config::lang().empty() ? "auto" : Config::lang(),
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        edits.push_back([value](nlohmann::json& j) { j["lang"] = value; });
        log::println("lang = {}", value);
    }

    // --mirror
    if (auto mirror = args.value("mirror")) {
        std::string value(*mirror);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "mirror", .label = "mirror",
                .values = { "GLOBAL", "CN" },
                .current = Config::mirror(),
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        edits.push_back([value](nlohmann::json& j) { j["mirror"] = value; });
        log::println("mirror = {}", value);
    }

    // --ui-mode / --theme / --interactive
    //
    // Deliberately the same mechanism as --mirror: option -> collected edit ->
    // one locked read-modify-write of ~/.xlings.json -> read back by Config,
    // project layer overriding global. `lang` already proved that pipeline
    // works end to end (it even has an e2e); these keys just use it.
    if (auto mode = args.value("ui-mode")) {
        std::string value(*mode);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "ui-mode", .label = "UI mode",
                .values = { "auto", "cli", "tui" },
                .current = std::string(ui::to_string(ui::current_mode())),
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        if (value != "auto" && !ui::parse_mode(value)) {
            diag::emit({
                .code    = "cli.bad_ui_mode",
                .summary = std::format("'{}' is not a UI mode", value),
                .facts   = { { "valid", "cli, tui, auto" } },
                .actions = { { "set one", "xlings config --ui-mode tui" } },
            });
            return 2;
        }
        edits.push_back([value](nlohmann::json& j) { j["uiMode"] = value; });
        log::println("uiMode = {}", value);
    }
    if (auto themeArg = args.value("theme")) {
        std::string value(*themeArg);
        if (value == kValueOmitted) {
            // The values are `default` plus whatever is in config/themes/ --
            // enumerated, not hardcoded, so a theme the user dropped in is
            // offered like any other. Same source as `--theme list`.
            std::vector<std::string> known { "default" };
            const auto dir = Config::paths().homeDir / "config" / "themes";
            std::error_code lec;
            if (std::filesystem::is_directory(dir, lec)) {
                for (const auto& e : platform::dir_entries(dir)) {
                    if (e.path().extension() == ".json")
                        known.push_back(e.path().stem().string());
                }
            }
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "theme", .label = "theme",
                .values = std::move(known),
                .current = Config::theme().empty() ? "default" : Config::theme(),
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        // `list` is a query, not an edit; handled after commit_edits below so
        // it cannot swallow edits collected alongside it.
        if (value != "list") {
            // Refuse a value that resolves to nothing, exactly as --ui-mode
            // and --interactive above do.
            //
            // This one used to take any string. `xlings config --theme mnoo`
            // printed "theme = mnoo" and exited 0; the problem surfaced on the
            // NEXT command as a warning, and on every command after that. A
            // setter that reports success while storing something unusable is
            // the same shape as the diagnostics this release is about -- and
            // it is how a home ends up permanently warning about a theme.
            //
            // Resolved through `resolve_theme_path` so the check and the
            // runtime read agree by construction rather than by review.
            if (value != "default") {
                const auto probe = Config::resolve_theme_path_for(value);
                std::error_code tec;
                if (probe.empty() || !std::filesystem::is_regular_file(probe, tec)) {
                    std::vector<std::string> known { "default" };
                    const auto dir = Config::paths().homeDir / "config" / "themes";
                    std::error_code lec;
                    if (std::filesystem::is_directory(dir, lec)) {
                        for (const auto& e : platform::dir_entries(dir)) {
                            if (e.path().extension() == ".json")
                                known.push_back(e.path().stem().string());
                        }
                    }
                    diag::emit({
                        .code    = "cli.bad_theme",
                        .summary = std::format("'{}' is not a theme this home has",
                                               value),
                        .source  = probe.empty() ? std::string{}
                                                 : Config::display_path(probe),
                        .facts   = { diag::candidates("available", known,
                                                      known.size()),
                                     { "or a file", "the path of a theme's .json" } },
                        .actions = { { "see them", "xlings config --theme list" } },
                        .nothingChanged = true,
                    });
                    return 2;
                }
            }
            edits.push_back([value](nlohmann::json& j) { j["theme"] = value; });
            log::println("theme = {}", value);
        }
    }

    if (auto inter = args.value("interactive")) {
        std::string value(*inter);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "interactive", .label = "interactive mode",
                .values = { "true", "false" },
                .current = Config::tui_interactive()
                               ? (*Config::tui_interactive() ? "true" : "false")
                               : "false",
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        if (value != "true" && value != "false") {
            diag::emit({
                .code    = "cli.bad_interactive",
                .summary = std::format("'{}' is not true or false", value),
                .actions = { { "set one", "xlings config --interactive false" } },
            });
            return 2;
        }
        const bool on = (value == "true");
        edits.push_back([on](nlohmann::json& j) { j["tui"]["interactive"] = on; });
        log::println("tui.interactive = {}", value);
    }

    // --update-notice <BOOL>: the line that names a newer xlings at the end of
    // a command (#425). On by default.
    if (auto notice = args.value("update-notice")) {
        std::string value(*notice);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "update-notice", .label = "newer-version notice",
                .values = { "true", "false" },
                .current = Config::update_notice() ? "true" : "false",
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        if (value != "true" && value != "false") {
            diag::emit({
                .code    = "cli.bad_update_notice",
                .summary = std::format("'{}' is not true or false", value),
                .actions = { { "set one", "xlings config --update-notice false" } },
            });
            return 2;
        }
        const bool on = (value == "true");
        edits.push_back([on](nlohmann::json& j) { j["updateNotice"] = on; });
        log::println("updateNotice = {}", value);
    }

    // --runtime <glibc@VERSION|glibc@latest>: the home's default runtime
    // (part 3 §4.6). A pin stays until changed; latest follows the newest
    // installed. The links switch after the edit lands.
    bool runtimeChanged = false;
    if (auto runtimeArg = args.value("runtime")) {
        const std::string value(*runtimeArg);
        const auto at = value.find('@');
        const auto package = value.substr(0, at);
        const auto version = at == std::string::npos ? std::string("latest") : value.substr(at + 1);
        if (!abi::is_runtime(package) || abi::is_cxx_runtime(package) || version.empty()) {
            log::error("'{}' is not a runtime: give glibc@VERSION or glibc@latest (musl likewise)", value);
            return 2;
        }
        if (version != "latest") {
            const auto installed = std::ranges::any_of(abi::select(Config::paths().homeDir, {{package, version}}),
                [&](const abi::Family& f) { return f.libc.package == package && f.libc.version == version; });
            if (!installed) {
                log::error("{}@{} is not installed in this home", package, version);
                log::println("  install it first: xlings install xim:{}@{} -y", package, version);
                return 1;
            }
        }
        edits.push_back([package, version](nlohmann::json& j) {
            if (!j.contains("runtime") || !j["runtime"].is_object()) j["runtime"] = nlohmann::json::object();
            if (version == "latest") j["runtime"].erase(package);
            else j["runtime"][package] = version;
            if (j["runtime"].empty()) j.erase("runtime");
        });
        runtimeChanged = true;
    }

    auto commit_edits = [&]() -> bool {
        if (edits.empty()) return true;
        auto committed = update_home_config(
            Config::paths().homeDir, [&](nlohmann::json& j) {
                for (const auto& edit : edits) edit(j);
                return true;
            });
        if (!committed) {
            log::error("{}", committed.error());
            return false;
        }
        return true;
    };

    // --theme list
    if (args.value("theme") == "list") {
        // Edits collected alongside it land first: `xlings config --mirror CN
        // --theme list` must not print the list and drop the mirror.
        if (!commit_edits()) return 1;
        log::println("themes:");
        log::println("  default            (built in)");
        const auto dir = Config::paths().homeDir / "config" / "themes";
        std::error_code lec;
        if (std::filesystem::is_directory(dir, lec)) {
            for (const auto& e : platform::dir_entries(dir)) {
                if (e.path().extension() != ".json") continue;
                log::println("  {:<18} {}", e.path().stem().string(),
                             Config::display_path(e.path()));
            }
        }
        log::println("");
        log::println("  active: {}", theme::current().name);
        // Said explicitly because the shipped files are overwritten on
        // upgrade -- editing one in place looks like it works right up until
        // the next release.
        log::println("  to customise: copy a file, then "
                     "`xlings config --theme ./my-theme.json`");
        return 0;
    }

    // --add-xpkg
    if (auto xpkg = args.value("add-xpkg")) {
        if (!commit_edits()) return 1;
        return xim::cmd_add_xpkg(std::string(*xpkg), stream);
    }

    // --list-xpkg
    if (args.is_flag_set("list-xpkg")) {
        if (!commit_edits()) return 1;
        return xim::cmd_list_xpkg();
    }

    // --remove-xpkg <NAME>
    if (auto name = args.value("remove-xpkg")) {
        if (!commit_edits()) return 1;
        return xim::cmd_remove_xpkg(std::string(*name));
    }

    // --clear-xpkg <all|stale|refused>
    if (auto what = args.value("clear-xpkg")) {
        if (!commit_edits()) return 1;
        return xim::cmd_clear_xpkg(std::string(*what));
    }

    // --index-repo  namespace:https://....git
    if (auto repo = args.value("index-repo")) {
        std::string val(*repo);
        auto colonPos = val.find(':');
        // Find the colon that separates name from URL (skip scheme "https://")
        // Format: name:url  e.g. myrepo:https://github.com/user/repo.git
        if (colonPos == std::string::npos || colonPos == 0) {
            log::error("invalid format, expected: <namespace>:<url>");
            log::error("  e.g. myrepo:https://github.com/user/repo.git");
            return 1;
        }
        auto name = val.substr(0, colonPos);
        auto url = val.substr(colonPos + 1);
        if (url.empty()) {
            log::error("invalid format, expected: <namespace>:<url>");
            return 1;
        }

        // A name the default index already declares as a sub-index is one of
        // two things, and neither is "a second repository": the same url
        // configures that sub-index (it stays a sub-index -- this is how it
        // gets pinned with `xlings index use`); a different url would be two
        // repositories answering to one namespace, which nothing can resolve.
        {
            IndexRepo probe;
            probe.name = name;
            probe.url = url;
            switch (xim::classify_index_entry(probe)) {
            case xim::IndexEntryKind::NameCollision:
                log::error("'{}' is already a sub-index declared by the default index ({})",
                           name, xim::declared_sub_index_url(name));
                log::error("  two repositories cannot share one namespace -- use another name");
                return 1;
            case xim::IndexEntryKind::DeclaredSubIndex:
                log::println("note: '{}' is a sub-index declared by the default index; "
                             "this entry configures it (for example "
                             "`xlings index use {} <version>`) and it stays a sub-index",
                             name, name);
                break;
            case xim::IndexEntryKind::Independent:
                break;
            }
        }

        // Upsert against the freshly-read document: a repo another process
        // added since we started must be updated in place, not duplicated.
        edits.push_back([name, url](nlohmann::json& json) {
            if (!json.contains("index_repos")
                || !json["index_repos"].is_array()) {
                json["index_repos"] = nlohmann::json::array();
            }
            for (auto& entry : json["index_repos"]) {
                if (entry.is_object() && entry.contains("name") &&
                    entry["name"].get<std::string>() == name) {
                    entry["url"] = url;
                    return;
                }
            }
            // Appending is right HERE: this is a repo the USER is adding, not a
            // built-in default being materialised, so no other writer has an
            // opinion about where it goes. (index_cmd.cpp's materialise path is
            // the one that has to match Config, and now does.)
            nlohmann::json entry;
            entry["name"] = name;
            entry["url"] = url;
            json["index_repos"].push_back(entry);
        });
        log::println("index-repo {} = {}", name, url);
    }

    // --rm-index-repo <NAME>
    //
    // The inverse of --index-repo. Until now the only way to take an entry out
    // was the NDJSON `remove_repo` capability or a hand-edit -- so the remedy a
    // dependency-ambiguity error needs to print had no command a person types.
    if (auto rm = args.value("rm-index-repo")) {
        const std::string name(*rm);
        bool removed = false;
        edits.push_back([name, &removed](nlohmann::json& json) {
            if (!json.contains("index_repos") || !json["index_repos"].is_array()) return;
            auto& arr = json["index_repos"];
            for (auto it = arr.begin(); it != arr.end(); ) {
                if (it->is_object() && it->contains("name") && (*it)["name"].is_string()
                    && (*it)["name"].get<std::string>() == name) {
                    it = arr.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
        });
        if (!commit_edits()) return 1;
        if (!removed) {
            log::error("no index_repos entry named '{}'", name);
            log::error("  `xlings index` lists the configured sources");
            return 1;
        }
        log::println("index-repo {} removed", name);
        if (name == Config::DEFAULT_INDEX_REPO_NAME) {
            log::println("  the default index stays configured with its built-in source");
        }
        return 0;
    }

    // --add-archives <DIR> / --rm-archives <DIR>: the home's archive
    // directories (`archives`), kept absolute so the entry means the same
    // directory from wherever the next command runs. Added at the end: the
    // order is the order they are asked in.
    if (auto dir = args.value("add-archives")) {
        const auto abs = std::filesystem::absolute(std::string(*dir)).lexically_normal();
        std::error_code ec;
        if (!std::filesystem::is_directory(abs, ec)) {
            log::error("{} is not a directory", abs.string());
            return 1;
        }
        const auto value = abs.string();
        edits.push_back([value](nlohmann::json& json) {
            if (!json.contains("archives") || !json["archives"].is_array()) json["archives"] = nlohmann::json::array();
            for (const auto& entry : json["archives"])
                if (entry.is_string() && entry.get<std::string>() == value) return;
            json["archives"].push_back(value);
        });
        log::println("archives += {}", value);
    }
    if (auto dir = args.value("rm-archives")) {
        const auto raw = std::string(*dir);
        const auto value = std::filesystem::absolute(raw).lexically_normal().string();
        bool removed = false;
        edits.push_back([raw, value, &removed](nlohmann::json& json) {
            if (!json.contains("archives") || !json["archives"].is_array()) return;
            auto& arr = json["archives"];
            for (auto it = arr.begin(); it != arr.end();) {
                const bool same = it->is_string() && (it->get<std::string>() == value || it->get<std::string>() == raw);
                if (same) { it = arr.erase(it); removed = true; }
                else ++it;
            }
            if (arr.empty()) json.erase("archives");
        });
        if (!commit_edits()) return 1;
        if (!removed) {
            log::error("{} is not an archive directory of this home (xlings config lists them)", value);
            return 1;
        }
        log::println("archives -= {}", value);
        return 0;
    }

    if (!edits.empty()) {
        if (!commit_edits()) return 1;
        if (runtimeChanged) {
            auto switched = abi::refresh(Config::paths().homeDir, "config --runtime");
            if (!switched) { log::error("{}", switched.error()); return 1; }
            const auto now = abi::select(Config::paths().homeDir, abi::pins(Config::paths().homeDir));
            for (const auto& f : now) log::println("runtime {} = {}@{}", f.tag, f.libc.package, f.libc.version);
            if (now.empty()) log::println("runtime: none installed yet");
        }
        return 0;
    }

    // No options: show the current configuration.
    //
    // Delegated, not duplicated. This function used to build its own
    // `std::vector<ui::InfoField>` -- a near-copy of `xself::cmd_config`'s
    // table, and the two had already drifted: one showed `theme` only when
    // set, the other always; one called the row `tui.interactive`, the other
    // `interactive`. Only this one was reachable from `xlings config`, so
    // edits to the other were invisible no matter how correct.
    //
    // The delegate emits a DataEvent, which reaches this same renderer AND
    // `xlings interface` -- so the panel a person sees and the record a
    // program reads come from one place.
    return xself::cmd_config(stream);
}

// `xlings profile list|commit|rollback` — generations of the active subos.
//
// The module had commit / list_generations / rollback and no way to reach
// any of them: four exported functions, zero callers, no subcommand. So the
// feature read as working and was not, and `rollback` in particular wrote a
// YAML file nothing consulted.
//
// Commit is explicit rather than automatic. Recording a generation on every
// install would change the hot path for everyone, and which mutations
// deserve a generation is a product decision, not one to make on the way
// past. Explicit commits make the feature usable now without deciding it.
int run_profile_(int argc, char* argv[], EventStream& stream) {
    const std::string action = (argc >= 3) ? argv[2] : "list";
    auto& p = Config::paths();
    const auto envDir = p.subosDir;

    if (action == "list") {
        auto gens = profile::list_generations(envDir);
        auto current = profile::load_current(envDir);
        if (gens.empty()) {
            std::println("no generations yet — record one with "
                         "`xlings profile commit [reason]`");
            return 0;
        }
        for (const auto& gen : gens) {
            std::println("{}{:>4}  {}  {} package(s)  {}",
                         gen.number == current.number ? "*" : " ",
                         gen.number, gen.created, gen.packages.size(),
                         gen.reason);
        }
        return 0;
    }

    if (action == "commit") {
        const std::string reason = (argc >= 4) ? argv[3] : "manual";
        std::map<std::string, std::string> packages;
        for (const auto& [target, version] : Config::effective_workspace()) {
            packages[target] = version;
        }
        profile::commit(envDir, packages, reason);
        auto current = profile::load_current(envDir);
        std::println("[xlings:profile] recorded generation {} ({} package(s))",
                     current.number, packages.size());
        return 0;
    }

    if (action == "rollback") {
        if (argc < 4) {
            ui::print_usage("xlings profile rollback <generation>");
            return 1;
        }
        int target = 0;
        try { target = std::stoi(argv[3]); }
        catch (...) {
            log::error("not a generation number: {}", argv[3]);
            return 1;
        }
        auto packages = profile::rollback(envDir, target);
        if (!packages) {
            log::error("[xlings:profile] {}", packages.error());
            return 1;
        }
        // Apply through the same path `xlings use` takes. Recording the
        // selection is not rolling back: the previous implementation stopped
        // at the record and left every version where it was.
        int failed = 0;
        for (const auto& [name, version] : *packages) {
            if (xvm::cmd_use(name, version, stream) != 0) ++failed;
        }
        std::println("[xlings:profile] rolled back to generation {}", target);
        return failed == 0 ? 0 : 1;
    }

    ui::print_usage("xlings profile [list | commit [reason] | rollback <n>]");
    return action == "-h" || action == "--help" ? 0 : 1;
}

// Install the configured colour theme, saying so when it cannot be used.
//
// Every failure here is REPORTED. Falling back to the default in silence is
// the shape this whole round is about: "I configured a theme" and "my theme
// file has a typo in it" would produce identical output, and the user would
// conclude the setting does nothing.
//
// Once per cause, though: a theme that is not there is said the first time
// and remembered (hintsSeen, keyed by the setting and the cause); changing
// the setting asks again. And not inside an environment -- a SubOS view or
// a Luban root -- where the home's theme files are not projected and the
// environment is not where a theme is configured: there the default is used
// without a word.
bool theme_problem_is_news_(std::string_view cause) {
    std::error_code ec;
    if (const char* mode = std::getenv("XLINGS_SUBOS_MODE"); (mode && *mode)
        || std::filesystem::exists("/etc/xlings/root.json", ec)) {
        return false;
    }
    const auto id = std::format("theme:{}:{}", Config::theme(), cause);
    if (Config::hint_seen(id)) return false;
    Config::mark_hint_seen(id);
    return true;
}

void load_configured_theme_() {
    const auto path = Config::resolve_theme_path();
    if (path.empty()) return;              // built-in default, nothing to do

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        if (!theme_problem_is_news_("not_found")) return;
        diag::emit({
            .level   = diag::Level::Warn,
            .code    = "theme.not_found",
            .summary = "the configured theme file is not there",
            .source  = Config::display_path(path),
            .facts   = { { "using instead", "the built-in default" } },
            .actions = { { "list what is available", "xlings config --theme list" },
                         { "go back to default", "xlings config --theme default" } },
        });
        return;
    }

    std::string content;
    try {
        content = platform::read_file_to_string(path.string());
    } catch (...) {
        if (!theme_problem_is_news_("unreadable")) return;
        diag::emit({
            .level   = diag::Level::Warn,
            .code    = "theme.unreadable",
            .summary = "the configured theme file could not be read",
            .source  = Config::display_path(path),
            .facts   = { { "using instead", "the built-in default" },
                         { "check", "its permissions" } },
            .actions = { { "go back to default", "xlings config --theme default" } },
        });
        return;
    }

    auto loaded = theme::load_from_json(content, theme::builtin_default());
    const bool sayIssues = loaded.issues.empty()
        || theme_problem_is_news_(std::format("issues:{}", std::hash<std::string>{}(content)));
    for (const auto& issue : loaded.issues) {
        if (!sayIssues) break;
        diag::Diagnostic d {
            .level  = diag::Level::Warn,
            .source = Config::display_path(path),
            .facts  = { { "using instead", "the parts that parsed, the default for the rest" } },
            .actions = { { "go back to default", "xlings config --theme default" } },
        };
        switch (issue.kind) {
            case theme::LoadIssue::Kind::BadJson:
                d.code = "theme.bad_json";
                d.summary = "the theme file is not valid JSON";
                d.facts = { { "using instead", "the built-in default" } };
                break;
            case theme::LoadIssue::Kind::UnknownSlot:
                d.code = "theme.unknown_slot";
                d.summary = std::format("'{}' is not a colour slot", issue.detail);
                if (!issue.suggestion.empty()) {
                    d.facts.push_back({ "did you mean", issue.suggestion });
                } else {
                    d.facts.push_back({ "valid slots",
                        "accent, alt, success, warn, error, text, muted, "
                        "border, surface" });
                }
                break;
            default:
                d.code = "theme.bad_color";
                d.summary = std::format("'{}' is not a colour", issue.detail);
                d.facts.push_back({ "expected", "#RRGGBB or #RGB" });
                break;
        }
        diag::emit(d);
    }
    // Applied even with issues: the parts that parsed are still what the user
    // asked for, and dropping all of them because one line was wrong would be
    // a worse answer than reporting the line.
    theme::set_current(std::move(loaded.theme));
}

// Settings whose value may be OMITTED, meaning "show me the choices".
//
// cmdline 0.0.2 has no optional-value option: `takes_value()` makes the value
// mandatory and the parse fails before any of this program runs, with
// "option --theme requires a value". That is accurate and unhelpful -- the
// values are a short known list, and somebody typing the bare flag is usually
// asking to see it.
//
// So argv is rewritten before parsing: a flag from this set that is last, or
// followed by another option, gets a sentinel value. Everything downstream
// sees an ordinary value and decides what to do with it (see
// `choose_setting_value_`). This is the same heuristic every parser with real
// optional-value support uses; doing it here keeps it out of the shared
// library until that support exists.
std::vector<std::string> inject_omitted_values_(int argc, char* argv[]) {
    static constexpr std::string_view kOptional[] = {
        "--lang", "--mirror", "--ui-mode", "--theme", "--interactive", "--update-notice",
    };
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(argc) + 2);
    for (int i = 0; i < argc; ++i) {
        std::string_view tok(argv[i]);
        out.emplace_back(tok);
        if (tok.find('=') != std::string_view::npos) continue;
        if (std::ranges::find(kOptional, tok) == std::ranges::end(kOptional)) continue;
        // The value is missing when nothing follows, or when what follows is
        // another option rather than a value.
        const bool has_value = (i + 1 < argc) && argv[i + 1][0] != '-';
        if (!has_value) out.emplace_back(kValueOmitted);
    }
    return out;
}

// A command that changes nothing in the home: a read-only one, or a dry run
// (which says what would happen). It starts no journal and is not the first
// command of an upgrade.
bool changes_nothing_(std::span<const std::string_view> words) {
    // `interface --version` is a program asking which protocol this is.
    if (words.size() == 2 && words[0] == "interface" && words[1] == "--version") return true;
    return home::is_read_only_command(words) || std::ranges::find(words, std::string_view("--dry-run")) != words.end();
}

// The environment's names an operation's journal keeps: what changes how
// xlings behaves, never what a user's other programs keep there.
std::vector<std::string> journal_env_names_() {
    std::vector<std::string> out;
    for (const auto& name : luban::journal::redact_env(platform::environment())) {
        const bool kept = name.starts_with("XLINGS_") || name.starts_with("LUBAN_") || name == "LANG"
            || name.starts_with("LC_") || name == "TERM" || name == "SHELL" || name == "DISPLAY"
            || name == "WAYLAND_DISPLAY" || name.ends_with("_PROXY") || name.ends_with("_proxy");
        if (kept) out.push_back(name);
    }
    return out;
}

// A project whose declaration cannot be used stops the commands that act on it (design 2026-12-11
// §5.3; XT-13, XT-23, XT-24): its xlings.toml could not be read, or its base is not an overlay
// environment of this home. -1: the caller goes on; else the exit code. `words` is the command
// without global flags.
int project_refusal_(const std::vector<std::string>& words) {
    static const std::set<std::string_view> acts{"install", "use", "remove", "list", "info",
                                                 "why", "update", "search", "download"};
    if (words.empty() || !Config::has_project_config() || !acts.contains(words.front())) return -1;
    if (std::ranges::any_of(words, [](const std::string& w) { return w == "-g" || w == "--global"; })) return -1;
    std::string line = "xlings";
    for (const auto& w : words) line += " " + w;
    const auto project = Config::project_dir();
    const diag::Action outside{ "outside this project", "cd " + project.parent_path().string() };
    if (const auto& why = Config::project_declaration_error(); !why.empty()) {
        std::vector<diag::Action> ways;
        // -g: the home's environment, which the project is not (install, remove, use take it).
        if ((words.front() == "install" || words.front() == "remove" || words.front() == "use") && words.size() > 1)
            ways.push_back({ "act on the home's environment instead", line + " -g" });
        ways.push_back(outside);
        diag::emit({
            .code    = "scope.declaration_unreadable",
            .summary = "this project's xlings.toml cannot be used, so nothing acts on the project",
            .source  = Config::display_path(Config::project_declaration()),
            .facts   = { { "why", why } },
            .actions = std::move(ways),
            .nothingChanged = true,
        });
        return 1;
    }
    const auto& base = Config::project_base();
    if (base.kind != view::Base::Kind::Named) return -1;
    std::error_code ec;
    if (!std::filesystem::is_directory(Config::paths().homeDir / "subos" / base.name, ec)) {
        diag::emit({
            .code    = "xim.subos_absent",
            .summary = std::format("subos '{}', this project's base, does not exist", base.name),
            .source  = Config::display_path(Config::project_declaration()),
            .actions = { { "see the subos there are", "xlings subos list" },
                         { "make it", std::format("xlings subos new {}", base.name) } },
            .nothingChanged = true,
        });
        return 1;
    }
    if (::xlings::subos_root::kind_of(Config::paths().homeDir, base.name) == ::xlings::subos::roles::Kind::Rootfs) {
        diag::emit({
            .code    = "scope.base_not_overlay",
            .summary = std::format("'{}' is a Luban system; a project stacks only on an overlay environment", base.name),
            .source  = Config::display_path(Config::project_declaration()),
            .actions = { { "work in the system with luban", std::format("luban enter {}", base.name) } },
            .nothingChanged = true,
        });
        return 1;
    }
    return -1;
}

// A command that acts on a home environment whose xlings.toml cannot be used (XT-3, XT-24): the
// one it names with --subos, the shell's with -g, else the one its scope reads (the environment
// it acts on, or the project's base). -1: the caller goes on; else the exit code.
int environment_refusal_(const std::vector<std::string>& words) {
    static const std::set<std::string_view> acts{"install", "use", "remove", "list", "info",
                                                 "why", "update", "search", "download"};
    if (words.empty() || !acts.contains(words.front())) return -1;
    std::optional<std::filesystem::path> environment;
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i] == "--subos" && i + 1 < words.size()) environment = subos::HomeView{Config::paths().homeDir}.instance(words[i + 1]);
        else if (words[i].starts_with("--subos=")) environment = subos::HomeView{Config::paths().homeDir}.instance(words[i].substr(8));
        else if ((words[i] == "-g" || words[i] == "--global") && !environment) environment = Config::global_subos_dir();
    }
    const auto broken = Config::environment_declaration_error(environment);
    if (!broken) return -1;
    diag::emit({
        .code    = "scope.declaration_unreadable",
        .summary = "this environment's xlings.toml cannot be used, so nothing acts on it",
        .source  = Config::display_path(broken->file),
        .facts   = { { "why", broken->why } },
        .nothingChanged = true,
    });
    return 1;
}

// Where a command that changes something runs (design 2026-10-21 §3.0):
// here (-1: the caller goes on), or it was sent to the broker or refused,
// and this is its exit code. `words` is the command without global flags;
// what reaches the broker is the command as given, its global flags too, so
// the events it emits (--agent, --json) are the ones the caller asked for.
int route_(const std::vector<std::string>& words, int argc, char* argv[]) {
    namespace where = subos::situation;
    if (words.empty()) return -1;
    const auto& paths = Config::paths();
    const auto s = where::measure(paths.systemLayer.empty() ? paths.homeDir : paths.systemLayer);
    if (s.place == where::Place::Host) return -1;
    const char* active = std::getenv("XLINGS_ACTIVE_SUBOS");
    const auto cls = subos::broker::classify(words, active ? active : s.system);
    std::string line;
    for (const auto& w : words) line += " " + w;
    switch (where::route(s, cls.touch)) {
        case where::Way::Here:
            return -1;
        case where::Way::Broker: {
            std::vector<std::string> given;
            for (int i = 1; i < argc; ++i) given.emplace_back(argv[i]);
            if (given.empty() || given.front() != words.front()) given = words;
            return subos::broker::forward(given);
        }
        case where::Way::Admin:
            diag::emit({
                .code    = "subos.needs_admin",
                .summary = cls.touch == where::Touch::Index
                    ? "updating the index changes it for every user of this system"
                    : "this changes the system for every user",
                .actions = { { "as the administrator", "sudo xlings" + line } },
                .nothingChanged = true,
            });
            return 77;
        case where::Way::Owner:
            diag::emit({
                .code    = "subos.owner_only",
                .summary = s.place == where::Place::Sandbox
                    ? "E_PERMISSION: only the owner, outside the sandbox, can do this"
                    : "E_PERMISSION: this computer's store is its owner's: do it on the host",
                .actions = { { "as the owner, on the host", "xlings" + line } },
            });
            return subos::broker::kExitPermission;
        case where::Way::NoBroker:
            diag::emit({
                .code    = "subos.no_broker",
                .summary = "this computer's store is read-only here, and the host's luban has no broker for it",
                .actions = { { "on the host, a newer luban", "luban upgrade" },
                             { "for yourself, without sudo", "xlings" + line } },
                .nothingChanged = true,
            });
            return subos::broker::kExitPermission;
    }
    return -1;
}

// The parser's tree: the declared one (src/cli/spec.cpp), with the agent's
// sheets -- docs/xlings-skills, rendered into xlings.skills by build.mcpp --
// answering `--agent-skill-doc` on every command (design 2026-11-27 §22.3
// item 4). The sheet of a command without its own is its nearest parent's.
mcpplibs::cmdline::App make_app_(const luban::climodel::Binder& bind = {}) {
    auto app = luban::climodel::to_cmdline(spec::root(), Info::VERSION, bind);
    mcpplibs::cmdline::agent_skills::install_default(app, xlings::skills::sheets);
    return app;
}

// The root's help, from the declared tree: the common commands, or with
// `--all` every one.
void print_root_help_(bool all) {
    std::vector<ui::HelpOpt> commands, options;
    std::size_t more = 0;
    for (const auto& command : spec::root().children) {
        if (command.level != spec::Level::Common && !all) { ++more; continue; }
        commands.push_back({command.name, std::string(i18n::tr(command.description))});
    }
    for (const auto& option : spec::root().options)
        options.push_back({option.syntax, std::string(i18n::tr(option.description))});
    ui::print_help(Info::VERSION, commands, options, more);
}

// A usage error the declaration's own check finds where the parser accepts
// the words (a surplus word, an option's value missing before another
// option): said as the parser says its own, and exit 2.
int usage_error_(const spec::CliError& error) {
    std::println(std::cerr, "xlings: {}", error.message);
    std::println(std::cerr, "xlings: see '{} --help'", error.command.empty() ? "xlings" : error.command);
    return 2;
}

int dispatch_(int argc, char* argv[]) {
    // Tab completion. Handled before anything else so a Tab press does not pay
    // for the event stream, theme, i18n or the capability registry — its
    // consumer is a shell, not a person. The profiles that invoke it live in
    // src/core/xself/profile_resources.cppm.
    //
    // Found as the first non-flag token rather than strictly argv[1]: global
    // flags may precede it (`--verbose`), and `--ui-mode`'s value is not a
    // command.
    for (int i = 1; i < argc; ++i) {
        std::string_view token{argv[i]};
        if (token.starts_with("-")) {
            if (token == "--ui-mode" && i + 1 < argc) ++i;
            continue;
        }
        if (token == "__complete") return run_completion_(argc, argv, i);
        // The host door an image started this program as (design 2026-12-12-host-door-design.md
        // §5): the host's provider and the SubOS environment's verbs, answered over the channel
        // at this program's input until the image closes it. Plumbing: in no help, no completion.
        if (token == "__door") {
            auto channel = mcpplibs::os::channel::endpoint::from_input();
            if (!channel) {
                log::error("__door is started by an image, with a channel at its input: {}", channel.error().message());
                return 2;
            }
            EventStream stream;
            auto provider = luban::hostdoor::host::provider();
            subos::door::add_environment_verbs(provider, subos::make_ports(stream));
            xim::lua_boundary::add_door_verbs(provider);
            provider.serve(*channel);
            return 0;
        }
        // An index's CI holds an asset to the payload rules (design
        // 2026-11-27 §8.2, K2): plumbing, in no help, no completion.
        if (token == "__payload-check") {
            std::string dir, arch;
            bool asJson = false;
            for (int k = i + 1; k < argc; ++k) {
                const std::string_view a{argv[k]};
                if (a == "--json") asJson = true;
                else if (a == "--arch" && k + 1 < argc) arch = argv[++k];
                else if (!a.starts_with('-')) dir = std::string(a);
            }
            return xim::cmd_payload_check(dir, arch, asJson);
        }
        // A user's view adding to the system's store, as the administrator
        // (design 2026-10-20 §4.4): an install that the elevation door ran;
        // it activates nothing another version already holds (install never
        // switches unasked). Plumbing: in no help, no completion.
        if (token == "__store-add") {
            // Run where the store can be written: the administrator's, the
            // view's own process never (it is the layer above).
            if (!Config::paths().systemLayer.empty() || !platform::can_write(Config::paths().homeDir)) {
                // A machine's shared store is the host's: its broker adds to it.
                if (Config::paths().systemLayer.empty()) {
                    std::vector<std::string> words{"__store-add"};
                    for (int k = i + 1; k < argc; ++k) words.emplace_back(argv[k]);
                    if (const int rc = route_(words, argc, argv); rc >= 0) return rc;
                }
                log::error("__store-add writes the system's store: the administrator's (sudo)");
                return 77;
            }
            std::vector<std::string> words{argv[0], "install", "-y"};
            for (int k = i + 1; k < argc; ++k) words.emplace_back(argv[k]);
            std::vector<char*> forwarded;
            for (auto& w : words) forwarded.push_back(w.data());
            forwarded.push_back(nullptr);
            // Into the store for a user, not in use for everyone (part 2 J33):
            // the version is the system's (registered), what this install made
            // active where nothing was is taken back -- the user's view uses it.
            const auto before = Config::workspace();
            const int rc = dispatch_(static_cast<int>(words.size()), forwarded.data());
            if (rc != 0) return rc;
            Config::reload_state();
            auto& active = Config::workspace_mut();
            std::size_t taken = 0;
            for (auto it = active.begin(); it != active.end();) {
                if (!before.contains(it->first)) { it = active.erase(it); ++taken; }
                else ++it;
            }
            if (taken > 0) {
                Config::save_workspace();
                if (const auto synced = xself::sync_shim_tables(); !synced.root_error.empty()) return 1;
            }
            return 0;
        }
        break;
    }
    if (argc == 2
        && std::string_view{argv[1]} == "--command-reference-json") {
        std::println("{}", spec::reference_json().dump());
        return 0;
    }
    if (argc == 2
        && std::string_view{argv[1]} == "--xpkg-api-json") {
        std::println("{}", xim::xpkg_interface_json().dump());
        return 0;
    }
    if (argc == 2
        && std::string_view{argv[1]} == "--diagnostic-codes-json") {
        std::println("{}", luban::diag::to_json(diag::codes::table()).dump());
        return 0;
    }
    using namespace mcpplibs;

    // `help <command>...` is `<command>... --help` (design 2026-11-27 §22.3
    // item 6), and `help` alone the root's help.
    std::vector<std::string> helpWords;
    std::vector<char*> helpArgv;
    if (argc >= 2 && std::string_view(argv[1]) == "help") {
        helpWords.emplace_back(argv[0]);
        for (int i = 2; i < argc; ++i)
            if (!std::string_view(argv[i]).starts_with('-')) helpWords.emplace_back(argv[i]);
        helpWords.emplace_back("--help");
        for (int i = 2; i < argc; ++i)
            if (std::string_view(argv[i]).starts_with('-')) helpWords.emplace_back(argv[i]);
        for (auto& word : helpWords) helpArgv.push_back(word.data());
        helpArgv.push_back(nullptr);
        argc = static_cast<int>(helpWords.size());
        argv = helpArgv.data();
    }

    // What moved to Luban (design §2) says where it went before the parse
    // can call it unknown; its implementation is the plumbing `subos
    // __boot` / `subos __export` (never in the spec, help or completion).
    if (argc >= 3 && std::string_view(argv[1]) == "subos") {
        const std::string_view sub = argv[2];
        // `subos export`'s bootable formats, which `luban export` writes now.
        static constexpr std::array<std::string_view, 5> moved{"--iso", "--drive", "--qcow2", "--kernel", "--boot"};
        bool bootable = false;
        for (int i = 3; i < argc && sub == "export"; ++i)
            bootable = bootable || std::ranges::find(moved, std::string_view(argv[i])) != moved.end();
        if (sub == "boot" || bootable) {
            std::string rest;
            for (int i = 3; i < argc; ++i) rest += std::string(" ") + argv[i];
            log::error("{}", sub == "boot"
                ? std::format("a machine's boot entries are Luban's now: luban boot{}", rest)
                : std::string("an image a machine boots is Luban's now: luban export <name> <file> "
                              "(.iso, .img, .qcow2); `xlings subos export` writes --rootfs, --tar and --disk"));
            return 2;
        }
    }

    // Where xlings's own words end: at `--`, or after the word that fills a
    // trailing argument (`script <file> [args...]`, `subos exec <name>
    // <command...>`). What follows is another program's, `--help` and `-v`
    // included, and nothing below reads it as xlings's.
    std::vector<std::string_view> allWords;
    for (int i = 1; i < argc; ++i) allWords.emplace_back(argv[i]);
    const int ownEnd = 1 + static_cast<int>(spec::passthrough_from(spec::root(), allWords));

    // Answered before the home is read (design 2026-11-27 §22.3 item 3): a
    // usage error (with the closest name and the help to read, exit 2) and
    // the agent's sheet. The declared tree is the parser's (xlings.cli.cmdline).
    // Plumbing (`subos __boot`) is in no declaration, and is not checked here:
    // a command word in `__`, not a value (`index use __mine 1.0`).
    const bool plumbingWords = [&] {
        std::vector<std::string_view> path;
        for (const auto word : allWords | std::views::take(ownEnd - 1)) {
            if (word.starts_with('-')) continue;
            const auto* node = path.empty() ? &spec::root() : spec::find(path);
            if (!node || node->children.empty()) return false;
            if (word.starts_with("__")) return true;
            path.push_back(word);
        }
        return false;
    }();
    if (argc > 1 && !plumbingWords) {
        auto early = make_app_();
        auto words = inject_omitted_values_(argc, argv);
        auto parsed = early.parse_silent(std::span<const std::string>(words));
        if (!parsed && parsed.error().is_error()) return early.run(std::span<const std::string>(words));
        if (parsed) {
            if (const auto answered = early.answer_flags(*parsed)) return *answered;
            // A command group named alone (`xlings subos`): its commands,
            // each with its line, and exit 2 (design §22.3 item 6). `index`
            // alone lists the indexes.
            const std::string named = parsed->command_path();
            std::vector<std::string_view> path;
            for (const auto part : std::views::split(std::string_view(named), '.'))
                path.emplace_back(part.begin(), part.end());
            const auto* group = path.empty() ? nullptr : spec::find(path);
            if (group && !group->children.empty() && !(path.size() == 1 && path[0] == "index")) {
                std::string typed = "xlings";
                for (const auto part : path) typed += " " + std::string(part);
                std::println(std::cerr, "{}: a subcommand is required", typed);
                std::size_t width = 0;
                for (const auto& child : group->children) width = std::max(width, child.name.size());
                for (const auto& child : group->children)
                    std::println(std::cerr, "  {:<{}}  {}", child.name, width, child.description);
                std::println(std::cerr, "xlings: see '{} --help'", typed);
                return 2;
            }
        }
    }

    // Bare `xlings` (no args) used to silently exit 0 because the
    // help branch below requires fargc >= 2 (i.e. at least one arg).
    // Treat it as `xlings --help` instead — much friendlier for first
    // contact and matches what most modern package managers do.
    if (argc <= 1) {
        print_root_help_(false);
        return 0;
    }

    // Create EventStream for core→UI decoupling
    EventStream stream;
    // Default TUI consumer for CLI mode (will be toggled in agent mode).
    // ErrorEvent/LogEvent surfacing keeps capability-emitted errors visible
    // to CLI users — without it, anything that emits an ErrorEvent (subos
    // operations, repo helpers) would silently fail in CLI mode.
    int tui_listener = stream.on_event([&stream](const Event& e) {
        if (auto* d = std::get_if<DataEvent>(&e)) {
            dispatch_data_event(*d);
        }
        else if (auto* p = std::get_if<PromptEvent>(&e)) {
            handle_prompt(stream, *p);
        }
        else if (auto* er = std::get_if<ErrorEvent>(&e)) {
            // Wrapped here, not at the call sites. An ErrorEvent's message is
            // composed by whichever command raised it, and some of them carry
            // a list of candidates or a full command line -- the width
            // contract has to be a property of the renderer, or every command
            // re-derives it and one of them gets it wrong. log:: itself
            // cannot do this: core does not depend on ui.
            // Wrapped into ONE message with embedded newlines, not one
            // `log::error` per wrapped line.
            //
            // The per-line form turned a single sentence into several
            // independent-looking errors: a message wrapping at 100 columns
            // produced `[error] package 'x' not found in the synced index
            // (xim@...,` followed by `[error] dsh@..., +3 more)` -- the second
            // half of a clause, wearing its own severity marker. `log::` already
            // indents continuation lines to the tag width; it just had no
            // callers using that.
            const auto wrapped = [](std::string_view text,
                                    std::string_view indent) {
                const int prefix = 8  // "[error] "
                    + ui::layout::display_width(indent);
                const int width = std::max(1,
                    ui::layout::fit_width(
                        prefix + ui::layout::display_width(text)) - prefix);
                std::string out;
                for (auto& line : ui::layout::wrap_to_width(text, width)) {
                    if (!out.empty()) out += '\n';
                    out += indent;
                    out += line;
                }
                return out;
            };
            auto block = wrapped(er->message, "");
            if (!er->hint.empty()) {
                block += '\n';
                block += wrapped(er->hint, "  ");
            }
            log::error("{}", block);
        }
        else if (auto* l = std::get_if<LogEvent>(&e)) {
            switch (l->level) {
                case LogLevel::debug: log::debug("{}", l->message); break;
                case LogLevel::info:  log::info("{}",  l->message); break;
                case LogLevel::warn:  log::warn("{}",  l->message); break;
                case LogLevel::error: log::error("{}", l->message); break;
            }
        }
    });

    // `lang` had a complete pipeline -- CLI option, locked write into
    // ~/.xlings.json, project override, `xlings config` echo, a documented
    // schema field, an e2e assertion, and a bilingual table -- and NOTHING
    // called this. It was a setting users could set, xlings would echo, and
    // that changed no output at all.
    i18n::set_language(Config::lang());
    load_configured_theme_();

    // Build Capability Registry (for Agent/MCP use — CLI keeps direct dispatch)
    auto registry = capabilities::build_registry();

    // Scan for global flags (--verbose, -v, --quiet, -q, --agent) anywhere
    // in argv so they work regardless of position.
    // The audience is DECLARED, never inferred from a terminal (design §13):
    // `--agent` for one command, XLINGS_AGENT_MODE=1 for a whole process tree
    // (0 declares a human). Exported below so every xlings this one starts --
    // including the one inside a sandbox, where the variable is allow-listed
    // -- keeps the same contract.
    bool agent_mode = [] {
        const char* v = std::getenv("XLINGS_AGENT_MODE");
        return v != nullptr && std::string_view(v) == "1";
    }();
    std::string uiModeFlag;
    for (int i = 1; i < ownEnd; ++i) {
        std::string_view a { argv[i] };
        if (a == "--verbose" || a == "-v") log::set_level(log::Level::Debug);
        else if (a == "--quiet" || a == "-q") log::set_level(log::Level::Error);
        else if (a == "--agent") agent_mode = true;
        else if (a.starts_with("--ui-mode=")) {
            uiModeFlag = std::string(a.substr(std::string_view{"--ui-mode="}.size()));
        }
        else if (a == "--ui-mode" && i + 1 < ownEnd) {
            uiModeFlag = std::string(argv[i + 1]);
        }
    }

    // Resolve the frontend ONCE, here, from flag > config > auto -- the same
    // precedence `mirror` uses. Before this the answer was assembled
    // independently by `--agent` and by `interface`, so a third caller had to
    // assemble a third.
    {
        std::optional<ui::UiMode> preferred;
        auto origin = ui::PreferenceOrigin::Config;
        if (!uiModeFlag.empty() && uiModeFlag != "auto") {
            origin = ui::PreferenceOrigin::Flag;
            preferred = ui::parse_mode(uiModeFlag);
            if (!preferred) {
                diag::emit({
                    .code    = "cli.bad_ui_mode",
                    .summary = std::format("'{}' is not a UI mode", uiModeFlag),
                    .facts   = { { "valid", "cli, tui, auto" } },
                    .actions = { { "set one", "xlings config --ui-mode tui" },
                                 { "for one command", "xlings --ui-mode tui list" } },
                });
                return 2;
            }
        } else if (uiModeFlag.empty()) {
            preferred = ui::parse_mode(Config::ui_mode());
        }

        const auto env = ui::detect();
        const auto resolved = ui::resolve(preferred, origin, agent_mode, env);
        // Degrading in silence is how a user concludes a setting does nothing.
        if (!resolved.degradedReason.empty()) {
            diag::emit({
                .level   = diag::Level::Note,
                .code    = "ui.mode_degraded",
                .summary = std::format("using the {} frontend instead of {}",
                                       ui::to_string(resolved.mode),
                                       preferred ? ui::to_string(*preferred)
                                                 : "tui"),
                .facts   = { { "why", resolved.degradedReason } },
            });
        }
        // Interactive prompting is OPT-IN, not on by default.
        //
        // The obvious default is "on for terminals", and it is wrong. E2E-48
        // (non_interactive_contract_test.sh, N3) locks down the reason: a pty
        // is not evidence that a human is there. Agents and automation
        // routinely allocate one, so "is this a terminal" selects the
        // BLOCKING branch for exactly the callers that cannot answer. That
        // picker was removed on purpose in 2026.7.30 and `--pick`, its
        // explicit door, was removed with it.
        //
        // A stored preference is different in kind: `xlings config
        // --interactive true` is a promise that somebody will be at the
        // keyboard, made once, by the person who would be. That is the signal
        // a tty never was.
        ui::set_current(resolved.mode,
                        ui::capabilities_of(resolved.mode,
                                            Config::tui_interactive().value_or(false),
                                            agent_mode, env));
    }

    // Is there anyone to answer a question?
    //
    // One answer, resolved above: an explicit preference, gated by whether a
    // terminal is even attached and whether the caller announced itself as a
    // machine. Asking `ui::` rather than re-deriving it here is the point --
    // the version of this that tested `!agent_mode && stdout_is_terminal()`
    // locally was a second opinion, and second opinions are what this whole
    // change is about.
    stream.set_can_confirm(ui::current_capabilities().canConfirm);
    stream.set_can_select(ui::current_capabilities().canSelect);

    // --agent: replace TUI listener with plain-text renderer, disable colors.
    // Unlike interface mode, we do NOT set tui_mode(true) — log output should
    // still reach the terminal, just without ANSI decoration.
    if (agent_mode) {
        platform::set_env_variable("XLINGS_AGENT_MODE", "1");
        diag::show_codes(true);
        stream.set_enabled(tui_listener, false);
        log::enable_color(false);
        // One switch for every writer, not just log's own prefixes.
        ui::layout::set_plain(true);
        stream.on_event([&stream](const Event& e) {
            if (auto* d = std::get_if<DataEvent>(&e)) {
                agent::render_data_event(*d);
            }
            else if (auto* p = std::get_if<PromptEvent>(&e)) {
                // Reached only when something registered an auto-responder;
                // an unanswerable prompt is refused inside EventStream and
                // never emitted. Kept so a registered responder still works.
                stream.respond(p->id, p->defaultValue);
            }
            else if (auto* er = std::get_if<ErrorEvent>(&e)) {
                std::println(stderr(), "Error: {}", er->message);
                if (!er->hint.empty()) std::println(stderr(), "Hint: {}", er->hint);
            }
            else if (auto* l = std::get_if<LogEvent>(&e)) {
                if (l->level == LogLevel::error)
                    std::println(stderr(), "{}", l->message);
                else if (l->level == LogLevel::warn)
                    std::println(stderr(), "{}", l->message);
                else
                    std::println("{}", l->message);
            }
        });
    }

    // Build filtered argv without global flags for positional-arg handlers
    // (subos, self, script parse argv[2]/argv[3] positionally)
    // What follows `--` is another command's (`subos exec box -- grep -v`),
    // passed on as it is.
    std::vector<char*> fargv;
    fargv.push_back(argv[0]);
    for (int i = 1; i < ownEnd; ++i) {
        std::string_view a { argv[i] };
        if (a == "--verbose" || a == "-v" || a == "--quiet" || a == "-q"
            || a == "--agent" || a.starts_with("--ui-mode")) continue;
        // `--ui-mode tui` (space form): drop the value too.
        if (i > 1 && std::string_view{argv[i - 1]} == "--ui-mode") continue;
        fargv.push_back(argv[i]);
    }
    // Where the words of another program start in fargv (see ownEnd).
    const int fEnd = static_cast<int>(fargv.size());
    for (int i = ownEnd; i < argc; ++i) fargv.push_back(argv[i]);
    int fargc = static_cast<int>(fargv.size());

    // Find the first non-flag argument as the command name
    std::string cmd;
    for (int i = 1; i < fargc; ++i) {
        std::string_view a { fargv[i] };
        if (!a.starts_with("-")) { cmd = std::string(a); break; }
    }

    // Help changes nothing and needs no home: answered before the journal
    // and the home's health check (design 2026-11-27 §22.3 item 3), from the
    // declared tree, in this frontend's style.
    if (fargc >= 2) {
        // Handle -h/--help/--version before cmdline library to avoid
        // std::format width-specifier crash in GCC 15 C++23 modules.
        //
        // No `cmd == "-h"` / `cmd == "--help"` / `cmd == "--version"` branch
        // here: the loop above only ever assigns `cmd` from an argument that
        // does NOT start with `-` (see its own comment), so `cmd` can never
        // hold any of the three -- those three comparisons were dead code,
        // unreachable on every input. Only `cmd.empty()` (only flags, no
        // command at all) is a real case, and its own scan over `fargv`
        // below is what actually answers -h/--help/--version.
        if (cmd.empty()) {
            const bool all = std::ranges::any_of(fargv | std::views::drop(1) | std::views::take(fEnd - 1),
                                                 [](const char* a) { return std::string_view(a) == "--all"; });
            for (int i = 1; i < fargc; ++i) {
                std::string_view a { fargv[i] };
                if (a == "-h" || a == "--help") { print_root_help_(all); return 0; }
                if (a == "--version") { std::println("xlings {}", Info::VERSION); return 0; }
            }
            print_root_help_(all);
            return 0;
        }

        // Intercept subcommand help: xlings <cmd> -h/--help
        // Only xlings's own words: `script x.lua --help` is the script's.
        bool wantsHelp = false;
        for (int i = 2; i < fEnd; ++i) {
            std::string_view a { fargv[i] };
            if (a == "-h" || a == "--help") { wantsHelp = true; break; }
        }
        if (wantsHelp) {
            using A = ui::HelpArg;
            using O = ui::HelpOpt;

            std::vector<std::string_view> commandPath;
            commandPath.push_back(cmd);
            if (fEnd > 2) {
                const std::string_view nested{fargv[2]};
                if (!nested.starts_with('-')) {
                    auto candidate = commandPath;
                    candidate.push_back(nested);
                    if (spec::find(candidate)) commandPath = std::move(candidate);
                }
            }
            if (const auto* command = spec::find(commandPath)) {
                std::vector<A> arguments;
                std::vector<O> options;
                std::vector<O> children;
                for (const auto& argument : command->arguments) {
                    arguments.push_back({argument.name,
                                         std::string(i18n::tr(argument.description)),
                                         argument.required});
                }
                // Descriptions go through `tr` with the ENGLISH TEXT as the
                // key.
                //
                // `spec.cpp` is not touched: `tr` returns the key when no
                // catalogue has it, so English is the source text and its own
                // fallback. A language file states only the lines it has
                // translated, which is the same per-key overlay rule the
                // themes and the rest of i18n follow -- and it means a
                // description added to the spec is never missing, only
                // untranslated.
                //
                // The SYNTAX is never translated: `-g, --global` and
                // `<packages>` are what the user types.
                for (const auto& option : command->options) {
                    options.push_back({option.syntax,
                                       std::string(i18n::tr(option.description))});
                }
                for (const auto& child : command->children) {
                    children.push_back({child.name,
                                        std::string(i18n::tr(child.description))});
                }
                // The FULL path, not the leaf name.
                //
                // `command->name` for the nested `use` is just "use", so
                // `xlings subos use -h` printed a title of `xlings use` and a
                // usage line of `xlings use [OPTIONS] [name]` -- which is a
                // real and completely different command (switch tool version).
                // Anyone copying that line ran the wrong one.
                std::string fullName;
                for (const auto& part : commandPath) {
                    if (!fullName.empty()) fullName += ' ';
                    fullName += part;
                }
                ui::print_subcommand_help(
                    fullName, i18n::tr(command->description),
                    arguments, options, children);
                return 0;
            }

        }

    }

    // The operation journal (design §13): one file per operation, which
    // every process it runs appends to under the trace id it inherits.
    // A read-only command (a dry run among them) starts none of its own, and
    // joins the one it is a step of. `self uninstall` keeps none: it removes
    // the home the journal is in (and a cancelled one leaves it untouched).
    const char* inherited = std::getenv("XLINGS_TRACE_ID");
    std::vector<std::string_view> commandWords;
    for (int i = 1; i < fargc; ++i)
        if (!commandWords.empty() || !std::string_view(fargv[i]).starts_with("-")) commandWords.emplace_back(fargv[i]);
    const bool joining = inherited && *inherited;
    const bool self_ = cmd == "self" && commandWords.size() > 1;
    if (!cmd.empty() && !(self_ && (commandWords[1] == "log" || commandWords[1] == "uninstall"))
        && (joining || !changes_nothing_(commandWords))) {
        const auto trace = luban::journal::ops::trace_from_environment();
        std::vector<std::string> words;
        bool agentFlag = false;
        for (int i = 1; i < fargc; ++i) {
            words.emplace_back(fargv[i]);
            agentFlag = agentFlag || std::string_view(fargv[i]) == "--agent";
        }
        const char* agentEnv = std::getenv("XLINGS_AGENT_MODE");
        const bool agent = agentFlag || (agentEnv && std::string_view(agentEnv) == "1");
        // Who this is (openas, part 4 §7.3): the actor whoever started this
        // process acts as, inherited through XLINGS_ACTOR -- never declared by
        // this process for itself -- else what this process can tell.
        std::string principal = agent ? "agent" : cmd == "interface" ? "program"
                              : platform::stdin_is_terminal() ? "person" : "program";
        std::string principalSource = "observed";
        if (const char* a = std::getenv("XLINGS_ACTOR"); a && *a && std::string_view(a).size() <= 256
            && std::ranges::all_of(std::string_view(a), [](char c) {
                   return std::isalnum(static_cast<unsigned char>(c)) || std::string_view(":;=,-_.@").find(c) != std::string_view::npos;
               })) {
            principal = a;
            principalSource = "inherited";
        }
        luban::journal::ops::begin(Config::paths().homeDir, trace,
                            nlohmann::json{{"client", "xlings"}, {"version", std::string(Info::VERSION)},
                                           {"argv", luban::journal::ops::redact_argv(words)},
                                           {"platform", std::string(platform::os_name())},
                                           {"layout", home::format::kLayout},
                                           {"actor", agent ? "agent" : cmd == "interface" ? "program" : "cli"},
                                           {"principal", principal}, {"principal_source", principalSource},
                                           {"env", journal_env_names_()}},
                            !(inherited && trace == inherited));
        platform::set_env_variable("XLINGS_TRACE_ID", trace);
        platform::set_env_variable("XLINGS_ACTOR", principal);
        if (const auto proc = luban::journal::ops::proc(); !proc.empty()) platform::set_env_variable("XLINGS_OPS_PARENT", proc);
    }

    // Told once per version, not once per command -- see
    // show_upgrade_notice_once_. `self`/`interface` are excluded: `self
    // doctor`/`self update` report the same fact as part of their own job,
    // and `interface` is a machine's NDJSON stream, not a person's terminal.
    // No `--version`/`-h` check needed here: the loop above only assigns
    // `cmd` from an argument that does NOT start with `-`, so `cmd` can
    // never hold either of those (and `cmd.empty()` already covers a bare
    // `xlings` with no command at all).
    // A home config xlings cannot read is one failure domain: every command
    // still runs, and every command says what falls back and the fix --
    // never silently, which is how a corrupt file used to look like an
    // empty home. `self doctor` reports it as its own finding.
    if (!(cmd == "self" && fargc > 2 && std::string_view(fargv[2]) == "doctor") && cmd != "interface") {
        if (auto found = home_health::quick_problems(Config::paths().homeDir); !found.empty())
            log::warn("{}", home_health::summary(Config::paths().homeDir, found));
        // The home's xlings.toml likewise (XT-3, XT-24): its settings are not applied, and why.
        if (auto broken = Config::home_declaration_error())
            log::warn("{}; the home's settings come from its .xlings.json until that line is fixed", broken->why);
    }

    // Special: subos, self, script need raw argc/argv
    if (fargc >= 2) {
        // Where a change goes (design 2026-10-21 §3.0): this xlings's
        // situation -- host, sandbox, machine, a system booted as itself; the
        // owner, the system's administrator, a user's view; which store -- and
        // what the command touches decide it in one table
        // (xlings.subos.situation). Help changes nothing: it was answered above.
        {
            std::vector<std::string> words;
            for (int i = 1; i < fargc; ++i) words.emplace_back(fargv[i]);
            if (const int rc = route_(words, argc, argv); rc >= 0) return rc;
            std::vector<std::string> bare;
            for (const auto& w : words)
                if (!w.starts_with("-") || !bare.empty()) bare.push_back(w);
            if (const int rc = project_refusal_(bare); rc >= 0) return rc;
            if (const int rc = environment_refusal_(bare); rc >= 0) return rc;
        }

        // index — positional dispatch like subos/self, so it validates the
        // same way and never reaches the cmdline builder's package semantics.
        if (cmd == "index") {
            const std::array<std::string_view, 1> path{cmd};
            if (const auto* command = spec::find(path)) {
                std::vector<std::string_view> manualArgs;
                for (int i = 2; i < fargc; ++i) manualArgs.emplace_back(fargv[i]);
                if (auto validated = spec::validate_manual_argv(*command, manualArgs);
                    !validated)
                    return usage_error_(validated.error());
            }
            std::string sub = fargc > 2 ? fargv[2] : "list";
            if (sub == "ls") sub = "list";
            if (sub == "list") {
                std::string filter;
                bool asJson = false;
                for (int i = 3; i < fargc; ++i) {
                    std::string_view a{fargv[i]};
                    if (a == "--json") asJson = true;
                    else if (!a.starts_with('-')) filter = std::string(a);
                }
                return xim::cmd_index_list(filter, asJson, stream);
            }
            if (sub == "use") {
                return xim::cmd_index_use(fargc > 3 ? fargv[3] : "",
                                          fargc > 4 ? fargv[4] : "", stream);
            }
            if (sub == "check") {
                std::string target;
                bool asJson = false;
                for (int i = 3; i < fargc; ++i) {
                    std::string_view a{fargv[i]};
                    if (a == "--json") asJson = true;
                    else if (!a.starts_with('-')) target = std::string(a);
                }
                return xim::cmd_index_check(target, asJson, stream);
            }
            log::error("unknown subcommand for `xlings index`: {}", sub);
            return 2;
        }

        const bool plumbing = cmd == "subos" && fargc >= 3 && std::string_view(fargv[2]).starts_with("__");
        if ((cmd == "subos" && !plumbing) || cmd == "self" || cmd == "profile") {
            const std::array<std::string_view, 1> path{cmd};
            if (const auto* command = spec::find(path)) {
                std::vector<std::string_view> manualArgs;
                for (int i = 2; i < fargc; ++i) manualArgs.emplace_back(fargv[i]);
                if (auto validated = spec::validate_manual_argv(
                        *command, manualArgs); !validated)
                    return usage_error_(validated.error());
            }
        }

        // The agent contract (design §13.3): nothing waits for input. An
        // interactive shell is the one subos entry that does by design, so an
        // agent is pointed at the form that does not -- decided here, at the
        // interaction surface, never inside the core.
        if (cmd == "subos" && agent_mode && fargc >= 4
            && std::string_view(fargv[2]) == "use") {
            bool non_interactive = false;
            for (int i = 3; i < fargc; ++i) {
                std::string_view a{fargv[i]};
                if (a == "--cmd" || a.starts_with("--cmd=") || a == "--shell"
                    || a.starts_with("--shell=") || a == "--global")
                    non_interactive = true;
            }
            if (!non_interactive) {
                std::string name;
                for (int i = 3; i < fargc && name.empty(); ++i)
                    if (fargv[i][0] != '-') name = fargv[i];
                if (name.empty()) name = "default";
                diag::emit({
                    .code    = "subos.interactive_in_agent_mode",
                    .summary = "`subos use` without --cmd opens an interactive shell, "
                               "and in agent mode nothing waits for input",
                    .actions = { { "run a command in it", std::format("xlings subos exec {} -- xlings list", name) },
                                 { "keep a session", std::format("xlings subos start {}", name) } },
                });
                return 2;
            }
        }
        if (cmd == "subos") return subos::run(fargc, fargv.data(), stream);
        // `self doctor --isolation`: what this host can isolate with, and the
        // one root repair (design §20). Answered by the SubOS adapter.
        if (cmd == "self" && fargc >= 3 && std::string_view(fargv[2]) == "doctor") {
            bool isolation = false, fix = false, yes = false, json = false;
            for (int i = 3; i < fargc; ++i) {
                std::string_view a{fargv[i]};
                if (a == "--isolation") isolation = true;
                else if (a == "--fix") fix = true;
                else if (a == "--json") json = true;
            }
            for (int i = 1; i < argc; ++i) {
                std::string_view a{argv[i]};
                if (a == "-y" || a == "--yes") yes = true;
            }
            if (isolation) return subos::sandbox::doctor_isolation(fix, yes, json, stream);
        }
        if (cmd == "self") return xself::run(fargc, fargv.data(), stream);
        if (cmd == "profile") return run_profile_(fargc, fargv.data(), stream);
        if (cmd == "script") {
            if (fargc < 3) {
                ui::print_usage("xlings script <script-file> [args...]");
                return 1;
            }
            namespace fs = std::filesystem;
            fs::path scriptFile = fargv[2];
            std::vector<std::string> args;
            for (int i = 3; i < fargc; ++i) args.emplace_back(fargv[i]);
            auto ctx = xim::make_execution_context({
                .xpkg_dir = Config::paths().dataDir / "xpkgs",
                .args = std::move(args),
            });
            auto execResult = xim::lua_boundary::create_executor(scriptFile, ctx);
            if (!execResult) {
                log::error("failed to load script: {}", execResult.error());
                return 1;
            }
            auto result = execResult->run_script(ctx);
            if (!result.success) {
                log::error("script error: {}", result.error);
                return 1;
            }
            return 0;
        }
    }

    // The actions of the commands the parser runs, by their path in the one
    // declared tree (src/cli/spec.cpp, design 2026-11-27 §22.3 item 2): the
    // options and arguments they read are the declaration's, so the parse,
    // the help, the completion and the agent's sheet cannot disagree with them.
    std::map<std::string_view, std::function<int(const cmdline::ParsedArgs&)>> actions;
    // install
    actions["install"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::vector<std::string> targets;
        for (std::size_t i = 0; i < args.positional_count(); ++i) {
            auto t = args.positional(i);
            if (!t.empty()) targets.emplace_back(t);
        }
        // Friendly hint: `install` treats every positional as an
        // independent target (multi-package semantic). If the user
        // wrote two args where the first looks like a bare package
        // name and the second looks version-like, they probably
        // meant the combined `name@version` form (single package),
        // which is the convention the rest of the CLI follows.
        if (targets.size() == 2
            && targets[0].find('@') == std::string::npos
            && !targets[1].empty()
            && (std::isdigit(static_cast<unsigned char>(targets[1][0]))
                || targets[1] == "latest"))
        {
            log::warn("install: each positional is a separate package; "
                      "did you mean `{}@{}` (single package) instead "
                      "of two packages '{}' and '{}'?",
                      targets[0], targets[1], targets[0], targets[1]);
        }

        const bool reconfig = args.is_flag_set("reconfig");
        // --from <dir>: absolute, so a forwarded install (a domain,
        // the system layer) reads the same directory.
        std::string from;
        if (auto dir = args.value("from")) from = std::filesystem::absolute(std::string(*dir)).lexically_normal().string();
        if (args.is_flag_set("system"))
            return install_into_system_layer_(targets, args.is_flag_set("yes"), reconfig, from);
        // --subos <name> (design §9; remove already had it): act on
        // that subos, set the way `subos runtime` does -- the override
        // recomputes the cached paths, the variable is what the
        // activation path re-reads.
        // The project's own subos (`--subos _` inside a project) is
        // where this command already acts.
        if (auto named = args.value("subos"); named && !Config::names_project_subos(*named)) {
            const std::string name(*named);
            if (name.empty() || !std::filesystem::is_directory(Config::subos_dir(name))) {
                log::error("no subos named '{}' (xlings subos list)", name);
                return 1;
            }
            // A Luban system in a prefix domain installs where it lives
            // (part 3 §3.4): into its domain's store, at its paths.
            std::vector<std::string> forwarded{"install"};
            forwarded.insert(forwarded.end(), targets.begin(), targets.end());
            forwarded.insert(forwarded.end(), {"--subos", name});
            if (args.is_flag_set("yes")) forwarded.push_back("-y");
            if (reconfig) forwarded.push_back("--reconfig");
            if (args.is_flag_set("use")) forwarded.push_back("--use");
            if (!from.empty()) forwarded.insert(forwarded.end(), {"--from", from});
            if (auto rc = run_in_domain_(name, forwarded)) return *rc;
            platform::set_env_variable("XLINGS_ACTIVE_SUBOS", name);
            (void)Config::set_active_subos_override(name);
        }
        if (!from.empty()) {
            if (auto used = xim::use_bundle(from); !used) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = used.error(),
                    .recoverable = true,
                    .hint = "a directory written by `xlings download <package>... --to <dir> --with-index`",
                });
                return 1;
            }
        }
        if (targets.empty()) return install_from_project_config_(stream, reconfig);

        bool yes = args.is_flag_set("yes");
        bool global = args.is_flag_set("global");
        bool useAfter = args.is_flag_set("use");
        return xim::cmd_install(targets, yes, false, stream, global,
                                /*cancel=*/nullptr, /*dryRun=*/false,
                                useAfter, /*allInStore=*/nullptr,
                                reconfig);
    };
    // download -- what an install needs, into a directory a machine
    // without a network installs from (install --from)
    actions["download"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::vector<std::string> targets;
        for (std::size_t i = 0; i < args.positional_count(); ++i) {
            auto t = args.positional(i);
            if (!t.empty()) targets.emplace_back(t);
        }
        return xim::cmd_download(targets, std::string(args.value("to").value_or("")),
                                 args.is_flag_set("with-index"),
                                 args.value("host").value_or(""), stream);
    };
    // remove
    // `-g` mirrors install's. Without it, a package installed with
    // `install -g` from inside a project could not be removed from inside
    // that project at all: remove resolved the project subos, found the
    // package registered in the home's, and there was no way to say
    // otherwise. Scope has to be expressible on both halves of a
    // reversible pair, or the pair is not reversible.
    actions["remove"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        if (args.is_flag_set("global")) {
            Config::set_force_global_scope(true);
        }
        // `remove <package> [version]` takes one package. A second word that
        // is an installed package and not a version of the first is a second
        // package (#754): read as a version, it removed "ripgrep@gh" and
        // answered that it was not found. Said as a usage error, with the two
        // ways to say what was meant.
        if (args.positional_count() == 2) {
            const auto first = std::string(args.positional(0));
            const auto bare_ = [](std::string word) {
                word = word.substr(0, word.find('@'));
                const auto colon = word.find(':');
                return colon == std::string::npos ? word : word.substr(colon + 1);
            };
            const auto second = bare_(std::string(args.positional(1)));
            const auto& db = Config::versions();
            if (first.find('@') == std::string::npos && db.contains(second)
                && !xvm::has_version(db, bare_(first), second)) {
                return usage_error_({
                    .message = std::format(
                        "'{0}' is an installed package, not a version of {1}; remove takes one package: "
                        "`xlings remove {1}` and `xlings remove {0}`, or one version: `xlings remove {1}@<version>`",
                        second, first),
                    .command = "xlings remove"});
            }
        }
        std::string target;
        if (!parse_target_spec_(args, target)) return 1;
        bool yes = args.is_flag_set("yes");
        if (auto bound = args.value("older-than")) {
            return xim::cmd_remove_older_than(target, std::string(*bound), yes,
                                              args.is_flag_set("dry-run"), stream);
        }
        if (args.is_flag_set("dry-run")) {
            log::error("--dry-run goes with --older-than");
            return 1;
        }
        // Separate from `yes`, deliberately. `-y` says "do not ask me",
        // which is a statement about prompting; breaking a dependency
        // link is a different decision and a scripted `remove -y`
        // should still be stopped by it.
        bool force = args.is_flag_set("force");
        bool all = args.is_flag_set("all");
        // --subos names one subos directly; --all-subos means every
        // subos that references the target ("*"); neither means "act
        // on the current subos" (nullopt), the pre-existing default.
        // --subos wins if both are somehow given.
        std::optional<std::string> subosScope;
        if (auto named = args.value("subos")) {
            subosScope = *named;
            std::vector<std::string> forwarded{"remove", target, "--subos", std::string(*named)};
            if (yes) forwarded.push_back("-y");
            if (force) forwarded.push_back("--force");
            if (all) forwarded.push_back("--all");
            if (auto rc = run_in_domain_(std::string(*named), forwarded)) return *rc;
        } else if (args.is_flag_set("all-subos")) {
            subosScope = "*";
        }
        return xim::cmd_remove(target, yes, stream, force, all, subosScope);
    };
    // update
    actions["update"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::string target;
        if (args.positional_count() > 0) {
            if (!parse_target_spec_(args, target)) return 1;
        }
        bool yes = args.is_flag_set("yes");
        return xim::cmd_update(target, yes, stream);
    };
    // search
    actions["search"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        const auto category = args.value("category").value_or("");
        if (args.positional(0).empty() && category.empty()) {
            log::error("xlings search <keyword>, or --category <name>");
            return 2;
        }
        return xim::cmd_search(std::string(args.positional(0)), stream, std::string(category));
    };
    // list
    actions["list"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::string filter;
        if (args.positional_count() > 0)
            filter = std::string(args.positional(0));
        bool show_all = args.is_flag_set("all");
        return xim::cmd_list(filter, stream, show_all);
    };
    // info
    actions["info"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::string target;
        if (!parse_target_spec_(args, target)) return 1;
        return xim::cmd_info(target, stream,
                             args.is_flag_set("all-versions"));
    };
    // why — the resolution record, read back
    actions["why"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        return xim::cmd_why(args.value("package").value_or(""),
                            args.value("dep").value_or(""), stream);
    };
    // use — accepts both `<name> <ver>` (legacy form) and `<name>@<ver>`
    // (one-shot form, matching install/remove). Bare `<name>` LISTS —
    // always, at any candidate count — and switches only when a version
    // is named, or when the user picks one from the inline selector that
    // `xlings config --interactive true` turns on. It used to switch
    // silently when the count happened to be 1, which made one command
    // mean two things depending on state the user could not see; see
    // xvm::cmd_use_by_name. `--all` widens the candidate set to the
    // global view (every version every subos has ever installed).
    actions["use"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        if (args.is_flag_set("global")) Config::set_force_global_scope(true);
        auto n = args.positional_count();
        if (n == 0) {
            log::error("missing target argument");
            return 1;
        }
        if (n > 2) {
            log::error("too many positional arguments (expected 1 or 2, got {})", n);
            log::error("  hint: use `<name>@<version>` or `<name> <version>`");
            return 1;
        }
        bool show_all = args.is_flag_set("all");
        bool strict = args.is_flag_set("strict");
        auto first = std::string(args.positional(0));
        // Activation is a use site of the package's configuration:
        // one derived from host facts that changed is made again
        // (xpkg host_facts).
        const auto activated = [&stream](const std::string& name, int rc) {
            if (rc == 0) xim::reconcile_host_facts({}, name, stream);
            return rc;
        };
        if (n == 1) {
            auto at = first.find('@');
            if (at == std::string::npos)
                return activated(first, xvm::cmd_use_by_name(first, stream, show_all,
                                                             strict));
            return activated(first.substr(0, at),
                             xvm::cmd_use(first.substr(0, at),
                                          first.substr(at + 1), stream, strict));
        }
        // n == 2: must be `<name> <version>`
        if (first.find('@') != std::string::npos) {
            auto bare = first.substr(0, first.find('@'));
            log::error("ambiguous target: '{}' already includes "
                       "@<version>, but a separate version '{}' was "
                       "also given", first,
                       std::string(args.positional(1)));
            log::error("  hint: pick one of `{}` or `{} {}`",
                       first, bare, std::string(args.positional(1)));
            return 1;
        }
        return activated(first, xvm::cmd_use(first, std::string(args.positional(1)),
                                             stream, strict));
    };
    // config
    actions["config"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        return cmd_config_(args, stream);
    };
    // interface — programmatic JSON API (NDJSON over stdio).
    // See docs/plans/2026-04-25-interface-api-v1.md for full protocol spec.
    actions["interface"] = [&stream, tui_listener, &registry](const cmdline::ParsedArgs& args) -> int {
        return interface::run(args, stream, tui_listener, registry);
    };

    auto app = make_app_([&actions](cmdline::App& command, std::string_view path) {
        if (const auto found = actions.find(path); found != actions.end()) (void)command.action(found->second);
    });
    // argv, with a sentinel where an optional value was omitted.
    auto rewritten = inject_omitted_values_(argc, argv);
    std::vector<char*> rw;
    rw.reserve(rewritten.size());
    for (auto& a : rewritten) rw.push_back(a.data());
    return app.run(static_cast<int>(rw.size()), rw.data());
}

// Top-level catch: any uncaught std::exception (most commonly
// std::filesystem::filesystem_error from a missing error_code overload, but
// also out-of-memory, invalid_argument from JSON parsing, etc.) would
// otherwise propagate out of main() and trigger std::terminate(). On Windows,
// terminate() does not flush stdio buffers, so any log::error already queued
// is lost — CI sees a silent non-zero exit. Convert to a logged error + a
// non-zero return so the user always sees what went wrong.
//
// It wraps the WHOLE dispatch, and that is the point of the split.
//
// This used to be a `try` opened two thirds of the way down `run()`, after
// the command had already been read -- and `subos`, `self` and `profile` are
// dispatched BEFORE that point, from the hand-rolled branch that reads argv
// directly. Three entire subtrees were therefore outside the handler whose
// comment claimed to cover everything, and the gap was not theoretical:
// `self doctor --fix` on a read-only home threw from the home-config writer,
// found no handler, and aborted with SIGABRT after printing a full report
// (issue #583). A handler that lives in the caller cannot be outrun by a
// dispatch decision made in the callee.
namespace {

// A project whose declaration is still the .xlings.json a person wrote, after a command wrote its
// scope (design 2026-12-11 §5.3; XT-27 to XT-29): xlings.toml is written from it, once, and the
// state of its local environment is brought to `<project>/.xlings/`; a key xlings.toml has no
// place for converts nothing and is named. With both files, the note that .xlings.json is no
// longer read, once per project and difference.
void bring_project_forward_() {
    namespace fs = std::filesystem;
    if (!Config::has_project_config()) return;
    const auto project = Config::project_dir();
    const view::ProjectPlace place{project};
    const auto legacy = place.legacy_declaration();
    const auto toml = place.declaration();
    std::error_code ec;
    if (!fs::is_regular_file(legacy, ec)) return;
    nlohmann::json person;
    try {
        person = nlohmann::json::parse(platform::read_file_to_string(legacy.string()), nullptr, false);
    } catch (...) {
        return;
    }
    if (!person.is_object()) return;
    // Both files, said once per project and per difference of the two workspaces.
    const auto both_id = [&](const nlohmann::json& ours) {
        return std::format("legacy-project:{}:{}", project.string(),
                           std::hash<std::string>{}(person.value("workspace", nlohmann::json::object()).dump()
                                                    + "|" + ours.dump()));
    };
    if (!Config::project_declaration_legacy()) {
        auto declared = view::read(toml);
        if (!declared) return;
        const auto theirs = person.value("workspace", nlohmann::json::object());
        const auto ours = declared->settings.value("workspace", nlohmann::json::object());
        const auto id = both_id(ours);
        if (Config::hint_seen(id)) return;
        Config::mark_hint_seen(id);
        std::vector<diag::Fact> facts{ { "delete it", "once nobody on the project uses an xlings older than this one" } };
        if (theirs != ours) {
            std::string differ;
            for (auto it = theirs.begin(); it != theirs.end(); ++it)
                if (!ours.contains(it.key()) || ours[it.key()] != *it) differ += (differ.empty() ? "" : ", ") + it.key();
            for (auto it = ours.begin(); it != ours.end(); ++it)
                if (!theirs.contains(it.key())) differ += (differ.empty() ? "" : ", ") + it.key();
            facts.push_back({ "the two workspaces differ in", differ });
        }
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "scope.legacy_project_file",
            .summary = ".xlings.json is no longer read here: xlings.toml is this project's declaration",
            .source  = Config::display_path(legacy),
            .facts   = std::move(facts),
        });
        return;
    }
    auto text = view::from_legacy(person);
    if (!text) {
        const auto id = std::format("legacy-unmapped:{}:{}", project.string(), text.error());
        if (Config::hint_seen(id)) return;
        Config::mark_hint_seen(id);
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "scope.legacy_project_file",
            .summary = std::format("xlings.toml is not written: '{}' in .xlings.json has no place in it, so "
                                   ".xlings.json stays this project's declaration", text.error()),
            .source  = Config::display_path(legacy),
        });
        return;
    }
    // The local environment's state, at its place in the new layout (the one an unnamed project
    // has): the selections and records of .xlings/subos/<n>/.xlings.json, and an older client's
    // `versions`, are the project state's (.xlings/.xlings.json); the directory is the project's
    // own (.xlings/subos/_/).
    const auto local = view::legacy_local_name(person);
    const auto state = place.state();
    const auto read_object = [&](const fs::path& file) -> std::optional<nlohmann::json> {
        if (!fs::is_regular_file(file, ec)) return nlohmann::json::object();
        try {
            auto j = nlohmann::json::parse(platform::read_file_to_string(file.string()), nullptr, false);
            if (j.is_object()) return j;
        } catch (...) {
        }
        return std::nullopt;   // could not read is never empty: left as it is
    };
    auto own = read_object(place.state_file());
    if (!own) return;
    bool changed = false;
    if (!local.empty() && local != "_" && fs::is_directory(place.environment(local), ec)) {
        // An unnamed environment already there: only its empty skeleton gives way (a command made
        // its directories); one with anything in it is the person's to decide, and nothing moves.
        if (fs::exists(place.environment("_"), ec)) {
            for (auto it = fs::recursive_directory_iterator(place.environment("_"), ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                if (!it->is_directory(ec)) return;
            if (ec) return;
            fs::remove_all(place.environment("_"), ec);   // subos-remove-all-ok: an empty skeleton, no file in it (checked above)
            if (ec) return;
        }
        auto named = read_object(place.environment(local) / ".xlings.json");
        if (!named) return;
        for (auto it = named->begin(); it != named->end(); ++it)
            if (!own->contains(it.key())) {
                (*own)[it.key()] = *it;
                changed = true;
            }
    }
    if (person.contains("versions") && person["versions"].is_object() && !own->contains("versions")) {
        (*own)["versions"] = person["versions"];
        changed = true;
    }
    if (changed) {
        fs::create_directories(state, ec);
        platform::write_file_atomic(place.state_file().string(), own->dump(2) + "\n");
    }
    if (!local.empty() && local != "_" && fs::is_directory(place.environment(local), ec)) {
        fs::rename(place.environment(local), place.environment("_"), ec);
        if (ec) return;   // not brought forward: the next writing command tries again
    }
    platform::write_file_atomic(toml.string(), *text);
    // Its programs are on PATH as every project's are (a named one's were not, #764).
    Config::reload_state();
    (void)xself::sync_shim_tables();
    // What it says now is what the note beside it would say next time.
    if (auto written = view::read(toml)) Config::mark_hint_seen(both_id(written->settings.value("workspace", nlohmann::json::object())));
    diag::emit({
        .level   = diag::Level::Note,
        .code    = "scope.legacy_project_file",
        .summary = "xlings.toml is written from .xlings.json; it is this project's declaration now",
        .source  = Config::display_path(toml),
        .facts   = { { ".xlings.json", "no longer read; delete it once nobody on the project uses an older xlings" } },
    });
}

}  // namespace

void after_command(int argc, char* argv[]) {
    // The words of the command, without the global options before it.
    std::vector<std::string_view> words;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a{argv[i]};
        if (words.empty() && a.starts_with("-")) {
            if (a == "--ui-mode" || a == "--mirror" || a == "--lang") ++i;
            continue;
        }
        words.push_back(a);
    }
    if (words.empty() || changes_nothing_(words)) return;
    const auto cmd = words[0];
    if (cmd == "self" || cmd == "interface" || (cmd == "config" && words.size() == 1)) return;
    // A session's exit code is the program's that ran in it, not a sign the
    // home changed.
    if (cmd == "subos" && words.size() > 1
        && (words[1] == "use" || words[1] == "exec" || words[1] == "start" || words[1] == "stop"))
        return;
    if ((cmd == "install" || cmd == "use" || cmd == "remove")
        && std::ranges::none_of(words, [](std::string_view w) { return w == "-g" || w == "--global"; })) {
        try {
            bring_project_forward_();
        } catch (...) {
        }
    }
    try {
        show_upgrade_notice_once_();
    } catch (...) {
    }
    // A newer xlings (#425, design 2026-11-27 §9.2): a person's terminal
    // only -- an agent or a program reads it as `update`'s event.
    bool agent = false;
    if (const char* v = std::getenv("XLINGS_AGENT_MODE"); v && std::string_view(v) == "1") agent = true;
    for (int i = 1; i < argc; ++i) if (std::string_view(argv[i]) == "--agent") agent = true;
    try {
        show_update_notice_once_(agent);
    } catch (...) {
    }
}

int run_guarded_(int argc, char* argv[]);

int run(int argc, char* argv[]) {
    const int rc = run_guarded_(argc, argv);
    luban::journal::ops::end(rc);
    return rc;
}

int run_guarded_(int argc, char* argv[]) {
    try {
        return dispatch_(argc, argv);
    } catch (const std::filesystem::filesystem_error& e) {
        log::error("filesystem error: {}", e.what());
        if (!e.path1().empty()) log::error("  path: {}", e.path1().string());
        // "Report this" is wrong advice for a permission error, and this
        // handler now sees them: widening its reach to `subos`/`self`/
        // `profile` brought in the read-only home, where the right next step
        // is a writable location, not a bug report. Telling a user their
        // read-only mount is our defect wastes their time and ours.
        // A path past what the system accepts is said as that, not as a
        // defect (design mcpp 2026-10-16 §14 X6): on Windows without
        // LongPathsEnabled every path is limited to 259 characters.
        const auto longest = std::max(e.path1().native().size(), e.path2().native().size());
        if (e.code() == std::errc::filename_too_long || (platform::is_windows && longest >= 260)) {
            log::error("  the path is too long ({} characters) for this system", longest);
            log::error("  hint: {}", platform::is_windows
                ? "enable long paths (HKLM\\SYSTEM\\CurrentControlSet\\Control\\FileSystem LongPathsEnabled = 1), "
                  "or use a shorter XLINGS_HOME"
                : "use a shorter XLINGS_HOME");
        } else if (e.code() == std::errc::permission_denied
            || e.code() == std::errc::read_only_file_system) {
            log::error("  hint: this path is not writable — check the "
                       "permissions on it, or point XLINGS_HOME at a "
                       "location this user can write");
        } else {
            log::error("  hint: this is likely a bug; please report at "
                       "https://github.com/openxlings/xlings/issues");
        }
        return 1;
    } catch (const std::exception& e) {
        log::error("internal error: {}", e.what());
        log::error("  hint: this is likely a bug; please report at "
                   "https://github.com/openxlings/xlings/issues");
        return 1;
    } catch (...) {
        log::error("internal error: unknown exception");
        return 1;
    }
}

}
