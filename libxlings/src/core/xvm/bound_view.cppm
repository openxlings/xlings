// The binding view of a version (design 2026-12-14, E4): the programs of the versions it is bound
// to, as what its program is started with at the front of PATH.
//
// A version that depends on a program (`bound`, the default of a runtime dependency) runs on the
// version its install resolved. The caller's PATH is not part of that: it is made from
// the install's record (`.xlings-resolution.json`) and is put in front of the child's PATH by the
// dispatch itself, so a caller that reset its environment (`env -i`) still gets the bound versions.
// A dependency that has libraries is linked (its payload is in the program's search path) and a
// version that `follow`s runs on what the scope has active: neither is in the view.
export module xlings.core.xvm.bound_view;

import std;
import nlohmann.json;

export namespace xlings::xvm {

// The `bin` directories of the versions a record binds, in the order it states them: those that
// are bound (the record's kind over the scope's `[bindings]`, keyed `<package>.<dependency>`),
// have no libraries of their own to link, and have programs.
std::vector<std::filesystem::path>
bound_bin_dirs(const nlohmann::json& record, const std::map<std::string, std::string>& bindings);

// What stands in front of the PATH of the version installed at `payload` (`<home>/data/xpkgs/<store>/<version>`): the
// `bin` directory of its view, made under `home` when it is not there; nothing when the version binds no program or the
// view cannot be made (the program then runs on the PATH it was given). On Windows a program finds its libraries and
// its files beside the path it was started by, which a link in another directory has not: there it is the `bin`
// directories themselves.
std::vector<std::filesystem::path>
bound_path(const std::filesystem::path& home, const std::filesystem::path& payload,
           const std::map<std::string, std::string>& bindings);

}  // namespace xlings::xvm
