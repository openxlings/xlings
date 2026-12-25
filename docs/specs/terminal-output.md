# Terminal output

> Status: in force since 2026.12.22.2; the width, the space, the icons and the region of §3 to §5 since 2026.12.23.1
> (design `2026-12-23-command-line-look`); the names of places (§3), the one row of progress (§5) and `info`'s SubOSes
> since 2026.12.25.1.
> Implemented in `modules/terminal` (`glyph`, `prose`, `screen`, `theme`, `uimode`), `modules/ui` (blocks and
> screens), `modules/dots` (the pictures of progress), `libxlings/src/core/log.cppm` (what a line is) and `src/front.cpp`
> (who shows it); asserted by `tests/unit/test_prose.cpp`, `tests/unit/test_ui_blocks.cpp`,
> `tests/unit/test_progress_output.cpp`, `tests/unit/test_dots.cpp`, `tests/unit/test_theme.cpp`,
> `tests/e2e/tui_output_contract_test.sh`, `tests/e2e/download_progress_frames_test.sh`, `tests/e2e/test_screens.cpp` and
> `tools/lint_terminal_output.sh`.

This specification covers what xlings writes for a person. The formats for programs are
[NDJSON interface v1](interface-ndjson-v1.md) and the documents of `--json`; a problem's content is
[Diagnostics](diagnostics.md); colours are [Themes](themes.md).

## 1. Two destinations

| Destination | What it gets |
|---|---|
| a person's terminal | icons, colour, rows broken to the window, a region that is drawn again (§3 to §6) |
| anything else | plain text: whole lines of any length, the symbols `✓ ✗ ⚠ ▸`, the tags `[error]`, `[warn]` and `[xlings]`; no colour, no cursor control, no break |

Standard output and standard error are judged each by itself. A stream is a person's terminal unless one of these holds:

- it is not a terminal;
- `--ui-mode cli`, `--agent` or `XLINGS_AGENT_MODE=1` is given, or the configuration says `ui_mode = cli`;
- a coding agent started the command, which the variables of `uimode::agent_variables` tell: `AI_AGENT`,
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

What a terminal shows is made of these and of nothing else. Drawing one is a pure function of the block and the room it is
drawn in: width, height, colour, icon set.

| Block | Holds | Used by |
|---|---|---|
| `Result` | a mark, a sentence, the lines under it | what a command did |
| `Rows` | rows of the same columns, each column with its way to overflow | `list`, `search`, `subos list`, an install's plan |
| `Fields` | labels and values, in groups | `info`, `config`, `self doctor` |
| `Message` | a mark, a summary, facts, the next commands, remarks | every diagnostic |

The first column of a row is empty, an icon stands in the next two, and text begins at column 4, in every block and with every
icon set. A row that continues begins under the text it continues. What qualifies a value or a statement (where it is from, what
it was before) stands after it in the quiet colour, and whole on the next row where this one does not hold both. Commands that
follow stand in one column and their purposes in another.

A fact there are many of (versions, SubOSes) is a list: one row of it that counts the rest (`… 296 more`), or all of it in
columns where the command was asked for everything (`info --all`).

A package is named one way wherever it is named: in `ns:name@version` the name stands out and what is around it is quiet
(`prose::coordinate`).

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

**Width.** A character of East Asian width W or F takes two columns, a combining one none, any other one.

**Breaking.** A row breaks between words, between two Chinese characters where their punctuation allows it, and after a `/` of
a path that is wider than a row. A package coordinate, a version and a command are never broken or shortened, even where they
are wider than the window: they are copied from the screen.

**Overflow.** A column of `Rows` that does not fit moves to a line of its own, in every row alike. The value of a `Field` that
does not fit beside its label stands under it. The description in `list`, `search` and an install's plan is shortened, which `…` says and
`info` gives in full; `list`'s status is shortened too, and takes a line of its own where under twelve columns are left. The window's width is the only limit a row has; a window under 24 columns is drawn as 24.

**Colour.** Each role has one meaning ([Themes §3](themes.md)). A verdict colours its icon and not its sentence. Nothing is said
by colour alone.

**Icons.** An icon is two columns wide, and changes in place as the state does.

| Meaning | `line` | `block` | `ascii` |
|---|---|---|---|
| waiting | `⠐⠂` | `⠤⠤` | `..` |
| under way | `⠢⠔`, turning | `⠿⠶`, moving | `->` |
| done | `⠢⠊` | `⠿⠿` | `ok` |
| failed | `⠕⠅` | `⠕⠅` | `xx` |
| warning | `⠼⠧` | `⠼⠧` | `!!` |
| the one in effect | `⠶` | `⠶` | `*` |
| a command to run | `⠕` | `⠇` | `>` |

The dot sets are braille patterns (U+2800 to U+28FF), whose East Asian width is N: one column in every terminal, where `↓ ○ █`
take two in one set up for Chinese. The lowest of the four rows of dots stays empty, so that the icons of two rows that follow
each other do not touch.

`xlings config --icons auto|line|block|ascii` chooses a set. `auto`, the default, is the theme's ([Themes §2](themes.md)), and
`ascii` where the locale's character set is not UTF-8 or `TERM` is `linux`. Whether a font has the patterns cannot be asked: a
terminal that shows boxes takes `ascii`.

## 5. The screen

`xlings.terminal.screen` is the only writer of a person's terminal.

**Space.** One blank line stands between two blocks of different kinds and around a diagnostic that has facts or commands, and none
between results. Output of more than one row has one before it and one after it, which set it off from the prompts; a single row
has none. The writer adds it: no text brings its own.

**The region that is drawn again** stands at the bottom, for downloads and for what is waited on.

- It appears after 300 ms and is composed ten times a second. An operation that ends sooner shows its result only.
- A composed frame reaches the terminal as the rows that differ from the one before. A row that did not change gets no bytes,
  neither its text nor an erase: a terminal drops a selection whose cells are written, so what a person has selected in it
  stays selected, while another row changes. The region is erased and drawn again whole after other output, in a window whose
  size changed, and in one too low to reach its first row.
- The numbers of the row for all of them, and of a row's item, change at most twice a second; a state an item reaches, and an
  item that comes or goes, are shown at once. An icon that turns (`Busy`) turns ten times a second.
- An install has one region from its first package to its last: a row for each (waiting, connecting, downloading, downloaded,
  installing), at most seven, and under them one row for all of them. A row keeps its columns through every state, and the
  result that replaces it stands in the same ones.
- The row for all of them is a bar of twenty cells and its numbers on one line:
  `⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇⠄⠄⠄⠄⠄⠄⠄⠄⠄  52%  3 of 5  39.4 / 75.4 MB  6.1 MB/s  6 s left`. A finished cell is `⣿`, the one the
  work is at `⡇`, a waiting one `⠄`; with the `ascii` icons the bar is `#` and `-`. `XLINGS_PROGRESS` names an animation in its
  place, drawn on the same row: how far the chomper has come (`chomp`), how far the stack is filled (`stack`), how far the
  deposit reaches (`ions`); `bar` or no value is the bar, and `plain` the numbers alone. One package alone is named where
  several are counted; once nothing is fetched any more the numbers are `3 of 5 installed` and the time.
- The share is of what is to be fetched: an archive the download cache or an archive directory had is no part of it. It
  counts bytes once every size is known, and packages until then. One that was shown never goes back.
- Every row of it fits the window. Its secondary numbers leave first, the time left before the speed; a window of fewer than 50
  columns has the numbers without the bar.
- What is written meanwhile stands above it.
- At the end it is gone, and the results remain: one for each package up to eight, one for all of them beyond, and one for each
  failure always.
- The cursor stays visible, and Ctrl-C ends the region with the transfers it shows: an interrupted command leaves nothing to
  restore.

## 6. Adding a screen

A command emits a data event (`DataEvent`), whose content is an interface ([NDJSON interface v1](interface-ndjson-v1.md)), and
`modules/ui/src/view/` turns it into blocks. The event carries facts and no layout. A line that belongs to no screen is a call of §2.

`tools/lint_terminal_output.sh` fails on a write to a stream outside the modules above, on an escape sequence or an icon literal
outside them, and on the text of a status call that brings its own indentation or line break. Its exceptions, each with a reason, are the
writers of formats for programs and of shell code.
