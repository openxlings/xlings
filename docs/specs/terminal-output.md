# Terminal output

> Status: in force since 2026.12.22.2.
> Implemented in `modules/terminal` (`glyph`, `prose`, `screen`, `theme`, `uimode`), `modules/ui` (blocks and
> screens), `libxlings/src/core/log.cppm` (what a line is) and `src/front.cpp` (who shows it); asserted by
> `tests/unit/test_prose.cpp`, `tests/unit/test_ui_blocks.cpp`, `tests/unit/test_progress_output.cpp`,
> `tests/unit/test_theme.cpp`, `tests/e2e/tui_output_contract_test.sh`, `tests/e2e/download_progress_frames_test.sh` and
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
| `diag::emit` | a problem or a remark ([Diagnostics](diagnostics.md)) | its text form |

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

An icon stands at column 0 and text begins at column 3, in every block and with every icon set. A row that continues begins
under the text it continues.

A command shows no title that repeats what was typed: `list` and `search` have none and end with their total.

## 4. Text and icons

**Width.** A character of East Asian width W or F takes two columns, a combining one none, any other one.

**Breaking.** A row breaks between words, between two Chinese characters where their punctuation allows it, and after a `/` of
a path that is wider than a row. A package coordinate, a version and a command are never broken or shortened, even where they
are wider than the window: they are copied from the screen.

**Overflow.** A column of `Rows` that does not fit moves to a line of its own, in every row alike. The value of a `Field` that
does not fit beside its label stands under it. Only the description in `list` and `search` is shortened, which `…` says and
`info` gives in full. Sentences grow to 100 columns at most and tables to 120; a window under 24 columns is drawn as 24.

**Colour.** Each role has one meaning ([Themes §3](themes.md)). A verdict colours its icon and not its sentence. Nothing is said
by colour alone.

**Icons.** An icon is two columns wide, and changes in place as the state does.

| Meaning | `line` | `block` | `ascii` |
|---|---|---|---|
| waiting | `⢎⡱` | `⣀⣀` | `..` |
| under way | `⢎⡡`, turning | `⣿⣶`, moving | `->` |
| done | `⢄⠎` | `⣿⣿` | `ok` |
| failed | `⡱⢎` | `⡱⢎` | `xx` |
| warning | `⢘⡃` | `⢘⡃` | `!!` |
| the current one; the next command | `⡷` | `⡇` | `>` |

The dot sets are braille patterns (U+2800 to U+28FF), whose East Asian width is N: one column in every terminal, where `↓ ○ █`
take two in one set up for Chinese.

`xlings config --icons auto|line|block|ascii` chooses a set. `auto`, the default, is the theme's ([Themes §2](themes.md)), and
`ascii` where the locale's character set is not UTF-8 or `TERM` is `linux`. Whether a font has the patterns cannot be asked: a
terminal that shows boxes takes `ascii`.

## 5. The screen

`xlings.terminal.screen` is the only writer of a person's terminal.

**Space.** One blank line stands between two blocks of different kinds and around a diagnostic that has facts or commands; none at
the ends of a command's output, and none between results. The writer adds it: no text brings its own.

**The region that is drawn again** stands at the bottom, for downloads and for what is waited on.

- It appears after 300 ms and is drawn ten times a second. An operation that ends sooner shows its result only.
- It has at most the window's height less four rows, and at most eight: the items under way, and one row for all of them.
- Every row of it fits the window. Its secondary numbers leave first: the time left, the speed, the sizes.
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
