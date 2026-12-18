// A program's format and its runner (design 2026-12-11 §7): which formats an environment starts on
// its kernel, and, for any other, which installed package runs it -- one function, from the
// registrations and the scope's configuration alone.
//
// A format is a name: `native` is the kernel's, an alias of its full name `<system>-<arch>`
// (`linux-x86_64`); `ok` is an openkal image's; any other is brought by a package that declares
// `runs` for it. The format table of an environment: its configuration's `[runners]` (a format to
// `native`, or to a runner package with an optional version), over the built-in rows (`native`
// and the kernel's full name are the kernel's; `ok` is `xim:okrun`'s).
export module xlings.core.xvm.runner;

import std;
import xlings.core.xvm.types;

export namespace xlings::xvm::runner {

// The full name of the kernel this environment runs on: `linux-x86_64`, `macos-aarch64`,
// `windows-x86_64`.
std::string host_format();

// Whether a program of `format` starts on the kernel here, by the environment's configured table.
bool native(std::string_view format, const std::map<std::string, std::string>& configured);

// A runner named by its package and a version condition (the deps grammar): `xim:okrun`,
// `xim:okrun@0.7.3` (that version alone), `xim:okrun>=0.7.1` (a range).
struct Condition {
    std::string package;     // as written: `xim:okrun`, or a bare name
    std::string exact;       // `@<version>`
    std::string range;       // `>=0.7.1`, `^0.7`, ...
    std::string text;
};
std::optional<Condition> parse_condition(std::string_view runner);

// The runner chosen for a program, and why: its registration (target, version key) and command.
struct Choice {
    std::string package;     // canonical: `xim:okrun`
    std::string target;      // the runner's program, as registered
    std::string versionKey;  // its version key in the records
    std::string version;     // bare
    RunsCommand command;
    std::string why;         // "the program names it", "the scope's configuration", ...
};
// No runner can be chosen: what is missing, and the command that installs it (empty when none can).
struct Refusal {
    std::string message;
    std::string install;
};

// The runner of a program of `format` whose record names `condition` (may be empty), in the scope
// whose active versions are `active` and whose configuration is `configured`: nullopt when the format
// is native here. In order: a program that names an exact version gets it; else the scope's
// configuration, else the built-in row, else the declared runner whose program is active is the
// candidate; a candidate that does not meet the condition gives way to the highest installed version
// that does; none is a needs-install refusal naming both sides.
std::expected<std::optional<Choice>, Refusal> resolve(const VersionDB& db, const Workspace& active,
                                                     const std::map<std::string, std::string>& configured,
                                                     std::string_view format, std::string_view condition);

// The records once `package`'s `version` is removed: what resolve() answers after a removal
// (`remove` names the programs a runner's removal leaves without one).
VersionDB without(const VersionDB& db, std::string_view package, std::string_view version);

// The argv the runner is started with: its command's words with `${program}` (the runner's program
// file), `${file}` (the program's file) and `${argv0}` (the name the program was started by).
std::vector<std::string> command_line(const RunsCommand& command, std::string_view program,
                                      std::string_view file, std::string_view argv0);


// The libokrun version the native entry (the door) links.
inline constexpr std::string_view entry_okrun_version = "0.8.0";

// Whether the entry's built-in libokrun (`version`) satisfies an `ok` runner condition; an empty
// condition names the built-in row (xim:okrun, any version).
bool entry_okrun_meets(std::string_view condition, std::string_view version);

// Whether the entry runs an `ok` program itself: the scope's `ok` runner, when its configuration
// names one, and the program's condition both admit the entry's libokrun. One decision for the
// shim record and for the image's start of a program that has none.
bool entry_runs_ok(const std::map<std::string, std::string>& configured, std::string_view condition,
                   std::string_view version = entry_okrun_version);

// The entry's okrun role as a runner's command (the okrun command line, xpkg §3.6):
// `${program} --argv0=${argv0} -- ${file}`.
RunsCommand entry_okrun_command();
}  // namespace xlings::xvm::runner
