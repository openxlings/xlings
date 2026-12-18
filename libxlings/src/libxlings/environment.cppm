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
};

// The scope's environment as the programs run in it see it. An environment that does not describe
// itself is an Info with a note, not a problem. Feature `environment_info`.
[[nodiscard]] Result<Info> info(const Scope& scope, const Call& call = {});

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
