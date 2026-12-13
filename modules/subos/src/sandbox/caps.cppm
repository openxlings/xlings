export module xlings.subos.caps;

import std;
import luban.subos.home_view;
import luban.subos.ports;

// What this host can do for isolation (design §18), measured, never assumed.
//
// The compiler decides what a sandbox gets from Policy + Caps; the platform
// matrix `subos status` prints is these probes (xlings.confine.gates). A
// capability is a FACT with its evidence: a backend that was found but does
// not work carries the probe's raw output, because "bwrap failed" without
// the reason is how #640's misleading sysctl advice happened.
export namespace xlings::subos::caps {

namespace fs = std::filesystem;

struct Backend {
    std::string name;            // "bwrap" | "proot"
    fs::path bin;
    // root-owned | payload | runtimedir | system -- where it was found
    // (xlings.subos.tools, the one table of where a tool may come from); a
    // machine's binary is used only when that table names its path.
    std::string source;
    bool usable { false };       // the probe passed
    std::string probe_output;    // raw stdout+stderr of a failed probe
    // Why `--disable-userns` fails with it (bwrap's first line), empty when
    // it works: a setuid bwrap does not support it, and a private policy
    // needs it.
    std::string disable_userns_fails;
    // It has overlays (--overlay-src, bwrap 0.10+): a session that keeps less
    // than everything (persist home / none) needs them.
    bool overlay { false };
};

struct Caps {
    std::string platform;                 // linux | macos | windows
    std::optional<Backend> bwrap;
    std::optional<Backend> proot;
    bool userns { false };                // unprivileged user namespaces work
    int landlock_abi { 0 };               // 0 = no Landlock
    std::optional<fs::path> pasta;        // for net=nat (only when /dev/net/tun exists)
    std::string pasta_missing;            // why not, when it is not there
    bool seccomp { false };
    std::string kernel;                   // uname release, for the cache key
};

// Where the backends are looked for, in order (design §20, #640 F10):
//   bwrap  1. /usr/lib/xlings/bwrap, root-owned and not writable by others --
//             what `self doctor --isolation --fix` installs, with a narrow
//             AppArmor profile that grants it user namespaces;
//          2. the system's /usr/bin/bwrap, /usr/local/bin/bwrap (not a shim),
//             when its probe passes -- used, and reported as the host's;
//          3. <home>/data/xpkgs/xim-x-bwrap/*/bin/bwrap.
//          No setuid: xlings neither makes one nor relies on one.
//   proot  <home>/data/xpkgs/xim-x-proot/*/bin/proot, <home>/runtimedir/proot,
//          then /usr/bin/proot, /usr/local/bin/proot when not a shim
inline constexpr std::string_view kRootOwnedBwrap = "/usr/lib/xlings/bwrap";

// Every bwrap found, in that order, each probed. The doctor reports them all.
// `fresh` probes every one again (the doctor's view) and refreshes the cache.
std::vector<Backend> bwrap_candidates(const luban::subos::HomeView& home, const luban::subos::Ports& ports, bool fresh = false);
// The first usable one that can also forbid nested user namespaces, then the
// first usable one; otherwise the first found (with its probe output).
std::optional<Backend> locate_bwrap(const luban::subos::HomeView& home, const luban::subos::Ports& ports);
// The payload only (what `xlings install bwrap` put there).
std::optional<Backend> payload_bwrap(const luban::subos::HomeView& home);
std::optional<Backend> locate_proot(const luban::subos::HomeView& home, const luban::subos::Ports& ports);

// pasta (from passt) for net=nat: the payload, then the host's at the two
// usual paths when it is not a shim. Usable only with /dev/net/tun.
std::optional<fs::path> locate_pasta(const luban::subos::HomeView& home, const luban::subos::Ports& ports, std::string& why_not);

// `bwrap --unshare-user --ro-bind / / -- /bin/true`; fills usable / probe_output,
// then the same with --disable-userns; fills disable_userns_fails.
void probe_bwrap(Backend& b);

// Locate and probe everything. Cheap enough to run per entry today; the
// cache (state/isolation-caps.json) keys on kernel + boot + backend + version.
Caps probe(const luban::subos::HomeView& home, const luban::subos::Ports& ports);

// The current platform's name.
std::string_view platform_name();

}  // namespace xlings::subos::caps
