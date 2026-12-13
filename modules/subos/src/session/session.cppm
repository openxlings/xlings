export module xlings.subos.session;

import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.policy;

// Sessions (design §12, §16): one running sandbox per instance, hosted by a
// supervisor outside it.
//
//   host:     supervisor (an xlings process) -- the session's name, audit
//                 |  started through luban.subos.confine: a channel at its input,
//                 |  the backend and all it starts one unit (session family
//                 |  design §2a, S3b)
//   sandbox:  session-init (xlings in an internal mode, the first process)
//                 |-- the main command (the shell of `use`, or `--cmd`)
//                 `-- commands that joined (`exec`, a second `use`)
//
// A client joins by connecting to the name "session" in <home>/run/subos/<n>/
// (a mcpplibs.os channel) and handing over its standard input, output and
// error as streams. The supervisor records the request and hands request and
// streams to session-init on its channel; the command inside reads and writes
// the client's terminal or pipes directly -- nothing relays the bytes. The
// exit status comes back the same way. Clients never talk to the sandbox:
// only the supervisor does, so the sandbox cannot answer for it.
//
// Messages are one JSON object each, the streams handed over with the message
// they belong to (xlings.subos.session.wire). No program is given a
// descriptor by its number.
export namespace xlings::subos::session {

namespace fs = std::filesystem;

// Exit codes (design §12.2), shared by every surface that runs a command.
inline constexpr int kExitSetup = 125;      // failed before the command started
inline constexpr int kExitCannotRun = 126;  // found, could not be executed
inline constexpr int kExitNotFound = 127;   // not found
inline constexpr int kExitTimeout = 124;    // --timeout
// signal n -> 128 + n

// What a live session publishes in run/subos/<n>/session.json.
struct Info {
    std::string instance;
    std::string id;
    int supervisor_pid { 0 };
    int sandbox_pid { 0 };
    std::string started;            // UTC
    std::string backend;
    std::string digest;             // of the compiled spec: a join with a different spec is refused
    int ttl { 0 };                  // idle seconds after the last command; 0 = until stop
    bool detached { false };        // started by `subos start`
    // What a root keeps of it (all | home | none): a join that asks for the same joins.
    std::string persist { "all" };
};

// Idle seconds a session started for terminals (`subos use`, interactive)
// lives after its last one leaves: every terminal joins it as a peer, any of
// them leaves at once (Luban 2026-10-18 design §12).
inline constexpr int kPeerIdleSeconds = 3;

nlohmann::json to_json(const Info& i);
Info info_from_json(const nlohmann::json& j);

// The live session of an instance. A session.json whose supervisor is gone
// is stale: it is removed, and the instance has no session.
std::optional<Info> find(const luban::subos::HomeView& home, std::string_view instance);
std::vector<Info> list(const luban::subos::HomeView& home);

// ── Hosting ──────────────────────────────────────────────────────────

struct Launch {
    std::string instance;
    std::vector<std::string> argv;               // the backend's argv, session-init inside
    std::map<std::string, std::string> env;      // the backend's environment
    std::string backend;
    std::string digest;
    nlohmann::json spec;                         // SandboxSpec::describe(), for the audit
    bool audit_required { false };              // locked: refuse/terminate on a lost record
    std::map<std::string, std::string> exec_env; // base environment of joined commands
    std::vector<std::string> env_pass;           // what a joined command may add
    std::string default_cwd;                     // inside
    int ttl { 0 };
    bool detached { false };
    std::string persist { "all" };
    // Attached only: end the session after this long and return 124.
    std::optional<std::chrono::milliseconds> timeout;
    // net=nat: pasta's argv without its target. The backend then starts in a
    // user + network namespace made for it, which pasta has configured.
    std::vector<std::string> pasta;
    std::string proxy_url;                     // Linux, no-route netns and private relay
    bool trace_net { false };                  // nat connect/sendto attempts
    // The broker (xlings.subos.broker): set, the supervisor listens on
    // HomeView::broker_socket and runs what the policy allows with `exe`
    // (this client, on the host) in `broker_env`.
    std::optional<luban::subos::policy::Policy> broker_policy;
    std::vector<std::string> broker_exe;
    std::map<std::string, std::string> broker_env;
    // observe=full (design §22): every program executed in the sandbox is
    // recorded, through a seccomp user-notification filter on execve.
    bool trace_exec { false };
    // observe>=standard: host paths mapped read-write; what changed in them
    // during the session is listed when it ends.
    std::vector<std::string> rw_paths;
    // Trusted owner code refreshes a root's checked mount view before a
    // successful broker result becomes visible inside the sandbox.
    std::function<std::expected<void, std::string>(std::span<const int, 3>)> refresh_root;
    std::function<void()> finalize_root;
    // The root view as data (`root_view::View::state()`): a detached session's
    // supervisor, a program of its own, takes it over and makes the two
    // functions above of it (S3c).
    nlohmann::json root_view;
};

// A Launch as data, for the supervisor a detached session starts (S3c): all
// of it but the two functions, which the supervisor makes of `root_view`.
nlohmann::json to_json(const Launch& l);
std::expected<Launch, std::string> launch_from_json(const nlohmann::json& j);

// What session-init reads from its environment (`host` sets them; none is a
// descriptor's number): its idle TTL, whether it captures the root's mount
// view for the owner.
inline constexpr std::string_view kTtlEnv = "XLINGS_SESSION_TTL";
inline constexpr std::string_view kRootViewEnv = "XLINGS_SESSION_ROOT_VIEW";
// The terminal-injection filter (TIOCSTI, TIOCLINUX): session-init puts it up
// itself for everything it starts (SF7), where bwrap was handed it before.
inline constexpr std::string_view kBlockInjectionEnv = "XLINGS_SESSION_BLOCK_TIOCSTI";
// --sandbox landlock: the writable paths, one per line; session-init fences
// itself with them before it starts anything.
inline constexpr std::string_view kLandlockRwEnv = "XLINGS_SESSION_LANDLOCK_RW";

// Run the session to its end. Attached: returns the main command's exit code
// (128+n for a signal). Detached: starts a supervisor that outlives this
// process -- `xlings __session-supervise`, no terminal, its output the
// instance's session.log, the Launch handed over on the channel at its input
// -- and returns 0 once the session is ready, or kExitSetup.
int host(const luban::subos::HomeView& home, Launch launch);

// The session in this process, to its end, `ready` told once whether it started: what a program
// holding the Launch's functions itself runs on a thread of its own (a test's fixture with a root
// view of its own making). `host` is the product's way in.
int supervise_here(const luban::subos::HomeView& home, Launch launch, std::function<void(bool)> ready);

// `xlings __session-supervise`: the Launch and the session's Info from the
// channel at its input, `take_over` making the Launch's functions of its
// `root_view`, then the session to its end; the caller is told once whether
// it started.
int supervise_started(const luban::subos::HomeView& home,
                      const std::function<std::expected<void, std::string>(Launch&)>& take_over);

// ── Joining ──────────────────────────────────────────────────────────

struct ExecRequest {
    std::vector<std::string> argv;
    std::map<std::string, std::string> env;      // candidates; filtered by the session
    std::string cwd;                             // empty = the session's default
    std::optional<std::chrono::milliseconds> timeout;
    bool tty { false };
    // The login shell as the root's passwd says now, the joined command's
    // SHELL: the session's own is the one it started with.
    std::string shell;
};

struct ExecResult {
    int exit_code { kExitSetup };
    std::string phase;          // "setup" when it never started
    std::string error;
};

// Run a command in the live session of `instance`, with this process's
// stdin/stdout/stderr.
ExecResult join(const luban::subos::HomeView& home, std::string_view instance, const ExecRequest& request);

// A joined command's environment: the session's own, what the request
// passed that the policy lets in (`pass`: names, `PREFIX*`), and SHELL as
// the request names it now -- a login shell changed while the session ran.
std::map<std::string, std::string> joined_env(const std::map<std::string, std::string>& session_env,
                                              const nlohmann::json& request, const std::vector<std::string>& pass);

// Ask a live session to end (its supervisor ends the sandbox; the host door
// ends it outright when the supervisor does not).
bool stop(const luban::subos::HomeView& home, std::string_view instance);

// ── net=nat ──────────────────────────────────────────────────────────

// A backend's command started inside the user and network namespace that
// `xlings __netns` makes and holds while it runs; pasta joins that namespace
// through the holder's first child (luban.subos.confine). A namespace bwrap makes
// itself refuses pasta (EPERM switching to its user namespace).
std::vector<std::string> in_private_network(const std::vector<std::string>& argv);
// `xlings __netns <uid> <gid> -- <argv...>`: the holder. It makes the
// namespace while it is the only thread, then starts argv in it and ends as
// that ends; a request to end it is asked of argv.
int network_holder(std::span<const std::string> args);

// ── Inside ───────────────────────────────────────────────────────────

// `xlings __session-init [-- <argv...>]`: the sandbox's first process.
int session_init(std::span<const std::string> argv);

}  // namespace xlings::subos::session
