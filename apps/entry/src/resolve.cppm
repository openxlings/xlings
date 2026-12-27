export module xlings.entry.resolve;

import std;

// Which xlings image runs in a scope when its shim records do not answer (design 2026-12-17 D143,
// D144): the scope's own `xlings` registration (a root system carries its own), else the home's (the
// default SubOS's workspace). A registration whose payload cannot be used is an error naming it,
// never another version; only a home with no registration at all is searched for an image.
export namespace xlings::entry::resolve {

namespace fs = std::filesystem;

// Every xlings program carries these bytes: the sign that a file is an xlings entry, whatever its version,
// and that a stale copy of it still runs the home's selection (`caps=handoff`). A home's shims are told
// from other programs by it (xvm.shim_identity), and a domain takes a dispatcher only with it
// (entry_binary.refresh_mirror). The door carries it as the client does: a release's `bin/xlings` is the
// door. Never reword it: a build is recognised by these exact bytes. A future ABI adds a second marker
// rather than changing this one. Only the two programs name it: a library that looks for it puts the text
// together, or a program it is linked into (mcpp) would be taken for an entry.
inline constexpr std::string_view kMulticallMarker = "xlings:multicall-shim:abi=1:caps=handoff:f615c0de";

// The first argument of a start that is the Lua worker (xim.lua_boundary). The door knows it: a worker
// that is an ok image cannot fence itself, and the door that starts it does it.
inline constexpr std::string_view kWorkerWord = "__xpkg-worker";

struct Target {
    enum class Kind { Image, Native, None, Broken };
    Kind kind { Kind::None };
    fs::path file;        // the image (an okb or an oke) or the native program
    std::string source;   // what named it: "scope", "home", "store", "beside the entry"
    std::string what;     // Broken: the registration and what is missing
};

// The selection a workspace document holds for `target` (a string, or `{ "active": ... }`).
std::string selection_of(const fs::path& scope_dir, std::string_view target);

// The home's selection of xlings: the default SubOS's workspace.
std::string home_selection(const fs::path& home);

// The target of a selection, resolved against the home's registrations.
Target from_registration(const fs::path& home, std::string_view selection, std::string_view arch,
                         std::string_view source);

// The registration chain: the scope's selection, then the home's; `None` when neither names one.
Target registered(const fs::path& home, const fs::path& scope_dir, std::string_view arch);

// A home without registrations (a cold home, a release root): the newest image in the store, then
// the candidates beside the entry, in order.
Target unregistered(const fs::path& home, std::string_view arch, const std::vector<fs::path>& beside_entry);

// The package a door belongs to, from the door's path: the parent of bin/ for the package's
// launcher; for a door of another architecture the package carries under libexec/xlings/<system>/
// (the one the launcher hands its calls to on Windows on ARM64), the directory three levels up.
fs::path package_of(const fs::path& door);

// The door a package carries for `system` (`<os>-<arch>`): `<package>/libexec/xlings/<system>/
// xlings-door`, `.exe` for a Windows system; `package_of` reads it back. Relative to the package's
// root when `package` is empty (the member of a package's archive).
fs::path door_of(const fs::path& package, std::string_view system);

// The image of the release whose entry `entry` is: lib/<arch>/xlings.oke of its package, or the xlings.okb beside it.
// Empty for a client that runs by itself. An entry registered as a program is no client: started by its own file it
// is asked what it was asked before, and knows no more than its file's name of what it was called.
fs::path image_of_entry(const fs::path& entry, std::string_view arch);

// The release a door was built for, from its marker `XLINGS_DOOR_BUILD=<version>` read from the file
// without running it (design 2026-12-17 D150); empty for a file that is not a door (a client carries
// the marker's name, never a version after it).
std::string door_build_of(const fs::path& file);

// The okrun whose loader a door links, from its marker `XLINGS_DOOR_OKRUN=<version>`, read the same way; empty for a
// door before 2026.12.23.1, which has none.
std::string door_okrun_of(const fs::path& file);

// Release versions compared part by part as numbers (2026.12.17.1 > 2026.12.5.3; 0.4.52 < 2026.7.1.1);
// a part that is not a number compares as text.
int compare_versions(std::string_view a, std::string_view b);

}  // namespace xlings::entry::resolve
