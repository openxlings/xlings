// The versions of one program installed in a scope, and which of them serves. Listing reads;
// activating writes the scope.
export module libxlings.versions;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::versions {

// One installed version of a program.
struct Version {
    std::string ns;                             // the namespace of the index it came from; empty when it has none
    std::string version;                        // the bare version
    bool active{false};                         // the one this scope runs
    std::filesystem::path path;                 // where it is installed, when it says
    bool from_system{false};                    // the system's, seen through this scope
    std::string platform {};                    // the one it is a release for. Feature `platforms`
};

// The versions of one program in one scope.
struct List {
    std::string program;                        // the name asked
    std::string environment;                    // the scope's environment, by name
    std::vector<Version> versions;
};

// The versions of `program` this scope has. Never switches anything.
[[nodiscard]] Result<List> list(const Scope& scope, std::string_view program, const Call& call = {});

struct ActivateOptions {
    bool force{false};      // switch although a dependent that follows the program does not allow that version
};

// Makes `version` the one `program` runs in this scope, and reports the scope after it. `1.8.1+openkal` names the release
// of a platform, and `+openkal` the version in use on that platform.
[[nodiscard]] Result<Change> activate(const Scope& scope, std::string_view program, std::string_view version,
                                      const ActivateOptions& options = {}, const Call& call = {});

}  // namespace libxlings::versions
