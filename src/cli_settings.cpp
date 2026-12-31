// The command line's settings: global options, `config`, `profile` and the theme (split from cli.cpp
// by responsibility).
module xlings.cli;

import xlings.core.xim.lua_boundary;
import luban.subos.door.worker;
import xlings.core.xim.hook_context;
import std;
import xlings.core.view.envs;
import mcpplibs.mwrap.libc.macros;
import mcpplibs.cmdline;
import mcpplibs.xpkg.executor;
import xlings.core.config;
import xlings.core.home;
import xlings.core.home_identity;
import xlings.core.environment_ops;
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
import xlings.terminal;
import xlings.runtime;
import xlings.ui;
import mcpplibs.cliui.theme.json;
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

using mcpplibs::mwrap::libc::macros::stdout;
using mcpplibs::mwrap::libc::macros::stderr;

namespace xlings::cli {

namespace glyph = mcpplibs::cliui::glyph;
namespace theme = mcpplibs::cliui::theme;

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
// The sentinel `inject_omitted_values_` puts where a value was left out: kValueOmitted (cli.cppm).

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
        pick.question = std::format("Which {}?", setting.label);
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
// `config --env/--prepend-env/--unset-env/--envs` (design 2026-12-11 §5.7, D4): a home environment's
// variables, kept in its content file and applied by its presenter; -1 when none of them is asked.
int config_envs_(const mcpplibs::cmdline::ParsedArgs& args) {
    const auto set = args.value("env"), prepend = args.value("prepend-env"), unset = args.value("unset-env");
    const bool list = args.is_flag_set("envs");
    if (!set && !prepend && !unset && !list) return -1;
    // The environment: named, else the shell's (-g, or outside a project). A project's variables
    // are its declaration's, which a command does not write (D3).
    const bool inProject = Config::has_project_config() && !args.value("subos") && !args.is_flag_set("global");
    if (inProject && (set || prepend || unset)) {
        log::error("a project's variables are declared in its xlings.toml ([envs]); this command does not write it");
        log::error("  hint: edit [envs] there, then `xlings install`; or -g for the SubOS the shell is in");
        return 1;
    }
    const auto dir = args.value("subos") ? Config::subos_dir(std::string(*args.value("subos")))
                   : inProject           ? Config::subos_scope().root
                                         : Config::global_subos_dir();
    const auto subos = args.value("subos") ? std::string(*args.value("subos")) : dir.filename().string();
    const auto write = [&](std::string_view spec, bool front) -> int {
        const auto eq = spec.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            log::error("{} is not NAME=VALUE", spec);
            return 2;
        }
        const std::string name(spec.substr(0, eq)), value(spec.substr(eq + 1));
        const nlohmann::json v = front ? nlohmann::json{{"prepend", value}} : nlohmann::json(value);
        if (auto done = view::envs::write_env(dir, name, v); !done) {
            log::error("{}", done.error());
            return 1;
        }
        log::result("{} {} in subos {}", front ? "prepended to" : "set", name, subos);
        return 0;
    };
    if (set) if (const int rc = write(*set, false); rc != 0) return rc;
    if (prepend) if (const int rc = write(*prepend, true); rc != 0) return rc;
    if (unset) {
        if (auto done = view::envs::write_env(dir, *unset, nullptr); !done) {
            log::error("{}", done.error());
            return 1;
        }
        log::result("unset {} in subos {}", *unset, subos);
    }
    if (list) {
        const auto table = inProject ? view::envs::table() : view::envs::table_of_env(dir);
        if (table.empty()) log::println("subos {} sets no variables", subos);
        for (const auto& v : table) {
            const auto from = v.source == "user" ? std::string("set here")
                                                 : std::format("from {}", v.providers.empty() ? std::string("a package") : v.providers.front());
            log::println("{} {} {}  ({})", v.name, v.op == "prepend" ? "+=" : "=", v.value, from);
        }
    }
    return 0;
}

int cmd_config_(const mcpplibs::cmdline::ParsedArgs& args, EventStream& stream) {
    if (const int rc = config_envs_(args); rc >= 0) return rc;
    // Edits are collected rather than applied, then replayed against the
    // document `update_home_config` re-reads under the state lock. Applying
    // them to a copy read here instead would write back every *other* key as
    // it looked before an install that finished in the meantime -- see
    // core/home_config.cppm. Validation and the user-facing logging stay out
    // here so a rejected argument never reaches the lock.
    std::vector<std::function<void(nlohmann::json&)>> edits;
    std::vector<std::string> settings;   // what they come to, said once they are written

    // A setting the home's xlings.toml declares comes before the one this would write (XT-3, XT-7):
    // written, it would not take effect, so nothing is.
    for (const auto& [flag, key] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
             {"lang", "lang"}, {"mirror", "mirror"}, {"ui-mode", "uiMode"}, {"theme", "theme"}, {"icons", "icons"}, {"hook-boundary", "hook_boundary"}, {"interactive", "tui"}}) {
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
        settings.push_back(std::format("lang = {}", value));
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
        settings.push_back(std::format("mirror = {}", value));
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
                .current = std::string(ui::to_string(ui::frontend().mode())),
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
        settings.push_back(std::format("uiMode = {}", value));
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
                for (const auto& e : luban::platform::dir_entries(dir)) {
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
                        for (const auto& e : luban::platform::dir_entries(dir)) {
                            if (e.path().extension() == ".json")
                                known.push_back(e.path().stem().string());
                        }
                    }
                    std::ranges::sort(known.begin() + 1, known.end());
                    diag::emit({
                        .code    = "cli.bad_theme",
                        .summary = std::format("'{}' is not a theme this home has",
                                               value),
                        .source  = probe.empty() ? std::string{}
                                                 : Config::display_path(probe),
                        .facts   = { diag::listed("available", known, known.size()),
                                     { "or a file", "the path of a theme's .json" } },
                        .actions = { { "see them", "xlings config --theme list" } },
                        .nothingChanged = true,
                    });
                    return 2;
                }
            }
            edits.push_back([value](nlohmann::json& j) { j["theme"] = value; });
            settings.push_back(std::format("theme = {}", value));
        }
    }

    // --icons <SET>: over the theme's own (docs/specs/themes.md §10).
    if (auto icons = args.value("icons")) {
        std::string value(*icons);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "icons", .label = "icons",
                .values = { "auto", "line", "block", "ascii" },
                .current = Config::icons().empty() ? "auto" : Config::icons(),
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        if (value != "auto" && !glyph::set_from_name(value)) {
            diag::emit({
                .code    = "cli.bad_icons",
                .summary = std::format("'{}' is not an icon set", value),
                .facts   = { { "valid", "auto, line, block, ascii" } },
                .actions = { { "set one", "xlings config --icons auto" } },
                .nothingChanged = true,
            });
            return 2;
        }
        edits.push_back([value](nlohmann::json& j) { j["icons"] = value; });
        settings.push_back(std::format("icons = {}", value));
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
        settings.push_back(std::format("tui.interactive = {}", value));
    }

    // --hook-boundary <WORD>: whether the hooks of packages are held to what they are for (D343).
    if (auto boundary = args.value("hook-boundary")) {
        std::string value(*boundary);
        if (value == kValueOmitted) {
            int rc = 0;
            auto picked = choose_setting_value_(stream, {
                .key = "hook-boundary", .label = "what hooks may write",
                .values = { "held", "off" },
                .current = Config::hook_boundary().empty() ? "held" : Config::hook_boundary(),
            }, &rc);
            if (!picked) return rc;
            value = *picked;
        }
        if (value != "held" && value != "off") {
            diag::emit({
                .code    = "cli.bad_hook_boundary",
                .summary = std::format("'{}' is neither held nor off", value),
                .facts   = { { "held", "a package's hooks write what they are for, and nothing else" },
                             { "off", "they write what you may write" },
                             { "for one command", "XLINGS_HOOK_BOUNDARY=off in front of it" } },
                .actions = { { "set one", "xlings config --hook-boundary held" } },
                .nothingChanged = true,
            });
            return 2;
        }
        edits.push_back([value](nlohmann::json& j) { j["hook_boundary"] = value; });
        settings.push_back(std::format("hook_boundary = {}", value));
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
        settings.push_back(std::format("updateNotice = {}", value));
    }

    // --index-ttl <SECONDS>: how long after an index check `update <package>` and an install's
    // refresh take the index as current (design 2026-12-14 D101). 600 by default; 0 checks every time.
    if (auto ttl = args.value("index-ttl")) {
        const std::string value(*ttl);
        int seconds = -1;
        const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), seconds);
        if (value.empty() || ec != std::errc{} || end != value.data() + value.size() || seconds < 0) {
            diag::emit({
                .code    = "cli.bad_index_ttl",
                .summary = std::format("'{}' is not a number of seconds", value),
                .actions = { { "set one", "xlings config --index-ttl 600" } },
            });
            return 2;
        }
        edits.push_back([seconds](nlohmann::json& j) { j["indexRefreshTtl"] = seconds; });
        settings.push_back(std::format("indexRefreshTtl = {}", seconds));
    }

    // --runtime <glibc@VERSION|glibc@latest>: the home's default runtime
    // (part 3 §4.6). A pin stays until changed; latest follows the newest
    // installed. The links switch after the edit lands.
    bool runtimeChanged = false;
    // Checked before any edit lands; pinned after them (environment_ops, the library's too).
    std::string runtimePin;
    if (auto runtimeArg = args.value("runtime")) {
        runtimePin = std::string(*runtimeArg);
        if (auto checked = environment_ops::check_runtime(runtimePin); !checked) {
            log::error("{}", checked.error());
            return checked.error().starts_with("'") ? 2 : 1;
        }
        runtimeChanged = true;
    }

    auto commit_edits = [&]() -> bool {
        if (edits.empty()) return true;
        auto committed = update_home_config(
            Config::paths().homeDir, [&](nlohmann::json& j) {
                const auto before = j;
                for (const auto& edit : edits) edit(j);
                return j != before;
            });
        if (!committed) {
            log::error("{}", committed.error());
            return false;
        }
        for (const auto& setting : settings) log::result("{}", setting);
        return true;
    };

    // --theme list
    if (args.value("theme") == "list") {
        // Edits collected alongside it land first: `xlings config --mirror CN
        // --theme list` must not print the list and drop the mirror.
        if (!commit_edits()) return 1;
        const auto listed = [](std::string_view name, std::string_view where) {
            log::status(name == theme::current().name ? log::Form::Current : log::Form::Detail, std::format("{:<18} {}", name, where));
        };
        listed("default", "(built in)");
        const auto dir = Config::paths().homeDir / "config" / "themes";
        std::error_code lec;
        if (std::filesystem::is_directory(dir, lec)) {
            for (const auto& e : luban::platform::dir_entries(dir))
                if (e.path().extension() == ".json") listed(e.path().stem().string(), Config::display_path(e.path()));
        }
        // Said explicitly because the shipped files are overwritten on upgrade: editing one in place
        // looks like it works until the next release.
        log::next("xlings config --theme ./my-theme.json", "to customise, copy a file");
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
        settings.push_back(std::format("index-repo {} = {}", name, url));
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
        log::result("index-repo {} removed", name);
        if (name == Config::DEFAULT_INDEX_REPO_NAME) {
            log::detail("the default index stays configured with its built-in source");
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
        settings.push_back(std::format("archives += {}", value));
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
        log::result("archives -= {}", value);
        return 0;
    }

    if (!edits.empty() || runtimeChanged) {
        if (!commit_edits()) return 1;
        if (runtimeChanged) {
            auto now = environment_ops::pin_runtime(runtimePin, "config --runtime");
            if (!now) { log::error("{}", now.error()); return 1; }
            for (const auto& f : *now) log::println("runtime {} = {}@{}", f.tag, f.libc.package, f.libc.version);
            if (now->empty()) log::println("runtime: none installed yet");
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
        // The record (interface-ndjson-v1 §7), then the lines rendered from it.
        nlohmann::json record{{"subos", p.activeSubos}, {"current", current.number},
                              {"generations", nlohmann::json::array()}};
        for (const auto& gen : gens)
            record["generations"].push_back({{"number", gen.number}, {"created", gen.created},
                                             {"reason", gen.reason}, {"packages", gen.packages}});
        stream.emit(DataEvent{"profile_generations", record.dump()});
        if (gens.empty()) {
            log::println("no generations yet — record one with `xlings profile commit [reason]`");
            return 0;
        }
        for (const auto& gen : gens) {
            log::println("{}{:>4}  {}  {} package(s)  {}", gen.number == current.number ? "*" : " ",
                         gen.number, gen.created, gen.packages.size(), gen.reason);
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
        log::result("[xlings:profile] recorded generation {} ({} package(s))",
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
        log::result("[xlings:profile] rolled back to generation {}", target);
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
        content = luban::platform::read_file_to_string(path.string());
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

}  // namespace xlings::cli
