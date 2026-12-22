// The command line's renderers: data events to the terminal, questions through the Asker, the
// upgrade and update notices (split from cli.cpp by responsibility).
module xlings.cli;

import xlings.core.xim.lua_boundary;
import luban.subos.door.worker;
import xlings.core.xim.hook_context;
import std;
import mcpplibs.cmdline;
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
import xlings.terminal.uimode;
import xlings.core.owner_commands;
import xlings.terminal.theme;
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
import xlings.terminal.palette;
import xlings.terminal.glyph;

namespace xlings::cli {

// ─── EventStream consumer: a data event to its screen (xlings.ui:view) ───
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
// Anything NOT on this list and without a screen is one the user never
// sees. `subos new --from` shipped in exactly that state.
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

void dispatch_data_event(const DataEvent& e) {
    const ui::Words words{.more_of = [](std::string_view subos) { return owner::command("status", subos); }};
    if (ui::show_event(e, words) || kind_is_interface_only_(e.kind)) return;
    // A screen with no renderer is a screen the user never sees, and at `debug` nobody finds out:
    // `subos new --from` shipped in exactly this state. A warning rather than an error: it is a gap of
    // this frontend, not a failed command.
    log::warn("no renderer for '{}' -- this screen was dropped; please report it", e.kind);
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
        log::caution("xlings {}: {}{}", Info::VERSION, a.summary, a.fixed_in.empty() ? std::string{} : " · fixed in " + a.fixed_in);
        log::next("xlings self update");
        Config::mark_advisory_said(a.id, day);
    }
    const auto newer = update_notice::pending();
    if (!newer) return;
    if (!asked) {
        if (!Config::update_notice() || !update_notice::notice_due(Config::update_notice_said(), today, false)) return;
        Config::mark_update_notice_said(day);
    }
    log::next("xlings self update", std::format("xlings {} is available, this is {}", *newer, Info::VERSION));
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
            d.facts.push_back({ "needs", p.what });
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
        ui::before_question();
        auto result = ui::confirm(p.question, defaultYes);
        ui::after_question();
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
