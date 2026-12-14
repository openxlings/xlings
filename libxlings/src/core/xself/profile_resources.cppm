// Single source of truth for xlings shell profile payloads.
//
// `xlings self init` (libxlings/src/core/xself/init.cppm) writes these byte streams
// to $XLINGS_HOME/config/shell/xlings-profile.{sh,fish,ps1} on first run,
// and on every subsequent init when the user's profile is older than
// `kVersion`. Edit the raw-string contents below to ship new profile
// content; bump `kVersion` whenever the change is meaningful enough that
// already-installed users should see it (init.cppm checks the
// `# xlings-profile-version: <N>` marker on the first non-empty line and
// upgrades when it differs).
//
// The raw-string delimiter `XPROFILE` is short, unique enough that no
// realistic shell content closes it, and within the 16-char limit C++
// imposes on raw-string delimiters.
//
// Active-subos resolution in the shell profile:
//
//   1. If $XLINGS_ACTIVE_SUBOS is set in the environment, point PATH at
//      $XLINGS_HOME/subos/$XLINGS_ACTIVE_SUBOS/bin (per-shell override).
//   2. Otherwise fall back to $XLINGS_HOME/subos/current/bin, the global
//      symlink that `xlings subos use --global <name>` updates.
//
// This lets multiple shells run different subos in parallel without the
// global symlink change of one shell leaking into another. The C++ side
// (xlings::Config) honors the same priority — project subos > env > global —
// so commands like `xlings xpkg install` see the same active subos that
// PATH does.
//
// Prompt marker: when the profile is sourced inside a shell that has
// XLINGS_ACTIVE_SUBOS set (the canonical case is the sub-shell spawned by
// `xlings subos use <name>`), the profile decorates the user's prompt
// with `(<name>) ` -- or `[<name>] ` for a sandbox -- so it's visually obvious
// which environment the shell is in. Idempotent — re-sourcing the profile
// won't double the marker.
//
// Tab completion (v12): the profile registers a shell hook that calls the
// hidden `xlings __complete` command on Tab. The candidate set is resolved
// from the live command spec at that moment, so it follows new commands and
// options without any per-release profile edit; installed tools and subos
// names come from the running home. bash, zsh, fish and PowerShell 7+ are
// covered (Windows PowerShell 5.1 has no native completer).
export module xlings.core.xself.profile_resources;

import std;
import xlings.core.log;
import luban.platform;

namespace xlings::xself::profile_resources {

// Bumped whenever the profile content changes in a way that already-
// installed users should pick up. init.cppm reads the
// `# xlings-profile-version: ...` marker on existing files and overwrites
// when the value differs from this constant.
//
// Version history:
//   1 — initial form: PATH = subos/current/bin (no version marker shipped)
//   2 — adds XLINGS_ACTIVE_SUBOS env override (shell-level subos)
//   3 — adds prompt marker for spawned subos shells (initially [xs:...])
//   4 — prompt marker label tightened to [xsubos:<name>] for clarity
//   5 — prompt marker uses ANSI color when terminal supports it
//       (respects NO_COLOR and TERM=dumb opt-outs)
//   6 — prompt marker tried inverted "tag pill" (bold black on cyan bg);
//       too aggressive in real prompts, dropped in v7
//   7 — prompt marker is foreground-only: brackets/label in default
//       color, the subos name itself in bold green
//   8 — prompt marker brackets/label tinted gray (slate-400), subos
//       name in bold green
//   9 — subos name color shifts from bold green to bold magenta (8-color
//       SGR 35) for a calmer "purple" reading; brackets stay slate-400
//  10 — sandbox-mode prompt: when XLINGS_SUBOS_MODE=sandbox is set in
//       env (set by `xlings subos use --sandbox`), the prompt pill
//       uses angle brackets `<xsubos:<name>>` instead of square
//       `[xsubos:<name>]` — visually obvious which entry mode the
//       shell is in. Re-source idempotency checks BOTH bracket forms.
//  11 — declares XLINGS_SUBOS_LIB (E2a). The subos library farm becomes a
//       named contract instead of a coincidence two consumers each derive
//       for themselves: the linker wrapper in the binutils payload reads
//       it for -rpath-link, and mcpp reads it to know what to strip at
//       pack time. `XLINGS_BIN` + "/../lib" would work today, which is
//       exactly the problem — it is true by layout, not by promise.
//  12 — registers shell tab completion (`xlings __complete`). bash/zsh,
//       fish and pwsh (7+) each get a hook that asks the CLI, so the
//       candidate set is the live command spec plus installed tools and
//       subos names rather than a snapshot frozen at install time.
//  13 — the system layer (deployment M, SubOS design part 2 §10): when a
//       root-owned /xlings (or $XLINGS_SYSTEM_LAYER) is present, its programs
//       come right after the home's own -- a user's version wins, the
//       system's is used without a copy, and both before the host's.
//  14 — packages' shell completion (design 2026-11-27 §20.2, #744): what a
//       package declares (xvm.add(name, { completion = ... })) is linked
//       into the active subos's usr/share/{bash-completion/completions,
//       zsh/site-functions, fish/vendor_completions.d,
//       powershell/completions} and follows `xlings use`; the profile loads
//       those directories. The header says the file is generated: an
//       upgrade keeps what it replaces in <home>/logs/profile-upgrades/.
//  15 — the prompt mark is the environment's shape and name: `(name)` for an
//       environment entered with the host's view, `[name]` for a sandbox
//       (design 2026-12-15 §5.8); the label `xsubos:` is gone. The older forms
//       (`[xsubos:name]`, `<xsubos:name>`) still count as present, so a
//       prompt that has one is not marked twice. A project's environment
//       entered with `xlings subos use` (XLINGS_ENTERED, XLINGS_ENTERED_DIR)
//       is marked and put on PATH the same way.
export inline constexpr std::string_view kVersion = "15";

export inline constexpr std::string_view bash_sh =
R"XPROFILE(# xlings-profile-version: 15
# Xlings Shell Profile (bash/zsh)
# Generated by xlings and rewritten when xlings is upgraded (what it replaces
# is kept in <home>/logs/profile-upgrades/). A package adds its shell
# completion by declaring it: xvm.add(name, { completion = { ... } }).

_xlings_dir="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/../.." 2>/dev/null && pwd)"
if [ -n "$_xlings_dir" ]; then
    export XLINGS_HOME="$_xlings_dir"
fi
unset _xlings_dir

# Active subos: per-shell env override > global current symlink.
# `xlings subos use foo` (default mode) spawns a sub-shell with
# XLINGS_ACTIVE_SUBOS=foo set; `--global` instead updates the
# subos/current symlink and the on-disk activeSubos field.
# A project's environment entered with `xlings subos use` (XLINGS_ENTERED_DIR) is the directory itself.
XLINGS_BIN="${XLINGS_ENTERED_DIR:-$XLINGS_HOME/subos/${XLINGS_ACTIVE_SUBOS:-current}}/bin"
export XLINGS_BIN
# E2a: the subos library farm, declared for build-side consumers (the linker
# wrapper in the binutils payload, and mcpp's pack-time strip). Re-derived
# here rather than inherited so a shell that sources the profile without
# having been spawned by `subos use` still has it.
XLINGS_SUBOS_LIB="${XLINGS_ENTERED_DIR:-$XLINGS_HOME/subos/${XLINGS_ACTIVE_SUBOS:-current}}/lib"
export XLINGS_SUBOS_LIB

case ":$PATH:" in
    *":$XLINGS_BIN:"*) ;;
    *) export PATH="$XLINGS_BIN:$XLINGS_HOME/bin:$PATH" ;;
esac

# The system layer's programs, after this home's own (deployment M).
_xlings_layer="${XLINGS_SYSTEM_LAYER:-/xlings}/subos/default/bin"
if [ -d "$_xlings_layer" ] && [ "$_xlings_layer" != "$XLINGS_BIN" ]; then
    case ":$PATH:" in
        *":$_xlings_layer:"*) ;;
        *) export PATH="$(printf '%s' "$PATH" | sed "s|$XLINGS_HOME/bin|$XLINGS_HOME/bin:$_xlings_layer|")" ;;
    esac
fi
unset _xlings_layer

# Prompt marker: when the sub-shell was spawned by `xlings subos use`,
# decorate PS1 with (<name>) so the user sees which environment they are in;
# [<name>] for a sandbox (XLINGS_SUBOS_MODE=sandbox): its own view of the
# files. The shape is the information, with or without color.
# Idempotent: re-sourcing the profile won't double the label, and a prompt
# an older profile marked ([xsubos:<name>], <xsubos:<name>>) keeps that mark.
#
# ANSI color is added when the terminal looks color-capable
# (TERM is set, not "dumb", and the de-facto NO_COLOR opt-out is unset).
# Colors are emitted as raw ESC bytes so both bash and zsh display them
# correctly; bash's \[...\] line-wrap markers are skipped because zsh
# would render them literally — the marker is short enough that any
# line-wrap glitch is barely noticeable.
_xlings_mark="${XLINGS_ENTERED:-${XLINGS_ACTIVE_SUBOS-}}"
if [ -n "$_xlings_mark" ] && [ -n "${PS1-}" ]; then
    case "$PS1" in
        *"($_xlings_mark)"*) ;;
        *"[$_xlings_mark]"*) ;;
        *"[xsubos:$_xlings_mark]"*) ;;
        *"<xsubos:$_xlings_mark>"*) ;;
        *)
            if [ "${XLINGS_SUBOS_MODE-}" = "sandbox" ]; then
                _xlings_lb='['; _xlings_rb=']'
            else
                _xlings_lb='('; _xlings_rb=')'
            fi
            if [ -z "${NO_COLOR-}" ] && [ -n "${TERM-}" ] && [ "$TERM" != "dumb" ]; then
                # Brackets tinted slate-400 gray; the name itself in bold
                # magenta (SGR 1;35).
                _xlings_esc=$(printf '\033')
                _xlings_g="${_xlings_esc}[38;2;148;163;184m"
                _xlings_n="${_xlings_esc}[1;35m"
                _xlings_r="${_xlings_esc}[0m"
                PS1="${_xlings_g}${_xlings_lb}${_xlings_n}${_xlings_mark}${_xlings_r}${_xlings_g}${_xlings_rb}${_xlings_r} ${PS1}"
                unset _xlings_esc _xlings_g _xlings_n _xlings_r
            else
                PS1="${_xlings_lb}${_xlings_mark}${_xlings_rb} ${PS1}"
            fi
            unset _xlings_lb _xlings_rb
            ;;
    esac
fi
unset _xlings_mark

# Tab completion: `xlings <TAB>` asks the CLI for candidates. The CLI owns the
# command list, options, installed tools and subos names, so nothing here goes
# stale when a command is added.
#
#   * bash  — complete -F reading `xlings __complete`.
#   * zsh   — the same file is sourced by zsh, where bash's `complete` does not
#             exist; a compdef wrapper is registered instead. Guarded on
#             compdef so a zsh without `compinit` is left untouched.
#
# Only POSIX syntax below, bash- and zsh-only parameter forms included: this
# file is also read by sh (a subos's ~/.profile chains to it), and a dash or
# busybox ash that cannot PARSE a line stops sourcing the file -- and a
# non-interactive one exits -- even though the branch never runs there.
#
# `xlings` must be on PATH for this to answer; the profile put it there, and a
# failure is silenced rather than printed on every Tab.
if [ -n "${BASH_VERSION-}" ] && command -v complete >/dev/null 2>&1; then
    _xlings_complete() {
        # The words up to the cursor, split on blanks only. bash's COMP_WORDS
        # also breaks at `:` and `=` (xim:gcc, --lang=en) and holds the words
        # after the cursor too.
        local line cur strip value tab i noglob
        line="${COMP_LINE:0:COMP_POINT}"
        cur="${COMP_WORDS[COMP_CWORD]}"
        tab="$(printf '\t')"
        case "$-" in *f*) noglob=1 ;; esac
        set -f
        set -- $line
        [ -n "$noglob" ] || set +f
        shift
        case "$line" in
            *" "|*"$tab") set -- "$@" "" ;;
        esac
        # bash replaces only its own current word: drop what of the full
        # token lies before it (`xim:` of `xim:gcc`, `--lang=` of `--lang=en`).
        eval "strip=\"\${$#}\""
        strip="${strip%"$cur"}"
        unset COMPREPLY
        i=0
        while IFS= read -r value; do
            value="${value%%"$tab"*}"
            [ -n "$value" ] || continue
            case "$value" in
                "$strip"*) COMPREPLY[i]="${value#"$strip"}"; i=$((i + 1)) ;;
            esac
        done <<_XLINGS_COMPLETE_
$(xlings __complete "$@" 2>/dev/null)
_XLINGS_COMPLETE_
    }
    # `default` keeps filename completion as the fallback for arguments that
    # are paths (e.g. `xlings script <file>`).
    complete -o default -F _xlings_complete xlings
elif [ -n "${ZSH_VERSION-}" ] && typeset -f compdef >/dev/null 2>&1; then
    _xlings_complete() {
        local value tab i
        tab="$(printf '\t')"
        set --
        i=2
        while [ "$i" -le "$CURRENT" ]; do
            set -- "$@" "${words[i]}"
            i=$((i + 1))
        done
        while IFS= read -r value; do
            value="${value%%"$tab"*}"
            [ -n "$value" ] && compadd -- "$value"
        done <<_XLINGS_COMPLETE_
$(xlings __complete "$@" 2>/dev/null)
_XLINGS_COMPLETE_
    }
    compdef _xlings_complete xlings
fi

# Packages' completion: what a package declares is linked into the active
# subos's usr/share and follows `xlings use`. bash sources each file; zsh puts
# the directory on fpath, and where compinit has already run, autoloads each
# `_<name>` and binds it to <name>. zsh's own syntax stays inside eval, which
# sh never parses.
_xlings_share="$XLINGS_HOME/subos/${XLINGS_ACTIVE_SUBOS:-current}/usr/share"
if [ -n "${BASH_VERSION-}" ] && command -v complete >/dev/null 2>&1; then
    for _xlings_c in "$_xlings_share"/bash-completion/completions/*; do
        [ -f "$_xlings_c" ] && . "$_xlings_c"
    done
elif [ -n "${ZSH_VERSION-}" ] && [ -d "$_xlings_share/zsh/site-functions" ]; then
    # (N): a directory with nothing left in it is no "no matches found" at
    # every shell start.
    eval '
        fpath=("$_xlings_share/zsh/site-functions" ${fpath:#$_xlings_share/zsh/site-functions})
        if typeset -f compdef >/dev/null 2>&1; then
            for _xlings_c in "$_xlings_share"/zsh/site-functions/_*(N); do
                [[ -f $_xlings_c ]] || continue
                _xlings_c=${_xlings_c:t}
                autoload -Uz -- "$_xlings_c" && compdef "$_xlings_c" "${_xlings_c#_}"
            done
        fi
    '
fi
unset _xlings_share _xlings_c
)XPROFILE";

export inline constexpr std::string_view fish =
R"XPROFILE(# xlings-profile-version: 15
# Xlings Shell Profile (fish)
# Generated by xlings and rewritten when xlings is upgraded (what it replaces
# is kept in <home>/logs/profile-upgrades/). A package adds its shell
# completion by declaring it: xvm.add(name, { completion = { ... } }).

set -l _script_dir (dirname (status filename))
set -gx XLINGS_HOME (dirname (dirname "$_script_dir"))

# Active subos: per-shell env override > global current symlink.
if set -q XLINGS_ENTERED_DIR
    # A project's environment entered with `xlings subos use`: the directory itself.
    set -gx XLINGS_BIN "$XLINGS_ENTERED_DIR/bin"
    set -gx XLINGS_SUBOS_LIB "$XLINGS_ENTERED_DIR/lib"
else if set -q XLINGS_ACTIVE_SUBOS
    set -gx XLINGS_BIN "$XLINGS_HOME/subos/$XLINGS_ACTIVE_SUBOS/bin"
    set -gx XLINGS_SUBOS_LIB "$XLINGS_HOME/subos/$XLINGS_ACTIVE_SUBOS/lib"
else
    set -gx XLINGS_BIN "$XLINGS_HOME/subos/current/bin"
    set -gx XLINGS_SUBOS_LIB "$XLINGS_HOME/subos/current/lib"
end

if not contains "$XLINGS_BIN" $PATH
    set -gx PATH "$XLINGS_BIN" "$XLINGS_HOME/bin" $PATH
end

# The system layer's programs, after this home's own (deployment M).
set -l _xlings_layer (set -q XLINGS_SYSTEM_LAYER; and echo $XLINGS_SYSTEM_LAYER; or echo /xlings)/subos/default/bin
if test -d "$_xlings_layer"; and not contains "$_xlings_layer" $PATH; and test "$_xlings_layer" != "$XLINGS_BIN"
    set -l _i (contains -i "$XLINGS_HOME/bin" $PATH)
    if test -n "$_i"
        set -gx PATH $PATH[1..$_i] "$_xlings_layer" $PATH[(math $_i + 1)..-1]
    else
        set -gx PATH $PATH "$_xlings_layer"
    end
end

# Prompt marker: wrap fish_prompt to prepend (<name>), or [<name>] for a
# sandbox, when the env is set. Snapshot the user's existing prompt into _xlings_orig_fish_prompt
# once so re-sourcing doesn't recursively wrap. Color is added via
# `set_color` when the terminal supports it; falls back to plain text
# under NO_COLOR / TERM=dumb.
if set -q XLINGS_ACTIVE_SUBOS; or set -q XLINGS_ENTERED
    if not functions -q _xlings_orig_fish_prompt
        functions -c fish_prompt _xlings_orig_fish_prompt
    end
    function fish_prompt
        set -l _xlings_mark "$XLINGS_ACTIVE_SUBOS"
        if set -q XLINGS_ENTERED
            set _xlings_mark "$XLINGS_ENTERED"
        end
        if test -n "$_xlings_mark"
            # A sandbox is [foo]; an environment entered with the host's view is (foo)
            if test "$XLINGS_SUBOS_MODE" = "sandbox"
                set _xlings_lb "["; set _xlings_rb "]"
            else
                set _xlings_lb "("; set _xlings_rb ")"
            end
            if not set -q NO_COLOR; and set -q TERM; and test "$TERM" != "dumb"
                set_color 94a3b8
                echo -n "$_xlings_lb"
                set_color --bold magenta
                echo -n "$_xlings_mark"
                set_color normal
                set_color 94a3b8
                echo -n "$_xlings_rb"
                set_color normal
                echo -n " "
            else
                echo -n "$_xlings_lb""$_xlings_mark""$_xlings_rb "
            end
        end
        _xlings_orig_fish_prompt
    end
end

# Tab completion: hand the CLI the words before the cursor and let it answer
# from the live command spec (plus installed tools and subos names). A
# `value<TAB>description` line is fish's own convention, so descriptions show
# up beside the value. Paths are offered only when the CLI has nothing, as
# bash's `complete -o default` does; otherwise every subcommand list would be
# mixed with the files in the current directory.
# The current token goes through a variable: a quoted variable is exactly one
# argument in fish, so an empty token still arrives (a command substitution
# inside double quotes is literal text, not a substitution).
function __xlings_complete
    set -l current (commandline -ct)
    set -l found (xlings __complete (commandline -opc) "$current" 2>/dev/null)
    if set -q found[1]
        printf '%s\n' $found
    else
        __fish_complete_path "$current"
    end
end
complete -c xlings -f -a '(__xlings_complete)'

# Packages' completion: what a package declares is linked into the active
# subos's usr/share and follows `xlings use`; fish loads it from its path when
# the command is first completed.
set -l _xlings_fc (dirname "$XLINGS_BIN")/usr/share/fish/vendor_completions.d
if test -d "$_xlings_fc"; and not contains -- "$_xlings_fc" $fish_complete_path
    set -g fish_complete_path "$_xlings_fc" $fish_complete_path
end
)XPROFILE";

export inline constexpr std::string_view pwsh =
R"XPROFILE(# xlings-profile-version: 15
# Xlings Shell Profile (PowerShell)
# Generated by xlings and rewritten when xlings is upgraded (what it replaces
# is kept in <home>/logs/profile-upgrades/). A package adds its shell
# completion by declaring it: xvm.add(name, { completion = { ... } }).

$env:XLINGS_HOME = (Resolve-Path "$PSScriptRoot\..\..").Path

# Active subos: per-shell env override > global current symlink.
$activeSubos = if ($env:XLINGS_ACTIVE_SUBOS) { $env:XLINGS_ACTIVE_SUBOS } else { 'current' }
# A project's environment entered with `xlings subos use` (XLINGS_ENTERED_DIR) is the directory itself.
$environmentDir = if ($env:XLINGS_ENTERED_DIR) { $env:XLINGS_ENTERED_DIR } else { "$env:XLINGS_HOME\subos\$activeSubos" }
$env:XLINGS_BIN = "$environmentDir\bin"
$env:XLINGS_SUBOS_LIB = "$environmentDir\lib"

if ($env:Path -notlike "*$env:XLINGS_BIN*") {
    $env:Path = "$env:XLINGS_BIN;$env:XLINGS_HOME\bin;$env:Path"
}

# Prompt marker: wrap the user's existing prompt to prepend (<name>), or [<name>] for a sandbox.
# Snapshot original once; subsequent re-sources won't recursively wrap.
# ANSI color is emitted via raw ESC bytes; modern Windows Terminal and
# pwsh on Linux/macOS render them. Falls back to plain text under
# NO_COLOR / TERM=dumb.
if ($env:XLINGS_ACTIVE_SUBOS -or $env:XLINGS_ENTERED) {
    if (-not (Test-Path Function:\_xlings_orig_prompt)) {
        Set-Item -Path Function:\_xlings_orig_prompt -Value $function:prompt
    }
    function global:prompt {
        $mark = if ($env:XLINGS_ENTERED) { $env:XLINGS_ENTERED } else { $env:XLINGS_ACTIVE_SUBOS }
        $useColor = (-not $env:NO_COLOR) -and $env:TERM -ne 'dumb'
        # A sandbox is [foo]; an environment entered with the host's view is (foo)
        if ($env:XLINGS_SUBOS_MODE -eq 'sandbox') {
            $lb = '['; $rb = ']'
        } else {
            $lb = '('; $rb = ')'
        }
        if ($useColor) {
            $e = [char]27
            $g = "$e[38;2;148;163;184m"
            $n = "$e[1;35m"
            $r = "$e[0m"
            Write-Host -NoNewline "$g$lb$n$mark$r$g$rb$r "
        } else {
            Write-Host -NoNewline "$lb$mark$rb "
        }
        & $function:_xlings_orig_prompt
    }
}

# Tab completion: register a native argument completer that asks the CLI for
# candidates, so the set follows the live command spec. `-Native` needs
# PowerShell 7+; Windows PowerShell 5.1 has no native completion hook, so it
# is skipped rather than registered and silently doing nothing.
if ($PSVersionTable.PSVersion.Major -ge 7) {
    Register-ArgumentCompleter -Native -CommandName xlings -ScriptBlock {
        param($wordToComplete, $commandAst, $cursorPosition)
        # Only the words before the cursor; the ones after it are not context.
        $words = @($commandAst.CommandElements |
            Select-Object -Skip 1 |
            Where-Object { $_.Extent.StartOffset -lt $cursorPosition } |
            ForEach-Object { $_.Extent.Text })
        if ($words.Count -eq 0 -or $words[-1] -ne $wordToComplete) {
            $words += $wordToComplete
        }
        foreach ($line in (& xlings __complete @words 2>$null)) {
            $parts = $line -split "`t", 2
            $value = $parts[0]
            $tooltip = if ($parts.Count -gt 1) { $parts[1] } else { $value }
            [System.Management.Automation.CompletionResult]::new(
                $value, $value, 'ParameterValue', $tooltip)
        }
    }
}

# Packages' completion: what a package declares is linked into the active
# subos's usr/share and follows `xlings use`; each script is dot-sourced.
$xlingsCompletions = Join-Path $env:XLINGS_HOME "subos\$activeSubos\usr\share\powershell\completions"
if (Test-Path $xlingsCompletions) {
    foreach ($script in (Get-ChildItem -Path $xlingsCompletions -Filter '*.ps1' -File)) {
        . $script.FullName
    }
}
)XPROFILE";

// The `# xlings-profile-version: <N>` marker of a profile's text; empty when
// there is none (a profile from before the marker: version 1).
export std::string profile_version(std::string_view text) {
    constexpr std::string_view marker = "# xlings-profile-version:";
    auto pos = text.find(marker);
    if (pos == std::string_view::npos) return {};
    auto start = pos + marker.size();
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    auto eol = text.find_first_of("\r\n", start);
    auto value = std::string{text.substr(start, (eol == std::string_view::npos ? text.size() : eol) - start)};
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
    return value;
}

// The one writer of a profile (`self init`, and every run's startup check
// after an update). Writes `content`, one of the payloads above, at `path`
// (<home>/config/shell/<file>) unless a profile of kVersion is there -- an
// edit of the current version is the user's. A profile of another version is
// xlings' previous generated file: what it held is kept first at
// <home>/logs/profile-upgrades/<file>.v<old> (an edit, or a block a package
// wrote before completion was a declaration -- design 2026-11-27 §20.2);
// when it cannot be kept the profile is left as it is, and the next run tries
// again. Returns whether `path` holds this version's profile.
export bool write_profile(const std::filesystem::path& home_dir, const std::filesystem::path& path,
                          std::string_view content) {
    namespace fs = std::filesystem;
    std::error_code ec;
    try {
        // Written whole or not at all (a shell or another run reads it at any
        // time): staged and renamed over.
        if (!fs::exists(path, ec)) {
            fs::create_directories(path.parent_path(), ec);
            luban::platform::write_file_atomic(path.string(), std::string(content));
            return true;
        }
        const auto existing = luban::platform::read_file_to_string(path.string());
        const auto version = profile_version(existing);
        if (version == kVersion) return true;
        // The marker is the file's own text: only its name characters name
        // the kept copy, which stays in profile-upgrades/.
        std::string tag;
        for (const char c : version)
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_') tag += c;
        const auto kept = home_dir / "logs" / "profile-upgrades" /
                          std::format("{}.v{}", path.filename().string(), tag.empty() ? "1" : tag);
        if (existing != content) {
            fs::create_directories(kept.parent_path(), ec);
            luban::platform::write_file_atomic(kept.string(), existing);
        }
        luban::platform::write_file_atomic(path.string(), std::string(content));
        log::debug("upgraded {} to profile version {}; the previous one is kept at {}", path.string(), kVersion,
                   kept.string());
        return true;
    } catch (const std::exception& e) {
        log::debug("{} is not upgraded to profile version {}: {}", path.string(), kVersion, e.what());
        return false;
    }
}

} // namespace xlings::xself::profile_resources
