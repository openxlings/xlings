// The kernel's isolation mechanisms, as calls (Linux; the SubOS design §16-
// §20 decides when each is used). Every one is declared everywhere and
// reports "unavailable" where the kernel does not have it, so a caller
// branches with `if constexpr (platform::is_linux)` or on the result -- never
// with an #if or a header of its own.
//
// The kernel ABIs (Landlock, seccomp, openat2) are written out in the
// implementation rather than taken from <linux/*.h>: the static musl
// toolchains' kernel headers can predate them, and the numbers are the
// kernel's stable interface.
export module xlings.platform:isolation;

import std;

export namespace xlings::platform {

// ── namespaces ───────────────────────────────────────────────────────

// In this process: a user namespace mapping this user to itself (not to
// root) and a network namespace it owns -- one an unprivileged pasta can
// join, which it cannot do for one bwrap made.
bool enter_private_network(unsigned uid, unsigned gid);

// Whether an unprivileged process here can make a user namespace and mount
// in it -- what a virtiofsd's namespace sandbox does. Ubuntu's AppArmor
// (kernel.apparmor_restrict_unprivileged_userns) lets the namespace be made
// and refuses the mount. Probed in a child; false off Linux.
bool userns_can_mount();

// ── Landlock: a write fence without namespaces ───────────────────────

namespace landlock {
// 0 when the kernel has no Landlock, or it is not in the LSM list.
int abi();
// From here on this process and its children may write only beneath `rw`
// (paths that do not exist grant nothing). Sets no_new_privs. `scoped`
// (ABI 6, Linux 6.12) also keeps it from signalling processes and reaching
// abstract unix sockets outside the fence; a kernel without it fences writes.
std::expected<void, std::string> restrict_writes(std::span<const std::filesystem::path> rw,
                                                 bool scoped = false);
}  // namespace landlock

// ── seccomp ──────────────────────────────────────────────────────────

namespace seccomp {
// `ioctl(TIOCSTI | TIOCLINUX)` refused with EPERM, as the bytes bwrap reads
// from `--seccomp <fd>`. Empty on an architecture this does not know.
std::vector<std::uint8_t> block_terminal_injection();
std::size_t instruction_count(std::span<const std::uint8_t> program);
// Installs a classic filter (such as the one above) in this program, under
// no_new_privs: it holds for everything this program starts from then on.
// false where it could not be installed (or off Linux).
bool install(std::span<const std::uint8_t> program);

// execve / execveat turned into user notifications, installed in this
// process (inherited by everything it starts); the listener, or -1.
int exec_listener();
struct ExecNotice {
    int pid { 0 };
    std::string path;           // empty when it could not be read safely
    std::uint64_t id { 0 };
};
// The next exec the listener holds, still blocked until complete_exec().
// nullopt when there was nothing to read.
std::optional<ExecNotice> next_exec(int listener);
// Audit must be stored before allowing the exec; false denies it with EACCES.
bool complete_exec(int listener, std::uint64_t id, bool allow);
}  // namespace seccomp

// ── the filesystem, beneath a root ───────────────────────────────────
//
// Paths under `root` are resolved without following a link at any level
// (openat2 RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS, a per-component O_NOFOLLOW
// walk before Linux 5.6). A link at the destination is replaced, a linked
// directory on the way refused, and a link copied out is copied as a link.
// Elsewhere: std::filesystem's copy.

// host `src` -> `root` / `rel` (a file, a directory's contents; `rel` ending
// in `/` or naming a directory of its own receives `src` inside it).
std::expected<void, std::string> copy_into_beneath(const std::filesystem::path& src,
                                                   const std::filesystem::path& root,
                                                   const std::filesystem::path& rel);
// `root` / `rel` -> host `dst`.
std::expected<void, std::string> copy_out_of_beneath(const std::filesystem::path& root,
                                                     const std::filesystem::path& rel,
                                                     const std::filesystem::path& dst);

// ── facts ────────────────────────────────────────────────────────────

struct FileOwnership {
    unsigned uid { 0 };
    unsigned mode { 0 };        // st_mode, type and permission bits
};
std::optional<FileOwnership> file_ownership(const std::filesystem::path& path);

// `uname -r`; empty where there is none.
std::string kernel_release();

// ── a machine's first process (SubOS design part 2 §8.2) ─────────────
//
// For stage-0, PID 1 of a machine whose root is a SubOS: the kernel's file
// systems (proc, sysfs, devtmpfs, tmpfs) at `target`, created when missing;
// already mounted is success. And `/` read-write, which the kernel mounts
// read-only unless told otherwise.
bool mount_kernel_fs(std::string_view type, const std::filesystem::path& target);
// A tmpfs at `target` with permissions `mode` (0755, 01777): no devices,
// and no set-user-ID programs unless `setuid` (a machine's root-owned sudo
// lives on one; design 2026-10-20 WuXian §13.1).
bool mount_tmpfs(const std::filesystem::path& target, unsigned mode, bool setuid = false);
bool remount_root_rw();
bool is_pid1();
// `dir` opened and left open across exec (no close-on-exec): the init that
// replaces this process holds it, so the mount it is on stays in use.
bool hold_across_exec(const std::filesystem::path& dir);

// ── a Luban machine's first process (Luban OS architecture §8.1) ──────
//
// A virtio 9p share by its tag at `target` (created when missing): how the
// environment's own tree and the home reach the guest. The share's file
// systems a mount moves with it; `/` becomes `newroot` (switch_root without
// deleting the initramfs, which the kernel frees). Power off after sync.
bool mount_9p(std::string_view tag, const std::filesystem::path& target, bool read_only);
// The same share over virtio-fs (a Mac's Virtualization.framework shares no 9p).
bool mount_virtiofs(std::string_view tag, const std::filesystem::path& target, bool read_only);
bool move_mount(const std::filesystem::path& from, const std::filesystem::path& to);
// `from` seen again at `to` (an existing directory; links on the way are followed).
bool bind_mount(const std::filesystem::path& from, const std::filesystem::path& to);
bool switch_root(const std::filesystem::path& newroot);
// `path` owned by root with `mode` (the setuid bit too): what a share that
// shows the host's owner cannot give a file (sudo refuses anything else).
bool own_by_root(const std::filesystem::path& path, unsigned mode);
[[noreturn]] void power_off();
bool set_hostname(std::string_view name);

}  // namespace xlings::platform
