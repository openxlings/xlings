export module xlings.core.subos;

import std;

import xlings.core.config;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import xlings.runtime;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer;
import xlings.core.utils;
import xlings.core.xself;
import xlings.core.xim.commands;  // auto_install_backend_ needs cmd_install
import xlings.subos.gpu;
import xlings.subos.graphics;
import xlings.core.subos.sandbox;
import luban.subos.manifest;
import luban.subos.policy;
import luban.subos.roles;
// Leaf module (std + json only). Same source for "is this a global option"
// that the CLI validator uses, so the two cannot disagree about `--yes`.
import xlings.cli.spec;
import luban.subos.carrier;

// What the root commands' files share (root/root_shared.cppm).
export import :root_shared;
import luban.subos.home_view;

namespace xlings::subos {

namespace fs = std::filesystem;

export struct SubosInfo {
    std::string   name;
    fs::path      dir;
    bool          isActive;
    // How many COMMAND NAMES this subos routes -- the size of its routing
    // table. Was called `toolCount` and printed as `tools`, which read as a
    // package count and is not one: one release can register dozens of names
    // (llvm registers about forty), and before the routing table existed the
    // number also included entries no version backed at all (measured: the
    // default subos on a real home reported 121 with 99 active programs).
    int           commandCount;
    // How many PACKAGES are active here, counted per RELEASE -- the answer to
    // "what have I installed", which the command count cannot give.
    // -1 means "not computed" (the caller asked for the cheap view).
    int           packageCount { -1 };
};

export struct SubosCandidateView {
    std::vector<SubosInfo> candidates;
};

export SubosCandidateView candidate_view(bool includeToolCount = true);

// The `subos_list` data event: every SubOS with its kind, its role, where it
// runs (carrier, abi) and how it is seen (view). One emitter for the CLI and
// the NDJSON interface.
export int list(EventStream& stream);

export std::vector<SubosInfo> list_all();

struct CandidateResolution_ {
    std::string selected;
    std::string reason;
    std::vector<SubosInfo> candidates;
    bool autoSelected { false };
};

struct UseNameResolution_ {
    std::string selected;
    int exitCode { 0 };
};

// Create a subos. V6: storage mode is a creation-time property
// (`--storage image|tmpfs|shared`). Non-shared modes force sandbox
// entry at use-time. The sandbox-private dirs are laid down lazily.
//
// `runtime` is the subos's declared runtime binding ("glibc@2.39"): what its
// binaries are built against. Empty means "resolve it" -- see
// resolve_default_runtime below. It is a creation-time property because
// changing it after the fact would invalidate every payload already installed.
export int create(const std::string& name, const fs::path& customDir,
                  sandbox::StorageMode storage, const std::string& imageSize,
                  const std::string& runtime,
                  EventStream& stream);

// As above, and a directory that already exists and holds files is adopted --
// registered as this subos, contents kept -- only once the user confirmed
// (terminal, or `yes` spelled `yesSpelling`). Without that, nothing is
// created and it returns 2. The forms without `yes` never adopt silently.
export int create(const std::string& name, const fs::path& customDir,
                  sandbox::StorageMode storage, const std::string& imageSize,
                  const std::string& runtime, bool yes, std::string_view yesSpelling,
                  EventStream& stream);

// What a subos gets when nobody named a runtime: the index's answer for
// manifest::DEFAULT_RUNTIME_PACKAGE, or the pinned fallback when the index
// cannot be read.
//
// It lives HERE and not in the manifest module because answering it needs the
// catalog, and that module is deliberately free of Config/xvm/catalog imports
// so its invariant checks stay testable without a home on disk. The catalog is
// read LocalOnly -- index files already on disk, no sync, no network -- which
// is the same access subos/sandbox.cpp already takes for backend availability.
//
// `resolved` distinguishes the two outcomes, and the caller must record it:
// a fallback binding and a resolved one are byte-identical in the manifest,
// and only one of them is a decision.
export struct DefaultRuntime {
    std::string binding;
    bool        resolved { false };   // false -> came from the pinned fallback
};
export DefaultRuntime resolve_default_runtime();

// Back-compat overloads. Callers that predate the runtime argument get the
// built-in default, and callers that predate storage get shared as before.
export int create(const std::string& name, const fs::path& customDir,
                  sandbox::StorageMode storage, const std::string& imageSize,
                  EventStream& stream);

export int create(const std::string& name, const fs::path& customDir,
                  EventStream& stream);

// ─────────────────────────────────────────────────────────────────────
// M2: subos new --from <spec>
//
// Two flavours dispatched by spec shape:
//   1. pkg-spec (`<ns>:<name>[@<ver>]` or `<name>@<ver>`): the source is
//      a `type="subos"` xpkg. If not yet installed, this auto-invokes
//      `xlings install <spec>` (E5 — agent always 1 command). After
//      install, the base lives at xpkgs/<ns>-x-<name>/<ver>/.
//   2. local-name: source is an existing subos in subos/<name>/. Plain
//      local fork.
//
// Both flavours land in subos/<new-name>/ with content copied from the
// base. xpkg deps remain global (shared via xpkgs/) so the fork is
// near-instant for shared storage; image storage clones home.img too.
//
// Cross-platform copy: Linux reflink-where-possible via `cp -a
// --reflink=auto`, macOS APFS clonefile via `cp -ac`, Windows std::fs
// recursive copy (full byte copy).
//
// Refs: .agents/docs/subos-as-xpkg-design-2026-05-16.md (M2, E1-E5).
namespace new_from_detail_ {

// Parse `[<ns>:]<name>[@<ver>]` → {ns, name, ver}. Empty ns if absent;
// empty ver if absent ("latest" semantics handled downstream).
struct PkgRef {
    std::string ns;
    std::string name;
    std::string ver;
};

} // namespace new_from_detail_

// `yes`: the caller's explicit auto-confirm (`-y`), passed to create() for a
// target directory that already exists -- see create().
export int new_from(const std::string& name, const fs::path& customDir,
                    sandbox::StorageMode storage, const std::string& imageSize,
                    const std::string& fromSpec, const std::string& runtime,
                    bool yes, EventStream& stream);

// `xlings subos use` modes:
//
//   spawn  (default) — exec a fresh interactive $SHELL with
//                      XLINGS_ACTIVE_SUBOS=<name> set. The user lives in a
//                      sub-context until they `exit`, then PATH / env are
//                      restored to whatever the parent shell had. Other
//                      shells are unaffected.
//   shell  (--shell) — emit shell code on stdout for the user to eval into
//                      the current shell. No fork. Useful in scripts and for
//                      tools that don't want a sub-shell layer.
//   global (--global)— legacy behavior: write activeSubos into
//                      ~/.xlings.json and re-point subos/current symlink.
//                      Affects every shell that picks up the next profile
//                      load (i.e., new shells; existing shells via the
//                      indirect symlink).
//
// All three share validation through the bounded candidate view. This keeps
// registered environments authoritative while allowing only the legacy
// default-manifest compatibility case.

namespace use_detail_ {

inline int validate_subos_(const std::string& name, EventStream& stream) {
    auto candidates = candidate_view(false).candidates;
    if (std::ranges::find(candidates, name, &SubosInfo::name)
        == candidates.end()) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::NotFound,
            .message = "subos '" + name + "' not found",
            .recoverable = true,
            .hint = "create it first: xlings subos new " + name,
        });
        return 1;
    }
    return 0;
}

// Entering a SubOS is a use site of its packages' configurations: one that was
// derived from host facts which changed since (xpkg `host_facts`) is made
// again before the entry, in that SubOS's scope (xim::reconcile_host_facts).
// One that cannot be is reported and the entry goes on: the SubOS is usable,
// and the report names what is stale and the command that refreshes it.
inline int prepare_entry_(const std::string& name, EventStream& stream) {
    if (auto rc = validate_subos_(name, stream); rc != 0) return rc;
    (void)xim::reconcile_host_facts(name, {}, stream);
    return 0;
}

// Build the new PATH for shell-level switching. The fresh subos bin goes to
// the front; any *other* xlings-managed subos bin segments are removed so
// repeated --shell / spawn calls don't pile up stale entries. The PATH
// separator differs by platform — `;` on Windows, `:` everywhere else.
inline std::string rebuild_path_for_subos_(const std::string& orig_path,
                                          const fs::path& home_dir,
                                          const fs::path& new_bin) {
    const char SEP = luban::platform::path_separator();
    auto subos_root = (luban::subos::HomeView{home_dir}.subos_root()).string();
    std::string out;
    out.reserve(orig_path.size() + new_bin.string().size() + 1);

    out += new_bin.string();

    std::size_t pos = 0;
    while (pos < orig_path.size()) {
        auto sep = orig_path.find(SEP, pos);
        auto end = (sep == std::string::npos) ? orig_path.size() : sep;
        std::string_view seg{orig_path.data() + pos, end - pos};
        // Skip empty segments and any xlings-owned subos bin — those will
        // be replaced by new_bin.
        bool is_subos_bin =
            seg.size() > subos_root.size() &&
            seg.starts_with(subos_root) &&
            (seg[subos_root.size()] == '/' || seg[subos_root.size()] == '\\');
        if (!seg.empty() && !is_subos_bin) {
            out += SEP;
            out.append(seg);
        }
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    return out;
}

// Where a provider's payload lives, for `${pkgdir}`.
//
// A binding is `<name>@<version>` and carries no namespace, while the store
// directory is `<ns>-x-<name>` (or a bare `<name>` for the primary index). So
// the bare spelling is tried first and the namespaced ones are found by scan.
// The scan is over the handful of bindings that actually appear in `envs`,
// not over the whole store.
//
// Returning empty is meaningful: expansion then leaves `${pkgdir}` in place
// rather than collapsing the value to a host path, and doctor D3 reports it.
inline fs::path pkgdir_for_binding_(std::string_view binding) {
    const auto at = binding.find('@');
    if (at == std::string_view::npos) return {};
    const std::string name(binding.substr(0, at));
    const std::string version(binding.substr(at + 1));
    if (name.empty() || version.empty()) return {};

    const auto store = Config::paths().dataDir / "xpkgs";
    std::error_code ec;

    if (auto direct = store / name / version; fs::is_directory(direct, ec))
        return direct;

    if (!fs::is_directory(store, ec)) return {};
    const auto suffix = "-x-" + name;
    for (const auto& entry : luban::platform::dir_entries(store)) {
        if (!entry.is_directory(ec)) continue;
        if (!entry.path().filename().string().ends_with(suffix)) continue;
        if (auto candidate = entry.path() / version;
            fs::is_directory(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

inline luban::subos::manifest::Placeholders placeholders_for_(const fs::path& subosDir) {
    return luban::subos::manifest::Placeholders{
        .subosdir    = subosDir,
        .home        = luban::platform::get_home_dir(),
        .xlings_home = Config::paths().homeDir,
        .pkgdir_of   = pkgdir_for_binding_,
    };
}

// Is this the name of a library that is welded to a particular ld.so?
//
// ld.so and libc.so.6 are two halves of one build and talk to each other over
// GLIBC_PRIVATE. Pairing halves from different builds does not fail to load --
// it segfaults before main, naming nothing.
//
// This list is deliberately just those two, and not the rest of the glibc set.
// The argument for a wider list is that libm and friends come from the same
// build; the argument against is measured. nvidia-gl-host-link has to offer
// the vendor library libpthread/librt/libdl, which since glibc 2.34 are
// compatibility stubs with 27, 13 and 9 defined symbols -- their
// implementations moved into libc.so.6 -- and without them the NVIDIA device
// disappears from EGL enumeration entirely. Flagging those would break a
// working configuration to prevent nothing. libm has real surface (1203
// symbols), but a host binary that picks up a mismatched libm dies with
// "version `GLIBC_2.38' not found" and names the file. Loud and diagnosable
// is not what this guard is for; it is for the failure that names nothing.
inline bool is_loader_coupled_soname_(std::string_view file) {
    return file == "libc.so.6"
        || file.starts_with("libc.musl-")
        || file.starts_with("ld-linux")
        || file.starts_with("ld-musl");
}

// Refuse to put a libc on a process-global search path.
//
// LD_LIBRARY_PATH and LD_PRELOAD are inherited by every child, and most
// children in a subos are HOST binaries running under the HOST loader. A
// directory of ours holding libc.so.6 hands them our half of a pair whose
// other half is the host's, which is the loader/libc split the rest of this
// codebase exists to prevent -- arrived at from the one direction the
// same-source assertion cannot see, because nothing we installed is wrong.
// `xlings subos use` returned a /bin/bash that died of SIGSEGV before
// printing a character, on a host whose glibc was the same upstream version
// as ours and merely a different build.
//
// Dropping the offending entry rather than the whole variable: the other
// directories on it are usually the point of the declaration, and a package
// that gathers dependencies into one directory has no way to ask for "all of
// these except the libc" today.
inline void drop_loader_coupled_dirs_(std::vector<luban::subos::manifest::Resolved>& vars) {
    for (auto& v : vars) {
        const bool is_preload = v.var == "LD_PRELOAD"
                             || v.var == "DYLD_INSERT_LIBRARIES";
        if (v.var != "LD_LIBRARY_PATH" && v.var != "DYLD_LIBRARY_PATH"
            && !is_preload) continue;

        std::vector<std::string> kept, dropped;
        std::error_code ec;
        // Hand-rolled split/join. `views::split | ranges::to<std::string>`
        // reads better and makes gcc 16 fail the whole module with "Bad file
        // data" pointing at an unrelated TU; gcc 15 compiles it. Not worth a
        // toolchain investigation for four lines.
        for (std::size_t pos = 0; pos <= v.value.size(); ) {
            const auto sep = v.value.find(':', pos);
            const auto len = (sep == std::string::npos ? v.value.size() : sep) - pos;
            std::string entry = v.value.substr(pos, len);
            pos = (sep == std::string::npos ? v.value.size() : sep) + 1;
            if (entry.empty()) { if (sep == std::string::npos) break; continue; }

            bool offends = false;
            if (is_preload) {
                offends = is_loader_coupled_soname_(
                    fs::path(entry).filename().string());
            } else if (fs::is_directory(entry, ec)) {
                for (const auto& e : luban::platform::dir_entries(entry)) {
                    if (is_loader_coupled_soname_(e.path().filename().string())) {
                        offends = true;
                        break;
                    }
                }
            }
            (offends ? dropped : kept).push_back(std::move(entry));
            if (sep == std::string::npos) break;
        }
        if (dropped.empty()) continue;

        v.value.clear();
        for (const auto& k : kept) {
            if (!v.value.empty()) v.value += ':';
            v.value += k;
        }
        for (const auto& d : dropped) {
            std::println(std::cerr,
                "[xlings]   {} — dropped {} (declared by {}): it holds a libc, "
                "and this variable is inherited by host binaries running under "
                "the host loader",
                v.var, d,
                v.providers.empty() ? std::string{"?"} : v.providers.front());
        }
    }
    std::erase_if(vars, [](const luban::subos::manifest::Resolved& v) {
        return v.value.empty() && !v.unresolved;
    });
}

// The variables a subos exports, resolved and ready to apply.
//
// Empty for a subos with no declarations, which is every subos until a package
// makes one -- so both call sites below stay silent in the common case.
inline std::vector<luban::subos::manifest::Resolved> subos_env_for_(const std::string& name) {
    const auto dir = Config::subos_dir(name);
    auto doc = luban::subos::manifest::read_document(dir);
    if (!doc) return {};
    // C2: only the providers that can take effect. A package installed at two
    // versions keeps both sections -- the dormant one is what lets `xlings use`
    // switch back without a reinstall -- but only the active one contributes.
    // Which is active is xvm's answer, recorded in this same file; nothing here
    // re-derives it. See manifest::select_effective.
    auto info = luban::subos::manifest::select_effective(luban::subos::manifest::parse(*doc),
                                           luban::subos::manifest::active_versions(*doc));
    auto vars = luban::subos::manifest::resolve(info, placeholders_for_(dir));
    drop_loader_coupled_dirs_(vars);
    return vars;
}

// UC-2: say what was injected.
//
// To stderr, always -- the `--shell` path's stdout is eval'd by the caller's
// shell, and this is a report, not code. Without it the user pipes an opaque
// blob into `eval` and cannot tell which package changed what.
//
// `summary`: the count line. Running a program in a subos (luban run, subos
// exec) says it only with -v -- its output is the program's (design
// 2026-10-19 F21); a variable that could not be set is said either way.
inline void report_injected_env_(const std::string& subosName,
                                 const std::vector<luban::subos::manifest::Resolved>& vars, bool summary = true) {
    if (vars.empty()) return;
    std::set<std::string> providers;
    for (const auto& v : vars)
        providers.insert(v.providers.begin(), v.providers.end());

    if (summary)
        std::println(std::cerr, "[xlings] subos {}: {} env var(s) from {} package(s)",
                     subosName, vars.size(), providers.size());
    for (const auto& v : vars) {
        if (v.unresolved) {
            std::println(std::cerr, "[xlings]   {} — unresolved path, skipped "
                                 "(run `xlings self doctor`)", v.var);
        } else if (v.conflicted) {
            std::println(std::cerr, "[xlings]   {} — declared by {} packages, "
                                 "conflicting", v.var, v.providers.size());
        }
    }
}

// Put a subos's declared variables into THIS process's environment.
//
// Shared by the shell-spawn path and the sandbox path. Both hand their
// environment to a child -- `run_shell` to a shell, the sandbox to
// proot/bwrap, which pass it through -- so a variable only one of them sets
// makes the same subos two different environments depending on how it was
// entered. It did: `subos use` had LIBGL_DRIVERS_PATH and
// __EGL_VENDOR_LIBRARY_DIRS, `subos use --sandbox` had neither, and a GL
// program inside the sandbox fell back to whatever the host offered without
// anything saying so.
//
// UC-1 -- a variable already set in this environment is the user's, and `set`
// leaves it alone. `prepend` still contributes, since composing is what
// prepend means.
inline void apply_subos_env_(const std::string& name) {
    const auto envVars = subos_env_for_(name);
    report_injected_env_(name, envVars, log::get_level() == log::Level::Debug);
    for (const auto& v : envVars) {
        if (v.unresolved) continue;
        const auto existing = utils::get_env_or_default(v.var);
        if (v.op == luban::subos::manifest::OP_PREPEND) {
            luban::platform::set_env_variable(v.var, luban::platform::prepend_to_list(v.var, v.value, existing, ':'));
        } else if (!utils::env_is_set(v.var)) {
            // Not `existing.empty()`: an exported-but-empty variable is a value
            // the user chose, and `set` yields to the user's value.
            luban::platform::set_env_variable(v.var, v.value);
        }
    }
}

}

// The variables a SubOS declares for the programs run in it, resolved -- what
// `subos use` and `subos exec` apply (the Port's subos_env: Luban starts a
// machine's GL qemu with its graphics stack's).
export inline std::vector<luban::subos::manifest::Resolved> declared_variables(const std::string& name) {
    return use_detail_::subos_env_for_(name);
}



// Spawn a fresh interactive shell with XLINGS_ACTIVE_SUBOS set. Uses execvp
// to replace the current process — xlings exits, the new shell takes its
// place, and `exit` returns to the parent shell with original env intact.
//
// On Windows we'd need CreateProcess + WaitForSingleObject (no exec
// equivalent); for now POSIX-only with a stub that falls back to global
// mode on Windows.
// Internal — not exported. Default `xlings subos use <name>` routes here.
// Replaces the xlings process with a fresh interactive shell that has
// XLINGS_ACTIVE_SUBOS set; `exit` returns the user to the parent shell.
//
// Nesting policy:
//   * already in the same subos → print a friendly note and exit 0
//     (no point spawning a redundant duplicate layer);
//   * already in a different subos → spawn anyway (intentional nesting),
//     but print one line so the user can see the layering they just
//     created and remembers `exit` returns them to the previous one.
//
// "Exit current subos then enter new" is not implementable from a child
// process without shell-function infrastructure (we'd have to manipulate
// the parent shell's env, which exec(2) cannot do). Users who really
// want flat semantics type `exit` first.
int use_spawn_shell(const std::string& name, EventStream& stream,
                    bool sandbox = false,
                    const std::string& sandbox_backend = "",
                    bool gpu = false,
                    const std::string& cmd = "",
                    std::optional<luban::subos::policy::Preset> preset = std::nullopt,
                    const luban::subos::policy::Overrides& overrides = {},
                    std::string_view persist = {});

// Back-compat single-arg entry point: keeps existing callers (anyone who
// imports xlings::subos::use directly) on the legacy global behavior.
// CLI dispatch goes through `run()` which uses the flag-aware path below.
export int use(const std::string& name, EventStream& stream);

export int remove(const std::string& name, EventStream& stream);

// Removing a SubOS deletes its home and every other file in it, so it happens
// only once the user confirmed: at a terminal, or through the caller's explicit
// auto-confirm (`yes`, spelled `yesSpelling` -- "-y" or "yes:true" -- in what
// is reported and logged). With neither, nothing is deleted and the call
// returns 2 with what it WOULD have deleted. The two-argument form never
// auto-confirms.
export int remove(const std::string& name, bool yes, std::string_view yesSpelling,
                  EventStream& stream);

export std::optional<SubosInfo> info(const std::string& name);

// ── Shared by this module's implementation units ─────────────────────
//
// src/core/subos/cmd.cpp   lifecycle (new / use / list / info / remove) and `run`
// src/core/subos/run.cpp       exec, start, cp, and the isolation flags
// src/core/subos/configure.cpp config, status, doctor, policy packages
// src/core/subos/audit.cpp     requests / approve / deny, report, ps, log
// src/core/subos/root/root_cmd.cpp  new --rootfs, rollback, boot, export, diff, pack
//
// Not exported: they are the module's own.

CandidateResolution_ resolve_candidate_(std::string_view query);
void emit_candidates_(EventStream& stream, const CandidateResolution_& resolution,
                      std::string_view query, std::string_view hint = {});
UseNameResolution_ resolve_use_name_(std::string_view query, EventStream& stream);
std::string pick_subos_or_fail_(std::string_view verb, EventStream& stream,
                                const std::function<void(const std::string&)>& report, int* rc);
// The instance's declared environment (its packages' env), for an entry.
std::map<std::string, std::string> declared_env_(const std::string& name);

// The isolation flags every entry shares (design §10): `--sandbox`,
// `--sandbox=<dev|private|locked>`, `--sandbox[=| ]<bwrap|proot|landlock>`,
// and the tighten-only overrides `--net`, `--fetch`, `--allow`, `--no-degrade`.
struct IsolationArgs {
    bool sandbox { false };
    std::string backend;
    std::optional<luban::subos::policy::Preset> preset;
    luban::subos::policy::Overrides overrides;
    std::vector<std::string> publish;    // --publish HOST:SANDBOX
};
// 1 = consumed, 0 = not ours, -1 = malformed (`err` says why).
int parse_isolation_flag_(std::string_view a, int& i, int argc, char* argv[],
                          IsolationArgs& x, std::string& err);
// "K=V" -> {K, V}; nullopt without '='.
std::optional<std::pair<std::string, std::string>> split_env_(std::string_view kv);
void stop_legacy_keeper_(const std::string& name);
int declare_isolation_at_creation_(const std::string& name, std::optional<luban::subos::policy::Preset> preset,
                                   const std::string& from, EventStream& stream);

// A declared instance -- a policy, or a root -- is entered sandboxed however
// it is entered (design §10; part 2 §3.1).
bool enters_sandboxed_(const std::string& name);
// The role table (part 2 §8.3), asked by every command that could hurt the
// running system: false after emitting the refusal and what to do instead.
bool role_allows_(luban::subos::roles::Op op, const std::string& name, EventStream& stream);
bool role_allows_at_(const fs::path& home, luban::subos::roles::Op op, const std::string& name, EventStream& stream);
// A subos-type xpkg's payload (its template), installed when missing; empty
// after emitting why it could not be.
fs::path resolve_base_package_(const std::string& spec, EventStream& stream);
// `subos new --dry-run` (root/root_upgrade.cpp): a template's chain, read, nothing made.
int plan_from_(const std::string& ref, EventStream& stream);
// Shared by the making of a SubOS (create.cpp) and the other commands (cmd.cpp).
nlohmann::json read_config_json_(const fs::path& path);
void write_config_json_(const fs::path& path, const nlohmann::json& json);
std::string runtime_abi_for(std::string_view binding);
bool reject_empty_subos_name_(std::string_view what, const std::string& name, EventStream& stream);
bool reject_unrouted_domain_(const std::string& name, std::string_view operation, EventStream& stream);
// Where a SubOS runs (carriers.cpp): local/native unless recorded.
struct CarrierBinding_ {
    std::string carrier { "local" };
    std::string abi { "native" };
};
std::expected<CarrierBinding_, std::string> carrier_of_(const std::string& name);
std::expected<void, std::string> record_carrier_(const std::string& name, const CarrierBinding_& b);
luban::subos::carrier::Probe probe_carrier_(std::string_view name);
int forward_to_carrier_(const CarrierBinding_& b, std::vector<std::string> args, EventStream& stream);
int run_list_(EventStream& stream, bool listAll = false);
nlohmann::json graphics_fields_(const fs::path& subosDir);
// `subos new --rootfs`, and a fork of a root (part 2 §11).
std::expected<void, std::string> preflight_domain_at_creation_(std::string_view name, bool rootfs,
    std::string_view domain, std::string_view fromSpec);
// `fellBack` (--domain-if-possible): when this host cannot build in a private
// namespace, it is set and nullopt returned -- the caller makes the instance
// in its own prefix instead.
std::optional<int> produce_domain_at_creation_(const std::string& name, bool rootfs,
    std::string_view domain, std::span<const std::string> arguments, EventStream& stream,
    bool* fellBack = nullptr);
// A routed command, or the making of a system, where the system lives; its
// events relayed when asked through the interface (design 2026-10-16 L §5).
// `held`: its errors kept there instead, for a caller that may yet make it
// another way (and then says so once).
std::expected<int, std::string> run_domain_relayed_(const xlings::home::prefix_domain::Domain& domain,
                                                   std::vector<std::string> words,
                                                   std::optional<xlings::home::domain_producer::OutputBinding> output,
                                                   bool yes, EventStream& stream, bool runtime = true,
                                                   std::vector<ErrorEvent>* held = nullptr);
// One NDJSON line of an xlings that ran elsewhere (a domain, a carrier) as an
// event of `stream`: the one decoder both relays use. `answered` takes the
// result's exit code; `held` keeps errors instead of emitting them; `adjust`
// rewrites an error as it is said here (a carrier's paths).
void relay_line_(std::string_view text, EventStream& stream, int& answered, std::vector<ErrorEvent>* held = nullptr,
                 const std::function<void(ErrorEvent&)>& adjust = {});
// Any interface capability, run where a system lives, its events relayed into
// `stream` as they come (design 2026-10-21 §7.2): the one path an event takes
// out of a domain -- run_domain_relayed_ is it for subos_command.
export std::expected<int, std::string> relay_capability_(const xlings::home::prefix_domain::Domain& domain,
                                                 std::string_view capability, const nlohmann::json& call,
                                                 std::optional<xlings::home::domain_producer::OutputBinding> output,
                                                 EventStream& stream, bool runtime = true,
                                                 std::vector<ErrorEvent>* held = nullptr);
// What `subos new --offline-from <dir>` carries -- payloads/<package dir>/
// <version>/ and index/<index>/ (as a home keeps them under data/), what `luban import`
// unpacks from an archive -- placed in `home` where it lacks them, before
// anything is fetched (design 2026-10-19 §9.3). How many were placed.
std::expected<std::size_t, std::string> seed_offline_(const fs::path& dir, const fs::path& home);

std::optional<int> run_domain_operation_(const std::string& name,
    std::span<const std::string> arguments, EventStream& stream);
int declare_root_at_creation_(const std::string& name, bool rootfs, const std::string& from,
                              EventStream& stream, std::string_view domain = {});
// Whether a root of what `manifest` declares (its `abi`) can be made here;
// the reason when not (Luban design §A5). Asked before anything is fetched.
std::optional<std::string> root_abi_refusal_(const nlohmann::json& manifest);

using UsageError = std::function<void(std::string_view)>;
int run_exec_(int argc, char* argv[], EventStream& stream);
int run_start_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_cp_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_config_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_doctor_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_status_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_requests_(std::string_view sub, int argc, char* argv[], EventStream& stream,
                  const UsageError& usageError);
int run_report_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_broker_serve_(int argc, char* argv[], const UsageError& usageError);
int run_ps_(int argc, char* argv[], EventStream& stream);
int run_log_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
// src/core/subos/root/root_cmd.cpp: the root projection's commands.
int run_rollback_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_upgrade_(int argc, char* argv[], EventStream& stream, const UsageError& usageError, bool yes);
// src/core/subos/configure.cpp: a policy package, read and locked (installed when absent).
std::expected<luban::subos::policy::Policy, std::pair<int, std::string>> select_policy_package_(const std::string& ref, bool upgrade);
int run_boot_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_check_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_domain_check_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_export_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_diff_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_pack_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);

export int run(int argc, char* argv[], EventStream& stream);

} // namespace xlings::subos
