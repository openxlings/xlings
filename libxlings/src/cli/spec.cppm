// xlings's command tree. The model it is declared with (and validation,
// help, completion) is luban.climodel (base), shared with luban.
export module xlings.cli.spec;

import std;
import nlohmann.json;
export import luban.climodel;

export namespace xlings::cli::spec {

// The model's vocabulary, which xlings' tree is declared in.
using luban::climodel::spec::Level;
using luban::climodel::spec::ArgSpec;
using luban::climodel::spec::OptionSpec;
using luban::climodel::spec::CommandSpec;
using luban::climodel::spec::ParsedManualArgs;
using luban::climodel::spec::CliError;
using luban::climodel::spec::find_in;
using luban::climodel::spec::option_aliases;
using luban::climodel::spec::global_options_of;
using luban::climodel::spec::validate_in;
using luban::climodel::spec::passthrough_from;
using luban::climodel::spec::help_json;
using luban::climodel::spec::render_help;
using luban::climodel::spec::suggest;


const CommandSpec& root();

// The record kinds a read command prints with --json (D10), by its path (`list`, `subos info`);
// empty for a command that declares none.
std::vector<std::string> records_of(std::string_view path);

const CommandSpec* find(std::span<const std::string_view> path);

// The subset of root's options every command accepts. Kept as a view over
// root() rather than a second list so `--help`, the generated reference and
// this predicate cannot disagree about what "global" means. `-h`/`--version`
// are NOT global: they are commands in their own right, and accepting them
// mid-argv would make `xlings subos new foo --version` silently create a subos.
const std::vector<const OptionSpec*>& global_options();

bool is_global_option(std::string_view token);

std::expected<ParsedManualArgs, CliError> validate_manual_argv(
    const CommandSpec& command,
    std::span<const std::string_view> argv);

nlohmann::json reference_json();

std::string agent_reference();

}  // namespace xlings::cli::spec
