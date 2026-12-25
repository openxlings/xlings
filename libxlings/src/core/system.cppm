// The system a home's packages are for: an operating system and a CPU architecture. One home belongs to one
// system (design 2026-12-25 §12.2): this machine's, unless the home states another. Whatever of a package
// depends on the system -- a recipe's tables, `os.host()` and `pkginfo.arch()` in a hook, resolution, the
// runtime families -- reads `Config::system()`, never the program's own build.
export module xlings.core.system;

import std;
import mcpplibs.xpkg;
import luban.platform.target;

export namespace xlings {

struct System {
    std::string os;     // linux, macosx or windows
    std::string arch;   // as the platform's packages spell it: x86_64; aarch64 on linux, arm64 elsewhere
    [[nodiscard]] std::string str() const { return os + "-" + arch; }
    bool operator==(const System&) const = default;
};

// This machine's, as this program is built.
[[nodiscard]] System machine_system();

// `<os>-<arch>` as a person states it: the os linux, macosx or windows, the architecture by any of its names.
[[nodiscard]] std::expected<System, std::string> parse_system(std::string_view text);

// The same architecture under another of its names, or the same system.
[[nodiscard]] bool same_system(const System& a, const System& b);

// The architecture as images have it, and what they share, on every system (`lib/aarch64`, `openkal-aarch64`):
// aarch64 where the packages of macOS and of Windows say arm64.
[[nodiscard]] std::string image_arch(const System& system);

// The system whose packages this process takes: the one a call states, else the home's, else this machine's.
// `Config` states the home's when it is constructed; `Config::system()` is the same answer for its readers.
[[nodiscard]] System current_system();
void set_home_system(std::optional<System> system);
// For one call: returns the previous one.
std::optional<System> use_system(std::optional<System> system);

// The suffix of a program's file in the home. A home's files are written by its system's rules, so it is that
// system's; only what runs here goes by this machine's (`luban::platform::exe_suffix()`).
[[nodiscard]] std::string_view program_suffix();

// The program a file of the home names: its name without that suffix and nothing else (`ld.mold` is
// `ld.mold`). The inverse of `xvm::shim_filename`.
[[nodiscard]] std::string program_name_of(std::string_view file);

}  // namespace xlings

module :private;

import xlings.entry.record;

namespace xlings {

System machine_system() {
    return {std::string(luban::platform::build().os), std::string(luban::platform::build().arch)};
}

std::expected<System, std::string> parse_system(std::string_view text) {
    static constexpr std::array<std::string_view, 3> kSystems{"linux", "macosx", "windows"};
    const auto dash = text.find('-');
    const auto os = text.substr(0, dash);
    if (dash == std::string_view::npos || dash + 1 >= text.size() || std::ranges::find(kSystems, os) == kSystems.end())
        return std::unexpected(std::format("'{}' is not a system: <os>-<arch>, the os linux, macosx or windows", text));
    const auto given = text.substr(dash + 1);
    const auto* known = mcpplibs::xpkg::find_arch(given);
    if (!known) return std::unexpected(std::format("'{}' is not an architecture xlings knows", given));
    std::string arch(known->name);
    if (arch == "aarch64" && os != "linux") arch = "arm64";
    return System{std::string(os), std::move(arch)};
}

bool same_system(const System& a, const System& b) {
    return a.os == b.os && mcpplibs::xpkg::arch_matches(a.arch, b.arch);
}

std::string image_arch(const System& system) {
    const auto* known = mcpplibs::xpkg::find_arch(system.arch);
    return known ? std::string(known->name) : system.arch;
}

namespace {
std::optional<System>& home_system_() {
    static std::optional<System> v;
    return v;
}
std::optional<System>& call_system_() {
    static std::optional<System> v;
    return v;
}
}  // namespace

System current_system() {
    if (const auto& call = call_system_()) return *call;
    if (const auto& home = home_system_()) return *home;
    return machine_system();
}

void set_home_system(std::optional<System> system) { home_system_() = std::move(system); }

std::optional<System> use_system(std::optional<System> system) {
    return std::exchange(call_system_(), std::move(system));
}

std::string_view program_suffix() { return current_system().os == "windows" ? ".exe" : ""; }

std::string program_name_of(std::string_view file) { return entry::record::program_name_of(file, program_suffix()); }

}  // namespace xlings
