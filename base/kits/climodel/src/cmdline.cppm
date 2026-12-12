// The parser's tree for a declared command tree (design 2026-11-27 §22.3):
// the CommandSpec tree is the one declaration; the parse, the usage errors,
// the completion protocol and `--agent-skill-doc` read the mcpplibs.cmdline
// App made from it here, so no second list of commands exists to drift.
export module luban.climodel.cmdline;

import std;
export import mcpplibs.cmdline;
import luban.climodel;

export namespace luban::climodel {

// Called for every command made, with its dotted path (`install`,
// `subos.exec`): where a program attaches the command's action.
using Binder = std::function<void(mcpplibs::cmdline::App&, std::string_view path)>;

// `--help` (and the root's `--version`) are the parser's own; every other option, argument,
// alias, level, effect and scope (annotations) and the root's synonyms are the
// declaration's. An option written with an optional value (`--sandbox
// [PRESET]`) is a flag to this parser: the command that has one parses its own
// words (and its declaration still checks them, `validate_in`).
// `provider`, when given, answers a Tab on every argument and option value
// (the program's live values: installed packages, SubOS names), as it does
// for the engine in luban.climodel. The caller enables the completion
// entry (`App::completion`) and `help <command>` (HelpOptions) if it wants them.
mcpplibs::cmdline::App to_cmdline(const spec::CommandSpec& root, std::string_view version,
                                  const Binder& bind = {}, const completion::Provider& provider = {});

// One option's parse facts, read from its syntax (`-n, --lines <N>`).
mcpplibs::cmdline::Option option_of(const spec::OptionSpec& option);

}  // namespace luban::climodel
