export module xlings.core.abi;

import std;

// One default runtime per environment (Luban OS part 3 §4).
//
// A payload's binaries do not name the glibc they were installed with. They
// name the environment's runtime through one indirection per family:
//
//   <home>/abi -> abi.gen/<n>                     switched with one rename
//   <home>/abi.gen/<n>/<family>/ld-linux-...      the loader
//   <home>/abi.gen/<n>/<family>/libc.so.6 ...     its libraries, and the
//                                                 C++ runtime's (libstdc++ ...)
//
// `<family>` is the libc provider's ABI tag (linux-x86_64-glibc). What it
// points at is the environment's choice: a home pins a version or follows the
// newest it has; a Luban system carries its own in its generation. A payload
// is therefore the same file for every environment that uses it, and changing
// the runtime -- a security fix, a newer glibc a package needs -- changes the
// links, never a payload.
export namespace xlings::abi {

namespace fs = std::filesystem;

// A runtime payload: a libc (it has a loader), the C++ runtime beside one, or the provider of a family a
// package states.
struct Provider {
    std::string package;     // glibc | musl | gcc-runtime, or the providing package's name
    std::string version;
    fs::path payload;
    fs::path loader;         // empty but for a libc
    fs::path libdir;
    std::string identity;    // "<namespace>:<name>" of a stated family's provider
};

// A family is what the files of an environment are bound through by name. The libc families are recognised by
// their packages' names (glibc, musl, gcc-runtime), and the home links their files one by one. Any other is
// what a package states (`exports.runtime.abi`, such as openkal-x86_64), on every system: the home links the
// provider's library directory as a whole, `<home>/abi/<family>`.
struct Family {
    std::string tag;                     // linux-x86_64-glibc, openkal-x86_64
    Provider libc;                       // the provider
    std::optional<Provider> cxx;
    bool stated { false };
};

// The family a libc payload belongs to, from its loader (none: not a libc).
std::optional<Family> family_of(const Provider& libc);

// What a payload of `package` is, when it is a runtime: its loader and
// library directory, read from the payload itself.
std::optional<Provider> provider_at(std::string_view package, std::string_view version, const fs::path& payload);

// Whether a package is a runtime: a libc, or the C++ runtime that goes with one.
bool is_runtime(std::string_view package);
bool is_cxx_runtime(std::string_view package);

// Whether `word`, stated by `package` as its `exports.runtime.abi`, makes it the provider of a family: a plain
// name that is not a libc family's, of a package not recognised by name.
bool states_family(std::string_view package, std::string_view word);

// The families the payloads state, and those their resolution records bound through the environment, each at
// the newest version among them: what a root built of these payloads has to hold.
std::vector<Family> stated_by(std::span<const fs::path> payloads);

// Whether the home's run-time links name `package` as a family's provider.
bool provides_family(const fs::path& home, std::string_view package);

// The indirection a consumer is bound to, as the environment sees its home.
fs::path dir(const fs::path& logicalHome, std::string_view tag);
fs::path loader_path(const fs::path& logicalHome, std::string_view tag, const fs::path& loaderName);

// The runtimes a home has, each family's choice made: the pinned version
// (`.xlings.json` "runtime": {"glibc": "2.44.3"}) when installed, otherwise
// the newest installed. A stated family that several packages provide is the
// pinned package's; else the one the home is bound to; else the official
// index's package before another's, then the first by identity.
std::vector<Family> select(const fs::path& home, const std::map<std::string, std::string>& pins = {});
std::map<std::string, std::string> pins(const fs::path& home);

// The links of a family set: `<rel>` -> target, for a home's abi generation
// or a root's own copy. A glibc family whose payload has a loader cache adds
// `etc/ld.so.cache` -> that cache (`host_cache` below).
std::vector<std::pair<fs::path, fs::path>> links(const std::vector<Family>& families);

// The runtime loader's cache (design 2026-12-18, D165-D167).
//
// A host driver's user space opens its libraries and their dependencies by
// bare name and carries no search path. The glibc payload's loader reads a
// cache beside itself -- `<payload>/etc/ld.so.cache` when a program names the
// payload's loader, `<home>/abi/etc/ld.so.cache` when it names the ABI link --
// after each object's own search path. The cache holds what the home declares:
// each package whose resolution record names `host_libdirs` (libxpkg 0.0.76,
// `exports.runtime.host_libdirs`), at its newest installed version; its host
// directories first, then the library directories of its runtime closure (the
// runtime itself excepted: each payload's `ldconfig` adds its own). It is
// derived state: written by the payload's own `ldconfig`, beside a record of
// what it was made from (`etc/ld.so.cache.xlings`), and the generation carries
// a link to it, so both spellings of the loader read one file.
struct HostLibs {
    std::vector<std::string> declarers;   // "xim:nvidia-gl-host-link@0.1.5"
    std::vector<fs::path> dirs;           // in the cache's order
    // What each declarer requires of the runtime, from its record:
    // {"xim:nvidia-gl-host-link@0.1.5", "glibc", ">=2.44.3"}.
    struct Requirement { std::string declarer, package, range; };
    std::vector<Requirement> requirements;
};
HostLibs host_libs(const fs::path& home);

fs::path cache_of(const fs::path& libcPayload);   // <payload>/etc/ld.so.cache

struct CacheReport {
    bool changed { false };
    std::vector<std::string> what;        // "<payload>: 12 directories"
    std::vector<std::string> findings;    // a cache that could not be made: where and why
    std::vector<fs::path> stale;          // missing or out of date (reported when not writing)
};
// Brings the cache of each glibc payload in the home's own store to what the
// home declares: written (a temporary file, then a rename) when missing or out
// of date, removed with its record when nothing is declared. Then the home's
// generation is refreshed, so its link follows. A cache that cannot be made is
// a finding, never a failure of the command that asked. `write = false`
// reports what is stale and changes nothing.
CacheReport host_cache(const fs::path& home, std::string_view reason, bool write = true);

struct Switched {
    bool changed { false };
    std::vector<std::string> what;       // "linux-x86_64-glibc 2.44 -> 2.44.3"
};
// Makes <home>/abi what `select` says, when it differs; records the change in
// logs/abi.ndjson and the current state in abi.json. Unchanged: nothing
// written. On Linux and macOS a new generation is switched with one rename; on
// Windows, where the libc families do not exist and neither a directory nor a
// link can be renamed over a junction, each family's junction is given its new
// target in place. Linux keeps the link even where the home has no runtime, so
// that a root can mount over it; elsewhere a home without a family has none.
std::expected<Switched, std::string> refresh(const fs::path& home, std::string_view reason);

}  // namespace xlings::abi
