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

} // namespace xlings::cli
