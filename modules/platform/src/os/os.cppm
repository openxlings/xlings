// What this program asks of the system it runs on: its own image and process, files and links,
// processes it starts, its terminal, and who it runs as.
//
// One interface for every target, without the preprocessor (design 2026-12-11, principle 20, D26).
// What `mcpplibs.os` answers is implemented once over it (os.cpp). The rest -- the process's own
// environment, owners and the user database, the terminal's background query, the executable
// replaced in place, a directory link that needs no privilege on Windows, the lock older xlings
// takes -- is the host door's (§9.3) until it exists: declared here, defined by one unit per target
// (host/posix.cpp, host/windows.cpp, host/openkal.cpp), which the manifest selects. A name of one
// target used on another is a link error, never a branch at run time.
export module xlings.platform:os;

import std;
import mcpplibs.os;
import xlings.runtime.cancellation;

namespace xlings {
namespace platform_impl {

    // ─── This program ───

    // The file this program was started from, symlinks resolved; empty when the system does not say.
    export std::filesystem::path get_executable_path();

    export int get_pid();

    // Whether a process with this identifier is running.
    export bool is_process_alive(int pid);

    // The user's home directory; "." when the system names none.
    export std::string get_home_dir();

    // Set a variable of this process's own environment (seen by the processes it starts after).
    export void set_env_variable(const std::string& key, const std::string& value);

    // The UI language as a BCP-47 tag ("zh-CN", "en-US"), or empty. Windows has no LANG/LC_* to
    // read; elsewhere the environment answers and this is empty.
    export std::string user_ui_language();

    // ─── Shell commands ───

    // Run `cmd` through the system's shell (`/bin/sh -c`, `cmd /s /c`) with its error stream merged
    // into its output: the exit status (128 + n for a signal) and the text, or -1 when it could not
    // be started.
    export std::pair<int, std::string> run_command_capture(const std::string& cmd);

    // A shell command started in a group of its own, its output (both streams) read by wait_or_kill.
    export struct ProcessHandle {
        int pid{-1};
        std::shared_ptr<void> child;   // the started process (os.cpp), opaque to callers
    };

    export auto spawn_command(const std::string& cmd) -> ProcessHandle;

    // Wait for the command to end, at most `timeout`, or until `cancel` says so; then end it and
    // its group (a request first, then by force after two seconds). The exit status and the output,
    // or -1 when it was ended or could not be waited for.
    export auto wait_or_kill(const ProcessHandle& h,
                             CancellationToken* cancel,
                             std::chrono::milliseconds timeout) -> std::pair<int, std::string>;

    // ─── The terminal ───

    // Code pages and control sequences for the console (Windows); nothing elsewhere. Once, at start.
    export void init_console_output();

    // Whether stdout is a terminal that can be rewritten in place.
    export bool supports_rewrite_output();

    // Whether stderr is a terminal. Separate from stdout because warnings and errors go to stderr:
    // `xlings install > log` still has an interactive stderr, and `2>&1 | cat` has neither.
    export bool stderr_is_terminal();

    // Whether stdin is a terminal -- whether there is someone there to answer a question.
    export bool stdin_is_terminal();

    // Parse an accumulated terminal reply buffer for an OSC-11 background color and classify it as
    // light (true) or dark (false). Returns std::nullopt when no well-formed `rgb:RRRR/GGGG/BBBB`
    // reply is present. Pure, so the classification is testable without a controlling tty
    // (tests/unit/test_terminal_query.cpp). The buffer may contain unrelated leading bytes (e.g. a
    // CPR fence) and may be terminated by either ST (\e\\) or BEL (\a) -- parsing keys off the
    // `rgb:` marker, not the terminator.
    export std::optional<bool> parse_terminal_bg_is_light(std::string_view s);

    // Read a terminal query reply from `fd` as a framed byte stream: loop select()+read() against
    // ONE monotonic deadline, accumulating fragments into a bounded buffer, and stop as soon as the
    // DSR reply's terminator 'R' (a CPR: ESC[<row>;<col>R) is seen. The caller writes an OSC-11
    // query IMMEDIATELY followed by a DSR (ESC[6n); because terminals process input in order, the
    // CPR necessarily arrives after the OSC-11 reply (if any). Seeing it is a deterministic
    // "terminal is done" fence -- no valid OSC-11 reply body contains 'R', so the first 'R'
    // uniquely marks it.
    //
    // This fixes #368: the old single-50ms-select + single-read gave up on a slow
    // (Tabby/Electron/xterm.js) or fragmented reply, restored ECHO, and let the reply leak into the
    // parent shell. Reading through the CPR consumes the whole reply while ECHO is still disabled,
    // so nothing leaks. POSIX only (a descriptor of a terminal); defined by host/posix.cpp.
    export std::string read_terminal_query_reply(int fd, std::chrono::milliseconds timeout);

    // Query the controlling terminal for its background color via the OSC-11 sequence (xterm spec,
    // supported by xterm / iTerm2 / Alacritty / Kitty / WezTerm / modern Windows Terminal).
    // Returns std::nullopt if there's no controlling tty, the terminal doesn't respond within the
    // query deadline, or the reply is malformed. Windows conhost has no clean equivalent, so there
    // it answers nothing; XLINGS_THEME and the COLORFGBG fallback in ui::theme still apply.
    export std::optional<bool> query_terminal_is_light();

    // ─── Files ───

    // Every regular file directly in `dir` made executable (nothing to do where files carry no
    // executable bit).
    export void make_files_executable(const std::filesystem::path& dir);

    // `link` made to name the directory `target`, replacing what was there: relative where it can
    // be. False when it could not be made.
    export bool create_directory_link(const std::filesystem::path& link,
                                      const std::filesystem::path& target);

    // A directory link: `link` names the directory `target` (a symlink on POSIX, a junction on
    // Windows -- which needs no privilege). False with the reason when it could not be made.
    export bool create_dir_link(const std::filesystem::path& target, const std::filesystem::path& link,
                                std::string& error);
    // What a directory link names (absolute), or nothing when `p` is not one.
    export std::optional<std::filesystem::path> dir_link_target(const std::filesystem::path& p);

    // Free a path so something new can be written there. POSIX unlinks by name, so a running
    // executable's path is released immediately and the process keeps its inode; Windows cannot
    // delete a running executable and renames it aside instead.
    export bool displace_locked_file(const std::filesystem::path& path);

    // Atomically replace `dst` with the contents of `src`, even when `dst` is the currently running
    // executable. POSIX: copy to "<dst>.xlings.new" beside it, mode 0755, rename over -- the kernel
    // keeps the old inode for the running process. Windows: rename the live file aside to
    // "<dst>.xlings.old", copy the new one in, delete the old one (at reboot when it is still held).
    export bool atomic_replace_executable(const std::filesystem::path& src,
                                          const std::filesystem::path& dst);

    // Atomically swap two existing paths in a single, uninterruptible step. Both paths must already
    // exist. Returns true on a real atomic exchange (there is never a moment where either path is
    // missing -- so a crash/SIGKILL mid-swap cannot strand the live directory), false if the system
    // lacks the primitive (the caller must then fall back to a manual rename sequence).
    //
    // The index-artifact installer uses this to close the kill-window in its dir swap
    // (old -> backup -> new): without it, a kill between the two renames leaves the live index dir
    // missing, which on the next run degrades the official index to a destructive git clone.
    export bool atomic_swap_paths(const std::filesystem::path& a,
                                  const std::filesystem::path& b);

    // Which file object a path names -- the question `fs::equivalent` answers, as a value that can
    // key a map. Follows symlinks. Empty when the path cannot be observed: an unreadable path has no
    // identity, and a made-up one would compare equal to the next made-up one.
    export struct FileIdentity {
        std::uint64_t device {};
        std::uint64_t index  {};
        auto operator<=>(const FileIdentity&) const = default;
    };
    export std::optional<FileIdentity> file_identity(const std::filesystem::path& p);

    // An exclusive lock on a file, held until release or destruction; the system drops it when its
    // holder exits, so there is no stale lock to wait forever on.
    export class FileLock {
    public:
        FileLock() = default;
        FileLock(const FileLock&) = delete;
        FileLock& operator=(const FileLock&) = delete;
        FileLock(FileLock&& other) noexcept;
        FileLock& operator=(FileLock&& other) noexcept;
        ~FileLock();

        // `onWait` is called once as soon as the lock is known to be held by somebody else, and then
        // about every second while the wait continues, with the elapsed time.
        //
        // It exists because the wait used to be silent. A 50ms poll loop for the whole timeout
        // produces no output at all, so a second `xlings install` looked hung rather than queued --
        // which is exactly what it was reported as. A timeout of zero means wait indefinitely.
        bool acquire(const std::filesystem::path& path,
                     std::chrono::milliseconds timeout,
                     const std::function<bool()>& cancelled,
                     std::string& error,
                     const std::function<void(std::chrono::milliseconds)>&
                         onWait = {});

        // The lock now or not at all (design 2026-10-19 §3.2: a process is alive while it holds its
        // lock). False with `error` empty when another holds it; with `error` set when the lock
        // cannot be taken.
        bool try_acquire(const std::filesystem::path& path, std::string& error);

        void release();

    private:
        // The system's handle of the open file (a descriptor, or a HANDLE), -1 when none.
        std::intptr_t handle_ { -1 };
    };

    // Run `target` in place of this process: same arguments, same argv[0], so a shim handed to the
    // entry binary still dispatches under its own name, with XLINGS_HANDOFF=1. POSIX replaces the
    // image; Windows starts it, waits, and answers its exit code. Returns nothing when it could not
    // happen, and then the caller runs itself -- that is the pre-handoff behaviour, not an error.
    export std::optional<int> handoff_exec(const std::filesystem::path& target,
                                           int argc, char* argv[]);

    // ─── What platform.cpp builds on ───

    // A status std::system returned, as the command's exit code (128 + n for signal n).
    export int system_status_code(int raw);

    // A file made at `path` only if nothing is there, open for writing, not inherited by programs
    // this one starts; null with `taken` set when the name exists.
    export std::FILE* create_new_file(const std::filesystem::path& path, bool& taken);

    // What was written through `fp` on the disk (fsync, _commit).
    export bool flush_to_disk(std::FILE* fp);

    // `to` replaced by `from` in one step; on Windows also while readers hold `to` (#715).
    export std::error_code replace_file(const std::filesystem::path& from, const std::filesystem::path& to);

    // `to` made a copy of the regular file `from` that shares its blocks (FICLONE, clonefile);
    // false where the file system cannot, and nothing is left at `to`.
    export bool clone_file(const std::filesystem::path& from, const std::filesystem::path& to);

    // In a child between fork and exec: every descriptor from `first` up closed (close_range where
    // the kernel has it, else one by one below `limit`). Linux and macOS only.
    export void close_descriptors_from(int first, long limit);

    // A socket that never raises SIGPIPE on a closed peer (SO_NOSIGPIPE where the system has it);
    // false when it could not be made so. Linux and macOS only.
    export bool socket_without_sigpipe(int socket);
    // The flags of a send that never raises SIGPIPE (MSG_NOSIGNAL where the system has it).
    export int send_without_sigpipe();

    // In a child: end it when its parent ends (PR_SET_PDEATHSIG), false when the parent `parent`
    // already has. True with nothing done where the system has no such request.
    export bool die_with_parent(int parent);
    // A name for a local socket at `path` short enough for sun_path, through a descriptor of its
    // directory (`dirfd`, Linux: /proc/self/fd) or a short link (macOS); false when none can be made.
    export bool short_socket_name(const std::filesystem::path& path, std::string& name, int& dirfd);

    // In a child between fork and exec: every descriptor from 3 up closed but those in `keep`
    // (sorted), by close_range; false where the kernel has none, and the caller closes one by one.
    export bool close_ranges_except(const std::vector<int>& keep);
    // A descriptor of the process `pid` (Linux's pidfd_open), -1 where there is none.
    export int open_pidfd(int pid);
    // `signal` sent through such a descriptor (pidfd_send_signal); false where there is none.
    export bool signal_pidfd(int pidfd, int signal);

    // This process's environment as it is now, `NAME=value` each: what set_env_variable changed
    // since the start is in it. mcpplibs.os' view (and so the default environment of what it starts)
    // is the one the program was started with, so a program xlings starts is given this one.
    export std::vector<std::string> live_environment();
    // `o` given that environment (clear_env and every variable).
    export void with_live_environment(mcpplibs::os::process::spawn_options& o);

    // ─── Who this program runs as ───
    // Only the primitives live here; all policy (sudo parsing, chown-back) is in platform.cppm.

    // Whether this process runs as the system's administrator identity (euid 0).
    export bool is_root();
    // Whether this process may write into p (its effective identity).
    export bool can_write(const std::filesystem::path& p);

    // Single-path lchown (don't follow symlinks). Best-effort: ownership restoration must never
    // abort an otherwise-successful operation, so nothing is returned.
    export void lchown_path_(const std::filesystem::path& p,
                             unsigned int uid, unsigned int gid);

    // Resolve a user's home dir from the user database. Empty on lookup miss.
    export std::string home_for_user_(const std::string& name);

    // The uid that owns `p` (not followed), or nothing when it cannot be read or owners are not
    // POSIX's.
    export std::optional<unsigned int> owner_uid(const std::filesystem::path& p);
    // `p` and everything under it owned by uid:gid (links not followed); false when any of it could
    // not be.
    export bool chown_tree(const std::filesystem::path& p, unsigned int uid, unsigned int gid);

} // namespace platform_impl
} // namespace xlings
