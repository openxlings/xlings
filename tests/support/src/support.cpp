module xlings.test.support;

import std;
import xlings.test.support.sys;
import mcpplibs.os;
import mcpplibs.mtest;
import nlohmann.json;
import xlings.test.support.index_fixture;

namespace sys = xlings::test::sys;
namespace os = mcpplibs::os;

namespace xlings::test {

namespace {

// EACH PROCESS OF A TEST PROGRAM HAS A TEMPORARY DIRECTORY OF ITS OWN. mtest runs the cases of one
// program in several processes at once, and a case that names a fixed path under the system's
// temporary directory (a fixture's "xlings-extract-test") would meet the same case of another
// process there. TMPDIR (TMP and TEMP on Windows) names this process's directory from its start, for
// it and the programs it starts; what is left in it at the end goes, except the homes a failed case
// kept (`xtest-*`, Home::~Home). On macOS it is under /tmp, not the per-user TMPDIR
// (/var/folders/...): a Unix socket's path there is at most 103 bytes, and a home's socket under
// the longer base does not fit.
struct ProcessTemp {
    fs::path dir;
    ProcessTemp() {
        std::error_code ec;
        const auto base = is_macos ? fs::path("/tmp") : fs::temp_directory_path(ec);
        if (ec) return;
        const auto pid = mcpplibs::os::process::self()
                             .transform([](const mcpplibs::os::process::program& p) { return p.id; })
                             .value_or(0);
        dir = base / std::format("xtest-proc-{}", pid);
        fs::remove_all(dir, ec);
        if (!fs::create_directories(dir, ec) || ec) { dir.clear(); return; }
        for (const char* name : {"TMPDIR", "TMP", "TEMP"}) sys::set_env(name, dir.string());
    }
    ~ProcessTemp() {
        if (dir.empty()) return;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec))
            if (!entry.path().filename().string().starts_with("xtest-")) fs::remove_all(entry.path(), ec);
        fs::remove(dir, ec);   // only when nothing was kept
    }
};
ProcessTemp g_process_temp;


std::string env_or(const char* name, std::string fallback = {}) {
    if (const char* v = std::getenv(name); v && *v) return v;
    return fallback;
}


}  // namespace

// ── Capabilities ─────────────────────────────────────────────────────

namespace {

constexpr std::array<std::string_view, 20> kCapabilities {
    "linux", "macos", "windows", "posix",
    "xlings-bin",   // a built binary to drive
    "pty",          // pseudo-terminals (agent contract scan)
    "userns",       // unprivileged user namespaces
    "mntns-owner",  // this process can name the user namespace that owns its mount namespace
    "bwrap",        // a bwrap that can create a sandbox here
    "sandbox",      // `subos use --sandbox` can enter (any backend)
    "network",      // the lane allows network access (opt-in)
    "root",
    "sudo",         // non-interactive sudo
    "pasta",        // pasta (passt) and /dev/net/tun: net=nat can run
    "landlock",     // the kernel answers landlock_create_ruleset (ABI >= 1)
    "docker",       // a docker daemon this user can drive
    "qemu",         // qemu-system for this architecture
    "kvm",          // /dev/kvm is usable (a boot finishes in seconds, not minutes)
    "static-xlings",// the xlings under test has no loader (a release build): it can enter a root
    "other-volume", // XLINGS_TEST_OTHER_VOLUME: a directory on another volume than the test homes
};

// An ELF file with no PT_INTERP: what a static release build is. A build
// linked to its toolchain's runtime cannot be a root's session client.
bool elf_without_interpreter(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<unsigned char, 64> h{};
    if (!in.read(reinterpret_cast<char*>(h.data()), h.size()) || h[0] != 0x7f || h[1] != 'E' || h[4] != 2) return false;
    auto u16 = [&](std::size_t at) { return static_cast<std::uint16_t>(h[at] | h[at + 1] << 8); };
    std::uint64_t phoff = 0;
    for (int k = 7; k >= 0; --k) phoff = phoff << 8 | h[0x20 + static_cast<std::size_t>(k)];
    const auto size = u16(0x36), count = u16(0x38);
    for (std::uint16_t i = 0; i < count; ++i) {
        std::array<unsigned char, 4> type{};
        in.seekg(static_cast<std::streamoff>(phoff + std::uint64_t(i) * size));
        if (!in.read(reinterpret_cast<char*>(type.data()), 4)) return false;
        if (type[0] == 3 && type[1] == 0 && type[2] == 0 && type[3] == 0) return false;   // PT_INTERP
    }
    return true;
}

// Run a probe command quietly; true when it exits 0.
bool quiet_ok(const std::vector<std::string>& argv) {
    RunOptions o;
    o.argv = argv;
    o.env = { {"PATH", "/usr/local/bin:/usr/bin:/bin"} };
    o.timeout = std::chrono::seconds(20);
    auto r = run(o);
    return r.exit_code == 0;
}

std::optional<std::string> probe_uncached(std::string_view cap) {
    // A name the table does not have is unknown on every system, before any system's answer.
    if (std::ranges::find(kCapabilities, cap) == kCapabilities.end()) return "unknown capability";
    if (cap == "linux") {
        if constexpr (is_linux) return std::nullopt;
        else return "not Linux";
    }
    if (cap == "macos") {
        if constexpr (is_macos) return std::nullopt;
        else return "not macOS";
    }
    if (cap == "windows") {
        if constexpr (is_windows) return std::nullopt;
        else return "not Windows";
    }
    if (cap == "posix" || cap == "pty") {
        if constexpr (is_posix) return std::nullopt;
        else return "not POSIX";
    }
    if (cap == "static-xlings") {
        if constexpr (!is_linux) return "not Linux";
        if (xlings_binary().empty()) return "no xlings binary";
        if (!elf_without_interpreter(xlings_binary()))
            return "the xlings under test is a development build (it has a loader): set XLINGS_BIN to a release build";
        return std::nullopt;
    }
    if (cap == "xlings-bin") {
        if (xlings_binary().empty())
            return "no xlings binary (set XLINGS_BIN or run `mcpp build`)";
        return std::nullopt;
    }
    if (cap == "other-volume") {
        // A project on D: and the home on C: is a GitHub Windows runner's
        // layout and a common one (#755): the lane names the other volume.
        const auto other = env_or("XLINGS_TEST_OTHER_VOLUME");
        std::error_code ec;
        if (other.empty() || !fs::is_directory(other, ec))
            return "XLINGS_TEST_OTHER_VOLUME names no directory on another volume than the test homes";
        const auto there = sys::volume_of(other), here = sys::volume_of(fs::temp_directory_path());
        if (there == 0 || here == 0 || there == here)
            return "XLINGS_TEST_OTHER_VOLUME is on the volume of the test homes (" + fs::temp_directory_path().string() + ")";
        return std::nullopt;
    }
    if (cap == "network") {
        if (env_or("XLINGS_TEST_NETWORK") == "1") return std::nullopt;
        return "network is opt-in (XLINGS_TEST_NETWORK=1); runs are hermetic by default";
    }
    // What is POSIX's to answer: a branch Windows discards, so the POSIX names it uses are not
    // Windows' to define (xlings.test.support.sys).
    if constexpr (is_windows) {
        return "not available on Windows";
    } else {
        if (cap == "root") {
            if (os::posix::effective_user() == 0) return std::nullopt;
            return "not running as root";
        }
        if (cap == "sudo") {
            if (os::posix::effective_user() == 0 || quiet_ok({"sudo", "-n", "true"})) return std::nullopt;
            return "no non-interactive sudo";
        }
        if (cap == "userns") {
            if constexpr (!is_linux) return "user namespaces are Linux-only";
            if (quiet_ok({"unshare", "-Ur", "true"})) return std::nullopt;
            return "unprivileged user namespaces are not available "
                   "(kernel.apparmor_restrict_unprivileged_userns or "
                   "kernel.unprivileged_userns_clone)";
        }
        if (cap == "mntns-owner") {
            // The root mount's authority is proved from the mount namespace's owner
            // (NS_GET_USERNS). In a user namespace nested under another process's,
            // the owner is outside this process's view and the kernel answers EPERM;
            // GitHub's Linux runners answer it.
            if constexpr (!is_linux) return "mount namespaces are Linux-only";
            else return sys::linux::mount_namespace_owner_hidden();
        }
        if (cap == "bwrap") {
            if constexpr (!is_linux) return "bwrap is Linux-only";
            for (const auto& candidate : {env_or("XLINGS_TEST_BWRAP"),
                                          std::string("/usr/lib/xlings/bwrap"),
                                          std::string("/usr/bin/bwrap"),
                                          std::string("/usr/local/bin/bwrap")}) {
                if (candidate.empty() || !fs::exists(candidate)) continue;
                if (quiet_ok({candidate, "--ro-bind", "/", "/", "--", "/bin/true"}))
                    return std::nullopt;
            }
            return "no bwrap that can create a sandbox on this host";
        }
        if (cap == "pasta") {
            if constexpr (!is_linux) return "pasta is Linux-only";
            std::error_code ec;
            if (!fs::exists("/dev/net/tun", ec)) return "/dev/net/tun is missing";
            for (auto p : {"/usr/bin/pasta", "/usr/local/bin/pasta"})
                if (fs::exists(p, ec)) return std::nullopt;
            return "pasta (passt) is not installed";
        }
        if (cap == "landlock") {
            if constexpr (!is_linux) return "Landlock is Linux-only";
            else if (sys::linux::landlock_abi() >= 1) return std::nullopt;
            return "the kernel has no Landlock, or it is not in the LSM list";
        }
        if (cap == "docker") {
            if (quiet_ok({"docker", "info"})) return std::nullopt;
            return "no docker daemon this user can drive";
        }
        if (cap == "qemu") {
            if constexpr (!is_linux) return "the boot scenarios run on Linux";
            // A machine's copy, or the index's linked into /usr/local/bin (CI's
            // tools come from xlings: tools/ci/xlings_tools.sh).
            for (auto p : {"/usr/bin/qemu-system-x86_64", "/usr/bin/qemu-system-aarch64",
                           "/usr/local/bin/qemu-system-x86_64", "/usr/local/bin/qemu-system-aarch64"})
                if (fs::exists(p)) return std::nullopt;
            return "qemu-system is not installed (xlings install qemu-system)";
        }
        if (cap == "kvm") {
            if (sys::posix::can_read_write("/dev/kvm")) return std::nullopt;
            return "/dev/kvm is not usable by this user";
        }
        if (cap == "sandbox") {
            // Elsewhere home-redirect is always available.
            if constexpr (is_linux) return probe("bwrap");
            else return std::nullopt;
        }
        return "unknown capability";
    }
}

}  // namespace

std::span<const std::string_view> capability_names() { return kCapabilities; }

std::optional<std::string> probe(std::string_view capability) {
    static std::mutex m;
    static std::map<std::string, std::optional<std::string>, std::less<>> cache;
    {
        std::lock_guard lock(m);
        if (auto it = cache.find(capability); it != cache.end()) return it->second;
    }
    auto result = probe_uncached(capability);
    std::lock_guard lock(m);
    cache.insert_or_assign(std::string(capability), result);
    return result;
}

// ── Processes ────────────────────────────────────────────────────────

std::vector<nlohmann::json> RunResult::json_lines() const {
    std::vector<nlohmann::json> lines;
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() != '{') continue;
        auto j = nlohmann::json::parse(line, nullptr, false);
        if (!j.is_discarded() && j.is_object()) lines.push_back(std::move(j));
    }
    return lines;
}

std::string RunResult::transcript() const {
    std::string s = std::format("exit={} signal={} timed_out={} elapsed={}ms\n",
                                exit_code, signal, timed_out, elapsed.count());
    s += "--- stdout\n" + out;
    if (!out.empty() && out.back() != '\n') s += '\n';
    s += "--- stderr\n" + err;
    return s;
}

RunResult run(const RunOptions& o) {
    const auto reply = sys::run({.argv = o.argv, .env = o.env, .cwd = o.cwd, .timeout = o.timeout,
                                 .stdin_data = o.stdin_data, .pty = o.pty, .pty_background = o.pty_background,
                                 .pty_columns = o.pty_columns, .stopped_code = kStoppedByTerminal});
    RunResult r;
    r.exit_code = reply.exit_code;
    r.signal = reply.signal;
    r.timed_out = reply.timed_out;
    r.out = reply.out;
    r.err = reply.err;
    r.elapsed = reply.elapsed;
    return r;
}

std::optional<HeldFile> HeldFile::open(const fs::path& path, bool share_delete) {
    HeldFile held;
    held.handle_ = sys::hold_open(path, share_delete);
    if (held.handle_ == -1) return std::nullopt;
    return held;
}

HeldFile::HeldFile(HeldFile&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}

HeldFile& HeldFile::operator=(HeldFile&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

HeldFile::~HeldFile() { close(); }

void HeldFile::close() {
    if (handle_ == -1) return;
    sys::hold_close(handle_);
    handle_ = -1;
}

std::string HeldFile::read_all() const {
    if (handle_ == -1) return {};
    return sys::hold_read(handle_);
}

std::vector<std::string> own_arguments() { return os::env::arguments(); }

std::map<std::string, std::string> inherited_env() {
    std::map<std::string, std::string> e;
    for (const auto& [name, value] : os::env::assignments(os::env::variables()))
        if (value) e[name] = *value;
    return e;
}

fs::path xlings_binary() {
    static const fs::path cached = [] {
        // Only a FILE. The xlings shell profile exports XLINGS_BIN as the
        // installed home's bin DIRECTORY, so in a developer's shell the name
        // already means "the xlings you use", which is not the one under test.
        if (auto e = env_or("XLINGS_BIN"); !e.empty()) {
            std::error_code ec;
            if (fs::is_regular_file(e, ec)) {
                auto abs = fs::absolute(e, ec);
                return ec ? fs::path(e) : abs;
            }
        }
        const fs::path exe = is_windows ? "xlings.exe" : "xlings";
        fs::path newest;
        fs::file_time_type newest_time{};
        std::error_code ec;
        if (fs::exists("target", ec)) {
            for (auto it = fs::recursive_directory_iterator("target", ec);
                 !ec && it != std::default_sentinel; it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                if (it->path().filename() != exe) continue;
                if (it->path().parent_path().filename() != "bin") continue;
                auto t = fs::last_write_time(it->path(), ec);
                if (ec) continue;
                if (newest.empty() || t > newest_time) {
                    newest = it->path();
                    newest_time = t;
                }
            }
        }
        if (newest.empty()) return fs::path{};
        return fs::absolute(newest, ec);
    }();
    return cached;
}

// ── Homes ────────────────────────────────────────────────────────────

namespace {

// ── a synthetic ELF64 ────────────────────────────────────────────────
//
// Built rather than checked in: a committed binary fixture cannot be read to
// see what it is asserting, and the interesting cases here (RPATH *and*
// RUNPATH present, a DT_STRTAB whose vaddr must be translated through PT_LOAD)
// are exactly the ones a stock compiler will not produce on demand.

constexpr std::uint64_t kLoadVaddr = 0x400000;

struct Builder {
    std::vector<std::uint8_t> bytes;

    void u8(std::uint8_t v)  { bytes.push_back(v); }
    void u16(std::uint16_t v) { for (int i = 0; i < 2; ++i) bytes.push_back((v >> (8 * i)) & 0xff); }
    void u32(std::uint32_t v) { for (int i = 0; i < 4; ++i) bytes.push_back((v >> (8 * i)) & 0xff); }
    void u64(std::uint64_t v) { for (int i = 0; i < 8; ++i) bytes.push_back((v >> (8 * i)) & 0xff); }
    void pad(std::size_t n)  { bytes.insert(bytes.end(), n, 0); }
    void at_u64(std::size_t off, std::uint64_t v) {
        for (int i = 0; i < 8; ++i) bytes[off + i] = (v >> (8 * i)) & 0xff;
    }
};

// Writes a minimal but structurally valid ELF64 LE executable.
//
// Layout, fixed so the offsets below can be plain arithmetic:
//   [0,64)      ELF header
//   [64, ...)   program headers: PT_LOAD, PT_INTERP?, PT_DYNAMIC?
//   then        interpreter string, .dynstr, .dynamic
std::filesystem::path write_elf_(const std::filesystem::path& path, const ElfOptions& opt) {
    const bool wantInterp  = !opt.interp.empty();
    const bool wantDynamic = opt.rpath || opt.runpath || opt.omitStrtab || !opt.needed.empty();

    std::uint16_t phnum = 1;                       // PT_LOAD always
    if (wantInterp)  ++phnum;
    if (wantDynamic) ++phnum;
    constexpr std::uint16_t kPhentsize = 56;
    const std::size_t phoff = 64;
    const std::size_t bodyStart = phoff + std::size_t{kPhentsize} * phnum;

    // Body: interpreter string, then .dynstr, then .dynamic.
    std::vector<std::uint8_t> body;
    const auto appendString = [&](std::string_view s) {
        const auto off = body.size();
        body.insert(body.end(), s.begin(), s.end());
        body.push_back(0);
        return off;
    };

    std::size_t interpOff = 0;
    std::size_t interpLen = 0;
    if (wantInterp) {
        interpOff = appendString(opt.interp);
        interpLen = opt.interp.size() + 1;
    }

    // .dynstr — index 0 is the empty string, as the ABI requires.
    const std::size_t strtabOff = body.size();
    body.push_back(0);
    std::size_t rpathIdx = 0;
    std::size_t runpathIdx = 0;
    if (opt.rpath)   rpathIdx   = appendString(*opt.rpath)   - strtabOff;
    if (opt.runpath) runpathIdx = appendString(*opt.runpath) - strtabOff;
    std::vector<std::size_t> neededIdx;
    for (const auto& n : opt.needed) neededIdx.push_back(appendString(n) - strtabOff);

    // .dynamic — 16 bytes per entry (tag, value), DT_NULL terminated.
    std::size_t dynOff = 0;
    std::size_t dynSize = 0;
    if (wantDynamic) {
        while (body.size() % 8 != 0) body.push_back(0);
        dynOff = body.size();
        const auto entry = [&](std::uint64_t tag, std::uint64_t val) {
            for (int i = 0; i < 8; ++i) body.push_back((tag >> (8 * i)) & 0xff);
            for (int i = 0; i < 8; ++i) body.push_back((val >> (8 * i)) & 0xff);
        };
        if (!opt.omitStrtab) {
            entry(5, kLoadVaddr + bodyStart + strtabOff);   // DT_STRTAB (a VADDR)
        }
        if (opt.rpath)   entry(15, rpathIdx);               // DT_RPATH
        if (opt.runpath) entry(29, runpathIdx);             // DT_RUNPATH
        for (const auto idx : neededIdx) entry(1, idx);      // DT_NEEDED
        entry(0, 0);                                        // DT_NULL
        dynSize = body.size() - dynOff;
    }

    Builder b;
    // e_ident
    b.u8(0x7f); b.u8('E'); b.u8('L'); b.u8('F');
    b.u8(2);            // ELFCLASS64
    b.u8(1);            // ELFDATA2LSB
    b.u8(1);            // EV_CURRENT
    b.u8(0);            // ELFOSABI_NONE
    b.pad(8);
    b.u16(2);           // e_type = ET_EXEC
    b.u16(opt.machine); // e_machine
    b.u32(1);           // e_version
    b.u64(kLoadVaddr);  // e_entry
    b.u64(phoff);       // e_phoff
    b.u64(0);           // e_shoff — no section headers; the loader never needs them
    b.u32(0);           // e_flags
    b.u16(64);          // e_ehsize
    b.u16(kPhentsize);  // e_phentsize
    b.u16(phnum);       // e_phnum
    b.u16(64);          // e_shentsize
    b.u16(0);           // e_shnum
    b.u16(0);           // e_shstrndx

    const std::size_t total = bodyStart + body.size();

    const auto phdr = [&](std::uint32_t type, std::uint64_t off,
                          std::uint64_t vaddr, std::uint64_t size) {
        b.u32(type);
        b.u32(4);        // p_flags = PF_R
        b.u64(off);
        b.u64(vaddr);
        b.u64(vaddr);    // p_paddr
        b.u64(size);     // p_filesz
        b.u64(size);     // p_memsz
        b.u64(0x1000);   // p_align
    };

    phdr(1, 0, kLoadVaddr, total);                                   // PT_LOAD
    if (wantInterp) {
        phdr(3, bodyStart + interpOff,
             kLoadVaddr + bodyStart + interpOff, interpLen);         // PT_INTERP
    }
    if (wantDynamic) {
        phdr(2, bodyStart + dynOff,
             kLoadVaddr + bodyStart + dynOff, dynSize);              // PT_DYNAMIC
    }

    b.bytes.insert(b.bytes.end(), body.begin(), body.end());

    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(b.bytes.data()),
              static_cast<std::streamsize>(b.bytes.size()));
    out.close();
    return path;
}

}  // namespace

fs::path write_elf(const fs::path& path, const ElfOptions& options) { return write_elf_(path, options); }

std::string current_user() {
    if (auto u = sys::user_name(); !u.empty()) return u;
    return "user";
}

Home Home::isolated(std::string_view name, bool network) {
    static std::atomic<int> counter{0};
    Home h;
    const auto pid = os::process::self().transform([](const os::process::program& p) { return p.id; }).value_or(0);
    h.root_ = fs::temp_directory_path()
              / std::format("xtest-{}-{}-{}", name, pid, counter++);
    std::error_code ec;
    fs::remove_all(h.root_, ec);
    h.dir_ = h.root_ / ".xlings";
    fs::create_directories(h.dir_);
    fs::create_directories(h.root_ / "tmp");
    // The mirror the shell suite uses, for the same reason (AGENTS.md: an
    // unreachable mirror looks like the command under test hanging).
    const auto mirror = env_or("XLINGS_TEST_MIRROR", "GLOBAL");
    write_file(h.dir_ / ".xlings.json", network
        ? nlohmann::json{{"mirror", mirror}}.dump(2) : index_fixture::config(mirror));
    return h;
}

Home::Home(Home&& o) noexcept
    : root_(std::move(o.root_)), dir_(std::move(o.dir_)), keep_(o.keep_) {
    o.root_.clear();
}

Home& Home::operator=(Home&& o) noexcept {
    if (this != &o) {
        root_ = std::move(o.root_);
        dir_ = std::move(o.dir_);
        keep_ = o.keep_;
        o.root_.clear();
    }
    return *this;
}

Home::~Home() {
    if (root_.empty()) return;
    // A fatal expectation, a skip or an exception is unwinding the case, or a non-fatal
    // expectation of the case has failed (mtest 0.11.4).
    const bool failed = std::uncaught_exceptions() > 0 || mcpplibs::mtest::current_case_failed();
    std::error_code ec;
    if (failed) {
        // Keep what explains the failure: the home's config, logs and state.
        // Payloads are left out -- they are large and say nothing new.
        auto test = mcpplibs::mtest::current_case();
        for (auto& c : test) if (c == '/' || c == '\\' || c == ':') c = '_';
        if (test.empty()) test = "unknown";
        auto dest = artifacts_dir() / test;
        fs::create_directories(dest, ec);
        for (auto rel : {".xlings.json", "logs", "state", "config"}) {
            auto src = dir_ / rel;
            if (fs::exists(src, ec))
                fs::copy(src, dest / rel, fs::copy_options::recursive
                                          | fs::copy_options::overwrite_existing, ec);
        }
        std::cerr << "[testkit] home kept for the failed test: " << root_.string()
                  << "\n[testkit] artefacts: " << dest.string() << "\n";
        return;
    }
    if (keep_ || env_or("XTEST_KEEP") == "1") {
        std::cerr << "[testkit] home kept: " << root_.string() << "\n";
        return;
    }
    fs::remove_all(root_, ec);
}

std::map<std::string, std::string> Home::env() const {
    std::map<std::string, std::string> e;
    e["XLINGS_HOME"] = dir_.string();
    if constexpr (is_windows) {
        // Windows cannot start much without these; none of them names a home.
        for (auto name : {"SystemRoot", "SystemDrive", "WINDIR", "COMSPEC", "PATHEXT",
                          "PATH", "NUMBER_OF_PROCESSORS", "PROCESSOR_ARCHITECTURE", "OS",
                          "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "ProgramData",
                          "CommonProgramFiles", "PSModulePath", "ALLUSERSPROFILE", "PUBLIC"}) {
            if (auto v = env_or(name); !v.empty()) e[name] = v;
        }
        e["USERPROFILE"] = root_.string();
        e["USERNAME"] = current_user();
        e["TEMP"] = (root_ / "tmp").string();
        e["TMP"] = (root_ / "tmp").string();
    } else {
        e["HOME"] = root_.string();
        e["USER"] = current_user();
        e["LOGNAME"] = current_user();
        e["PATH"] = "/usr/local/bin:/usr/bin:/bin";
        e["SHELL"] = "/bin/sh";
        e["LANG"] = "C.UTF-8";
        e["TMPDIR"] = (root_ / "tmp").string();
    }
    // The lane's mirror and network choices pass through -- its proxy too, on a machine that
    // reaches the network through one; nothing else does.
    for (auto name : {"XLINGS_RELEASE_MIRROR", "XLINGS_TEST_MIRROR", "http_proxy", "https_proxy", "all_proxy",
                      "no_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "NO_PROXY"}) {
        if (auto v = env_or(name); !v.empty()) e[name] = v;
    }
    return e;
}

RunResult Home::xlings(std::vector<std::string> args,
                       std::map<std::string, std::string> extra_env,
                       std::chrono::milliseconds timeout) const {
    RunOptions o;
    o.argv = std::move(args);
    o.env = std::move(extra_env);
    o.timeout = timeout;
    return xlings(std::move(o));
}

RunResult Home::xlings(RunOptions o) const {
    auto bin = xlings_binary();
    o.argv.insert(o.argv.begin(), bin.string());
    auto base = env();
    for (auto& [k, v] : o.env) base[k] = v;
    o.env = std::move(base);
    if (o.cwd.empty()) o.cwd = root_;
    return run(o);
}

bool Home::seed_sandbox_backend() const {
    // Elsewhere the sandbox is home-redirect and needs no binary.
    if constexpr (!is_linux) return true;
    for (const auto& candidate : {env_or("XLINGS_TEST_BWRAP"),
                                  std::string("/usr/lib/xlings/bwrap"),
                                  std::string("/usr/bin/bwrap"),
                                  std::string("/usr/local/bin/bwrap")}) {
        if (candidate.empty() || !fs::exists(candidate)) continue;
        auto dest = dir_ / "data" / "xpkgs" / "xim-x-bwrap" / "0.0.0-host" / "bin";
        std::error_code ec;
        fs::create_directories(dest, ec);
        fs::copy_file(candidate, dest / "bwrap", fs::copy_options::overwrite_existing, ec);
        if (!ec) return true;
    }
    return false;
}

// ── Failure capture and results ──────────────────────────────────────

fs::path artifacts_dir() {
    if (auto e = env_or("XTEST_ARTIFACTS"); !e.empty()) return e;
    std::error_code ec;
    return fs::absolute("target/xtest-artifacts", ec);
}

std::string read_file(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void write_file(const fs::path& path, std::string_view content) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
}

// ── Captured output ──────────────────────────────────────────────────

namespace {
// What this process writes to its standard output and error, while a case asks (mcpplibs.os).
mcpplibs::os::stdio::capture g_capture[2];

void begin_capture(int which) {
    std::fflush(nullptr);
    auto c = os::stdio::capture::begin(which == 1 ? os::stdio::stream::output : os::stdio::stream::error);
    if (c) g_capture[which - 1] = std::move(*c);
}

std::string end_capture(int which) {
    std::fflush(nullptr);
    return g_capture[which - 1].text();
}
}  // namespace

void capture_stdout() { begin_capture(1); }
std::string captured_stdout() { return end_capture(1); }
void capture_stderr() { begin_capture(2); }
std::string captured_stderr() { return end_capture(2); }

}  // namespace xlings::test

namespace xlings::test {

void set_env(const std::string& name, const std::string& value) { sys::set_env(name, value); }

void unset_env(const std::string& name) { sys::unset_env(name); }

int system_exit_code(int raw) { return sys::system_exit_code(raw); }

}  // namespace xlings::test
