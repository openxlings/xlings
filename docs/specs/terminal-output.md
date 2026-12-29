# Terminal output

> Status: in force since 2026.12.22.2; the width, the space, the icons and the region of §3 to §5 since 2026.12.23.1
> (design `2026-12-23-command-line-look`); the names of places (§3), the one row of progress (§5) and `info`'s SubOSes
> since 2026.12.25.1; drawn by mcpplibs.cliui, the picker and the next commands of a help page since 2026.12.29.2.
> Implemented in [mcpplibs.cliui](https://github.com/mcpplibs/cliui) (blocks, icons, breaking, colours, the region,
> questions; its rules are its [docs/output.md](https://github.com/mcpplibs/cliui/blob/main/docs/output.md)),
> `modules/terminal` (which frontend speaks, the look that was chosen), `modules/ui` (what each screen says),
> `libxlings/src/core/log.cppm` (what a line is) and `src/front.cpp` (who shows it); asserted by
> `tests/unit/test_progress_output.cpp`, `tests/unit/test_theme.cpp`, `tests/e2e/tui_output_contract_test.sh`,
> `tests/e2e/download_progress_frames_test.sh`, `tests/e2e/test_screens.cpp` and `tools/lint_terminal_output.sh`.

This specification covers what xlings writes for a person. The formats for programs are
[NDJSON interface v1](interface-ndjson-v1.md) and the documents of `--json`; a problem's content is
[Diagnostics](diagnostics.md); colours are [Themes](themes.md). How a block is drawn is the library's to say; what is
said here is what xlings adds to it, and what a user of xlings can rely on.

## 1. Two destinations

| Destination | What it gets |
|---|---|
| a person's terminal | icons, colour, rows broken to the window, a region that is drawn again (§3 to §6) |
| anything else | plain text: whole lines of any length, the symbols `✓ ✗ ⚠ ▸`, the tags `[error]`, `[warn]` and `[xlings]`; no colour, no cursor control, no break |

Standard output and standard error are judged each by itself. A stream is a person's terminal unless one of these holds:

- it is not a terminal;
- `--ui-mode cli`, `--agent` or `XLINGS_AGENT_MODE=1` is given, or the configuration says `ui_mode = cli`;
- a coding agent started the command, which the variables of `cliui::mode::agent_variables` tell: `AI_AGENT`,
  `CLAUDE_CODE_CHILD_SESSION`, `CODEX_SANDBOX_NETWORK_DISABLED`, `CURSOR_AGENT`, `GEMINI_CLI`. This changes what is drawn.
  Whether a question may be asked stays with what was declared.

What is declared (`--agent`, `XLINGS_AGENT_MODE=1`) also keeps the form it has always had: the rows of `list` and `search` are
numbered, and a panel's fields stand as `• label: value`.

`NO_COLOR` and `TERM=dumb` take the colour away and nothing else. `XLINGS_TERM_WIDTH` states a width in place of the
terminal's; `0` is no limit.

The plain text is stable: a script may match `[error]`, a diagnostic's lines and the rows of `list`, `search` and `info`.
What a terminal shows is not, and is no interface.

## 2. Who says, who shows

The library says what a line is and never how it looks:

| Call | What it is | Plain text |
|---|---|---|
| `log::info`, `warn`, `error`, `debug` | a line of the log, by its level | the level's tag |
| `log::println` | a line of a report | as written |
| `log::detail` | belongs to the line above it | indented |
| `log::done`, `failed`, `caution`, `result` | what was done, with its verdict | the verdict's symbol |
| `log::next` | a command to run, and what for | `▸` |
| `log::total` | closes a report | after a blank line |
| `log::pulse` | still working; a terminal shows the last one only | `…` before it |
| `log::step` | one of several alike is done | one line |
| `log::changed` | what a change came to, in two forms: the one programs read, and a person's with a quiet remark | the first |
| `diag::emit` | a problem or a remark ([Diagnostics](diagnostics.md)) | its text form |

Two events carry the same distinction. An `ErrorEvent` has its `message` and `hint` for programs and logs, and may have a
`summary`, `facts` and `next` commands, which a terminal lays out. A `LogEvent` that is `passing` tells of work still going on:
a terminal shows the last one, and none afterwards.

The text of a call has no leading space, no symbol and no line break of its own. A line of the log that begins with two
spaces goes on with the one before it.

A program that shows these to a person installs a front (`log::set_front`, `diag::set_front`); xlings does, in
`src/front.cpp`. A line the front does not take, and every line of a program without one, is written as plain text. The
log file gets the plain text in both cases.

## 3. Blocks

What a terminal shows is made of the library's blocks and of nothing else. Drawing one is a pure function of the block and
the room it is drawn in: width, height, colour, icon set.

| Block | Used by |
|---|---|
| `Result` | what a command did |
| `Rows` | `list`, `search`, `subos list`, an install's plan |
| `Fields` | `info`, `config`, `self doctor` |
| `Message` | every diagnostic |
| `Choice` | the picker (`xlings config --interactive true`) |
| `help::Page` | `--help` of xlings and of each command |

What qualifies a value or a statement (where it is from, what it was before) stands after it in the quiet colour, and whole on
the next row where this one does not hold both. Commands that follow stand in one column and their purposes in another; a
command much wider than the others has its purpose beside it, or under it in that column.

A table states a time as how long ago it was to a person, and as the time to a program; the row in effect has the mark of
the one in effect (`index list`, `self log`, `subos ps`). A command that only holds others, named alone, lists them
with what each does, and exits 2.

A fact there are many of (versions, SubOSes) is a list: one row of it that counts the rest (`… 296 more`), or all of it in
columns where the command was asked for everything (`info --all`).

A package is named one way wherever it is named: in `ns:name@version` the name stands out and what is around it is quiet
(`cliui::prose::qualified_name`).

In plain text, which has no strong letters, a heading (of a help page, of a list's sections, `info`'s name) begins at column 0
and what stands under it at column 3 (since 2026.12.29.2).

A command shows no title that repeats what was typed: `list` and `search` have none and end with their total.

Where something is, ordinary output says with the name of the SubOS or of the project (`installed in subos default`,
`declared in project app`, `info`'s `in subos default`), in plain text as on a terminal. A configuration or declaration
file is named by warnings, errors, the notes that ask something of the file itself (a project's `.xlings.json` no longer
read, a lock to commit), the commands whose subject is the file (`config`, `--help`) and the formats for programs, which
keep the file and the key.

A place is said once: the line that says where a declaration was written or removed (`declared in …`,
`removed from …`) is printed only where no conclusion of the run named the place, as when a narrow window left it out.
The record for programs (`--json`, NDJSON, an agent's fields) is the same either way.

`info`'s SubOSes that have the package are one list, `subos`, the shell's first; with `--all`, each with the version it
uses.

The row of a package in a plan and in `list` and `search` is one row: its name stands out, its description is quiet and is
cut to the width.

## 4. Text and icons

Widths, breaking and overflow are the library's ([docs/output.md §4](https://github.com/mcpplibs/cliui/blob/main/docs/output.md)):
the window's width is the only limit a row has, and a package coordinate, a version and a command are never broken or
shortened. The description in `list`, `search` and an install's plan is shortened, which `…` says and `info` gives in full;
`list`'s status is shortened too, and takes a line of its own where under twelve columns are left.

A window too narrow for a table is without the columns that identify nothing, so that a thing stays one row: of a SubOS its
directory and then its number of commands, of an index snapshot the xlings it needs and then when it was published, of a run
in `self log` when it began and then its status, of a session its backend, its process and then when it began. Plain text and
the records for programs have every column (since 2026.12.29.2).

Each role has one colour ([Themes §3](themes.md)). A verdict colours its icon and not its sentence. Nothing is said by colour
alone.

`xlings config --icons auto|line|block|ascii` chooses a set. `auto`, the default, is the theme's ([Themes §2](themes.md)), and
`ascii` where the locale's character set is not UTF-8, `TERM` is `linux`, or the terminal is the console window of Windows
(since 2026.12.29.2), whose font lacks the patterns: one that has them states `WT_SESSION`, `TERM_PROGRAM`, `ConEmuANSI` or
`TERM`. Whether a font has the patterns cannot be asked: a terminal that shows boxes takes `ascii`.

## 5. The screen

`mcpplibs.cliui.screen` is the only writer of a person's terminal, and the log holds its lock for a line of its own. Space
between blocks, and the region that is drawn again at the bottom, are its matter: it appears after 300 ms, and a row that did
not change gets no bytes, so what a person has selected in it stays selected.

- An install has one region from its first package to its last: a row for each (waiting, connecting, downloading, downloaded,
  installing), at most seven, and under them one row for all of them. A row keeps its columns through every state, and the
  result that replaces it stands in the same ones.
- The row for all of them is a bar of twenty cells and its numbers on one line:
  `⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  6 s left`. `XLINGS_PROGRESS` names an animation in
  its place, drawn on the same row: `chomp`, `stack` or `ions`; `bar` or no value is the bar, and `plain` the numbers alone. One
  package alone is named where several are counted; once nothing is fetched any more the numbers are `3 of 5 installed` and the
  time.
- The share is of what is to be fetched: an archive the download cache or an archive directory had is no part of it. One that
  was shown never goes back.
- At the end it is gone, and the results remain: one for each package up to eight, one for all of them beyond, and one for each
  failure always.
- Ctrl-C ends the region with the transfers it shows: an interrupted command leaves nothing to restore.

**The picker** stands among the output like any other block: the arrows, `j` and `k` move, Enter chooses, Esc, `q` and Ctrl-C
leave with nothing changed. It is asked only where `xlings config --interactive true` promised a person at the keyboard; where
standard output is redirected the options are numbered on standard error.

## 6. Adding a screen

A command emits a data event (`DataEvent`), whose content is an interface ([NDJSON interface v1](interface-ndjson-v1.md)), and
`modules/ui/src/view/` turns it into blocks. The event carries facts and no layout. A line that belongs to no screen is a call of §2.

`tools/lint_terminal_output.sh` fails on a write to a stream, on an escape sequence, on an icon literal and on the text of a status call that brings its own indentation or line break. Its exceptions, each with a reason, are the
writers of formats for programs and of shell code.
