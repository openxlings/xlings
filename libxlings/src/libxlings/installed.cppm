// What a scope has opted into: the packages installed in it and the programs each provides.
export module libxlings.installed;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::installed {

// A package a scope has opted into.
struct Package {
    PackageRef ref;                         // namespace, name and version, all stated
    std::vector<std::string> programs;      // the programs it provides
    std::string environment;                // the environment holding it
    bool active{false};                     // it provides a program this scope runs (set only for a package with programs)
    bool degraded{false};                   // installed, but its payload is not whole
    bool from_system{false};                // the system's, seen through this scope
    std::filesystem::path dir {};           // its payload; empty where there is none. This and what follows: feature `platforms`
    // What starts each program here: its words, the program's own arguments after them (an image's are its runner's). One
    // that is started by more than words, an alias, is not in it.
    std::map<std::string, std::vector<std::string>> start {};
};

// The packages of one scope.
struct Listing {
    std::string environment;
    std::vector<Package> packages;
};

// The packages of `scope`, those whose name holds `filter` (empty: all). A payload in the store
// that this scope has not opted into is not listed.
[[nodiscard]] Result<Listing> list(const Scope& scope, std::string_view filter = {}, const Call& call = {});

}  // namespace libxlings::installed
