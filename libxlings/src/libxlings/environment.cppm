// What one environment of a home is for the programs run in it, and the runtime the home pins. A
// program that starts tools of an environment composes their environment from this; it never reads
// the environment's state files.
export module libxlings.environment;

import std;
import libxlings.events;
import libxlings.home;

export namespace libxlings::environment {

// One variable a package declares for the programs run in the environment.
struct Declaration {
    std::string variable;
    std::string op;                         // "set" or "prepend"
    std::string value;                      // may name the environment's own directory
};

// The declarations of one installed package, by its binding (`name@version`).
struct Declarer {
    std::string binding;
    std::vector<Declaration> declarations;
};

struct Info {
    std::string environment;                // its name
    std::filesystem::path dir;              // its root: what a build targets as its sysroot
    std::filesystem::path bin;              // the programs it provides
    std::string runtime;                    // the libc it is bound to ("glibc@2.44.3"); empty: none stated
    std::vector<Declarer> variables;
    std::string description;                // the environment's whole description (the record's `description`, JSON text)
    std::string note;                       // why it does not describe itself; empty when it does
    // What its packages are taken from, the first one first: what it declares, else the system's own platform and
    // openkal, without those whose programs nothing starts here. Feature `platforms`.
    std::vector<std::string> platforms {};
};

// The scope's environment as the programs run in it see it. An environment that does not describe
// itself is an Info with a note, not a problem. Feature `environment_info`.
[[nodiscard]] Result<Info> info(const Scope& scope, const Call& call = {});

// Where a program stands, in the values it was started with: the library reads no variable itself.
struct Standing {
    std::filesystem::path home;             // the home its commands act on (`XLINGS_HOME`); empty: none
    std::string active;                     // the environment its shell is in (`XLINGS_ACTIVE_SUBOS`); empty: the home's current one
    std::filesystem::path project;          // the directory of a project's `xlings.toml`; empty: none
};

// The order of platforms packages are taken from there, where a declaration states one: the nearest of the project's,
// the environment's and the Luban system's. Empty: none does. It opens no home, so that a program which holds one may
// ask it of another, and reads the declarations alone. Feature `platforms`.
[[nodiscard]] std::vector<std::string> declared_platforms(const Standing& at);

// One family's runtime in force after a pin.
struct Runtime {
    std::string tag;                        // linux-x86_64-glibc
    std::string package;
    std::string version;
};

// Pins the home's runtime of a family (`glibc@2.44.3`; `glibc@latest`: the newest installed); the
// version must be installed (`libxlings.invalid_input` says how to install it). The home's runtime
// links follow. Returns each family's runtime in force. Feature `runtime_pin`.
[[nodiscard]] Result<std::vector<Runtime>> pin_runtime(const Scope& scope, std::string_view runtime,
                                                       const Call& call = {});

}  // namespace libxlings::environment
