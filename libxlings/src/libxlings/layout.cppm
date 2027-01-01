// Where a package's payload is in a store, and whose payload a directory is: the store's layout
// as pure functions of paths and names. Nothing is read from a home and nothing is opened, so a
// program that holds only a path (a build cache, a project file) asks the same questions as the
// package manager.
//
//   <store>/<namespace>-x-<name>/<version>     a payload (a package without namespace: <name>); one for another
//                                              platform than the system's own: <version>+<platform>
export module libxlings.layout;

import std;
import libxlings.package;

export namespace libxlings::layout {

// The directory name a package has in a store.
[[nodiscard]] std::string store_name(const PackageRef& package);

// Where `package` (its version stated) has its payload in `store`.
[[nodiscard]] std::filesystem::path payload_dir(const std::filesystem::path& store, const PackageRef& package);

// Whose payload `dir` is, by where it lies: the two components after the last `xpkgs`,
// `<store name>/<version>`, or a path inside the payload. Absent when the path has no such shape.
// Separators of either platform are read.
[[nodiscard]] std::optional<PackageRef> payload_of(std::string_view dir);

// One payload found in a store.
struct Entry {
    PackageRef package;
    std::filesystem::path dir;
};

// Every payload directory of `store` (a directory that is empty is not one), by name then
// version. A store that is absent is empty; one that cannot be read is an error of the call's
// result, not an empty list.
[[nodiscard]] std::expected<std::vector<Entry>, std::string> entries(const std::filesystem::path& store);

}  // namespace libxlings::layout
