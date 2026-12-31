export module xlings.i18n.en;

import std;
import xlings.i18n;

// The BASE catalogue. Must be complete: every key any other language may
// override has to exist here, because English is the last stop before a key
// renders as itself. `I18nCatalogue.EnglishIsComplete` pins that.
//
// WHAT IS AND IS NOT IN HERE
//
// Rule: anything you can type into a terminal stays as it is; the prose that
// explains it gets translated. So command names (`install`), flag names
// (`--yes`), placeholders (`<version>`), config keys, environment variable
// names (`XLINGS_HOME`) and format arguments (versions, paths, package names)
// never appear as values here -- only as parts of the sentences around them.
//
// `SubOS` is a coined product noun and keeps its spelling when it names the
// concept; a language may still translate it where it reads as an ordinary
// noun inside a sentence.
export namespace xlings::i18n::en {

inline constexpr Entry kEntries[] = {
    // ── Help ─────────────────────────────────────────────
    { "help.usage",              "USAGE" },
    { "help.subcommands",        "SUBCOMMANDS" },
    { "help.options",            "OPTIONS" },
    { "help.args",               "ARGS" },
    { "help.examples",           "EXAMPLES" },
    { "help.agent_hint",
      "how an agent uses xlings; every command takes the flag" },
    { "help.more_commands",      "{} more commands" },
    { "help.tagline",
      "A modern package manager and development environment tool" },

    // ── Interactive prompts ──────────────────────────────
    // The keys line and the picker titles. Prompts are user-facing prose and
    // are translated; what the keys DO (arrows, enter, esc) is not text the
    // user types, so the glyphs stay.
    { "ui.select_subos",       "Which SubOS?" },
    { "ui.select_keys",        "up/down move   enter select   esc cancel" },
    { "ui.select_package",     "Select a package" },
    // ── `xlings config` field labels ─────────────────────
    // Left column only. The values are paths, names and versions, which are
    // data rather than prose.
    { "config.active_subos",     "active subos" },
    { "config.bin",              "bin" },
    { "config.mirror",           "mirror" },
    { "config.lang",             "lang" },
    { "config.ui_mode",          "ui mode" },
    { "config.theme",            "theme" },
    { "config.icons",            "icons" },
    { "config.hook_boundary",    "hook boundary" },
    { "config.interactive",      "interactive" },
    { "config.index_repo",       "index-repo" },
    { "config.archives",         "archives" },
    { "config.project_data",     "project data" },
    { "config.project_repo",     "project repo" },
    { "config.default_marker",   "default" },

    // ── Words that appear inside rendered values ─────────
    { "common.none",             "(none)" },
    { "common.builtin",          "built in" },
    { "common.more",             "more" },
    { "common.cancelled",        "cancelled" },
};

}  // namespace xlings::i18n::en
