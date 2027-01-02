module xlings.core.subos.sandbox;

import std;
import xlings.core.subos.environment;
import luban.subos.boundary;
import luban.sha.sha256;
import xlings.core.subos.sessions;
import xlings.core.owner_commands;
import xlings.core.config;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import xlings.runtime;
import xlings.core.utils;
import xlings.core.xim.commands;
import xlings.core.xim.compatibility;
import xlings.subos.gpu;
import xlings.core.xvm.shim;
import luban.subos.home_view;
import luban.subos.network;
import luban.subos.ports;
import luban.subos.policy;
import luban.subos.policy_store;
import luban.subos.caps;
import luban.subos.spec;
import luban.subos.backend.provider;
import luban.subos.backend;
import luban.subos.backend.gates;
import luban.subos.session;
import luban.subos.confine;
import luban.subos.rootfs;
import xlings.core.abi;
import luban.subos.broker;
import luban.okelf;
import xlings.core.semver;
import xlings.core.confirm;
import luban.journal;
import xlings.core.subos.ports;
import xlings.core.subos.root;
import xlings.core.subos.store_closure;
import luban.subos.root_view;
import luban.subos.roles;
import luban.subos.door;
import xlings.core.subos.shell;
import luban.subos.root_etc;
import luban.subos.tools;
import luban.subos.carrier;
import luban.subos.carrier.wsl2;
import xlings.subos.userdata;
import luban.subos.persona;
import luban.subos.edition;
import luban.platform.stream;
import mcpplibs.os;

namespace xlings::subos::sandbox {

namespace os = mcpplibs::os;

// Two settings that keep an ordinary program from a user namespace: Ubuntu's, by AppArmor, and Debian's older one.
constexpr const char* kRestriction = "/proc/sys/kernel/apparmor_restrict_unprivileged_userns";
constexpr const char* kUsersAllowed = "/proc/sys/kernel/unprivileged_userns_clone";

// The first line of a kernel setting; "(absent)" where this kernel has none of that name.
std::string sysctl_(const char* path) {
    std::ifstream in(path);
    std::string v;
    std::getline(in, v);
    return v.empty() ? std::string("(absent)") : v;
}

// A running root view brought to its scope's next plan (an install inside the root changed it).
std::expected<void, std::string> refresh_root_view_(luban::subos::root_view::View& view, std::span<const int, 3> target) {
    auto inputs = subos_root::store_closure::inputs_of(view.owner());
    if (!inputs) return std::unexpected("root refresh failed: " + inputs.error());
    auto plan = subos_root::store_closure::view_plan(*inputs);
    if (!plan) return std::unexpected("root refresh failed: " + plan.error());
    return view.refresh(target, *plan);
}

nlohmann::json read_config_json_(const fs::path& path) {
    if (!fs::exists(path)) return nlohmann::json::object();
    try {
        auto content = luban::platform::read_file_to_string(path.string());
        auto json = nlohmann::json::parse(content, nullptr, false);
        return json.is_discarded() ? nlohmann::json::object() : json;
    } catch (...) { return nlohmann::json::object(); }
}

StorageMode read_storage_mode_(const fs::path& subos_dir) {
    auto cfg = subos_dir / ".xlings.json";
    if (!fs::exists(cfg)) return StorageMode::Shared;
    auto json = read_config_json_(cfg);
    if (json.contains("storage") && json["storage"].is_string())
        return storage_from_string_(json["storage"].get<std::string>());
    return StorageMode::Shared;
}

// /etc/* template builders + sandbox dir layout init (POSIX sandboxes;
// plain code, so it compiles everywhere and needs no #if).
// We write per-user passwd/group at sandbox init time so getpwuid
// (real_uid) inside the sandbox returns the real user's home
// (= /home/<user>) and shell — most CLI tools depend on this. Root
// is also included so anything that does getpwuid(0) (scripts that
// assume "root must exist") doesn't bail.
std::string make_etc_passwd_(const std::string& user, unsigned uid, unsigned gid) {
    auto home = "/home/" + user;
    // When running as root (uid 0), emit a SINGLE uid-0 entry whose home is
    // the sandbox home (/home/<user>), so getpwuid(0)->pw_dir agrees with
    // $HOME and the bind-mounted home. The historical extra
    // "root:x:0:0:root:/root" line would otherwise create a second,
    // conflicting uid-0 record that getpwuid(0) resolves to /root — an
    // empty, unbound path — breaking `cd ~`, ~/.config, and profile sourcing
    // for the root user inside the sandbox.
    if (uid == 0) {
        return std::format("{}:x:0:0:{}:{}:/bin/sh\n", user, user, home);
    }
    return std::format(
        "root:x:0:0:root:/root:/bin/sh\n"
        "{}:x:{}:{}:{}:{}:/bin/sh\n",
        user, uid, gid, user, home);
}

std::string make_etc_group_(const std::string& user, unsigned gid) {
    // Mirror passwd: a single gid-0 entry when running as root avoids a
    // duplicate group-0 record (root + <user> both gid 0).
    if (gid == 0) {
        return std::format("{}:x:0:\n", user);
    }
    return std::format(
        "root:x:0:\n"
        "{}:x:{}:\n",
        user, gid);
}

// Initialize the sandbox-specific dirs / templates inside an existing
// subos. Idempotent: only writes files that don't yet exist, so a
// returning sandbox session won't clobber user customizations and a
// repeated `subos use --sandbox` is cheap.
void init_sandbox_dirs_(const fs::path& subos_dir,
                        const std::string& user,
                        unsigned uid, unsigned gid,
                        std::string_view etc_name = "etc")
{
    auto user_home = subos_dir / "home" / user;
    fs::create_directories(user_home);
    fs::create_directories(subos_dir / "tmp");
    auto etc = subos_dir / std::string(etc_name);
    fs::create_directories(etc);

    // Empty `subos/` marker dir at sandbox root. xlings's project
    // discovery walks cwd → / looking for `.xlings.json`; it stops at
    // any dir that ALSO contains a `subos/` sibling (xlings-home
    // boundary check, see config.cppm load_project_config_). Without
    // this marker, the sandbox's own `<subos>/.xlings.json` (the
    // workspace file, which appears at `/.xlings.json` inside the
    // chroot) gets misinterpreted as an anonymous-project root, which
    // OVERRIDES the per-shell XLINGS_ACTIVE_SUBOS=<name> and routes
    // all install / shim / workspace paths into a phantom
    // `<subos>/.xlings/subos/_/` tree disjoint from where PATH points.
    // Empty `<subos>/subos/` ≈ "this is an xlings-managed dir, not a
    // user project root" — boundary check terminates the walk.
    fs::create_directories(luban::subos::HomeView{subos_dir}.subos_root());

    // Pseudo-root for proot chroot (`-r`). Using an empty directory
    // that is NOT the subos_dir itself avoids a proot detranslate_path
    // bug: when the subos rootfs is under `~/.xlings/` and proot
    // also has `--bind=~/.xlings:~/.xlings`, the host path
    // `~/.xlings/subos/<name>/usr` is ambiguously interpretable as
    // both "rootfs + /usr" (→ matches --bind=/usr:/usr) and "~/.xlings
    // bind + subos/<name>/usr" (→ the real subos dir). proot chooses
    // the former, causing `cd subos/<name>/usr && ls` to show host
    // /usr instead of the subos's own usr/.
    //
    // Fix: use `<subos>/sandbox-root/` (always empty, mode 0555) as
    // the proot chroot root. Since `sandbox-root/usr` never exists,
    // the detranslate prefix-strip cannot produce `/usr`, and the
    // ambiguity disappears. All real content is bind-mounted in.
    {
        auto sandbox_root = subos_dir / "sandbox-root";
        fs::create_directories(sandbox_root);
        std::error_code perm_ec;
        fs::permissions(sandbox_root,
                        fs::perms::owner_read | fs::perms::owner_exec |
                        fs::perms::group_read | fs::perms::group_exec |
                        fs::perms::others_read | fs::perms::others_exec,
                        fs::perm_options::replace, perm_ec);
    }

    auto try_write = [&](const fs::path& path, std::string_view body) {
        if (fs::exists(path)) return;
        luban::platform::write_string_to_file(path.string(), std::string(body));
    };
    try_write(etc / "passwd", make_etc_passwd_(user, uid, gid));
    try_write(etc / "group", make_etc_group_(user, gid));
    try_write(etc / "hosts", kEtcHosts);
    try_write(etc / "nsswitch.conf", kEtcNsswitch);

    // Seed shell rc files so the xlings profile gets sourced (PATH +
    // prompt pill). Sandbox-private; user can edit freely.
    write_sandbox_rc_(user_home);
    auto fish_config_dir = user_home / ".config" / "fish";
    fs::create_directories(fish_config_dir);
    try_write(fish_config_dir / "config.fish", kSandboxFishConfig);
}

int init_image_(const fs::path& img, const std::string& size) {
    if (fs::exists(img)) return 0;
    // A sparse file of `size` (K/M/G/T suffixes, as truncate takes it), then
    // an ext4 on it with the mkfs the tool table finds.
    auto bytes = luban::subos::policy::parse_size(size);
    if (!bytes) {
        log::error("image size '{}' is not a size", size);
        return 1;
    }
    {
        std::ofstream create(img, std::ios::binary);
        if (!create) return 1;
    }
    std::error_code ec;
    fs::resize_file(img, *bytes, ec);
    if (ec) {
        log::error("cannot size {}: {}", img.string(), ec.message());
        return 1;
    }
    auto mkfs = luban::subos::door::first_tool("mkfs.ext4", subos::home_view(), luban::subos::Ports{});
    if (!mkfs) {
        log::error("mkfs.ext4 is not available; {}", luban::subos::tools::install_hint("mkfs.ext4"));
        return 1;
    }
    return luban::platform::run_argv({mkfs->bin.string(), "-F", "-m", "0", "-q", img.string()});
}

// A mount at exactly `path`, from this process's mount table.
bool is_mounted_(const fs::path& path) {
    std::ifstream in("/proc/self/mountinfo");
    const auto table = std::string(std::istreambuf_iterator<char>(in), {});
    const auto at = subos::userdata::mount_under_in(table, path);
    return at && *at == path;
}

// Mount an image file at mountpoint. Supports multi-terminal reuse.
// After mount, chown the mountpoint root to the calling user so
// subsequent directory/file creation doesn't need sudo.
int mount_image_(const fs::path& img, const fs::path& mountpoint,
                 const std::string& user = {}) {
    fs::create_directories(mountpoint);
    if (is_mounted_(mountpoint)) return 0;  // already mounted

    // Privileged, through the one elevation path (run directly when already
    // root -- sudo is frequently absent in minimal root containers).
    const auto home = subos::home_view();
    auto rc = luban::subos::door::elevate(home, {"mount", "-o", "loop", img.string(), mountpoint.string()},
                                    "mount a SubOS home image");
    if (rc != 0) return rc;

    // ext4 root dir is owned by root after mkfs; chown to real user
    // so sandbox init can create dirs without sudo.
    if (!user.empty())
        (void)luban::subos::door::elevate(home, {"chown", user + ":" + user, mountpoint.string()},
                                    "hand a SubOS home image to its user");
    return 0;
}

int unmount_image_(const fs::path& mountpoint) {
    if (!is_mounted_(mountpoint)) return 0;
    return luban::subos::door::elevate(subos::home_view(), {"umount", mountpoint.string()},
                                 "unmount a SubOS home image");
}

// ─────────────────────────────────────────────────────────────────────
// Sandbox entry: policy + host capabilities -> spec -> a session (Linux),
// or the home redirect (macOS, Windows). See docs/11-sandbox-and-policy.md.
// ─────────────────────────────────────────────────────────────────────


// Translate a failed bwrap probe into what happened and what to do about it.
//
// The raw output always comes first: "bwrap failed" without bwrap's own words
// is how #640 was misdiagnosed. The remedies are in least-privilege order and
// never include turning off the kernel's user-namespace restriction for the
// whole machine -- that was the old advice, and it trades every other
// program's protection for this one's convenience.
std::string classify_bwrap_probe_error_(const std::string& output,
                                         const fs::path& bin) {
    auto first_line = output.substr(0, output.find('\n'));
    while (!first_line.empty() && (first_line.back() == '\r' || first_line.back() == ' '))
        first_line.pop_back();
    std::string out = "bwrap cannot create a sandbox here: " + first_line
                      + "\n  binary: " + bin.string();

    if (output.find("setuid use of bubblewrap is not supported") != std::string::npos) {
        out += "\n  this bwrap is setuid but was built without setuid support;"
               " xlings no longer uses setuid bwrap";
    } else if (output.find("uid map") != std::string::npos
               || output.find("Permission denied") != std::string::npos
               || output.find("Operation not permitted") != std::string::npos
               || output.find("user namespaces are not enabled") != std::string::npos) {
        // Name the restriction that is in force, read from the kernel, so the
        // reader does not have to guess which of the two it is.
        if (sysctl_(kRestriction) == "1")
            out += "\n  cause: AppArmor restricts unprivileged user namespaces for "
                   "programs without a profile (kernel.apparmor_restrict_unprivileged_userns=1)";
        else if (sysctl_(kUsersAllowed) == "0")
            out += "\n  cause: the kernel disables unprivileged user namespaces "
                   "(kernel.unprivileged_userns_clone=0)";
        else
            out += "\n  cause: user namespaces are not available to this user";
    }
    out += "\n  fix, least privilege first:"
           "\n    1. xlings self doctor --isolation --fix"
           "   (one sudo: what makes sandboxes, installed as root, with a narrow AppArmor rule)"
           "\n    2. --sandbox proot   (works anywhere; a view, not a security boundary)";
    return out;
}

// Should we even try to fetch a sandbox backend for this host? Answered from
// the on-disk index, with no network access.
//
// The evidence rule here is deliberately stricter than the one `xlings
// install` uses, and the difference is who asked. A package-level `archs`
// union is weak evidence -- it went unenforced for all of spec V1 and is
// routinely under-declared -- so it must never veto an install the USER named:
// being wrong there means refusing a package that works, and the user has no
// way around it.
//
// This install is one nobody asked for. `--sandbox` triggers it implicitly,
// and being wrong costs only a skipped auto-install that
// `xlings install bwrap` still overrides. Being wrong the other way costs
// every `--sandbox` invocation on the arch a download that 404s, ~45s of
// waiting, and a diagnostic that blames the installer rather than naming the
// target. So a weak signal is enough to decline here.
//
// What it is NOT is a compile-time `#if defined(__aarch64__)`, which is what
// this replaced: that freezes a claim about the package index into the binary,
// so the day an aarch64 backend is published every client in the field still
// refuses. This is re-read from the index on every call.
std::optional<std::string> backend_target_unavailable_() {
    auto& catalog = xim::get_catalog(xim::CatalogAccess::LocalOnly);
    if (!catalog.is_loaded()) return std::nullopt;

    const auto hostArch = xim::host_architecture();
    std::string target;
    for (const auto* name : {"bwrap", "proot"}) {  // tool-ok: package names in the index
        auto match = catalog.resolve_target(name, "linux");
        if (!match) return std::nullopt;          // cannot say -> let it try
        auto pkg = catalog.load_package(*match);
        if (!pkg) return std::nullopt;
        const auto* entry = xim::find_entry(*pkg, "linux", match->version);
        const auto compatibility = xim::check_target_compatibility(
            *pkg, entry, "linux", hostArch);
        target = compatibility.target;
        // Supported AND not merely "we could not tell": an advisory means the
        // recipe does not claim this arch, which is as much as an
        // auto-install needs to hear.
        if (compatibility.supported && compatibility.advisory.empty()) {
            return std::nullopt;
        }
    }
    return std::format(
        "E_UNSUPPORTED_TARGET: no sandbox backend has a {} artifact", target);
}


int auto_install_backend_(const fs::path& home_dir, EventStream& stream) {
    // bwrap first; when it installs but its probe fails (user namespaces
    // restricted), proot is the fallback.
    log::info("installing sandbox backend...");
    auto home = subos::home_view();
    auto ports = subos::make_ports(stream);
    (void)home_dir;
    if (ports.install_backend("bwrap")) {
        if (auto b = luban::subos::caps::payload_bwrap(home)) {
            luban::subos::caps::probe_bwrap(*b);
            if (b->usable) return 0;
        }
    }
    return ports.install_backend("proot") ? 0 : 1;
}

namespace {

luban::subos::spec::Storage to_spec_storage_(StorageMode m) {
    switch (m) {
    case StorageMode::Image: return luban::subos::spec::Storage::Image;
    case StorageMode::Tmpfs: return luban::subos::spec::Storage::Tmpfs;
    default:                 return luban::subos::spec::Storage::Shared;
    }
}

std::map<std::string, std::string> current_env_() {
    return luban::platform::environment();
}

// The refusal as the one ErrorEvent the entry reports. Wording kept from the
// code this replaced; the remedy is the compiler's.
void emit_refusal_(EventStream& stream, const luban::subos::spec::Refusal& refusal) {
    const auto& u = refusal.missing.front();
    if (refusal.missing.size() == 1 && (u.dimension == "backend" || u.dimension == "storage")) {
        stream.emit(ErrorEvent{
            .code = u.dimension == "storage" ? ErrorCode::InvalidInput : ErrorCode::NotFound,
            .message = u.reason,
            .recoverable = false,
            .hint = u.fix.empty() ? std::string{} : "run: " + u.fix,
        });
        return;
    }
    // The shared format for a requirement the host cannot meet (design §10):
    // one line per missing item, and what to do about each.
    std::string message = "cannot enter: the policy requires what this host cannot provide";
    std::string hint;
    for (const auto& m : refusal.missing) {
        message += std::format("\n  \u2717 {}: {}", m.dimension, m.reason);
        // Each remedy once: several items often share it.
        if (!m.fix.empty() && hint.find(m.fix) == std::string::npos)
            hint += (hint.empty() ? "" : "; ") + m.fix;
    }
    stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = message,
                            .recoverable = false, .hint = hint });
}

// `! <dimension> not in effect: <reason>` -- entered, with less than asked.
// A host with no sound server is not news at every entry: a desktop has
// `audio` by default (design 2026-10-20 §20.1), its programs play into
// nothing, and nothing here changes that -- said with -v, and by status.
void report_degraded_(const luban::subos::spec::SandboxSpec& sb) {
    for (const auto& d : sb.degraded) {
        const auto text = std::format("! {} not in effect: {}{}", d.dimension, d.reason,
                                      d.fix.empty() ? std::string{} : " (" + d.fix + ")");
        if (d.dimension == "audio") log::debug("{}", text);
        else log::warn("{}", text);
    }
}


// Where session-init (this binary) lives inside every sandbox.
constexpr std::string_view kSessionInitPath = "/run/xlings/xlings";

// What a sandbox must be compared on to decide whether a call may join the
// running session: everything that isolates, nothing that varies per call.
// How an entry asks to be held: the sandbox's description without what every call has its own of. A session's record
// keeps it, and its digest says whether a later entry asks for the same.
nlohmann::json isolation_(const luban::subos::spec::SandboxSpec& sb, const luban::subos::spec::Request& request, const luban::subos::policy::Policy& pol) {
    auto stable = sb;
    if (!request.root.empty()) {
        std::erase_if(stable.mounts, [&](const luban::subos::spec::MountOp& mount) {
            return std::ranges::find(request.root_mounts, mount) != request.root_mounts.end();
        });
    }
    auto j = stable.describe();
    if (!request.root.empty()) {
        j["root_scope"] = request.instance;
        j["root_instance"] = request.instance_dir.generic_string();
        j["root_policy"] = luban::subos::policy::to_json(pol);
    }
    for (auto k : {"argv", "env", "cwd", "degraded"}) j.erase(k);
    return j;
}

// A digest every build computes alike (design 2026-12-17 D148): `std::hash` differs between
// standard libraries, and a session outlives the client that started it.
std::string digest_of_(const nlohmann::json& isolation) { return "sha256:" + luban::sha256::hex(isolation.dump()); }

// In what a running session is held otherwise than is asked for now. A policy in its record is read and written in this
// release's form first, so that a field a release added is no difference.
std::vector<luban::subos::boundary::Difference> differences_(nlohmann::json running, const nlohmann::json& asked, const fs::path& payloads) {
    if (running.is_object())
        if (auto it = running.find("root_policy"); it != running.end())
            if (const auto policy = luban::subos::policy::from_json(*it)) *it = luban::subos::policy::to_json(*policy);
    return luban::subos::boundary::differences(running, asked, std::span(&payloads, 1));
}

// The differences for a person, the weaker ones first and a few of them: `network: host, asked for none`.
std::string told_(std::span<const luban::subos::boundary::Difference> differences) {
    constexpr std::size_t shown = 4;
    std::vector<std::string> lines;
    for (const bool weaker : {true, false})
        for (const auto& d : differences)
            if (d.weaker == weaker)
                lines.push_back(std::format("{}: {}, asked for {}", d.what, d.running.empty() ? "none" : d.running, d.asked.empty() ? "none" : d.asked));
    std::string out;
    for (const auto& line : lines | std::views::take(shown)) out += (out.empty() ? "" : "; ") + line;
    if (lines.size() > shown) out += std::format("; and {} more", lines.size() - shown);
    return out;
}

// What an entry does where a session runs that is held otherwise than it asks. One that states no isolation of its own
// joins it where it is no weaker than the settings ask, and says so; where it is weaker, or not known, a person at a
// terminal is asked. One that states its isolation would not get it and is refused. nullopt: it joins.
std::optional<ErrorEvent> held_otherwise_(const std::string& name, const luban::subos::HomeView& home,
                                          const xlings::subos::sessions::Info& live, const nlohmann::json& isolation,
                                          const fs::path& payloads, const EnterOptions& opts, bool atTerminal, EventStream& stream) {
    const auto differences = differences_(live.isolation, isolation, payloads);
    if (differences.empty()) return std::nullopt;
    const auto& o = opts.overrides;
    const bool stated = !opts.backend.empty() || opts.gpu || opts.preset || !opts.publish.empty() || o.net || o.proxy || o.fetch
        || o.observe || !o.allow.empty() || !o.mounts.empty() || o.no_degrade;
    const bool known = live.isolation.is_object();
    const bool weaker = std::ranges::any_of(differences, &luban::subos::boundary::Difference::weaker);
    const auto what = known ? told_(differences) : std::string("in what is not known, since an earlier xlings started it");
    if (!stated && !weaker) {
        if (atTerminal) log::info("'{}' runs as it was started; its settings have changed since and hold from its next start", name);
        return std::nullopt;
    }
    if (!stated && atTerminal) {
        const auto asked = confirm::ask(stream, "subos_join", std::format(
            "'{}' is running with another isolation than its settings ask for ({}). Join it as it runs?", name, what), false, "-y");
        if (asked.outcome == confirm::Outcome::Confirmed) return std::nullopt;
    }
    const auto running = xlings::subos::sessions::who(home, name);
    const auto ends = running && running->empty() ? std::string() : std::format(", which ends {}", xlings::subos::sessions::ended(running));
    return ErrorEvent{
        .code = ErrorCode::InvalidInput,
        .message = std::format("'{}' is running with a different isolation; this call would not get what it asked for ({})", name, what),
        .recoverable = true,
        .hint = std::format("{}to start it anew{}: xlings subos stop {}",
                            stated ? std::format("to join it as it runs: xlings subos use {}; ", name) : std::string(), ends, name),
    };
}


// observe >= standard: the host paths a sandbox can write, to list what
// changed in them when the session ends.
std::vector<std::string> rw_mount_sources_(const luban::subos::policy::Policy& pol) {
    std::vector<std::string> out;
    if (pol.observe == luban::subos::policy::Observe::Off || pol.observe == luban::subos::policy::Observe::Basic) return out;
    for (auto& m : pol.mounts) if (m.rw) out.push_back(m.src);
    return out;
}

// This binary on the host: the broker runs what it allows with it.
// This binary, on every platform (/proc/self/exe is Linux's alone; macOS
// runs its home redirect's session-init from here too).
std::string host_exe_() {
    auto exe = luban::platform::get_executable_path();
    return exe.empty() ? std::string("xlings") : exe.string();
}

// What a brokered command runs with: this host environment, acting on this
// instance. Not the sandbox's markers -- it runs outside.
std::map<std::string, std::string> broker_env_(std::map<std::string, std::string> env,
                                               const fs::path& home, const std::string& name) {
    for (auto k : {"XLINGS_SUBOS_MODE", "XLINGS_PROJECT_DIR", "XLINGS_SESSION_FD"}) env.erase(k);
    env["XLINGS_HOME"] = home.string();
    env["XLINGS_ACTIVE_SUBOS"] = name;
    env["XLINGS_NON_INTERACTIVE"] = "1";
    return env;
}

// This binary at kSessionInitPath, plus -- for a dynamically linked build --
// its ELF interpreter's directory and its RUNPATH, read-only at their own
// paths. A static release binary needs neither.
std::vector<luban::subos::spec::MountOp> self_exe_mounts_() {
    std::vector<luban::subos::spec::MountOp> out;
    if (!luban::platform::on_linux()) return out;
    std::error_code ec;
    auto exe = fs::read_symlink("/proc/self/exe", ec);
    if (ec) return out;
    out.push_back({luban::subos::spec::MountKind::RoBind, exe.string(), std::string(kSessionInitPath)});
    auto info = luban::okelf::read(exe);
    if (!info) return out;
    std::set<std::string> dirs;
    if (!info->interpreter.empty()) dirs.insert(fs::path(info->interpreter).parent_path().string());
    for (auto p : info->searchPaths) {
        if (auto pos = p.find("$ORIGIN"); pos != std::string::npos)
            p.replace(pos, 7, exe.parent_path().string());
        dirs.insert(p);
    }
    auto covered = [](const std::string& d) {
        for (auto root : {"/usr", "/bin", "/lib", "/lib64"})
            if (d == root || d.starts_with(std::string(root) + "/")) return true;
        return false;
    };
    for (const auto& d : dirs) {
        if (d.empty() || covered(d) || !fs::is_directory(d, ec)) continue;
        out.push_back({luban::subos::spec::MountKind::RoBind, d, d});
    }
    return out;
}

}  // namespace

int enter(const std::string& name, EventStream& stream, const std::string& preferred_backend, bool gpu, const std::string& cmd) {
    return enter(name, stream, EnterOptions{ .backend = preferred_backend, .gpu = gpu, .cmd = cmd });
}

namespace {
std::string read_first_line_(const fs::path& file) {
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    return line;
}
}  // namespace

// The zone a neutral identity's TZ names (Luban design §C4). "proxy" -- or
// nothing chosen, with a proxy for the network -- is the proxy's exit: asked
// THROUGH the proxy (curl, from the tool table), cached in the persona per
// proxy for a day. Anything that fails is UTC, never the host's zone.
std::string resolve_zone_(const luban::subos::HomeView& home, const luban::subos::Ports& ports, EventStream& stream,
                          std::string_view name,
                          const luban::subos::policy::Policy& pol, luban::subos::persona::Persona& persona) {
    const bool via_proxy = pol.tz == "proxy" || (pol.tz.empty() && pol.net == luban::subos::policy::Net::Proxy);
    if (!via_proxy) {
        const auto zone = luban::subos::persona::normalize_zone(pol.tz);
        return zone.empty() ? std::string("UTC") : zone;
    }
    if (pol.proxy.empty()) return "UTC";
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (persona.tz_proxy == pol.proxy && !persona.tz_zone.empty() && now - persona.tz_at < 86400)
        return persona.tz_zone;
    const auto curl = luban::subos::door::first_tool("curl", home, ports);
    if (!curl) {
        log::warn("time zone: UTC -- the proxy's exit cannot be asked without curl ({})",
                  luban::subos::tools::install_hint("curl"));
        return "UTC";
    }
    const auto url = pol.geo_lookup.empty() ? std::string("https://ipinfo.io/timezone") : pol.geo_lookup;
    // The bundle the index's ca-certificates package carries: the question is
    // asked from here, not from inside the system whose /etc/ssl that package
    // set, and the machine here may have no /etc/ssl (a carrier's is minimal;
    // not every distribution names a bundle the same way). A home that does
    // not hold it yet installs it once, as a step of this entry -- a T1
    // package, through the same installer `xlings install` uses. Failing to
    // get it is the design's answer too: UTC, never the host's zone.
    auto bundle = luban::subos::tools::payload_file(home, "ca-certificates", "cacert.pem");
    if (!bundle) {
        std::vector<std::string> targets{"xim:ca-certificates"};
        const int rc = xim::cmd_install_step(targets, /*subos=*/{}, stream, /*plumbing=*/true);
        if (rc != 0) {
            log::warn("time zone: UTC -- the CA bundle could not be installed (exit {}); "
                      "manually: xlings install ca-certificates", rc);
            return "UTC";
        }
        bundle = luban::subos::tools::payload_file(home, "ca-certificates", "cacert.pem");
    }
    if (!bundle) {
        log::warn("time zone: UTC -- the proxy's exit cannot be asked "
                  "(no CA bundle; manually: xlings install ca-certificates)");
        return "UTC";
    }
    std::vector<std::string> argv{curl->bin.string(), "-fsS", "--max-time", "8",
                                  "--cacert", bundle->string(), "--proxy", pol.proxy, url};
    std::string out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const int rc = luban::platform::stream::run(
        argv,
        [&](std::string_view channel, std::string_view bytes) { if (channel == "stdout") out.append(bytes); },
        [&] { return std::chrono::steady_clock::now() > deadline; });
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) out.pop_back();
    const auto zone = rc == 0 ? luban::subos::persona::normalize_zone(out) : std::string{};
    if (zone.empty()) {
        log::warn("time zone: UTC -- the proxy's exit could not be asked ({}): {}", url,
                  rc == 0 ? "not a zone: " + out.substr(0, 40) : std::format("exit {}", rc));
        return "UTC";
    }
    persona.tz_proxy = pol.proxy;
    persona.tz_zone = zone;
    persona.tz_at = now;
    if (auto w = luban::subos::persona::write(home, name, persona); !w) log::warn("{}", w.error());
    log::debug("time zone: {} (the exit of {})", zone, pol.proxy);
    return zone;
}

int enter(const std::string& name, EventStream& stream, const EnterOptions& opts) {
    const auto& preferred_backend = opts.backend;
    const bool gpu = opts.gpu;
    const auto& cmd = opts.cmd;
    // `subos exec` reports a failure before the command started as 125.
    const int kFail = opts.exec_codes ? luban::subos::session::kExitSetup : 1;

    // A session that outlives its shell needs a session host (design §16,
    // part 3 §6.3): Linux and macOS. On Windows the entry below is an
    // interactive shell, the opposite of detached, and waits for input.
    if (luban::platform::on_windows() && opts.detached) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "a detached session (subos start) needs a session host: Linux or macOS",
            .recoverable = false,
            .hint = std::format("run commands with `xlings subos exec {} -- <cmd>`", name),
        });
        return luban::subos::session::kExitSetup;
    }

    // Refuse nested sandbox entry.
    if (utils::get_env_or_default("XLINGS_SUBOS_MODE") == "sandbox") {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "cannot enter sandbox from inside another sandbox",
            .recoverable = true,
            .hint = "type 'exit' first to leave the current one",
        });
        return kFail;
    }

    auto& p = Config::paths();
    auto subos_dir = luban::subos::HomeView{p.homeDir}.instance(name);
    auto storage = read_storage_mode_(subos_dir);

    auto user = utils::get_env_or_default(luban::platform::on_windows() ? "USERNAME" : "USER");
    if (user.empty()) user = "user";

    fs::path image_mountpoint;
    if (storage == StorageMode::Image) image_mountpoint = subos_dir / ".mountpoint";

    if (storage == StorageMode::Shared) {
        fs::create_directories(subos_dir / "home" / user);
        fs::create_directories(subos_dir / "tmp");
    }
    if (luban::platform::on_posix() && storage == StorageMode::Shared)
        write_sandbox_rc_(subos_dir / "home" / user);
    if (luban::platform::on_windows()) {
        fs::create_directories(subos_dir / "home" / user / "AppData" / "Roaming");
        fs::create_directories(subos_dir / "home" / user / "AppData" / "Local");
    }

    const auto home = subos::home_view();
    const auto ports = subos::make_ports(stream);

    // A rootfs instance (design part 2 §3.1) is entered as its own root,
    // always in a sandbox; with no isolation declared it is `dev`. Its
    // projection is brought up to date first -- a no-op when nothing moved.
    const auto kind = subos_root::read_kind(p.homeDir, name);
    if (!kind) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = kind.error(),
                                .recoverable = false });
        return kFail;
    }
    const bool rootfs = *kind == luban::subos::roles::Kind::Rootfs;
    auto preset = opts.preset;
    if (rootfs) {
        if (!luban::platform::on_linux()) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::InvalidInput,
                .message = "a rootfs SubOS is entered as a Linux root; this host is not Linux",
                .recoverable = false,
                .hint = std::format("on Windows: xlings subos export {} --wsl <file> on a Linux "
                                    "machine, then wsl --import", name),
            });
            return kFail;
        }
        if (!preset && !luban::subos::policy_store::has_file(home, name)) preset = luban::subos::policy::Preset::Dev;
    }

    // What this instance may do: its policy file, a stricter preset named on
    // this call, this call's (tighten-only) overrides. A policy that does not
    // parse, or names what this version cannot enforce, refuses entry.
    auto effective = luban::subos::policy_store::effective(home, name, preset, opts.overrides, Info::VERSION);
    if (!effective) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = effective.error(),
                                .recoverable = false });
        return kFail;
    }
    auto pol = std::move(*effective);
    if (luban::subos::policy::fetches_into_layer(pol) && !rootfs) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "fetch = layer installs into the root's own system scope, and '" + name
                       + "' is a view of the host with none",
            .recoverable = false,
            .hint = std::format("a root: xlings subos new <name> --rootfs --from {}; or "
                                "xlings subos config {} --fetch auto|ask|deny", name, name),
        });
        return kFail;
    }

    struct RootViewLifetime {
        std::shared_ptr<luban::subos::root_view::View> view;
        bool transferred { false };
        ~RootViewLifetime() {
            if (view && !transferred)
                view->close();
        }
    } rootView;

    luban::subos::spec::Request request{
        .instance = name,
        .instance_dir = subos_dir,
        .user = user,
        .storage = to_spec_storage_(storage),
        .image_mountpoint = image_mountpoint,
        .host_env = current_env_(),
    };
    {
        auto shell = utils::get_env_or_default("SHELL");
        request.shell = shell.empty() ? "/bin/sh" : shell;
    }
    request.preferred = luban::subos::spec::backend_named(preferred_backend);
    if (gpu) request.grants.insert("gpu");
    // The host's GPU, as the host door gives it (H2): asked only when it is granted.
    if (gpu || pol.grants.contains("gpu")) {
        if (auto devices = luban::subos::door::devices("gpu")) {
            request.gpu_nodes = std::move(devices->nodes);
            request.gpu_views = std::move(devices->views);
        } else {
            request.gpu_absent = devices.error();
        }
    }
    if (luban::platform::on_posix()) request.interactive = luban::platform::stdin_is_terminal();
    if (!cmd.empty()) request.argv = {request.shell, "-c", cmd};
    else if (!opts.argv.empty()) request.argv = opts.argv;
    request.publish = opts.publish;
    request.persist = luban::subos::spec::persist_from_string(opts.persist).value_or(luban::subos::spec::Persist::All);
    if (luban::platform::on_linux()) {
        // Keeping less than everything is an overlay, which bwrap has from
        // 0.10 (a distribution's may be older: Ubuntu 24.04 ships 0.9). It
        // is a package (T1): brought before the session, as making a root does.
        if (rootfs && request.persist != luban::subos::spec::Persist::All) {
            const auto ports = subos::make_ports(stream);
            auto overlays = [&] {
                return std::ranges::any_of(luban::subos::caps::bwrap_candidates(home, ports),
                                           [](const luban::subos::caps::Backend& b) { return b.usable && b.overlay; });
            };
            if (!overlays()) {
                log::info("keeping {} needs a bwrap with overlays (0.10+): installing xim:bwrap first",
                          request.persist == luban::subos::spec::Persist::Home ? "only /home" : "nothing");
                const std::vector<std::string> bwrap{"xim:bwrap"};
                if (xim::cmd_install_step(bwrap, {}, stream, /*plumbing=*/true) != 0 || !overlays()) {
                    stream.emit(ErrorEvent{.code = ErrorCode::NotFound,
                        .message = "no bwrap here has overlays, which keeping less than everything needs",
                        .recoverable = true,
                        .hint = std::format("xlings install bwrap, or enter {} keeping everything", name)});
                    return kFail;
                }
            }
        }
    }
    request.explicit_env = opts.env;
    request.cwd = opts.cwd;
    if (opts.detached) request.interactive = false;
    std::string edition;
    if (rootfs) {
        request.root = subos_root::tree_of(p.homeDir, name);
        // A root laid out before /usr was a mount point is laid out once more
        // (design 2026-10-16 L §6.2): the view mounts the generation there.
        if (std::error_code uec; fs::is_symlink(request.root / "usr", uec)) {
            if (auto laid = luban::subos::rootfs::lay_out(request.root, luban::subos::rootfs::usr_of(subos_dir), p.homeDir); !laid) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = laid.error(), .recoverable = false});
                return kFail;
            }
        }
        if (!cmd.empty()) request.argv = {"/bin/sh", "-c", cmd};
        // The root's own login shell: its passwd answers (design §7), the
        // same answer the sandbox, a machine and a drive give.
        std::error_code sec;
        // Who logs in (part 3 §6.1): this call's --user, else the root's
        // etc/luban/login, else root; the root's passwd says who that is.
        const auto asked = utils::get_env_or_default("XLINGS_ROOT_LOGIN");
        const auto who = asked.empty() ? luban::subos::root_etc::login_user(request.root / "etc") : asked;
        if (who != "root") {
            const auto user = luban::subos::root_etc::find_user(request.root / "etc", who);
            if (!user) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                    .message = std::format("'{}' has no user '{}'", name, who), .recoverable = true,
                    .hint = owner::command("enter", name, " --user root")});
                return kFail;
            }
            request.root_login = {user->name, user->uid, user->gid, user->home};
        }
        request.shell = luban::subos::root_etc::login_shell(request.root, who);
        if (fs::is_regular_file(home.instance_file(name), sec)) {
            auto doc = nlohmann::json::parse(
                luban::platform::read_file_to_string(home.instance_file(name).string()), nullptr, false);
            if (!doc.is_discarded())
                if (auto rec = luban::subos::edition::read(doc)) edition = rec->ref;
        }
        // Where you are, in the prompt (part 3 §7.2): sh and bash read PS1
        // from the environment (bash's own default would otherwise be
        // `bash-5.2#`); a login shell and `su -` read the root's
        // profile.d/luban.sh, from LUBAN_KIND and LUBAN_PERSIST.
        const auto persist = opts.persist.empty() ? std::string("all") : opts.persist;
        // A system made before a shell's script existed gets it now (written
        // when missing; design 2026-10-19 F26).
        if (auto written = luban::subos::root_etc::ensure_prompt_script(request.root / "etc"); !written)
            log::debug("the prompt's scripts: {}", written.error());
        // Its machine-id and this computer's time zone, for one made before
        // they were (part 2 J43); a neutral identity's are its persona's.
        if (pol.identity != luban::subos::policy::Identity::Neutral) {
            if (auto written = luban::subos::root_etc::ensure_machine_id(request.root / "etc"); !written)
                log::debug("its machine-id: {}", written.error());
            if (auto written = luban::subos::root_etc::ensure_localtime(request.root / "etc"); !written)
                log::debug("its time zone: {}", written.error());
        }
        request.system_env["LUBAN_KIND"] = "sandbox";
        request.system_env["LUBAN_PERSIST"] = persist;
        if (cmd.empty() && opts.argv.empty()) {
            const char* term = std::getenv("TERM");
            const char* no_color = std::getenv("NO_COLOR");
            request.system_env["PS1"] = (luban::subos::root_etc::prompt("sandbox", persist, term ? term : "",
                                                                             no_color && *no_color));
        }
        // Who it is: the system's name, unless its /etc says otherwise.
        request.hostname = luban::subos::root_etc::hostname(request.root / "etc", name);
    }

    // A neutral identity is a persona (Luban design §C4): the same host name
    // and machine-id every time this instance is entered, and a time zone
    // that is the proxy's exit unless one was chosen.
    if (pol.identity == luban::subos::policy::Identity::Neutral) {
        auto persona = luban::subos::persona::read_or_make(home, name);
        if (!persona) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = persona.error(), .recoverable = false});
            return kFail;
        }
        request.hostname = persona->hostname;
        pol.tz = resolve_zone_(home, ports, stream, name, pol, *persona);
        if (rootfs) {
            const auto machine_id = request.root / "etc" / "machine-id";
            std::error_code ec;
            if (fs::is_directory(machine_id.parent_path(), ec) && read_first_line_(machine_id) != persona->machine_id)
                luban::platform::write_string_to_file(machine_id.string(), persona->machine_id + "\n");
        }
    }

    nlohmann::json payload;
    payload["name"] = name;
    payload["mode"] = "sandbox";

    std::cout.flush();
    std::cerr.flush();

    // Under a supervisor wherever there is a session host (Linux, macOS):
    // join, --timeout, exit codes and the audit are the same (part 3 §6.3).
    // An ok image has no session host of its own on macOS and Windows; it takes
    // the home-redirect branch there, as the image always did.
    const bool posix_route = [] {
        if constexpr (luban::platform::is_posix) return true;
        else return luban::platform::on_linux();
    }();
    if (posix_route) {
        // image/tmpfs storage requires bwrap (mount namespace needed)
        if (storage != StorageMode::Shared && preferred_backend == "proot") {
            stream.emit(ErrorEvent{
                .code = ErrorCode::InvalidInput,
                .message = "image/tmpfs storage requires bwrap sandbox backend",
                .recoverable = false,
                .hint = "run: xlings install bwrap",
            });
            return kFail;
        }

        if (storage == StorageMode::Image) {
            auto img = subos_dir / "home.img";
            if (!fs::exists(img)) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::NotFound,
                    .message = "home.img not found — was this subos created with --storage image?",
                    .recoverable = false,
                });
                return kFail;
            }
            if (const int mounted = mount_image_(img, image_mountpoint, user); mounted != 0) {
                const bool nobody = mounted == luban::subos::door::kNobodyToAsk;
                stream.emit(ErrorEvent{
                    .code = nobody ? ErrorCode::Permission : ErrorCode::Internal,
                    .message = nobody ? luban::subos::door::nobody_to_ask(
                                            std::format("mounting the home image of '{}'", name),
                                            std::format("xlings subos use {}", name))
                                      : "failed to mount home.img",
                    .recoverable = nobody,
                    .hint = nobody ? std::string{} : "ensure you have sudo permission for mount",
                });
                return nobody ? 2 : kFail;
            }
        }

        init_sandbox_dirs_(subos_dir, user, luban::subos::door::user_ids().uid, luban::subos::door::user_ids().gid);
        // The read-only home's tmpfs mount points must exist on the host: bwrap
        // cannot create a directory inside a read-only bind.
        for (auto dir : {"logs", "run", "state", "subos"}) fs::create_directories(p.homeDir / dir);
        // A neutral identity's user and its passwd/group (spec: etc-neutral/).
        if (pol.identity == luban::subos::policy::Identity::Neutral)
            init_sandbox_dirs_(subos_dir, "user", luban::subos::door::user_ids().uid, luban::subos::door::user_ids().gid, "etc-neutral");
        if (storage == StorageMode::Image) {
            auto mp_home = image_mountpoint / user;
            fs::create_directories(mp_home);
            write_sandbox_rc_(mp_home);
        }

        if (rootfs) {
            auto scope = subos_root::store_closure::read_scope(p.homeDir, name, request.root);
            if (!scope) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = scope.error(),
                                       .recoverable = false});
                return kFail;
            }
            auto plan = subos_root::store_closure::view_plan(*scope);
            if (!plan) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = plan.error(),
                                       .recoverable = false});
                return kFail;
            }
            auto prepared = luban::subos::root_view::prepare(*plan);
            if (!prepared) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = prepared.error(),
                                       .recoverable = false});
                return kFail;
            }
            rootView.view = std::move(*prepared);
            for (const auto& binding : rootView.view->bindings())
                request.root_mounts.push_back({luban::subos::spec::MountKind::RoBind, binding.source.generic_string(),
                                              binding.destination.generic_string()});
            // The root's own default runtime is the home's runtime
            // indirection inside it (part 3 §4): a payload bound through
            // <home>/abi runs on the runtime this generation carries.
            if (std::error_code rec;
                fs::is_directory(luban::subos::rootfs::usr_of(subos_dir).parent_path() / std::string(luban::subos::rootfs::kRuntimeDir), rec)
                && abi::refresh(p.homeDir, std::format("enter {}", name)).has_value())
                request.root_mounts.push_back({luban::subos::spec::MountKind::RoBind,
                    (luban::subos::rootfs::usr_of(subos_dir).parent_path() / std::string(luban::subos::rootfs::kRuntimeDir)).generic_string(),
                    (p.homeDir / "abi").generic_string()});
        }

        if (pol.net == luban::subos::policy::Net::Nat) luban::subos::network::place_resolver(home);
        auto host_caps = luban::subos::caps::probe(home, ports);
        auto compiled = luban::subos::backend::compile(pol, home, host_caps, request);

        // Nothing usable and nothing asked for: fetch a backend, once.
        if (!compiled && !request.preferred && compiled.error().missing.front().dimension == "backend") {
            // Ask the index whether it ships a backend for this target before
            // touching the network, so an unsupported host gets one causal error
            // and zero download requests.
            if (auto unavailable = backend_target_unavailable_(); unavailable) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = *unavailable,
                    .recoverable = false,
                    .hint = "use shell isolation, install your distribution's "
                            "bubblewrap package, or `xlings install bwrap` to "
                            "try anyway",
                });
                if (storage == StorageMode::Image) unmount_image_(image_mountpoint);
                return kFail;
            }
            if (auto_install_backend_(p.homeDir, stream) != 0) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::NotFound,
                    .message = "failed to install sandbox backend",
                    .recoverable = false,
                    .hint = "manually: xlings install bwrap (or: xlings install proot)",
                });
                if (storage == StorageMode::Image) unmount_image_(image_mountpoint);
                return kFail;
            }
            host_caps = luban::subos::caps::probe(home, ports);
            compiled = luban::subos::backend::compile(pol, home, host_caps, request);
            if (!compiled && compiled.error().missing.front().dimension == "backend") {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::NotFound,
                    .message = "no sandbox backend available after install attempt",
                    .recoverable = false,
                });
                if (storage == StorageMode::Image) unmount_image_(image_mountpoint);
                return kFail;
            }
        }
        // What the back end that was taken does not give and a package of the index does: fetched once each, for a
        // start that asks for it. Where it cannot be had or cannot start, what is lacking is said below.
        for (std::set<std::string> fetched; !request.preferred;) {
            const auto package = luban::subos::backend::package_that_gives(compiled ? compiled->degraded : compiled.error().missing);
            if (!package || !fetched.insert(*package).second || backend_target_unavailable_() || !ports.install_backend(*package)) break;
            host_caps = luban::subos::caps::probe(home, ports);
            compiled = luban::subos::backend::compile(pol, home, host_caps, request);
        }
        if (!compiled) {
            auto refusal = compiled.error();
            // A bwrap that is installed and fails its probe: the probe's own
            // words, classified, instead of a generic "install bwrap".
            if (host_caps.bwrap && !host_caps.bwrap->usable
                && (refusal.missing.front().dimension == "storage"
                    || request.preferred == luban::subos::spec::Backend::Bwrap)) {
                auto& u = refusal.missing.front();
                if (request.preferred == luban::subos::spec::Backend::Bwrap) u.reason = "bwrap probe failed";
                u.fix.clear();
                stream.emit(ErrorEvent{
                    .code = u.dimension == "storage" ? ErrorCode::InvalidInput : ErrorCode::NotFound,
                    .message = u.reason,
                    .recoverable = false,
                    .hint = classify_bwrap_probe_error_(host_caps.bwrap->probe_output,
                                                        host_caps.bwrap->bin),
                });
            } else {
                emit_refusal_(stream, refusal);
            }
            if (storage == StorageMode::Image) unmount_image_(image_mountpoint);
            return kFail;
        }
        if (compiled->backend == luban::subos::spec::Backend::HomeRedirect) {
            // macOS: the home redirect, now under the same supervisor. Say
            // what it is where the person is: a dotfile redirect -- no
            // filesystem, network or process boundary (the carrier is).
            if (cmd.empty())
                log::warn("sandbox on macOS redirects the home directory only -- it does not contain the "
                          "filesystem, network or processes. A boundary: --carrier vz, or a VM.");
            if (compiled->argv.empty()) {
                compiled->argv = {luban::platform::resolve_shell()};
                if (request.interactive) compiled->argv.push_back("-i");
            }
        }
        const auto& sb = *compiled;
        auto trace_spec = sb.describe();
        trace_spec.erase("argv");
        trace_spec["argc"] = sb.argv.size();
        luban::journal::trace("spec", trace_spec.dump());
        if (pol.preset != luban::subos::policy::Preset::Legacy) report_degraded_(sb);
        // proot because bwrap is there and cannot make a sandbox (Ubuntu 24.04's
        // AppArmor restriction, most often): never silently. Asked for by name,
        // it is the user's choice and goes unremarked.
        if (sb.backend == luban::subos::spec::Backend::Proot && !request.preferred && host_caps.bwrap
            && !host_caps.bwrap->usable) {
            auto why = host_caps.bwrap->probe_output;
            if (auto nl = why.find('\n'); nl != std::string::npos) why.resize(nl);
            log::warn("bwrap cannot make a sandbox here ({}); entering with proot -- a view, "
                      "not a security boundary. A real sandbox: xlings self doctor --isolation --fix",
                      why.empty() ? "probe failed" : why);
        }
        if (sb.backend == luban::subos::spec::Backend::Proot && host_caps.proot && host_caps.proot->source == "system") {
            log::warn("using the host's proot ({}) -- no proot payload in {}. "
                      "Run `xlings install proot` to make this deterministic.",
                      sb.backend_bin.string(), p.homeDir.string());
        }

        const auto backend_name = std::string(luban::subos::spec::to_string(sb.backend));
        log::debug("sandbox backend: {} storage: {}", backend_name, storage_to_string_(storage));
        const auto isolation = isolation_(sb, request, pol);
        const auto digest = digest_of_(isolation);
        const auto started = [&](std::string_view kind) {
            environment::record({.instance = name, .kind = kind, .backend = backend_name,
                                 .asked = std::string(luban::subos::policy::to_string(pol.preset)), .held = luban::subos::boundary::of(sb)});
        };

        // One session per instance (design §12.1): a running one is JOINED --
        // same /tmp, processes and network as the terminal that started it.
        if (auto live = xlings::subos::sessions::find(home, name)) {
            if (storage == StorageMode::Image) unmount_image_(image_mountpoint);
            if (xlings::subos::sessions::older(*live)) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = std::format("'{}' runs a session an older xlings started; this xlings does not "
                                           "join it", name),
                    .recoverable = true,
                    .hint = std::format("xlings subos stop {}, which ends every program in it, then enter again "
                                        "(the SubOS and its files stay)", name),
                });
                return luban::subos::session::kExitSetup;
            }
            if (live->digest != digest)
                if (auto refused = held_otherwise_(name, home, *live, isolation, home.home / "data" / "xpkgs", opts,
                                                   request.interactive && cmd.empty() && opts.argv.empty(), stream)) {
                    stream.emit(std::move(*refused));
                    return luban::subos::session::kExitSetup;
                }
            payload["backend"] = backend_name;
            payload["joined"] = live->id;
            started("joined");
            if (opts.announce) stream.emit(DataEvent{"subos_entering", payload.dump()});
            std::fflush(nullptr);
            if (request.interactive && cmd.empty() && !opts.started_for_this)
                log::info("joined the running session of '{}'", name);
            auto r = luban::subos::session::join(home, name, luban::subos::session::ExecRequest{
                .argv = sb.argv, .env = request.host_env, .tty = request.interactive, .shell = request.shell });
            if (!r.error.empty()) log::error("{}", r.error);
            return r.exit_code;
        }

        payload["backend"] = backend_name;
        payload["shell"] = request.shell;
        if (!edition.empty()) payload["edition"] = edition;
        payload["storage"] = storage_to_string_(storage);
        started(opts.detached ? "session" : cmd.empty() && opts.argv.empty() ? "shell" : "command");
        if (opts.announce) stream.emit(DataEvent{"subos_entering", payload.dump()});
        std::fflush(nullptr);

        // session-init is this very binary, read-only at a fixed path inside; a
        // dynamically linked build brings its loader and library directories.
        auto launched = sb;
        for (auto& mount : self_exe_mounts_()) {
            if (rootfs && mount.dst != kSessionInitPath) {
                const auto& bindings = rootView.view->bindings();
                const auto path = fs::path(mount.src).lexically_normal();
                const bool permitted = std::ranges::any_of(bindings, [&](const auto& binding) {
                    if (binding.source != binding.destination)
                        return false;
                    const auto relative = path.lexically_relative(binding.source);
                    return path == binding.source || (!relative.empty() && !relative.is_absolute() &&
                                                       *relative.begin() != "..");
                });
                if (!permitted) {
                    stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                        .message = "the session client needs a runtime directory outside this root's checked closure: " + mount.src,
                        .recoverable = false,
                        .hint = "use a static release client, or install its recorded runtime closure into this root"});
                    return kFail;
                }
                continue;
            }
            launched.mounts.push_back(std::move(mount));
        }
        // The broker's name, where the supervisor listens before the backend starts.
        const bool held = sb.backend == luban::subos::spec::Backend::Openkal;
        const bool shows = held || sb.backend == luban::subos::spec::Backend::Bwrap;
        const bool brokered = shows || sb.backend == luban::subos::spec::Backend::Landlock;
        if (shows)
            launched.mounts.push_back({luban::subos::spec::MountKind::Bind, home.broker_name(name).string(),
                                       std::string(luban::subos::broker::kNameInside)});
        launched.argv = {std::string(kSessionInitPath), "__session-init"};
        if (!opts.detached) {
            // A detached session has no main command: it idles until its TTL or
            // `subos stop`, and everything in it joins.
            launched.argv.push_back("--");
            launched.argv.insert(launched.argv.end(), sb.argv.begin(), sb.argv.end());
        }
        // The implementation's command (luban.subos.backend): bwrap's or proot's
        // argv around session-init, or -- Landlock, no view to mount it into
        // -- this binary where it is, fencing itself before it starts anything.
        // Held by openkal there is none: session-init itself is started, within the places its mounts come to.
        auto argv = held ? launched.argv : luban::subos::backend::launch_argv(launched, host_exe_());
        std::optional<luban::subos::confine::Within> within;
        fs::path view;
        if (held) {
            std::error_code vec;
            std::random_device random;
            view = home.run_dir(name) / std::format("view-{:x}{:x}", random(), random());
            fs::create_directories(home.broker_name(name).parent_path(), vec);
            fs::create_directories(view, vec);
            auto laid = luban::subos::confine::within(launched, view);
            if (!laid) {
                fs::remove_all(view, vec);   // subos-remove-all-ok: this start's own view, under run/
                stream.emit(ErrorEvent{.code = ErrorCode::Internal, .message = "cannot lay out what the session finds: " + laid.error(),
                                       .recoverable = false, .hint = std::format("xlings subos use {} --sandbox bwrap", name)});
                return kFail;
            }
            within = std::move(*laid);
        }

        if (luban::journal::trace_enabled("provider")) {
            std::string line;
            line = std::format("{} ({} arguments)", backend_name, argv.size());
            luban::journal::trace("provider", line);
        }
        std::vector<std::string> pass(luban::subos::policy::kBaseEnvPass.begin(), luban::subos::policy::kBaseEnvPass.end());
        pass.insert(pass.end(), pol.env_pass.begin(), pol.env_pass.end());
        // The supervisor hosts the session: the sandbox's owner stays outside it,
        // watching, and the audit is written where the sandbox cannot reach (F15).
        const int rc = luban::subos::session::host(home, luban::subos::session::Launch{
            .instance = name,
            .argv = std::move(argv),
            .env = luban::subos::backend::provider::process_env(sb, request.host_env),
            .within = std::move(within),
            .view = view,
            .backend = backend_name,
            .digest = digest,
            .isolation = isolation,
            .spec = sb.describe(),
            .audit_required = pol.preset == luban::subos::policy::Preset::Locked,
            .exec_env = sb.env,
            .env_pass = std::move(pass),
            .default_cwd = sb.cwd.string(),
            .ttl = opts.ttl,
            .detached = opts.detached,
            .persist = opts.persist,
            .timeout = opts.timeout,
            .pasta = sb.net_nat ? luban::subos::backend::provider::pasta_args(sb, luban::subos::door::user_ids()) : std::vector<std::string>{},
            .proxy_url = sb.net_proxy ? sb.proxy_url : std::string{},
            .trace_net = (sb.net_nat || sb.net_proxy) && (pol.observe == luban::subos::policy::Observe::Standard || pol.observe == luban::subos::policy::Observe::Full),
            .broker_policy = brokered ? std::optional(pol) : std::nullopt,
            .broker_exe = { host_exe_() },
            .broker_env = broker_env_(request.host_env, p.homeDir, name),
            .trace_exec = pol.observe == luban::subos::policy::Observe::Full && shows,
            .rw_paths = rw_mount_sources_(pol),
            .refresh_root = rootView.view
                ? std::function<std::expected<void, std::string>(std::span<const int, 3>)>{
                    [view = rootView.view](std::span<const int, 3> target) { return refresh_root_view_(*view, target); }}
                : std::function<std::expected<void, std::string>(std::span<const int, 3>)>{},
            .finalize_root = rootView.view ? std::function<void()>{[view = rootView.view] { view->close(); }}
                                         : std::function<void()>{},
            .root_view = opts.detached && rootView.view ? rootView.view->state() : nlohmann::json(),
        });
        if (opts.detached && rc == 0)
            rootView.transferred = true;
        if (storage == StorageMode::Image) unmount_image_(image_mountpoint);
        return rc;
    } else {
        // Windows: the home redirect (dotfile isolation), its command in a
        // Job Object -- the whole tree ends with it, or at --timeout (124).
        auto host_caps = luban::subos::caps::probe(home, ports);
        auto compiled = luban::subos::backend::compile(pol, home, host_caps, request);
        if (!compiled) {
            emit_refusal_(stream, compiled.error());
            return kFail;
        }
        // Say it where the person is, not only in the README. A user who reaches
        // for `--sandbox` to run something they do not trust is exactly the user
        // who did not read the isolation matrix, and on these two platforms this
        // is a dotfile redirect -- no filesystem, network or process boundary.
        //
        // Only on interactive entry: a `--cmd` run is a script, and a warning it
        // emits on every invocation is noise nobody reads. `--quiet` silences it.
        if (cmd.empty()) {
            log::warn("sandbox on Windows redirects the home directory only -- "
                      "it does not contain the filesystem, network or processes. "
                      "A boundary: --carrier wsl2.");
        }
        if (pol.preset != luban::subos::policy::Preset::Legacy) report_degraded_(*compiled);
        payload["backend"] = "home-redirect";
        environment::record({.instance = name, .kind = cmd.empty() && opts.argv.empty() ? "shell" : "command",
                             .backend = "home-redirect", .asked = std::string(luban::subos::policy::to_string(pol.preset)),
                             .held = luban::subos::boundary::of(*compiled)});
        if (opts.announce) stream.emit(DataEvent{"subos_entering", payload.dump()});
        std::fflush(nullptr);
        for (const auto& [k, v] : compiled->env) xlings::utils::set_env(k, v);
        // `subos exec -- argv`: the argv, not a shell (which, with no command,
        // is an interactive one -- and waits for input).
        if (!opts.argv.empty()) {
            std::error_code ec;
            fs::current_path(opts.cwd.empty() ? compiled->cwd : fs::path(opts.cwd), ec);
            return luban::platform::run_argv_with_timeout(opts.argv, opts.timeout.value_or(std::chrono::milliseconds::max()));
        }
        return xlings::subos::shell::run(cmd);
    }
}

nlohmann::json preview(const std::string& name, const luban::subos::policy::Policy& pol, EventStream& stream) {
    const auto home = subos::home_view();
    const auto ports = subos::make_ports(stream);
    auto user = utils::get_env_or_default(luban::platform::os_name() == "windows" ? "USERNAME" : "USER");
    if (user.empty()) user = "user";
    const auto dir = luban::subos::HomeView{Config::paths().homeDir}.instance(name);
    luban::subos::spec::Request request{ .instance = name, .instance_dir = dir, .user = user,
                           .storage = to_spec_storage_(read_storage_mode_(dir)) };
    if (pol.grants.contains("gpu")) {
        if (auto devices = luban::subos::door::devices("gpu")) {
            request.gpu_nodes = std::move(devices->nodes);
            request.gpu_views = std::move(devices->views);
        } else {
            request.gpu_absent = devices.error();
        }
    }
    const auto host_caps = luban::subos::caps::probe(home, ports);
    nlohmann::json out;
    auto compiled = luban::subos::backend::compile(pol, home, host_caps, request);
    if (compiled) {
        out["enters"] = true;
        out["spec"] = compiled->describe();
        out["boundary"] = luban::subos::boundary::to_json(luban::subos::boundary::of(*compiled));
    } else {
        out["enters"] = false;
        out["missing"] = nlohmann::json::array();
        for (auto& m : compiled.error().missing)
            out["missing"].push_back({{"dimension", m.dimension}, {"reason", m.reason}, {"fix", m.fix}});
    }
    out["gates"] = nlohmann::json::array();
    for (auto& g : luban::subos::backend::gates::probe(host_caps))
        out["gates"].push_back({{"gate", g.gate}, {"supported", g.supported},
                                {"enforced", std::string(luban::subos::backend::gates::to_string(g.enforced))},
                                {"reason", g.reason}, {"route", g.route}});
    return out;
}


namespace {
// What the one repair that needs an administrator is for.
struct Repair {
    bool openkal { false };    // the starts openkal holds: SubOSes, declared environments, hooks under a policy
    bool bwrap { false };      // what openkal does not hold: a system's own root, a network joined to another
};

// The runner package's program, installed when the home has none that can be the helper. An older one than
// 0.9.1 does not know `--prepare`.
std::optional<fs::path> helper_program_(const luban::subos::HomeView& home, EventStream& stream) {
    const auto have = [&]() -> std::optional<fs::path> {
        const auto file = luban::subos::tools::payload_file(home, "okrun", fs::path("bin") / "okrun");
        if (!file) return std::nullopt;
        const auto version = semver::parse(file->parent_path().parent_path().filename().string());
        const auto knows = semver::parse_range(">=0.9.1");
        return version && knows && semver::satisfies(*version, *knows) ? file : std::nullopt;
    };
    if (auto file = have()) return file;
    log::info("the helper is a package's program: installing xim:okrun first");
    const std::vector<std::string> okrun{"xim:okrun@>=0.9.1"};
    if (xim::cmd_install_step(okrun, {}, stream, /*plumbing=*/true) != 0) return std::nullopt;
    return have();
}

// The one repair that needs root (self doctor --isolation --fix, and the first root a host makes), where
// AppArmor keeps a program without a rule from making name spaces: the program that starts others within
// theirs, at a path only root writes, and one rule that names it. openkal installs its own
// (`okrun --prepare`: /usr/local/libexec/openkal-start), and for a bwrap a root-owned copy is made at
// /usr/lib/xlings/bwrap. The restriction stays on for every other program. Asked once; the commands are
// printed; run through the one door for administrator rights (sudo asks for the password at the terminal).
int repair_isolation_(const luban::subos::HomeView& home, const luban::subos::Ports& ports,
                      const std::vector<luban::subos::caps::Backend>& candidates, Repair repair, bool yes,
                      EventStream& stream, std::string_view question) {
    if (sysctl_(kRestriction) != "1") {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput,
            .message = "user namespaces are not restricted by AppArmor here; nothing this repair "
                       "changes would help",
            .recoverable = false,
            .hint = "the kernel disables them outright (see the sysctl values above); "
                    "--sandbox proot works without them" });
        return 1;
    }
    std::vector<std::vector<std::string>> steps;
    if (repair.openkal) {
        if (const auto helper = helper_program_(home, stream)) {
            steps.push_back({helper->string(), "--prepare"});    // tool-ok: elevated below
        } else if (!repair.bwrap) {
            stream.emit(ErrorEvent{ .code = ErrorCode::NotFound,
                .message = "xim:okrun is not here, and its program is what an administrator installs", .recoverable = true,
                .hint = "xlings install okrun, then run this again" });
            return 1;
        }
    }
    const auto tmp = fs::temp_directory_path() / std::format("xlings-bwrap-profile-{}", luban::platform::get_pid());
    if (repair.bwrap) {
        const auto source = std::ranges::find_if(candidates, [](const auto& b) { return b.source != "root-owned"; });
        if (source == candidates.end()) {
            stream.emit(ErrorEvent{ .code = ErrorCode::NotFound,
                .message = "no bwrap to install", .recoverable = true,
                .hint = "xlings install bwrap, then run this again" });
            return 1;
        }
        const std::string profile =
            "# xlings: grant user namespaces to the root-owned bwrap xlings uses for SubOS\n"
            "# sandboxes (xlings self doctor --isolation --fix). Nothing else.\n"
            "abi <abi/4.0>,\n"
            "include <tunables/global>\n\n"
            "profile xlings-bwrap /usr/lib/xlings/bwrap flags=(unconfined) {\n"
            "  userns,\n\n"
            "  include if exists <local/xlings-bwrap>\n"
            "}\n";
        luban::platform::write_string_to_file(tmp.string(), profile);
        // Each step runs through door::elevate below (tool-ok on each line).
        steps.push_back({"install", "-D", "-o", "root", "-g", "root", "-m", "0755", source->bin.string(),  // tool-ok: elevated below
                         std::string(luban::subos::caps::kRootOwnedBwrap)});
        steps.push_back({"install", "-D", "-o", "root", "-g", "root", "-m", "0644", tmp.string(),  // tool-ok: elevated below
                         "/etc/apparmor.d/xlings-bwrap"});
        steps.push_back({"apparmor_parser", "-r", "/etc/apparmor.d/xlings-bwrap"});  // tool-ok: elevated below
    }
    struct Gone { fs::path file; ~Gone() { std::error_code ec; fs::remove(file, ec); } } const gone{tmp};
    auto spelled = [](const std::vector<std::string>& argv) {
        std::string line;
        for (const auto& a : argv) line += (line.empty() ? "" : " ") + luban::platform::shell_quote(a);
        return line;
    };
    std::string plan = "this runs, as root:";
    for (auto& c : steps) plan += "\n    " + spelled(c);
    log::info("{}", plan);
    auto asked = confirm::ask(stream, "self.doctor.isolation.fix",
                              std::string(question), yes, "-y");
    if (asked.outcome == confirm::Outcome::NobodyToAsk) {
        // An event, not a log line: through the interface (luban, a
        // carrier's guest) the log is not on the stream, and the caller
        // got an exit 2 with nothing to act on.
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
            .message = "this machine needs a one-time setup first (a program that makes sandboxes and one AppArmor "
                       "rule for it, installed as root); nothing changed",
            .recoverable = true, .hint = "xlings self doctor --isolation --fix -y"});
        return 2;
    }
    if (asked.outcome != confirm::Outcome::Confirmed) {
        log::info("nothing changed");
        return 1;
    }
    for (auto& c : steps) {
        log::info("$ {}", spelled(c));
        if (luban::subos::door::elevate(home, c, "self doctor --isolation --fix") != 0) {
            log::error("failed: {}", spelled(c));
            return 1;
        }
    }
    if (repair.bwrap) {
        const auto after = luban::subos::caps::locate_bwrap(home, ports);
        if (!after || !after->usable || after->source != "root-owned") {
            log::error("installed, but the probe still fails: {}",
                       after ? after->probe_output.substr(0, after->probe_output.find('\n')) : std::string("no bwrap"));
            return 1;
        }
    }
    // What openkal can do is found once by a program: one that starts now says it.
    if (repair.openkal) {
        os::process::spawn_options again{.program = luban::platform::get_executable_path(), .args = {"self", "doctor", "--isolation", "--json"}};
        luban::platform_impl::with_live_environment(again);
        const auto said = os::process::run(std::move(again), os::process::bounds{.hard = std::chrono::minutes{1}});
        const auto report = said ? nlohmann::json::parse(said->out, nullptr, false) : nlohmann::json();
        const auto openkal = report.is_object() ? report.value("openkal", nlohmann::json::object()) : nlohmann::json::object();
        if (!openkal.value("usable", false)) {
            log::error("installed, but a program started now is still told: {}", openkal.value("probe", "nothing"));
            return 1;
        }
    }
    log::info("sandboxes are held here from now on; the restriction is as it was for every other program");
    return 0;
}

// Windows: what its first Linux SubOS needs (the wsl2 carrier) -- WSL from
// the index (xim:wsl-installer, Microsoft's MSI, pinned by its digest) and the Virtual
// Machine Platform, each through the one door for administrator rights
// (UAC). Asked once, the commands printed; nothing to find or install by
// hand. 3010 is Windows asking for one restart.
int repair_wsl_(const luban::subos::HomeView& home, bool yes, EventStream& stream) {
    log::info("this machine needs a one-time setup before it can run a Linux SubOS:");
    log::info("  WSL (Microsoft's, from the xlings index) and the Virtual Machine Platform it runs on.");
    auto asked = confirm::ask(stream, "self.doctor.isolation.wsl",
                              "install WSL and turn on the Virtual Machine Platform? (administrator)", yes, "-y");
    if (asked.outcome != confirm::Outcome::Confirmed) {
        if (asked.outcome == confirm::Outcome::NobodyToAsk) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                .message = "this machine needs a one-time setup first (WSL and the Virtual Machine Platform, "
                           "as administrator); nothing changed",
                .recoverable = true, .hint = "xlings self doctor --isolation --fix -y"});
            return 2;
        }
        log::info("nothing changed");
        return 1;
    }
    auto msi = luban::subos::tools::payload_file(home, "wsl-installer", "wsl.msi");
    if (!msi) {
        const std::vector<std::string> wsl{"xim:wsl-installer"};
        if (xim::cmd_install_step(wsl, {}, stream, /*plumbing=*/false) != 0) return 1;
        msi = luban::subos::tools::payload_file(home, "wsl-installer", "wsl.msi");
    }
    if (!msi) {
        stream.emit(ErrorEvent{ .code = ErrorCode::NotFound, .message = "xim:wsl-installer installed no wsl.msi",
                                .recoverable = false });
        return 1;
    }
    const auto root = utils::get_env_or_default("SystemRoot");
    const fs::path system32 = fs::path(root.empty() ? "C:\\Windows" : root) / "System32";
    bool restart = false;
    for (const auto& step : luban::subos::carrier::wsl2::setup_steps(*msi, system32)) {
        std::string line;
        for (const auto& a : step) line += (line.empty() ? "" : " ") + luban::platform::shell_quote(a);
        log::info("$ {}", line);
        const int rc = luban::subos::door::elevate(home, step, "self doctor --isolation --fix (WSL)");
        if (rc == luban::subos::carrier::wsl2::kRestartRequired) { restart = true; continue; }
        if (rc != 0) {
            log::error("failed (exit {}): {}", rc, line);
            return 1;
        }
    }
    if (restart) log::info("done -- restart Windows once, then a Linux SubOS runs (xlings subos new <name> --carrier wsl2)");
    else log::info("done -- a Linux SubOS runs here now (xlings subos new <name> --carrier wsl2)");
    return 0;
}

}  // namespace

// `xlings self doctor --isolation [--fix]` (design §18, §20; #640 F10, F12).
//
// What this host can isolate with, measured: whether openkal holds a program
// here, each bwrap found and what its probe said, the kernel's user-namespace
// settings, pasta, the platform interfaces. --fix does the one repair that
// needs root, and only that (repair_isolation_) -- never turning the
// restriction off for the machine. Every command it runs is printed.
int doctor_isolation(bool fix, bool yes, bool json, EventStream& stream) {
    const auto home = subos::home_view();
    const auto ports = subos::make_ports(stream);
    nlohmann::json report;
    report["platform"] = std::string(luban::subos::caps::platform_name());
    std::vector<luban::subos::caps::Backend> candidates;
    const bool restricted = sysctl_(kRestriction) == "1";
    if (luban::platform::on_linux()) {
        report["sysctl"] = {
            {"kernel.apparmor_restrict_unprivileged_userns",
             sysctl_(kRestriction)},
            {"kernel.unprivileged_userns_clone", sysctl_(kUsersAllowed)},
            {"user.max_user_namespaces", sysctl_("/proc/sys/user/max_user_namespaces")},
        };
        // Whose answer this is. A process confined by an AppArmor profile
        // that allows user namespaces (Ubuntu's `busybox` one, inherited from
        // whatever started it) succeeds where a shell started normally is
        // refused -- measured on 2026-10-09: the same machine said yes in one
        // terminal and no in another.
        // Which module says it: AppArmor has a file of its own since Linux 5.8, and `current` is SELinux's where
        // that is mounted (xlings#837: a Fedora's context was called an AppArmor label).
        const auto said = [](const char* attr) {
            std::ifstream in(attr);
            std::string label;
            std::getline(in, label);
            while (!label.empty() && (label.back() == '\n' || label.back() == '\0')) label.pop_back();
            return label;
        };
        std::error_code ec;
        const bool selinux = fs::exists("/sys/fs/selinux/enforce", ec);
        if (const auto context = selinux ? said("/proc/self/attr/current") : std::string{}; !context.empty())
            report["selinux"] = {{"context", context}, {"enforcing", sysctl_("/sys/fs/selinux/enforce") == "1"}};
        auto label = said("/proc/self/attr/apparmor/current");
        if (label.empty() && !selinux) label = said("/proc/self/attr/current");
        if (!label.empty()) report["apparmor_label"] = label;
        candidates = luban::subos::caps::bwrap_candidates(home, ports, /*fresh=*/true);
        const auto lacking = luban::subos::confine::cannot_hold();
        report["openkal"] = {{"usable", lacking.empty()}, {"probe", lacking.empty() ? "ok" : lacking}};
        if (fix && candidates.empty() && !restricted && !lacking.empty()) {
            // A kernel openkal cannot hold a program with (before Linux 5.12), and no bwrap: it is a
            // package (T1), and needs no administrator.
            log::info("this kernel needs bwrap for a sandbox: installing xim:bwrap");
            const std::vector<std::string> bwrap{"xim:bwrap"};
            if (xim::cmd_install_step(bwrap, {}, stream, /*plumbing=*/true) == 0)
                candidates = luban::subos::caps::bwrap_candidates(home, ports, /*fresh=*/true);
        }
        report["bwrap"] = nlohmann::json::array();
        for (auto& b : candidates) {
            auto first = b.probe_output.substr(0, b.probe_output.find('\n'));
            report["bwrap"].push_back({{"path", b.bin.string()}, {"source", b.source}, {"usable", b.usable},
                                       {"probe", !b.usable ? first : b.disable_userns_fails.empty() ? std::string("ok")
                                           : "ok, but cannot forbid nested user namespaces (a private policy "
                                             "needs that): " + b.disable_userns_fails},
                                       {"forbids_userns", b.usable && b.disable_userns_fails.empty()}});
        }
    }
    // Where every external tool would come from (luban.subos.tools): the
    // one table, its answer on this machine, and what brings a missing one.
    report["tools"] = nlohmann::json::array();
    for (const auto& tool : luban::subos::tools::known()) {
        auto found = luban::subos::door::first_tool(tool.name, home, ports);
        auto row = found
            ? nlohmann::json{{"name", tool.name}, {"path", found->bin.string()},
                             {"source", luban::subos::tools::to_string(found->source)}}
            : nlohmann::json{{"name", tool.name}, {"path", nullptr},
                             {"install", luban::subos::tools::install_hint(tool.name)}};  // tool-ok: a JSON key
        // Where it comes from when it is not here: a package of the index,
        // or the operating system itself (and why).
        row["package"] = tool.package;
        if (!tool.os.empty()) row["os"] = tool.os;
        if (!tool.platform.empty()) row["platform"] = tool.platform;
        if (!tool.planned.empty()) row["planned"] = tool.planned;
        report["tools"].push_back(std::move(row));
    }
    // Where a SubOS can run on this machine (design part 3 §5): each carrier
    // this platform has, measured.
    report["carriers"] = nlohmann::json::array();
    for (const auto name : luban::subos::carrier::carriers_of(luban::subos::caps::platform_name())) {
        const auto* c = luban::subos::carrier::find(name);
        const auto p = c ? c->probe(home) : luban::subos::carrier::Probe{.reason = "not in this build"};
        report["carriers"].push_back({{"name", name}, {"supported", p.supported}, {"reason", p.reason},
                                      {"route", p.route}, {"evidence", p.evidence}});
    }
    auto host_caps = luban::subos::caps::probe(home, ports);
    const auto usable = [](const auto& b) { return b.usable; };
    const auto complete = [](const auto& b) { return b.usable && b.disable_userns_fails.empty(); };
    report["backend"] = host_caps.openkal ? nlohmann::json{{"name", "openkal"}}
        : host_caps.bwrap && host_caps.bwrap->usable
        ? nlohmann::json{{"name", "bwrap"}, {"path", host_caps.bwrap->bin.string()}, {"source", host_caps.bwrap->source}}
        : host_caps.proot ? nlohmann::json{{"name", "proot"}, {"path", host_caps.proot->bin.string()}}
                          : nlohmann::json(nullptr);
    report["pasta"] = host_caps.pasta ? nlohmann::json(host_caps.pasta->string())
                                      : nlohmann::json(host_caps.pasta_missing);
    report["gates"] = nlohmann::json::array();
    for (auto& g : luban::subos::backend::gates::probe(host_caps))
        report["gates"].push_back({{"gate", g.gate}, {"supported", g.supported},
                                   {"enforced", std::string(luban::subos::backend::gates::to_string(g.enforced))}, {"reason", g.reason}});
    // Under the AppArmor restriction the one-time setup also gives a bwrap that is here what it is for: a
    // system's own root, a network joined to another, and a policy that forbids nested user namespaces
    // (a setuid one cannot). A home with no bwrap has asked for none of it.
    const Repair repair{.openkal = !host_caps.openkal,
                        .bwrap = !candidates.empty() && std::ranges::none_of(candidates, complete)};
    // On Windows a Linux SubOS runs in the wsl2 carrier: ready when it is.
    const bool wsl_ready = std::ranges::any_of(report["carriers"], [](const nlohmann::json& c) {
        return c["name"] == "wsl2" && c["supported"].get<bool>();
    });
    report["boundary"] = luban::subos::boundary::to_json(luban::subos::boundary::best(host_caps));
    const bool ok = host_caps.platform == "linux"
        ? (host_caps.openkal || std::ranges::any_of(candidates, usable)) && !(restricted && repair.bwrap)
        : host_caps.platform != "windows" || wsl_ready;
    report["ok"] = ok;

    auto print = [&] {
        if (json) { std::println(std::cout, "{}", report.dump()); return; }
        const bool all = log::get_level() == log::Level::Debug;
        auto fields = environment::rows(report["boundary"]);
        auto& boundary = fields[0];
        boundary["label"] = "can hold";
        boundary["alert"] = !ok;
        // Which of them gives it, and which one cannot, with what its probe said.
        if (report.contains("openkal"))
            fields.push_back({{"label", "openkal"}, {"value", host_caps.openkal ? std::string("holds a program to its files, processes and network")
                                                                                : "cannot hold one here: " + host_caps.openkal_missing},
                              {"alert", !host_caps.openkal}});
        for (const auto& b : report.value("bwrap", nlohmann::json::array()))
            if (all || !b["usable"].get<bool>() || b["path"] == report["backend"].value("path", nlohmann::json()))
                fields.push_back({{"label", "bwrap"}, {"value", std::format("{} ({}): {}", b["path"].get<std::string>(), b["source"].get<std::string>(), b["probe"].get<std::string>())},
                                  {"alert", !b["usable"].get<bool>()}});
        if (report.contains("bwrap") && report["bwrap"].empty())
            fields.push_back({{"label", "bwrap"}, {"value", "none here: needed for a system's own root or a network joined to another"},
                              {"alert", !host_caps.openkal}});
        if (report["backend"].is_object() && report["backend"]["name"] == "proot")
            fields.push_back({{"label", "proot"}, {"value", report["backend"]["path"].get<std::string>() + ": shows a program its files, and holds nothing"}});
        fields.push_back({{"label", "net nat"}, {"value", report["pasta"]}});
        // What the answer rests on: always where this host is not ready, else for whoever asks for all of it.
        auto grounds = nlohmann::json::array();
        if (all || !ok) {
            const auto settings = report.value("sysctl", nlohmann::json::object());
            for (auto it = settings.begin(); it != settings.end(); ++it) grounds.push_back({{"label", it.key()}, {"value", it.value()}});
            if (report.contains("selinux"))
                grounds.push_back({{"label", "SELinux context"},
                                   {"value", report["selinux"]["context"].get<std::string>() + (report["selinux"]["enforcing"].get<bool>() ? ", enforcing" : ", permissive")}});
            if (const auto label = report.value("apparmor_label", ""); !label.empty())
                grounds.push_back({{"label", "AppArmor label"},
                                   {"value", label == "unconfined" ? label : label + ", inherited from what started this: a shell started normally may get another answer"}});
        }
        auto next = nlohmann::json::array();
        if (!ok) next.push_back({{"command", "xlings self doctor --isolation --fix"},
                                 {"why", luban::platform::on_windows() ? "once, as administrator: WSL from the index and the Virtual Machine Platform"
                                                                       : "once, with sudo: what makes sandboxes, installed as root, with a narrow AppArmor rule"}});
        if (!all) next.push_back({{"command", "xlings self doctor --isolation --verbose"}, {"why", "what holds each part here"}});
        stream.emit(DataEvent{"info_panel", nlohmann::json{{"title", "isolation on this host"},
                                                           {"fields", std::move(fields)}, {"extra_fields", std::move(grounds)}, {"next", std::move(next)}}.dump()});
        if (all) stream.emit(DataEvent{"table", environment::parts(report["gates"]).dump()});
    };
    print();
    if (ok || !fix) return ok ? 0 : 1;

    if (luban::platform::on_linux()) {
        return repair_isolation_(home, ports, candidates, repair, yes, stream, "install what makes sandboxes, with its AppArmor rule?");
    } else if (luban::platform::on_windows()) {
        return repair_wsl_(home, yes, stream);
    } else {
        (void)yes;
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput,
            .message = "this platform's isolation is not implemented yet; there is nothing to repair",
            .recoverable = false });
        return 1;
    }
}

int prepare_carrier_host(bool yes, EventStream& stream) {
    if (!luban::platform::on_windows()) return 1;
    const auto home = subos::home_view();
    const auto* wsl = luban::subos::carrier::find("wsl2");
    if (wsl && wsl->probe(home).supported) return 0;
    const int rc = repair_wsl_(home, yes, stream);
    if (rc != 0) return rc;
    return wsl && wsl->probe(home).supported ? 0 : 3;
}

namespace {
std::vector<luban::subos::caps::Backend> root_candidates_(const luban::subos::HomeView& home, const luban::subos::Ports& ports, EventStream& stream) {
    auto candidates = luban::subos::caps::bwrap_candidates(home, ports);
    if (candidates.empty()) {
        // No bwrap at all. It is a package (T1) and a root cannot do without
        // it -- not to enter, and not to make its loader cache, which failed
        // half-way through an edition's install on a home that had none --
        // so it is installed now, before the edition's download, the way
        // `luban try` installs its emulator.
        log::info("a root needs bwrap: installing xim:bwrap first");
        const std::vector<std::string> bwrap{"xim:bwrap"};
        if (xim::cmd_install_step(bwrap, {}, stream, /*plumbing=*/true) == 0)
            candidates = luban::subos::caps::bwrap_candidates(home, ports);
    }
    return candidates;
}
}  // namespace

std::expected<void, std::string> root_host_ready(EventStream& stream) {
    if (!luban::platform::on_linux()) return std::unexpected("a root needs Linux namespaces");
    if (luban::subos::door::user_ids().euid == 0) return {};
    const auto candidates = root_candidates_(subos::home_view(), subos::make_ports(stream), stream);
    if (std::ranges::any_of(candidates, [](const luban::subos::caps::Backend& b) { return b.usable; })) return {};
    if (candidates.empty()) return std::unexpected("there is no bwrap (xlings install bwrap)");
    const auto why = classify_bwrap_probe_error_(candidates.front().probe_output, candidates.front().bin);
    return std::unexpected(why.substr(0, why.find('\n')));
}

int prepare_root_host(bool yes, EventStream& stream) {
    if (!luban::platform::on_linux()) return 0;   // a root elsewhere is refused where it is made
    // root is not who the restriction is for (unprivileged user namespaces).
    if (luban::subos::door::user_ids().euid == 0) return 0;
    const auto home = subos::home_view();
    const auto ports = subos::make_ports(stream);
    auto candidates = root_candidates_(home, ports, stream);
    const auto restricted = sysctl_(kRestriction);
    if (std::ranges::any_of(candidates, [](const luban::subos::caps::Backend& b) {
            return b.usable && b.disable_userns_fails.empty(); })) return 0;
    if (auto usable = std::ranges::find_if(candidates, [](const luban::subos::caps::Backend& b) { return b.usable; });
        usable != candidates.end()) {
        // It enters; only a policy that forbids nested user namespaces will
        // refuse (a setuid bwrap). Said now, with the fix, not asked: most
        // roots do not need it.
        log::warn("{} cannot forbid nested user namespaces ({}): a private policy will refuse to enter{}",
                  usable->bin.string(), usable->disable_userns_fails,
                  restricted == "1" ? " -- fix: xlings self doctor --isolation --fix" : "");
        return 0;
    }
    if (candidates.empty() || restricted != "1") {
        // Nothing the one-time setup changes: the root is still worth making
        // (an export, an image for another machine) -- said now, not after
        // the download, and entering it will say the same.
        log::warn("this host cannot enter a root yet: {}",
                  candidates.empty() ? std::string("there is no bwrap (xlings install bwrap)")
                                     : classify_bwrap_probe_error_(candidates.front().probe_output,
                                                                   candidates.front().bin));
        return 0;
    }
    // The restriction most desktops ship (Ubuntu 23.10+), on a bwrap that is
    // here: lifted once, for this machine, by one narrow profile -- before
    // anything is fetched.
    log::println("this machine needs a one-time setup before it can run a root:");
    log::detail("AppArmor keeps programs without a profile from making the sandbox a root runs in.");
    log::detail("The setup installs, as root, the programs that make one and an AppArmor rule for each");
    log::detail("that allows exactly that -- once, for every user of this machine.");
    return repair_isolation_(home, ports, candidates, {.openkal = !luban::subos::caps::probe(home, ports).openkal, .bwrap = true},
                             yes, stream, "do it now? (sudo)");
}

// `xlings __session-supervise`: a detached session's supervisor, started by the
// command that prepared it (S3c). The root view it prepared is taken over here
// and closed when the session ends.
int supervise_detached() {
    return luban::subos::session::supervise_started(subos::home_view(), [](luban::subos::session::Launch& launch)
                                          -> std::expected<void, std::string> {
        if (launch.root_view.is_null()) return {};
        auto view = luban::subos::root_view::adopt(launch.root_view);
        if (!view) return std::unexpected(view.error());
        launch.refresh_root = [view = *view](std::span<const int, 3> target) { return refresh_root_view_(*view, target); };
        launch.finalize_root = [view = *view] { view->close(); };
        return {};
    });
}

}
