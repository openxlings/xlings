export module xlings.cli;

import std;

import nlohmann.json;
import mcpplibs.cmdline;
import mcpplibs.xpkg.executor;
import xlings.interface;
import xlings.core.platforms;
import xlings.core.subos;
import xlings.core.xself;
import xlings.cli.spec;
import xlings.runtime;

namespace xlings::cli {

export int run(int argc, char* argv[]);

// A tool's shim speaks seldom, and then as xlings does.
export void prepare_tool_front();

// The native entry's first-run hand-off and the stale record refresh (design 2026-12-14 E7, E9).
export void bootstrap_carried_home(const std::filesystem::path& staging, const std::string& version);
export void refresh_shim_record_if_stale(const std::string& program_name, const std::filesystem::path& invoked);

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
// After an install into the project from a shell that is in another SubOS: where it went, since that
// shell's PATH does not lead there (#764). `packages`: what the command named.
void note_shell_elsewhere_(const std::vector<std::string>& packages);

// What `install` and `remove` write into the declaration and the lock (design 2026-12-15 D117, D118):
// the environment they act on, its files, and the words that say where. cli_scope.cpp.
struct Declaring {
    bool active { false };               // false: nothing is written (--no-declare, --system)
    bool project { false };
    std::filesystem::path file;          // the xlings.toml
    std::filesystem::path lock;          // the xlings.lock beside it (`xlings.<name>.lock` for a variant)
    std::vector<std::filesystem::path> bases;        // the declarations it is built on, nearest first: their locks are where its versions start (D124)
    std::string name;                    // the project's name, or the environment's
    std::string label;                   // `project app`, `home environment dev`
    std::string phrase;                  // the conclusion line's words for where: `in subos <name>`, `in project <name>`
    platforms::Here here;                // what packages are taken from there: `linux-x86_64`, then `openkal-x86_64`
    std::function<std::string(const std::string&)> full_name;   // the package a bare name is in the indexes; unset: the default index's
};
// What an install reported for one requested package.
struct InstalledTarget {
    std::string request;
    std::string ns;
    std::string name;
    std::string version;
    std::string status;
    std::filesystem::path payload;
};
using IndexOf = std::function<std::string(std::string_view)>;
Declaring declaring_(bool global, const std::string& subos, bool no_declare, bool system);
Declaring declaring_project_(const std::filesystem::path& root, bool no_declare);
// Whether the declaration can be written: -1 go on, else the exit code, said as a diagnostic.
int declaration_writable_(const Declaring& d, std::span<const std::string> targets);
// An install that declares what it installs (`edit_declaration`: the packages were named on the command line;
// false for the bare `install` of a declaration that is already written) and keeps the lock; with --locked, it
// installs what the lock says or refuses before anything is installed. `run` does the install and reports each
// requested package; `set_context` tells the install the words for its conclusion and the versions to keep;
// `emit` sends the `declaration` record. -1: not applicable; else the exit code.
using RunInstall = std::function<int(std::span<const std::string> targets, std::vector<InstalledTarget>&)>;
using SetContext = std::function<void(const std::string& scope, bool declaration_follows, std::map<std::string, std::string> pins,
                                      std::set<std::string> by_name, bool keeps_platform)>;
using EmitRecord = std::function<void(const nlohmann::json&)>;
int install_declaring_(const Declaring& d, std::span<const std::string> targets, bool edit_declaration, bool locked,
                       const nlohmann::json* workspace, const RunInstall& run, const SetContext& set_context,
                       const IndexOf& index_of, const EmitRecord& emit, bool verbose, std::string_view unpin = {});
// The constraint a declaration gives a package on this platform (`update` moves within it).
std::optional<std::string> declared_constraint_(const Declaring& d, std::string_view package);
// `update` of a package the declaration names, with the index already asked. In a person's own environment one
// declared as a version alone, which is what `install` writes, moves to the newest and the declaration with
// it; a project's declaration is a decision of the people who share it, and stays: what is newer is said.
struct Updating {
    std::string package, name;           // `xim:gcc`, `gcc`
    std::string constraint;              // as declared
    std::string active, within, newest;  // in effect here (empty: not installed); the newest it admits; the newest
    bool pinned { false };               // the constraint is a version alone
    bool newer { false };                // `newest` is newer than `within`
    std::optional<std::pair<int, int>> revision {};   // the one in use, packaged again since: what is here, and what the index has
    std::string beside {};               // the newest of another platform of the order, where it is newer than `newest`
};
int update_declaring_(const Declaring& d, std::string_view package, const Updating& what,
                      const std::function<int(const std::string& target, bool edit_declaration)>& install);
// A package removed, and taken out of the declaration and the lock when the whole package went.
// `admitted`: whether a version of the package that the constraint admits is installed in this SubOS.
using Admitted = std::function<bool(const std::string& package, const std::string& constraint)>;
// `run` is the removal: its exit code, or nothing where the person asked said no and all stays as it is.
int remove_declaring_(const Declaring& d, std::string_view package, bool whole_package, const Admitted& admitted, const std::function<std::optional<int>()>& run,
                      const EmitRecord& emit, bool verbose);

// The parts of the command line by responsibility, for cli.cpp; not exported.
// cli_render.cpp: data events to the terminal, questions, the notices told once.
void dispatch_data_event(const DataEvent& e);
// front.cpp: how what the library says reaches a person.
void install_front_();
std::optional<int> resolve_frontend_(const std::string& uiModeFlag, bool agent_mode, bool home);
void load_configured_look_();        // the theme and the icons
void show_error_(const ErrorEvent& e);
void show_log_(const LogEvent& e);
int say_usage_error_(const std::string& message, const std::string& command);   // 2
int say_group_alone_(const spec::CommandSpec& group, const std::string& typed);   // 2
std::optional<int> show_parse_error_(const mcpplibs::cmdline::ParseError& e);    // nullopt: the parser's plain text says it
void handle_prompt(EventStream& stream, const PromptEvent& p);
void show_update_notice_once_(bool agent, bool asked);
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
