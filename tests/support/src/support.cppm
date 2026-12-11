export module xlings.test.support;

import std;
import mcpplibs.mtest;
import mcpplibs.os;
import xlings.libs.json;

// End-to-end test support (design §24.3, checkpoint T1).
//
// Four things, each with one answer:
//
//   which binary      `xlings_binary()`: $XLINGS_BIN, else the newest
//                     target/**/bin/xlings. A test never builds or guesses.
//   which home        `Home::isolated()`: a fresh directory under the system
//                     temp dir, never under $HOME, removed afterwards unless
//                     the test failed or XTEST_KEEP=1.
//   which environment `run()` starts from NOTHING and adds what the test
//                     names. Inheriting is what let XLINGS_ACTIVE_SUBOS from a
//                     developer's shell decide which subos a unit test saw.
//   why it did not run a case states what it needs as mtest attributes:
//                     `only{platform::linux}` for a place, a capability of
//                     `xlings::test::cap` for the rest (X1, design 2026-12-11
//                     §16.1). The program answers it and lists the reason of a
//                     skip; a CI job that must run a capability's cases states
//                     it in mtest's host requirements, so it cannot skip them.
export namespace xlings::test {

namespace fs = std::filesystem;

// The platform, as constants for `if constexpr`: mcpplibs.os' (design 2026-12-11 §9), the same
// the tests branch on, and not xlings::platform's -- the tool that measures the product does not
// share its modules.
inline constexpr bool is_windows = mcpplibs::os::is_windows;
inline constexpr bool is_macos = mcpplibs::os::is_macos;
inline constexpr bool is_linux = mcpplibs::os::is_linux;
inline constexpr bool is_posix = mcpplibs::os::is_posix;

// ── Capabilities ─────────────────────────────────────────────────────

// Known capability names. An unknown name in `requires_` is a test bug and
// fails the test: a typo must not turn into a permanent skip.
std::span<const std::string_view> capability_names();

// Probe one capability on this host. Cached per process.
// nullopt = present; otherwise the reason it is missing.
std::optional<std::string> probe(std::string_view capability);

// For the tools around the tests (xdev): this process's environment, and
// what std::system's return value means, without their own system headers.
void set_env(const std::string& name, const std::string& value);
// Removes a variable from this process's environment.
void unset_env(const std::string& name);
// The command's exit code, or 128 + the signal that ended it; -1 when the
// shell itself could not run.
int system_exit_code(int raw);

// ── Processes ────────────────────────────────────────────────────────

struct RunOptions {
    std::vector<std::string> argv;               // argv[0] is the program
    std::map<std::string, std::string> env;      // the WHOLE environment
    fs::path cwd;                                // empty = temp dir
    std::chrono::milliseconds timeout { std::chrono::seconds(120) };
    std::string stdin_data;                      // written, then stdin closed
    // Run on a pseudo-terminal with nothing typed. A program that waits for
    // input there times out instead of finishing -- which is the observation
    // the agent contract scan makes. POSIX only.
    bool pty { false };
    // With pty: run the program as a BACKGROUND job of that terminal (a
    // process group that is not its foreground), the way a shell's `cmd &`
    // or a command run for somebody else on their terminal is. A program that
    // changes the terminal's modes there is stopped by the kernel; the run
    // then ends with kStoppedByTerminal. POSIX only.
    bool pty_background { false };
    // With pty: the terminal's columns (0 = the kernel's default, none).
    unsigned short pty_columns { 0 };
};

// The exit code of a pty_background run whose program the kernel stopped
// for touching the terminal (SIGTTOU / SIGTTIN).
inline constexpr int kStoppedByTerminal = 150;

struct RunResult {
    int exit_code { -1 };       // -1 when it did not exit (timeout / signal)
    int signal { 0 };
    bool timed_out { false };
    std::string out;            // with pty: everything the terminal received
    std::string err;
    std::chrono::milliseconds elapsed { 0 };

    // Each line of `out` that parses as a JSON object, in order.
    std::vector<nlohmann::json> json_lines() const;
    // stdout + stderr, for failure messages.
    std::string transcript() const;
};

RunResult run(const RunOptions& options);

// The binary under test. Empty when there is none (the caller decides).
fs::path xlings_binary();

// This process's own environment, for tools (xdev) that run commands the way
// a developer would. Tests use Home::env() instead.
std::map<std::string, std::string> inherited_env();

// ── Homes ────────────────────────────────────────────────────────────

class Home {
public:
    // A new, empty xlings home in the system temp dir, with a user home
    // next to it. `name` only makes the directory recognisable.
    // Its default index/payloads use an owned loopback HTTP fixture. Only an
    // XTEST explicitly requiring network selects the real mirror.
    // `network`: the real mirror (a case that declares cap::network); else the
    // owned loopback fixture.
    static Home isolated(std::string_view name, bool network = false);

    Home(Home&&) noexcept;
    Home& operator=(Home&&) noexcept;
    Home(const Home&) = delete;
    Home& operator=(const Home&) = delete;
    ~Home();

    const fs::path& root() const { return root_; }       // $HOME of the run
    const fs::path& dir() const { return dir_; }         // $XLINGS_HOME

    // The hermetic environment every run in this home starts from.
    std::map<std::string, std::string> env() const;

    // `xlings <args...>` in this home. `extra_env` is added on top of env().
    RunResult xlings(std::vector<std::string> args,
                     std::map<std::string, std::string> extra_env = {},
                     std::chrono::milliseconds timeout = std::chrono::seconds(120)) const;
    RunResult xlings(RunOptions options) const;   // argv without the binary

    // Place a sandbox backend this host already has into the home, so a
    // sandbox test does not download one. Returns false when there is none.
    bool seed_sandbox_backend() const;

    // Keep the directory after the test (set automatically on failure).
    void keep() { keep_ = true; }

private:
    Home() = default;
    fs::path root_;
    fs::path dir_;
    bool keep_ { false };
};

// ── Failure capture ──────────────────────────────────────────────────

// Where failure artefacts go: $XTEST_ARTIFACTS, else target/xtest-artifacts.
fs::path artifacts_dir();

// This process's arguments, argv[0] first, as the system split them: on
// Windows CommandLineToArgvW over the command line it was created with (the
// rules the MSVC C runtime splits by), in UTF-8; /proc/self/cmdline on Linux;
// the C runtime's argv on macOS. A test binary run as a probe reports what a
// program it stands in for would have received.
std::vector<std::string> own_arguments();

// A file held open for reading, the way another program holds one a test
// replaces: with FILE_SHARE_READ | FILE_SHARE_WRITE, and FILE_SHARE_DELETE
// only when `share_delete` (std::ifstream and _wfopen do not give it). On
// POSIX a descriptor; sharing does not exist there. Closed when destroyed.
class HeldFile {
public:
    static std::optional<HeldFile> open(const fs::path& path, bool share_delete);
    HeldFile(HeldFile&& other) noexcept;
    HeldFile& operator=(HeldFile&& other) noexcept;
    HeldFile(const HeldFile&) = delete;
    HeldFile& operator=(const HeldFile&) = delete;
    ~HeldFile();
    // The whole content of the file this handle opened, read from its start.
    std::string read_all() const;
    void close();

private:
    HeldFile() = default;
    std::intptr_t handle_ { -1 };
};

// Small helpers shared by tests.
std::string read_file(const fs::path& path);
void write_file(const fs::path& path, std::string_view content);
std::string current_user();

// A minimal ELF64 LE executable with what a test asks of its dynamic
// section: built rather than checked in, so what a test asserts is readable.
struct ElfOptions {
    std::string interp;                  // empty => no PT_INTERP
    std::optional<std::string> rpath;    // DT_RPATH
    std::optional<std::string> runpath;  // DT_RUNPATH
    bool omitStrtab { false };           // a .dynamic with no DT_STRTAB
    std::vector<std::string> needed;     // DT_NEEDED, in order
    std::uint16_t machine { 0x3e };      // e_machine (EM_X86_64)
};
fs::path write_elf(const fs::path& path, const ElfOptions& options);

// ── Capabilities (mtest) ─────────────────────────────────────────────

// What a case may need of the machine beyond its place, answered once per
// process by probe(). A case names them as attributes:
//   UTest s{"name", cap::sandbox, [] { ... }};
namespace cap {
inline const mcpplibs::mtest::capability xlings_bin{"xlings-bin", {.test = [] { return !probe("xlings-bin"); }}};
inline const mcpplibs::mtest::capability pty{"pty", {.test = [] { return !probe("pty"); }}};
inline const mcpplibs::mtest::capability userns{"userns", {.test = [] { return !probe("userns"); }}};
inline const mcpplibs::mtest::capability mntns_owner{"mntns-owner", {.test = [] { return !probe("mntns-owner"); }}};
inline const mcpplibs::mtest::capability bwrap{"bwrap", {.test = [] { return !probe("bwrap"); }}};
inline const mcpplibs::mtest::capability sandbox{"sandbox", {.test = [] { return !probe("sandbox"); }}};
inline const mcpplibs::mtest::capability network{"network", {.test = [] { return !probe("network"); }}};
inline const mcpplibs::mtest::capability root{"root", {.test = [] { return !probe("root"); }}};
inline const mcpplibs::mtest::capability sudo{"sudo", {.test = [] { return !probe("sudo"); }}};
inline const mcpplibs::mtest::capability pasta{"pasta", {.test = [] { return !probe("pasta"); }}};
inline const mcpplibs::mtest::capability landlock{"landlock", {.test = [] { return !probe("landlock"); }}};
inline const mcpplibs::mtest::capability docker{"docker", {.test = [] { return !probe("docker"); }}};
inline const mcpplibs::mtest::capability qemu{"qemu", {.test = [] { return !probe("qemu"); }}};
inline const mcpplibs::mtest::capability kvm{"kvm", {.test = [] { return !probe("kvm"); }}};
inline const mcpplibs::mtest::capability static_xlings{"static-xlings", {.test = [] { return !probe("static-xlings"); }}};
inline const mcpplibs::mtest::capability other_volume{"other-volume", {.test = [] { return !probe("other-volume"); }}};
}  // namespace cap

// ── Fixtures ─────────────────────────────────────────────────────────

// A case of a fixture type: SetUp, the body, then TearDown whatever the body
// did (a fatal expectation ends the body by an exception).
template <class F>
void run_fixture(F& f) {
    if constexpr (requires { f.SetUp(); }) f.SetUp();
    struct after {
        F& f;
        ~after() { if constexpr (requires { f.TearDown(); }) f.TearDown(); }
    } guard{f};
    f.body_();
}

// A program-wide environment: made before the first case of the program and
// torn down after the last (SetUp and TearDown, when the type has them).
template <class E>
struct global_environment {
    E env;
    global_environment() { if constexpr (requires { env.SetUp(); }) env.SetUp(); }
    ~global_environment() { if constexpr (requires { env.TearDown(); }) env.TearDown(); }
};

// The running case's identifier as a file name ('/' and ':' replaced), for
// a directory of its own.
inline std::string case_slug() {
    auto name = mcpplibs::mtest::current_case();
    for (auto& c : name) if (c == '/' || c == '\\' || c == ':' || c == ' ') c = '_';
    return name.empty() ? std::string("case") : name;
}

// What this process writes to its standard output or error between the two
// calls, for a case that checks a function's printing.
void capture_stdout();
std::string captured_stdout();
void capture_stderr();
std::string captured_stderr();

}  // namespace xlings::test
