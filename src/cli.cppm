export module xlings.cli;

import std;
import ftxui;

import mcpplibs.cmdline;
import mcpplibs.capi.lua;
import mcpplibs.xpkg.executor;
import xlings.interface;
import xlings.core.subos;
import xlings.core.xself;
import xlings.cli.spec;
import xlings.runtime;

namespace lua = mcpplibs::capi::lua;

namespace xlings::cli {

export int run(int argc, char* argv[]);

// After a command that changed the home and succeeded: the home's upgrade to
// this client, once per version (xself::upgrade). Never after a read-only or
// a refused command -- those leave the home exactly as it was.
export void after_command(int argc, char* argv[]);

// The project's part of the command line (cli_scope.cpp), for cli.cpp; not exported.
// A command whose scope's declaration cannot be used, or whose project's base is not an overlay
// environment: -1, the caller goes on; else the exit code. `words`: the command without global
// flags.
int project_refusal_(const std::vector<std::string>& words);
int environment_refusal_(const std::vector<std::string>& words);
// After a command wrote a project declared by a person's .xlings.json (XT-27 to XT-29).
void bring_project_forward_();

// The parts of the command line by responsibility, for cli.cpp; not exported.
// cli_render.cpp: data events to the terminal, questions, the notices told once.
void dispatch_data_event(const DataEvent& e);
void handle_prompt(EventStream& stream, const PromptEvent& p);
void show_update_notice_once_(bool agent);
void show_upgrade_notice_once_();
// cli_settings.cpp: global options, `config`, `profile`, the theme.
void apply_global_opts_(const mcpplibs::cmdline::ParsedArgs& args);
int cmd_config_(const mcpplibs::cmdline::ParsedArgs& args, EventStream& stream);
int run_profile_(int argc, char* argv[], EventStream& stream);
void load_configured_theme_();
// The sentinel `inject_omitted_values_` puts where a setting's value was left out. Split across two
// literals: `\x` eats as many hex digits as follow, so "\x01omitted" would read as \x01o +
// "mitted" -- gcc allows it, clang rejects it outright.
constexpr std::string_view kValueOmitted = "\x01" "omitted";

} // namespace xlings::cli
