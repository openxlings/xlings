// Shell tab-completion for xlings: the shared engine (luban.climodel)
// over xlings's command tree.
//
// The engine is PURE: it knows the command tree, resolves which command and
// which positional argument the cursor is on, and asks an injected Provider
// for values that live outside the spec (installed tools, subos names, enum
// option values). The shell profiles in libxlings/src/core/xself/profile_resources.cppm
// call the hidden `xlings __complete` command, which adapts this engine's
// output (`value<TAB>description` per line) to bash/zsh/fish/PowerShell.
export module xlings.cli.completion;

import std;
export import luban.climodel;

export namespace xlings::cli::completion {

using luban::climodel::completion::Candidate;
using luban::climodel::completion::Request;
using luban::climodel::completion::Provider;
using luban::climodel::completion::complete_in;


std::vector<Candidate> complete(std::span<const std::string> words, const Provider& provider);

}  // namespace xlings::cli::completion
