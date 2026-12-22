export module xlings.terminal.uimode;

import std;

// Which frontend is speaking, and what it is allowed to do.
//
// BEFORE THIS, THERE WERE EIGHT KNOBS AND NO OWNER
//
//   stdout_is_terminal / stderr_is_terminal   palette
//   NO_COLOR, TERM=dumb                       palette::opted_out_
//   XLINGS_THEME=dark|light|auto              palette background detection
//   XLINGS_TERM_WIDTH                         ui::layout::term_width
//   --agent                                   cli.cpp, ad hoc
//   platform::set_tui_mode(true)              interface.cpp only
//   -v / -q                                   log::set_level
//   Config::lang()                            read, echoed, never applied
//
// Nowhere could answer "what mode am I in". `--agent` and `interface` each
// assembled their own combination, so a third caller had to assemble a third.
//
// `palette.cppm` had already decomposed the terminal side correctly into three
// orthogonal questions (colour / cursor rewrite / live progress); this lifts
// that into something the whole program can ask.
//
// DELIBERATELY ONLY TWO MODES
//
// `gui` is a separate binary, not another way for this one to draw. `ndjson`
// is the `interface` subcommand -- a different entry point whose output is not
// a document for a human. Interactivity and colour scheme are CONFIGURATION,
// not modes: a command's non-interactive output must be byte-identical whether
// or not interaction is available, so that e2e has one expected output rather
// than two.
export namespace xlings::ui {

enum class UiMode {
    Cli,   // plain text: pipes, CI, --agent. No ftxui, no cursor control.
    Tui,   // ftxui rendering, inline. Never full-screen -- see the design doc.
};

// TWO TIERS OF ASKING, because the two kinds of question fail differently.
//
// A CONFIRMATION carries a default and a documented escape (`-y`). Asking it
// whenever a terminal is attached is what `--yes` has always claimed happens,
// and refusing to ask made that flag describe a question that never occurred:
// `xlings remove foo` on a terminal printed "this needs confirmation, and
// there is nobody to ask" while the user sat at the keyboard.
//
// A SELECTION has no default and no timeout -- it blocks until somebody
// presses a key. A pty is not evidence that anybody will (agents and CI
// routinely allocate one), which is why 2026.7.30 removed the blocking picker
// and 2026.8.22.1 made it opt-in. That decision stands, and it applies to
// selections only.
struct UiCapabilities {
    bool color          { false };
    bool cursorRewrite  { false };  // may redraw in place
    bool drawOut        { false };  // stdout is a person's terminal: icons, wrapped rows, a live region
    bool drawErr        { false };  // stderr is, whatever stdout is (`xlings list | grep x`)
    bool canConfirm     { false };  // y/n, has a default: ask whenever stdin is a tty
    bool canSelect      { false };  // pick-from-list, blocks: opt-in via config
};

// Width is deliberately NOT here. `ui::layout::term_width()` already owns it,
// including the XLINGS_TERM_WIDTH override and the "a pipe has no limit rather
// than a default of 80" rule. Carrying a copy would be a second answer to a
// question that has one -- which is the defect this whole module exists to
// remove, so reproducing it here would be a poor start.

[[nodiscard]] constexpr std::string_view to_string(UiMode m) {
    return m == UiMode::Tui ? "tui" : "cli";
}

// Parse a configured or typed value. Unknown values return nullopt so the
// caller can say so rather than silently picking a default -- a mode that
// quietly ignores what you asked for is the failure this codebase keeps
// rediscovering.
[[nodiscard]] std::optional<UiMode> parse_mode(std::string_view s);

// What the environment can actually support, before preference is applied.
struct Detected {
    bool stdoutIsTerminal { false };
    // Whether a question can be ANSWERED is a property of the input side.
    // Gating on stdout got both directions wrong: `xlings install foo | tee
    // log` has a piped stdout and a human at the keyboard, and a stdout
    // terminal says nothing about whether anything will ever arrive on stdin.
    bool stdinIsTerminal  { false };
    bool colorAllowed     { false };  // terminal AND not NO_COLOR/TERM=dumb
    bool stderrIsTerminal { false };
    // A coding agent started this process and gave it a pty without saying so. What is drawn is then
    // what a pipe gets, whole and unwrapped; whether a question may be asked does not change, which
    // stays with what was declared (`--agent`, XLINGS_AGENT_MODE).
    bool byAgent          { false };
};

// The variables coding agents set in the commands they start, each from its maker's documentation.
// Not CLAUDECODE: the IDE extensions set it in their integrated terminals, where a person types.
inline constexpr std::array<std::string_view, 5> agent_variables{
    "AI_AGENT",                         // the general declaration
    "CLAUDE_CODE_CHILD_SESSION",        // Claude Code: its Bash, PowerShell and Monitor tools, its hooks
    "CODEX_SANDBOX_NETWORK_DISABLED",   // Codex: its shell tool
    "CURSOR_AGENT",                     // Cursor: its terminal tool
    "GEMINI_CLI",                       // Gemini CLI: run_shell_command
};
[[nodiscard]] bool started_by_agent();

[[nodiscard]] Detected detect();

// Where a mode preference came from.
//
// It decides whether a degradation is worth announcing, and the distinction is
// not cosmetic. `--ui-mode tui` typed on THIS invocation is a demand: silently
// doing something else is how a user concludes the flag does nothing. A stored
// `"uiMode": "tui"` is a preference, and piping the output of a command is the
// everyday way to not honour it -- announcing that on every `xlings list |
// grep foo` would be a line of noise per invocation, forever.
enum class PreferenceOrigin { Flag, Config };

// Resolve mode from preference + environment.
//
// `preferred` is nullopt for "auto". Returns the mode AND, when a DEMAND could
// not be met, a reason.
struct Resolution {
    UiMode mode { UiMode::Cli };
    std::string degradedReason;   // empty when nothing worth announcing happened
};

[[nodiscard]] Resolution resolve(std::optional<UiMode> preferred,
                                 PreferenceOrigin origin,
                                 bool agentMode,
                                 const Detected& env);

[[nodiscard]] UiCapabilities capabilities_of(UiMode mode,
                                             bool interactivePreference,
                                             bool agentMode,
                                             const Detected& env);

// Process-wide answer, set once during startup.
void set_current(UiMode mode, UiCapabilities caps);

[[nodiscard]] UiMode current_mode();

[[nodiscard]] const UiCapabilities& current_capabilities();

}  // namespace xlings::ui
