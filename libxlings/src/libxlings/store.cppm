// The home's store as a whole: collecting what nothing holds, the upstream homes it borrows payloads
// from and the copies it holds of theirs, and a directory that carries what an install needs to a
// machine without a network. A payload's own place is libxlings.layout's.
export module libxlings.store;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::store {

// One payload a collection removed, or would remove.
struct Collected {
    std::string name;                       // the store directory's name (`xim-x-gcc`)
    std::string version;
    std::filesystem::path path;
    std::uintmax_t bytes{};
};

struct Collection {
    bool dry_run{false};
    std::vector<Collected> removed;
    std::uintmax_t bytes{};
};

// Removes the payloads of the home's own store that no environment, no project and no root holds,
// as `xlings self clean` does; `dry_run` removes nothing and returns what would go (the plan). A
// store whose ownership cannot be proved, or an environment's state that cannot be read, refuses
// the whole collection. Feature `store_collect`.
[[nodiscard]] Result<Collection> collect(const Scope& scope, bool dry_run = false, const Call& call = {});

// A home this one borrows payloads from: its store is read after this home's own.
struct Upstream {
    std::filesystem::path home;
    std::filesystem::path store;            // empty: <home>/data/xpkgs
    std::vector<std::string> namespaces;    // empty: every namespace
};

// The home's upstreams, as its configuration states them. Feature `store_upstreams`.
[[nodiscard]] Result<std::vector<Upstream>> upstreams(const Scope& scope, const Call& call = {});

// Replaces the home's upstreams (an empty list: none); returns whether the configuration changed.
// Feature `store_upstreams`.
[[nodiscard]] Result<bool> set_upstreams(const Scope& scope, std::span<const Upstream> upstreams,
                                         const Call& call = {});

// A payload this home holds that an upstream holds too: the same name, version and packaging
// revision.
struct Duplicate {
    std::filesystem::path local;
    std::filesystem::path upstream;
};

// The home's copies of what its upstreams hold, the first upstream that has each. Feature
// `store_upstreams`.
[[nodiscard]] Result<std::vector<Duplicate>> duplicates(const Scope& scope, const Call& call = {});

// Puts a link to the upstream's payload in the place of the copy, in one step, and removes the
// copy. Refused (`libxlings.invalid_input`) unless `duplicate` is one `duplicates` finds now.
// Feature `store_upstreams`.
[[nodiscard]] Result<void> link_to_upstream(const Scope& scope, const Duplicate& duplicate, const Call& call = {});

// What a bundle holds after `download`.
struct Bundle {
    std::filesystem::path dir;
    std::size_t archives{};
    std::uintmax_t bytes{};
    std::size_t index_snapshots{};
};

// Writes into `dir` every archive the packages' closures download on this machine, named by
// content, the snapshots of the indexes that resolved them and the bundle's manifest, as
// `xlings download --with-index` does. An install given the directory (`install::Options::bundle`)
// on another machine resolves from it and takes its archives first. A package whose archive cannot
// be fetched fails the call, after the others are written. Feature `store_bundle`.
[[nodiscard]] Result<Bundle> download(const Scope& scope, std::span<const PackageRef> packages,
                                      const std::filesystem::path& dir, const Call& call = {});

// A system packages are taken for: `linux`, `macosx` or `windows`, and an architecture as a recipe of that system
// reads it (`x86_64`; `aarch64` on Linux, `arm64` elsewhere). The other spelling of aarch64 is taken too.
struct System {
    std::string os;
    std::string arch;
};

// One package's files.
struct Files {
    PackageRef package;          // namespace, name and version, all stated
    std::filesystem::path dir;   // <into>/<namespace>-x-<name>/<version>
};

// The files of the packages and of what they need to run, as they are for `system`, placed beneath `into`; a
// dependency comes before what needs it. Nothing is registered: no environment, version record or program of the
// home changes, and no configuration hook runs. An install hook runs to place its files; for a system other than
// this machine's, one that would run a program of a package fails the call, naming package and command, as does a
// file system that cannot hold the package's links or names. Archives come through the home's downloads; a
// payload already beneath `into` is kept. A system that is none is `libxlings.invalid_input`. Feature `store_fetch`.
[[nodiscard]] Result<std::vector<Files>> fetch(const Scope& scope, const System& system,
                                               std::span<const PackageRef> packages,
                                               const std::filesystem::path& into, const Call& call = {});

}  // namespace libxlings::store
