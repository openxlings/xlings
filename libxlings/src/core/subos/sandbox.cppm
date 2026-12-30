export module xlings.core.subos.sandbox;

import std;

import xlings.core.config;
import luban.platform;
import xlings.runtime;
import xlings.core.xim.commands;  // auto_install_backend_ needs cmd_install
import xlings.subos.gpu;
import luban.subos.policy;
import nlohmann.json;
import xlings.core.xvm.shim;   // resolve_owner_home: reject another home's shim

// Runtime isolation for a subos: proot/bwrap backends, storage images, GPU
// passthrough, and entering an isolated session.
//
// Split out of subos.cppm, which was 2285 lines holding three unrelated
// things: which versions are active (selection), the FHS tree they are
// materialized into (view), and this. The three have different lifetimes,
// different failure modes and different correctness criteria, and naming them
// alike is why "should this state be per-subos" had no single answer.
//
// The coupling turned out to be one directory path and one environment
// variable name -- across ~800 lines this code referenced the version model
// only as `subos_dir` (somewhere to bind-mount) and XLINGS_ACTIVE_SUBOS
// (something to set in the child). There is no shared invariant, which is why
// this move is mechanical and why getting it wrong fails to compile rather
// than failing quietly at runtime.
//
// Nothing here changes behaviour, and nothing here is user-visible: the
// command surface is unchanged. `subos use <n> --sandbox` still dispatches
// here, because a sandbox is always some subos's sandbox -- promoting it to a
// top-level command would only make users repeat the subos name.
//
// Refs: .agents/docs/2026-07-31-xvm-subos-architecture-review.md D5
namespace xlings::subos::sandbox {

namespace fs = std::filesystem;

// ── Storage mode (V6) ──────────────────────────────────────────────
// Storage isolation mode for sandbox data. Set at subos creation time
// via `--storage <mode>`, persisted in subos/.xlings.json["storage"].
// `image` and `tmpfs` are consumed only on the sandbox path; shell-
// level entry stays env/PATH-only regardless of storage mode (the two
// axes are orthogonal per V4 design — see use_spawn_shell).
export enum class StorageMode { Shared, Image, Tmpfs };

export inline std::string storage_to_string_(StorageMode m) {
    switch (m) {
    case StorageMode::Image: return "image";
    case StorageMode::Tmpfs: return "tmpfs";
    default: return "shared";
    }
}

export inline StorageMode storage_from_string_(const std::string& s) {
    if (s == "image") return StorageMode::Image;
    if (s == "tmpfs") return StorageMode::Tmpfs;
    return StorageMode::Shared;
}

// Read storage mode from subos config file.
export StorageMode read_storage_mode_(const fs::path& subos_dir);


// /etc/* templates for POSIX sandboxes (plain data, compiled everywhere).

inline constexpr std::string_view kEtcHosts =
    "127.0.0.1 localhost\n::1 localhost\n";
inline constexpr std::string_view kEtcNsswitch =
    "hosts: files dns\npasswd: files\ngroup: files\n";

// Minimal user shell rc files written into <subos>/home/<user>/ at
// init. Without these, bash starts with no .bashrc / .profile (sandbox
// $HOME is fresh empty dir, dotfile isolation by design) and never
// sources the xlings profile — so the prompt pill is missing AND
// PATH doesn't pick up the per-subos bin dir. We seed minimal rc
// files that just chain into the host xlings profile; user can edit
// these to add their own customizations later (they're sandbox-private
// so they won't pollute host).
// $XLINGS_HOME, not $HOME/.xlings.
//
// The sandbox already carries XLINGS_HOME in, correctly. These rc files did
// not read it, so a subos living in a non-default home sourced the DEFAULT
// home's profile and came up with `PATH[0]=$HOME/.xlings/subos/<name>/bin` —
// a directory that does not exist there. The shell starts fine and the first
// command reports `cannot execute: required file not found`, naming a path
// the user never asked for.
//
// Two readers of "which home is this", one taking the environment and one
// assuming the default. They agree for everybody using ~/.xlings, which is
// why it went unnoticed.
inline constexpr std::string_view kSandboxBashrc =
    "# xlings sandbox bashrc — chains to the xlings profile of THIS home so\n"
    "# PATH / prompt pill / XLINGS_BIN are set up. Edit this file to add your\n"
    "# own customizations (it's sandbox-private at <subos>/home/<user>).\n"
    "_xlings_profile=\"${XLINGS_HOME:-$HOME/.xlings}/config/shell/xlings-profile.sh\"\n"
    "if [ -r \"$_xlings_profile\" ]; then\n"
    "    . \"$_xlings_profile\"\n"
    "fi\n"
    "unset _xlings_profile\n";
inline constexpr std::string_view kSandboxProfile =
    "# xlings sandbox profile (sourced by sh / bash login shells)\n"
    "if [ -r \"$HOME/.bashrc\" ]; then\n"
    "    . \"$HOME/.bashrc\"\n"
    "fi\n";
inline constexpr std::string_view kSandboxFishConfig =
    "# xlings sandbox fish config — chains to the xlings profile of THIS home\n"
    "set -l _xlings_home $XLINGS_HOME\n"
    "test -n \"$_xlings_home\"; or set _xlings_home \"$HOME/.xlings\"\n"
    "if test -r \"$_xlings_home/config/shell/xlings-profile.fish\"\n"
    "    source \"$_xlings_home/config/shell/xlings-profile.fish\"\n"
    "end\n";


// Every shell's rc for one sandbox home, written from ONE set of templates.
//
// These files existed in three places with three copies of the same text, and
// the copies drifted: fixing the profile path in one left the other two
// pointing at `$HOME/.xlings`, so a subos in a non-default home still sourced
// the wrong profile. Duplication was not the bug, but it is what made the bug
// survive a fix.
inline void write_sandbox_rc_(const fs::path& home_dir) {
    auto try_write = [](const fs::path& path, std::string_view body) {
        if (fs::exists(path)) return;   // never clobber user edits
        luban::platform::write_string_to_file(path.string(), std::string(body));
    };
    fs::create_directories(home_dir);
    try_write(home_dir / ".bashrc",  kSandboxBashrc);
    try_write(home_dir / ".zshrc",   kSandboxBashrc);
    try_write(home_dir / ".profile", kSandboxProfile);
    auto fish_dir = home_dir / ".config" / "fish";
    fs::create_directories(fish_dir);
    try_write(fish_dir / "config.fish", kSandboxFishConfig);
}


// ── Image storage helpers (V6) ────────────────────────────────────

// Create a sparse ext4 image file. Idempotent.
export int init_image_(const fs::path& img, const std::string& size);

// Check if a path is already a mountpoint.
export bool is_mounted_(const fs::path& path);

// Unmount an image file.
export int unmount_image_(const fs::path& mountpoint);

// ── Backend auto-install ─────────────────────────────────────────────

int auto_install_backend_(const fs::path& home_dir, EventStream& stream);


// V5 sandbox entry. Reached via `xlings subos use <name> --sandbox [backend]`.
// Linux-only. Dual backend: bwrap (preferred, native compat) or proot
// (fallback, zero-privilege). Auto-detects which is available; user can
// force one via `--sandbox bwrap` or `--sandbox proot`.
//
// See .agents/docs/sandbox-v5-dual-backend-design.md for full design.
// How an instance is entered (design §12). One entry for every surface: the
// legacy `--cmd` string (run as `sh -c`), an argv (`subos exec -- ...`), an
// interactive shell (neither), and a detached session (`subos start`).
export struct EnterOptions {
    std::string backend;                          // "" or a name of luban::subos::spec::backend_named
    bool gpu { false };
    std::string cmd;                              // legacy --cmd
    std::vector<std::string> argv;                // exec form
    std::string cwd;                              // inside
    std::map<std::string, std::string> env;       // --env K=V
    std::optional<std::chrono::milliseconds> timeout;
    int ttl { 0 };                                // idle seconds (detached / --keep)
    bool detached { false };                      // `subos start`
    // `subos exec`: a failure before the command starts exits 125 (and the
    // command's own code otherwise), instead of the CLI's usual 1.
    bool exec_codes { false };
    // Report "entering <subos>". A command run from outside (`exec`) is not
    // someone entering anything; its own output is the whole story.
    bool announce { true };
    // A preset named on this call (--sandbox=dev|private|locked) and its
    // overrides; both may only tighten the instance's own policy.
    std::optional<luban::subos::policy::Preset> preset;
    luban::subos::policy::Overrides overrides;
    std::vector<std::string> publish;             // --publish HOST:SANDBOX (net=nat)
    // `--persist home|none`: a root's state through a memory overlay, gone
    // when the session ends (Luban OS architecture §10.1).
    std::string persist { "all" };
    // This terminal started the session it joins (a peer like any other):
    // not said to have joined someone's.
    bool started_for_this { false };
};

export int enter(const std::string& name, EventStream& stream, const EnterOptions& options);

// `xlings __session-supervise`: the supervisor a detached session starts
// (`session::host`), which takes over the root view `enter` prepared.
export int supervise_detached();

// What entering `name` under `pol` would give on this host, without entering:
// the compiled spec (or the refusal), and the platform matrix. For
// `subos status` and the interface. Nothing is created or mounted.
export nlohmann::json preview(const std::string& name, const luban::subos::policy::Policy& pol, EventStream& stream);

// `xlings self doctor --isolation [--fix] [--json]`.
export int doctor_isolation(bool fix, bool yes, bool json, EventStream& stream);
// Before a rootfs SubOS costs a download: can this host present a root? 0
// when it can (perhaps after the one-time setup, asked here); otherwise the
// command stops with the cause and the route, nothing fetched.
export int prepare_root_host(bool yes, EventStream& stream);
// The same question, never asked: whether a root made in this home can be
// entered now (bwrap installed first where there is none, as making one
// does); otherwise why. `subos __domain-check` asks it inside the domain.
export std::expected<void, std::string> root_host_ready(EventStream& stream);

// Windows, before its first Linux SubOS: the wsl2 carrier's one-time setup
// (WSL from the index, the Virtual Machine Platform), asked where it is
// needed -- as prepare_root_host asks Linux's. 0: ready now; 3: done, after a
// restart of Windows; 2: nobody to ask; 1: failed or declined.
export int prepare_carrier_host(bool yes, EventStream& stream);

export int enter(const std::string& name, EventStream& stream,
                      const std::string& preferred_backend = "",
                      bool gpu = false,
                      const std::string& cmd = "");

}  // namespace xlings::subos::sandbox
