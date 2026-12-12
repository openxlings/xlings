// xlings.test.support.sys -- the system interfaces the tests reach below mcpplibs.os: the process
// environment written, a program run on a pseudo-terminal or as a job of one, descriptors,
// sockets that carry descriptors, and Linux's seccomp (design 2026-12-11, principle 20, D25, §16.1).
//
// The tests branch on the platform with `if constexpr` over mcpplibs.os' constants. Everything
// here is declared on every system, as mcpplibs.os declares its platform modules (its R5): what
// one system has is defined only there, by the implementation unit the manifest selects for that
// target (src/sys/posix.cpp, linux.cpp, windows.cpp), so a call in a branch discarded for another
// system is no use of it and a call outside one is a link error, never a branch at run time. This
// interface reads no header; the implementation units are the only files of the test tree that do.
// The names keep POSIX's in lower case (`posix::o_rdwr`, `posix::exited(status)`): the upper-case
// ones are the C headers' macros.
export module xlings.test.support.sys;

import std;

export namespace xlings::test::sys {

// ── Every system ─────────────────────────────────────────────────────

// This process's environment, written (mcpplibs.os reads it and never writes it). An unset
// variable is absent, not empty.
void set_env(std::string_view name, std::string_view value);
void unset_env(std::string_view name);

// The volume a path is on: its device (POSIX), its volume's serial (Windows); 0 when unknown.
std::uint64_t volume_of(const std::filesystem::path& path);

// The name of the user this process runs as; empty when the system does not say.
std::string user_name();

// What std::system's return value means: the command's exit code, 128 + the signal that ended
// it, or -1 when the shell itself could not run.
int system_exit_code(int raw);

// A file held open for reading -- on Windows shared for deletion only when asked, the way a
// running program or a reader holds it. -1 when it cannot be opened.
std::intptr_t hold_open(const std::filesystem::path& path, bool share_delete);
void hold_close(std::intptr_t handle);
// Everything in the held file, read from its start.
std::string hold_read(std::intptr_t handle);

// A command run by the system's command interpreter (popen): what it wrote to its standard
// output, and its exit code (-1 when it could not be run).
struct shell_reply {
    std::string out;
    int code = -1;
};
shell_reply shell_output(std::string_view command);

// A program run with exactly the environment given, its input written and closed, its output
// and errors read until it ends or its time is up (its whole group, or job, is ended then).
struct run_request {
    std::vector<std::string> argv;
    std::map<std::string, std::string> env;
    std::filesystem::path cwd;
    std::chrono::milliseconds timeout{std::chrono::seconds(120)};
    std::string stdin_data;
    // On a pseudo-terminal (POSIX); as a background job of it; with this many columns (0: the
    // kernel's default). A background job the kernel stops ends the run with `stopped_code`.
    bool pty = false;
    bool pty_background = false;
    unsigned short pty_columns = 0;
    int stopped_code = 150;
};
struct run_reply {
    int exit_code = -1;  // -1 when it did not exit (time up, a signal)
    int signal = 0;
    bool timed_out = false;
    std::string out;  // on a pseudo-terminal: everything the terminal received
    std::string err;  // and why the run could not start, when it could not
    std::chrono::milliseconds elapsed{0};
};
run_reply run(const run_request& request);

// ── POSIX (Linux and macOS) ──────────────────────────────────────────

namespace posix {

// The constants the tests name. A failing call's reason is errno (mcpplibs.mwrap.libc).
extern const int o_rdonly, o_rdwr, o_noctty, o_nonblock;
extern const int f_getfl, f_setfl;
extern const int wnohang;
extern const int sigint, sigkill, sigterm;
extern const int eperm, eacces, eintr;
extern const int af_unix, af_inet, sock_stream, sock_dgram;
extern const int sock_cloexec;  // 0 where the system has no such flag (macOS)
extern const int msg_nosignal;

// A wait status read (WIFEXITED, WEXITSTATUS, WIFSIGNALED, WTERMSIG).
bool exited(int status);
int exit_status(int status);
bool signaled(int status);
int term_signal(int status);

// The calls, as the system has them.
int fork();
[[noreturn]] void exit_now(int code);  // _exit
int waitpid(int pid, int* status, int options);
int kill(int pid, int signal);
// The signal's action becomes the system's default (signal(SIG_DFL)): a job a terminal starts in its
// foreground receives Ctrl-C so, whatever its starter ignored.
int default_signal(int signal);
int close(int fd);
long read(int fd, void* buffer, std::size_t size);
long write(int fd, const void* buffer, std::size_t size);
long pread(int fd, void* buffer, std::size_t size, std::int64_t offset);
int open(const char* path, int flags);
int fcntl(int fd, int command, int argument = 0);
int dup2(int from, int to);
int pipe(int (&fds)[2]);
int setsid();
int getpgrp();
int tcgetpgrp(int fd);
unsigned getuid();
// Whether this user may read and write the file (access(R_OK | W_OK)).
bool can_read_write(const char* path);

// A program started in place of this one (execv), or found on PATH (execvp); returns only when
// it could not be started.
int exec(const std::string& path, const std::vector<std::string>& argv);
int exec_found(const std::string& name, const std::vector<std::string>& argv);

// Pseudo-terminals.
int posix_openpt(int flags);
int grantpt(int fd);
int unlockpt(int fd);
std::string ptsname(int fd);
// The terminal on `fd` becomes this process's controlling one (TIOCSCTTY).
int make_controlling_terminal(int fd);
// A terminal's size (TIOCSWINSZ, TIOCGWINSZ).
int set_window_size(int fd, unsigned short rows, unsigned short columns);
std::optional<std::pair<unsigned short, unsigned short>> window_size(int fd);

// Readiness: poll's answer for one descriptor read (1 ready, 0 time up, -1 failed).
int poll_readable(int fd, int timeout_ms);

// Sockets.
int socket(int domain, int type, int protocol);
int socket_pair(int (&fds)[2]);  // AF_UNIX, SOCK_STREAM
// Connects to a local socket by its path, or its abstract name written `@name` (Linux).
int connect_local(int fd, std::string_view path);
long send(int fd, const void* buffer, std::size_t size, int flags);
long recv(int fd, void* buffer, std::size_t size, int flags);
// A datagram to the loopback address's port (IPv4).
long send_to_loopback(int fd, const void* buffer, std::size_t size, std::uint16_t port);
// Bytes with descriptors attached (SCM_RIGHTS), and their reading: the bytes read (0 at the
// end, -1 failed), each descriptor that came appended to `fds`.
long send_with_descriptors(int fd, std::string_view bytes, std::span<const int> descriptors, int flags);
long receive_with_descriptors(int fd, void* buffer, std::size_t size, std::vector<int>& fds);

// A shared mapping of a file (nullptr when it fails), and its end.
void* map_shared(int fd, std::size_t size, bool writable);
int unmap(void* address, std::size_t size);

}  // namespace posix

// ── Linux ────────────────────────────────────────────────────────────

namespace linux {

// A seccomp filter (the BPF program's bytes) installed on this process, after no_new_privs:
// 0, or 10 when no_new_privs was refused, 11 when the filter was.
int install_seccomp_filter(std::span<const std::uint8_t> program);
// The terminal-injection request (TIOCSTI) on `fd`: through ioctl, and through the raw system
// call with the request's 64-bit spelling (a high bit set). -1 and errno when refused.
int inject_into_terminal(int fd, char c);
int inject_into_terminal_wide(int fd, char c);
// TIOCGWINSZ on `fd`, its result only (errno says why it failed).
int ask_window_size(int fd);
// Why the owner of this process's mount namespace cannot be seen from it (NS_GET_USERNS); none
// when it can.
std::optional<std::string> mount_namespace_owner_hidden();
// The Landlock ABI the kernel answers (landlock_create_ruleset's version query), or < 1.
int landlock_abi();

}  // namespace linux

}  // namespace xlings::test::sys
