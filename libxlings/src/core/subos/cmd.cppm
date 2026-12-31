export module xlings.core.subos;

import std;
import luban.subos.instance;
import xlings.core.view.envs;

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
                    bool yes, EventStream& stream,
                    luban::subos::instance::Enters enters = luban::subos::instance::Enters::Content);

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

// The variables a subos exports, resolved and ready to apply: its packages' (view::vars, the one
// table a shim's dispatch reads too).
inline std::vector<luban::subos::manifest::Resolved> subos_env_for_(const std::string& name) {
    return xlings::view::envs::package_envs(Config::subos_dir(name));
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
        log::aside("subos {}: {} env var(s) from {} package(s)",
                     subosName, vars.size(), providers.size());
    for (const auto& v : vars) {
        if (v.unresolved) {
            log::aside("  {} — unresolved path, skipped "
                                 "(run `xlings self doctor`)", v.var);
        } else if (v.conflicted) {
            log::aside("  {} — declared by {} packages, "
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
    // The environment's table: its person's vars over the process's, its packages' filling the rest.
    xlings::view::envs::apply(xlings::view::envs::table_of_env(Config::subos_dir(name)));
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
// libxlings/src/core/subos/cmd.cpp      lifecycle (use / list / info) and `run`
// libxlings/src/core/subos/cmd_remove.cpp remove
// libxlings/src/core/subos/create.cpp   new, new --from
// libxlings/src/core/subos/run.cpp       exec, start, cp, and the isolation flags
// libxlings/src/core/subos/configure.cpp config, status, doctor, policy packages
// libxlings/src/core/subos/audit.cpp     requests / approve / deny, report, ps, log
// libxlings/src/core/subos/root/root_cmd.cpp  new --rootfs, rollback, boot, export, diff, pack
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
// `--sandbox=<dev|private|locked>`, `--sandbox[=| ]<openkal|bwrap|proot|landlock>`,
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

std::optional<int> run_domain_operation_(const std::string& name,
    std::span<const std::string> arguments, EventStream& stream);
int declare_root_at_creation_(const std::string& name, bool rootfs, const std::string& from,
                              EventStream& stream, std::string_view domain = {});
// `subos __restore <name> --content <N> | --record <N>`: the scope's packages as content generation
// N recorded them (or, for a root generation made before content tables, its own record), made
// the scope's again and N its current generation -- without presenting: its owner has already put
// the presentation back (a root's rollback, convergence design §5.4).
int run_restore_(int argc, char* argv[], EventStream& stream, const std::function<void(std::string_view)>& usageError);
// The same by name: what the content port's `restore` asks (interface A, `scope_restore`).
// Exactly one of `content` and `record` is given.
export int restore_scope(const std::string& name, std::optional<int> content, std::optional<int> record,
                         EventStream& stream);
// A SubOS this home does not have is told: which there are, or whose it is. `inside`: environment::absent.
export void say_absent(const std::string& name, EventStream& stream, std::string_view inside = {});
// A system's generations, over the interface (design 2026-12-31 §3.2). A change of its packages -- those to install,
// to remove, to bring up to date (`*`: all), and an edition to move to -- is made as one generation that is not in
// effect: the record `generation` says its number, the one it was made from and where its /usr is. Whoever asked
// tries it there, and takes it where `expected` is still in effect, or drops it. An earlier one is taken the same way.
export struct GenerationChange {
    std::vector<std::string> install, remove, update;
    std::string edition;
};
export int prepare_generation(const std::string& name, const GenerationChange& change, const std::string& asked_by,
                              const std::string& reason, EventStream& stream, luban::runtime::CancellationToken* cancel = nullptr);
export int take_generation(const std::string& name, int number, int expected, EventStream& stream);
export int drop_generation(const std::string& name, int number, EventStream& stream);
export int keep_generation(const std::string& name, int number, bool kept, EventStream& stream);
// The home of the systems whose prefix is `at` (/xlings), made or brought up to date, with what a
// program started in it is given: the record `domain`. Nothing is started and no system is recorded
// here: whoever enters it makes systems in it by the client that is in it (interface A,
// `domain_prepare`; design 2026-12-30 D306).
export int prepare_domain(const std::string& at, EventStream& stream);
// `subos __owner-run <name> -- <program> [args...]`: a program of this home's bin/ run where the
// instance lives (its domain's namespace, when it has one): what its owner does to it there.
int run_owner_run_(int argc, char* argv[], EventStream& stream, const std::function<void(std::string_view)>& usageError);
// A root's or a machine's operation, said as its owner's (`subos.luban_tier`): the luban command
// that does it. Returns the exit code, 1.
int luban_tier_(EventStream& stream, std::string what, std::string command);
// The answer of a command that would start a program in an instance its owner enters (D293): the
// owner's own command, as the exit code; nothing where xlings enters it.
std::optional<int> entered_by_owner_(const std::string& name, EventStream& stream);
// The owner file `subos new --owner` handed over, placed where the instance lives.
std::expected<void, std::string> place_owner_file_(const std::string& name, const nlohmann::json& owner);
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
// libxlings/src/core/subos/root/root_cmd.cpp: the root projection's commands.
int run_upgrade_(int argc, char* argv[], EventStream& stream, const UsageError& usageError, bool yes);
// The move of an environment to another edition: what it comes to, told as `subos_upgrade_plan`; its making, inside the
// change it belongs to; and the move of a system, as one generation that is put in effect.
std::expected<rootcmd_::Upgrade, int> plan_upgrade_(const std::string& name, const std::string& to, bool dry, EventStream& stream);
int make_upgrade_(const rootcmd_::Upgrade& up, EventStream& stream, const UsageError& usageError);
// Its packages: one that moves serves what its version before served, one that is new takes no name another package has.
int install_edition_(const rootcmd_::Upgrade& up, EventStream& stream);
int upgrade_system_(const rootcmd_::Upgrade& up, EventStream& stream, const UsageError& usageError);
// libxlings/src/core/subos/configure.cpp: a policy package, read and locked (installed when absent).
std::expected<luban::subos::policy::Policy, std::pair<int, std::string>> select_policy_package_(const std::string& ref, bool upgrade);
int run_domain_check_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
// `subos __export-home <name> --into <dir> [--linked]`: the system home an image of the root
// carries (its packages' payloads, its own default instance and /usr generation, this client),
// written under <dir> at the home's path; the image around it is its owner's (luban export).
int run_export_home_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_diff_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);
int run_pack_(int argc, char* argv[], EventStream& stream, const UsageError& usageError);

export int run(int argc, char* argv[], EventStream& stream);

} // namespace xlings::subos
