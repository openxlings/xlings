// xlings-door: the one native program on a system (design 2026-12-14 E8/E9; supplement six D100).
// It has three roles:
//   - the host door: answers an xlings image over the channel at its input (`__door`, or started
//     with no argument under the name xlings-door);
//   - okrun: called as `okrun` where no package supplies one (or with okrun's command line from a
//     loader) it runs ok images through the libokrun it links;
//   - the entry and shim dispatcher: called as `xlings` or as a tool shim it reads the scope's
//     shim record (xlings.entry.record) and starts the program, or hands the call to the full
//     xlings image; a single-file build carries the image in its own section and bootstraps an
//     empty home from it.
import std;
import mcpplibs.os;
import openkal.run;
import xlings.entry.record;
import xlings.entry.exec;
import xlings.entry.loose_json;
import xlings.entry.resolve;
import xlings.door.compat.v2026_12;
import luban.hostdoor;
import luban.hostdoor.host;
import luban.platform;
import luban.subos.door;
import luban.subos.door.worker;
import luban.subos.home_view;
import luban.subos.ports;
import luban.subos.session;
import luban.subos.tools;
import nlohmann.json;

extern "C" int okrun_main(int argc, char** argv);

extern "C" const unsigned char xlings_carried_begin[];
extern "C" const unsigned char xlings_carried_end[];
extern "C" const char xlings_door_okrun[];   // `XLINGS_DOOR_OKRUN=<version>`, of the openkal-run mcpp resolved (build.mcpp)

namespace {

namespace fs = std::filesystem;
namespace rec = xlings::entry::record;

std::string arch_name();
void apply_env(const rec::Record& r);
int exec_client(const fs::path& home, const std::string& file, int argc, char** argv);
int exec_target(const std::string& file, int argc, char** argv);

// The single-file container (design 2026-12-14 E9, N3): a 64 KiB header followed by the ok image,
// the initial home files and the contentless entry. The ok image begins on a 64 KiB boundary so it
// can be mapped in place. Built by tools/ci/build_carried.py.
struct Carried {
    const unsigned char* image { nullptr };
    unsigned long long image_size { 0 };
    const unsigned char* snapshot { nullptr };
    unsigned long long snapshot_size { 0 };
    const unsigned char* entry { nullptr };
    unsigned long long entry_size { 0 };
    std::string version;
};

std::uint32_t read_u32(const unsigned char* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16)
        | (std::uint32_t(p[3]) << 24);
}
std::uint64_t read_u64(const unsigned char* p) {
    std::uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

std::optional<Carried> carried_data() {
    const auto begin = reinterpret_cast<std::uintptr_t>(xlings_carried_begin);
    const auto end = reinterpret_cast<std::uintptr_t>(xlings_carried_end);
    if (begin == 0 || end <= begin + 65536) return std::nullopt;
    const auto* base = reinterpret_cast<const unsigned char*>(begin);
    if (std::memcmp(base, "XLINGS_CARRIED1\0", 16) != 0) return std::nullopt;
    if (read_u32(base + 16) != 1) return std::nullopt;
    Carried c;
    const auto image_offset = read_u64(base + 24), image_size = read_u64(base + 32);
    const auto snap_offset = read_u64(base + 40), snap_size = read_u64(base + 48);
    const auto entry_offset = read_u64(base + 56), entry_size = read_u64(base + 64);
    const auto total = end - begin;
    if (image_offset > total || image_size > total - image_offset) return std::nullopt;
    if (snap_offset > total || snap_size > total - snap_offset) return std::nullopt;
    if (entry_offset > total || entry_size > total - entry_offset) return std::nullopt;
    c.image = base + image_offset;
    c.image_size = image_size;
    c.snapshot = base + snap_offset;
    c.snapshot_size = snap_size;
    c.entry = base + entry_offset;
    c.entry_size = entry_size;
    const char* ver = reinterpret_cast<const char*>(base + 80);
    std::size_t n = 0;
    while (n < 64 && ver[n]) ++n;
    c.version.assign(ver, n);
    return c;
}

bool safe_rel(const std::string& path) {
    if (path.empty() || path[0] == '/' || path.find('\\') != std::string::npos) return false;
    auto p = fs::path(path).lexically_normal();
    if (p.is_absolute()) return false;
    for (const auto& part : p)
        if (part == "..") return false;
    return true;
}

// Writes the carried initial home files (`.xlings.json`, themes, the index snapshot) that the home
// lacks; never replaces what is there.
void extract_snapshot(const Carried& c, const fs::path& home) {
    if (c.snapshot_size < 13 || std::memcmp(c.snapshot, "XLINGS_SNAP1\n", 13) != 0) return;
    std::size_t at = 13;
    const auto total = static_cast<std::size_t>(c.snapshot_size);
    std::error_code ec;
    while (at + 4 <= total) {
        const auto path_len = read_u32(c.snapshot + at);
        at += 4;
        if (path_len == 0) break;
        if (path_len > 65536 || at + 8 > total) break;
        const auto data_len = read_u64(c.snapshot + at);
        at += 8;
        if (data_len > total - at || at + path_len > total) break;
        const std::string rel(reinterpret_cast<const char*>(c.snapshot + at), path_len);
        at += path_len;
        const auto* data = reinterpret_cast<const char*>(c.snapshot + at);
        at += static_cast<std::size_t>(data_len);
        if (!safe_rel(rel)) continue;
        const auto target = home / rel;
        if (fs::exists(target, ec)) continue;
        fs::create_directories(target.parent_path(), ec);
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (!out) continue;
        out.write(data, static_cast<std::streamsize>(data_len));
    }
}

bool write_bytes(const fs::path& path, const unsigned char* data, std::size_t size, bool executable) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const auto staged = fs::path(path.string() + ".tmp");
    {
        std::ofstream out(staged, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!out) return false;
    }
    if (executable) (void)mcpplibs::os::fs::set_executable(staged, true);
    if (!mcpplibs::os::fs::rename(staged, path, true)) {
        fs::remove(staged, ec);
        return false;
    }
    return true;
}

// The image and the entry this file carries, as files of `directory`, from which xlings installs itself into a home
// (xself::bootstrap_carried_home, xself::ensure_home_entry).
bool write_carried(const Carried& c, const fs::path& directory) {
    return write_bytes(directory / "xlings.oke", c.image, static_cast<std::size_t>(c.image_size), false)
        && write_bytes(directory / "entry", c.entry, static_cast<std::size_t>(c.entry_size), true);
}

fs::path carried_store_image(const fs::path& home, const Carried& c) {
    const auto arch = arch_name();
    return home / "data" / "xpkgs" / "xim-x-xlings" / c.version / "lib" / arch / "xlings.oke";
}

// A variable of this process's environment, asked as the running system
// compares names: without regard to case on Windows, where the C library is
// case-sensitive without an ok image's fallback.
std::optional<std::string> env_find(const char* key) {
    if (const char* v = std::getenv(key)) return std::string(v);
    if (!luban::platform::on_windows()) return std::nullopt;
    const std::string_view wanted(key);
    for (const auto& [name, value] : luban::platform::environment()) {
        if (name.size() != wanted.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            const auto upper = [](char c) {
                return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            };
            if (upper(name[i]) != upper(wanted[i])) { same = false; break; }
        }
        if (same) return value;
    }
    return std::nullopt;
}

std::string env_or(const char* key) {
    return env_find(key).value_or(std::string{});
}

int serve_door() {
    auto channel = mcpplibs::os::channel::endpoint::from_input();
    if (!channel) {
        std::println(std::cerr, "xlings-door: no channel at its input: {}", channel.error().message());
        return 2;
    }
    auto provider = luban::hostdoor::host::provider();
    luban::subos::door::add_environment_verbs(provider, luban::subos::Ports{});
    luban::subos::door::worker::add_door_verbs(provider);
    luban::platform::offer_machine_etc_verbs(provider);
    provider.serve(*channel);
    return 0;
}

// The home that holds this entry's file: its marker above `<home>/bin/xlings`; empty where none does.
fs::path home_around(const fs::path& exe) {
    std::error_code ec;
    for (auto dir = exe.parent_path(); !dir.empty() && dir != dir.root_path(); dir = dir.parent_path()) {
        if (fs::exists(dir / ".xlings-home", ec)) return dir;
        if (dir.parent_path() == dir) break;
    }
    return {};
}

fs::path home_dir_of() {
    std::error_code ec;
    auto raw = [&]() -> fs::path {
        if (auto h = env_or("XLINGS_HOME"); !h.empty()) return fs::path(h);
        auto exe = luban::platform::get_executable_path();
        if (auto around = home_around(exe); !around.empty()) return around;
        // A release package's own root (`bin/xlings` beside `.xlings.json`) is a self-contained
        // home, as xlings' Config resolves it, also for a door it carries under libexec; a
        // standalone single file uses the default home.
        const auto candidate = xlings::entry::resolve::package_of(exe);
        const auto cfg = candidate / ".xlings.json";
        const auto bin = candidate / "bin" / ("xlings" + std::string(luban::platform::exe_suffix()));
        if (fs::exists(cfg, ec) && fs::exists(bin, ec)) {
            std::ifstream in(cfg, std::ios::binary);
            const auto j = nlohmann::json::parse(in, nullptr, false);
            if (j.is_object() && j.contains("version") && j.contains("activeSubos")) return candidate;
        }
        return fs::path(luban::platform::get_home_dir()) / ".xlings";
    }();
    // The home's locator (`<raw>/home.json`), as Config follows it: one hop to the selected home.
    const auto locator = raw / "home.json";
    if (fs::exists(locator, ec)) {
        std::ifstream in(locator, std::ios::binary);
        const auto j = nlohmann::json::parse(in, nullptr, false);
        if (j.is_object() && j.contains("home") && j["home"].is_string()) {
            const fs::path target(j["home"].get<std::string>());
            if (target.is_absolute() && fs::is_directory(target, ec))
                return target.lexically_normal();
        }
    }
    return raw;
}

std::string active_subos_of(const fs::path& home) {
    if (auto s = env_or("XLINGS_ACTIVE_SUBOS"); !s.empty()) return s;
    std::ifstream in(home / ".xlings.json", std::ios::binary);
    const auto config = xlings::entry::loose_json::read(std::string(std::istreambuf_iterator<char>(in), {})).doc;
    const auto active = config.find("activeSubos");
    return active != config.end() && active->is_string() ? active->get<std::string>() : "default";
}

// Whether the packages of `home` are another system's (`"system"` of its configuration, xlings.core.system): the
// xlings installed in it does not run here.
bool of_another_system(const fs::path& home) {
    std::ifstream in(home / ".xlings.json", std::ios::binary);
    const auto config = xlings::entry::loose_json::read(std::string(std::istreambuf_iterator<char>(in), {})).doc;
    const auto stated = config.find("system");
    if (stated == config.end() || !stated->is_string()) return false;
    const auto system = stated->get<std::string>();
    const auto dash = system.find('-');
    if (dash == std::string::npos) return false;
    const auto arch = system.substr(dash + 1);
    return system.substr(0, dash) != luban::platform::os_name() || (arch == "arm64" ? "aarch64" : arch) != arch_name();
}

// The scope a program is called in: the SubOS whose `bin` holds the name it was called by, else the active one.
fs::path scope_of(const fs::path& home, int argc, char** argv) {
    const auto called = argc > 0 && argv[0] ? fs::path(argv[0]) : fs::path{};
    if (called.has_parent_path() && called.parent_path().filename() == "bin") {
        const auto candidate = called.parent_path().parent_path();
        if (candidate.parent_path().filename() == "subos" && candidate.parent_path().parent_path() == home)
            return candidate;
    }
    return home / "subos" / active_subos_of(home);
}

// Whether a package of the home supplies `name` in the scope it is called in, or in the home's own. A copy of this
// entry outside a home is no program of one, whatever home the user has.
bool supplied(const std::string& name, int argc, char** argv) {
    if (home_around(luban::platform::get_executable_path()).empty()) return false;
    const auto home = home_dir_of();
    std::error_code ec;
    return fs::exists(rec::record_file(scope_of(home, argc, argv), name), ec)
        || fs::exists(rec::record_file(home / "subos" / "default", name), ec);
}

// `--prepare`, `--unprepare`: what an administrator does once where the system lets no ordinary program show another
// the names it chose (`okrun --prepare`). A copy of a program becomes the system's helper, and that program begins with
// openkal's own start: the package's okrun does, this entry, which begins with a C library's, does not. An image asks its
// loader, and the loader is this entry (`luban setup`).
int prepare_system(char* word, int argc, char** argv) {
    if (!luban::platform::on_linux()) return okrun_main(argc, argv);
    const auto around = home_around(luban::platform::get_executable_path());
    const auto okrun = luban::subos::tools::payload_file({around.empty() ? home_dir_of() : around}, "okrun", fs::path("bin") / "okrun");
    if (!okrun) {
        std::println(std::cerr, "xlings: what is installed is the program of the package okrun, which this home has not: xlings install okrun");
        return 2;
    }
    auto program = okrun->string();
    std::array<char*, 3> words{program.data(), word, nullptr};
    return luban::platform::handoff_exec(program, 2, words.data()).value_or(127);
}

bool inside_project() {
    if (!env_or("XLINGS_PROJECT_DIR").empty() || !env_or("XLINGS_PROJECT_SUBOS").empty()) return true;
    std::error_code ec;
    auto cwd = fs::current_path(ec);
    if (ec) return false;
    for (auto dir = cwd; !dir.empty(); dir = dir.parent_path()) {
        if (fs::exists(dir / "xlings.toml", ec) || fs::exists(dir / "xlings.lock", ec)) return true;
        if (dir.parent_path() == dir) break;
    }
    return false;
}

std::string arch_name() {
    std::string a(mcpplibs::os::name(mcpplibs::os::ARCH));
    return a == "arm64" ? "aarch64" : a;
}

// The release this door was built for (design 2026-12-17 D150): xlings reads it from the file, without
// running it, and replaces the home's entry only with a door of a later release. Bumped with
// mcpp.toml, libxlings/mcpp.toml and libxlings/src/core/config.cppm (test_version_consistency).
const char* volatile kDoorBuild = "XLINGS_DOOR_BUILD=2027.1.2.4";

// This entry is an xlings program (xlings.entry.resolve): a release's `bin/xlings` is told apart and
// taken as a domain's dispatcher by it.
const char* volatile kEntryMarker = xlings::entry::resolve::kMulticallMarker.data();

std::string door_release() {
    const std::string_view marker(kDoorBuild);
    return std::string(marker.substr(marker.find('=') + 1));
}

// What runs as xlings when no shim record answers (design 2026-12-17 D144): the scope's or the
// home's registration; a home with none, the newest image in the store, then the ones beside the
// entry (a release root, a system package's /usr/lib/xlings), then the image of this door's own
// release in the default home's store: a door copied out of its home into a tool's private one
// (mcpp copies the xlings it finds on PATH into its registry) still runs its release there
// (design 2026-12-18 D177).
namespace resolve = xlings::entry::resolve;

resolve::Target find_xlings_target(const fs::path& home, const fs::path& scope) {
    const auto arch = arch_name();
    if (auto target = resolve::registered(home, scope, arch); target.kind != resolve::Target::Kind::None)
        return target;
    // The package's image beside its launcher; a door the launcher handed its call to (Windows on
    // ARM64) reads the same package from libexec/xlings/<system>/.
    const auto package = resolve::package_of(luban::platform::get_executable_path());
    const auto own = fs::path(luban::platform::get_home_dir()) / ".xlings" / "data" / "xpkgs" / "xim-x-xlings"
                     / door_release();
    return resolve::unregistered(home, arch, {
        package / "lib" / arch / "xlings.oke",
        package / "lib" / "xlings" / arch / "xlings.oke",
        home / "lib" / arch / "xlings.oke",
        home / "lib" / "xlings" / arch / "xlings.oke",
        home / "lib" / "xlings" / "current" / arch / "xlings.oke",
        // The store of the home this entry is in (`self install`), whatever home the call is for and
        // whatever HOME says: a recipe's worker has a private HOME, and the home it builds for may
        // hold no xlings of its own.
        package / "data" / "xpkgs" / "xim-x-xlings" / door_release() / "lib" / arch / "xlings.oke",
        package / "data" / "xpkgs" / "xim-x-xlings" / door_release() / "xlings.okb",
        own / "lib" / arch / "xlings.oke",
        own / "xlings.okb",
    });
}

// WHAT DOES NOT ANSWER A REQUEST RUNS IN THE ENTRY'S OWN PROCESS, as it did before there was one: a native xlings
// becomes the program there and keeps all it was given, and an image of before 2026.12.27.1 starts a shim's program
// itself, bound to it, and passes the caller's signals on. The child that finds this out says so by a request without
// a program; false in a process that no entry waits for.
bool left_to_the_entry() { return xlings::entry::exec::request_handoff({}); }

// Whether an image is of a release before `version': `<store>/xim-x-xlings/<version>/...'. One that lies elsewhere is
// this entry's own release's.
bool of_before(const fs::path& image, std::string_view version) {
    constexpr std::string_view package = "/xim-x-xlings/";
    const auto file = image.generic_string();
    const auto at = file.find(package);
    if (at == file.npos) return false;
    const auto of = std::string_view(file).substr(at + package.size());
    return resolve::compare_versions(of.substr(0, of.find('/')), version) < 0;
}

bool starts_programs_itself(const fs::path& image, const char* argv0) {
    if (rec::takes_entry_words(argv0 ? argv0 : "xlings")) return false;   // `subos use`, which images answer from the first
    return of_before(image, "2026.12.27.1");
}

// The words that name `image' the place of its request; none where no entry waits for one.
std::vector<std::string> handoff_words(const fs::path& home, const fs::path& image, std::string_view named) {
    if (named.empty()) return {};
    return {"__exec-handoff", xlings::entry::exec::name_for(home, named, of_before(image, "2026.12.28.2")).string()};
}

int run_xlings_image(const fs::path& home, int argc, char** argv, std::string_view exec_handoff = {}) {
    std::vector<std::string> named;
    const auto add_handoff = [&](std::vector<const char*>& args, const fs::path& image) {
        named = handoff_words(home, image, exec_handoff);
        for (const auto& word : named) args.push_back(word.c_str());
    };
    char why[512] = {};
    okrun_options options{};
    const auto self = luban::platform::get_executable_path().string();
    options.loader = self.c_str();
    const auto args = const_cast<const char* const*>(argv);
    if (const auto carried = carried_data(); carried) {
        const auto store_image = carried_store_image(home, *carried);
        std::error_code ec;
        // A home that already carries its configuration (or a SubOS) is somebody's existing home:
        // run the image without writing into it first. `self init` on an empty directory lays out
        // the home itself, and `self uninstall` needs none laid out: one it refuses to remove
        // (`XLINGS_HOME=/`, a person's own directory) was given these files before the refusal.
        // Only another command's first run on a cold home installs the carried files and the layout.
        const bool existing_home = fs::exists(home / ".xlings.json", ec) || fs::exists(home / "subos", ec);
        const std::string_view action = argc >= 3 && argv[1] && argv[2] && std::string_view(argv[1]) == "self" ? argv[2] : "";
        const bool lays_home = action != "init" && action != "uninstall";
        if (!fs::exists(store_image, ec) && !existing_home && lays_home) {
            // First run (or this version's first run): hand the carried files to the image, which
            // installs them into the store and lays the home out before the command runs (N3).
            fs::create_directories(home, ec);
            extract_snapshot(*carried, home);
            const auto staging = home / ".xlings-bootstrap";
            fs::remove_all(staging, ec);
            fs::create_directories(staging, ec);
            (void)write_carried(*carried, staging);
            options.carried = 1;
            const auto stagingText = staging.string();
            std::vector<const char*> boot;
            boot.push_back(argv[0]);
            boot.push_back("__carried-bootstrap");
            const auto homeText = home.string();
            boot.push_back(stagingText.c_str());
            boot.push_back(carried->version.c_str());
            boot.push_back(homeText.c_str());
            boot.push_back("__door-program");
            boot.push_back(self.c_str());
            add_handoff(boot, {});
            for (int i = 1; i < argc; ++i) boot.push_back(argv[i]);
            if (int rc = okrun_run_bytes(carried->image, carried->image_size, "xlings",
                                         static_cast<int>(boot.size()), boot.data(), &options, why, sizeof why)) {
                std::println(std::cerr, "xlings: {}", why);
                return rc;
            }
            return 0;
        }
        if (!fs::exists(store_image, ec)) {
            // The home is not bootstrapped from this file: run the carried image for this command
            // alone, without extracting or writing anything into the home.
            options.carried = 1;
            const auto homeText = home.string();
            std::vector<const char*> start;
            start.push_back(argv[0] ? argv[0] : "xlings");
            start.push_back("__entry-home");
            start.push_back(homeText.c_str());
            start.push_back("__door-program");
            start.push_back(self.c_str());
            add_handoff(start, {});
            for (int i = 1; i < argc; ++i) start.push_back(argv[i]);
            if (int rc = okrun_run_bytes(carried->image, carried->image_size, "xlings",
                                         static_cast<int>(start.size()), start.data(), &options, why, sizeof why)) {
                std::println(std::cerr, "xlings: {}", why);
                return rc;
            }
            return 0;
        }
        // The version is in the store already: run the store's image (the single file is no longer
        // read after its first run).
    }
    // The xlings selection decides which image runs (design 2026-12-17 D143, D144): the shim record
    // of the scope, then the home's (the default SubOS's), name this version's image or a native
    // rollback target; without a usable record the registrations are read.
    // A home of another system is worked on by the xlings of the home this entry is in, else of its package.
    const auto selecting = [&] {
        if (!of_another_system(home)) return home;
        const auto entry = luban::platform::get_executable_path();
        const auto own = home_around(entry);
        return own.empty() ? resolve::package_of(entry) : own;
    }();
    const auto scope = scope_of(selecting, argc, argv);
    std::vector<fs::path> recordScopes{scope};
    if (const auto homeScope = selecting / "subos" / "default"; homeScope != scope) recordScopes.push_back(homeScope);
    for (const auto& recordScope : recordScopes) {
        // A scope with a selection of its own (a root system's xlings) never runs the home's.
        if (recordScope != scope && !resolve::selection_of(scope, "xlings").empty()) break;
        std::error_code sec;
        auto loaded = rec::read(rec::record_file(recordScope, "xlings"));
        if (loaded && !loaded->fallback && loaded->name == "xlings" && rec::fresh(*loaded)
            && !loaded->file.empty() && fs::exists(loaded->file, sec)) {
            apply_env(*loaded);
            if (loaded->format == "native") {
                const auto self = luban::platform::get_executable_path();
                std::error_code cec;
                // A release's entry registered as a program (its recipe did, until 2026-12-28): what runs is its image,
                // which the registrations name below.
                if (resolve::image_of_entry(loaded->file, arch_name()).empty()
                    && fs::weakly_canonical(loaded->file, cec) != fs::weakly_canonical(self, cec))
                    return left_to_the_entry() ? 0 : exec_client(home, loaded->file, argc, argv);
            } else if (loaded->format == "ok") {
                if (starts_programs_itself(loaded->file, argv[0]) && left_to_the_entry()) return 0;
                if (loaded->run.size() == 1 && loaded->run[0] == "@loader") {
                    char why[512] = {};
                    okrun_options options{};
                    const auto self = luban::platform::get_executable_path().string();
                    options.loader = self.c_str();
                    const auto homeText = home.string();
                    std::vector<const char*> storage;
                    storage.push_back(argv[0] ? argv[0] : "xlings");
                    storage.push_back("__entry-home");
                    storage.push_back(homeText.c_str());
                    storage.push_back("__door-program");
                    storage.push_back(self.c_str());
                    add_handoff(storage, loaded->file);
                    for (int i = 1; i < argc; ++i) storage.push_back(argv[i]);
                    if (int rc = okrun_run_file(loaded->file.c_str(), static_cast<int>(storage.size()),
                                                storage.data(), &options, why, sizeof why)) {
                        std::println(std::cerr, "xlings: {}", why);
                        return rc;
                    }
                    return 0;
                }
                std::vector<std::string> words;
                for (auto w : loaded->run) {
                    for (auto at = w.find("${file}"); at != std::string::npos; at = w.find("${file}", at + loaded->file.size()))
                        w.replace(at, 7, loaded->file);
                    words.push_back(std::move(w));
                }
                if (!words.empty()) return exec_target(words.front(), argc, argv);
            }
        }
    }
    const auto target = find_xlings_target(selecting, scope);
    if (target.kind == resolve::Target::Kind::Native) {
        std::error_code cec;
        if (fs::weakly_canonical(target.file, cec) != fs::weakly_canonical(luban::platform::get_executable_path(), cec))
            return left_to_the_entry() ? 0 : exec_client(home, target.file.string(), argc, argv);
    }
    if (target.kind == resolve::Target::Kind::Broken || target.kind == resolve::Target::Kind::Native) {
        std::println(std::cerr, "xlings: {}", target.kind == resolve::Target::Kind::Broken
                                                  ? target.what : "the selected xlings is this entry itself");
        std::println(std::cerr, "  repair: {} self doctor --fix   or reinstall over this home (keeps everything in it)",
                     luban::platform::get_executable_path().string());
        return 127;
    }
    if (target.kind == resolve::Target::Kind::None) {
        std::println(std::cerr, "xlings: no xlings image found (home {}); run this from a release archive or install xlings",
                     home.string());
        return 127;
    }
    const auto image = target.file;
    if (starts_programs_itself(image, argv[0]) && left_to_the_entry()) return 0;
    const auto homeText = home.string();
    std::vector<const char*> start;
    start.push_back(argv[0] ? argv[0] : "xlings");
    start.push_back("__entry-home");
    start.push_back(homeText.c_str());
    start.push_back("__door-program");
    start.push_back(self.c_str());
    add_handoff(start, image);
    for (int i = 1; i < argc; ++i) start.push_back(argv[i]);
    if (int rc = okrun_run_file(image.string().c_str(), static_cast<int>(start.size()), start.data(), &options, why, sizeof why)) {
        std::println(std::cerr, "xlings: {}", why);
        return rc;
    }
    return 0;
}

void apply_env(const rec::Record& r) {
    std::error_code ec;
    std::string path = env_or("PATH");
    std::string prefix;
    for (const auto& p : r.path_prefix) {
        if (p.empty()) continue;
        if (!prefix.empty()) prefix += luban::platform::path_separator();
        prefix += p;
    }
    if (!prefix.empty())
        path = path.empty() ? prefix : prefix + luban::platform::path_separator() + path;
    // The scope's variables: the program's own prepends first, then the scope table's packages and
    // people in the one order view::envs::apply uses.
    for (const auto& e : r.envs) {
        if (e.source != "program" || e.op != "prepend") continue;
        std::string existing = env_or(e.name.c_str());
        if (existing.empty()) existing = std::string(luban::platform::list_default(e.name));
        if (existing.find(e.value) != std::string::npos && (existing == e.value || existing.starts_with(e.value + luban::platform::path_separator())
            || existing.find(luban::platform::path_separator() + e.value) != std::string::npos))
            continue;
        luban::platform::set_env_variable(e.name, existing.empty() ? e.value : e.value + luban::platform::path_separator() + existing);
    }
    for (const auto* source : {"package", "user"})
        for (const auto& e : r.envs) {
            if (e.source != source) continue;
            const auto now = env_find(e.name.c_str());
            if (e.op == "prepend") {
                luban::platform::set_env_variable(e.name,
                    luban::platform::prepend_to_list(e.name, e.value, now ? *now : std::string{},
                                                     luban::platform::path_separator()));
            } else if (e.source == std::string_view("user") || !now) {
                luban::platform::set_env_variable(e.name, e.value);
            }
        }
    for (const auto& e : r.envs)
        if (e.source == "program" && e.op == "set") luban::platform::set_env_variable(e.name, e.value);
    if (!path.empty()) luban::platform::set_env_variable("PATH", path);
    int depth = std::atoi(env_or("XLINGS_SHIM_DEPTH").c_str());
    luban::platform::set_env_variable("XLINGS_SHIM_DEPTH", std::to_string(depth + 1));
}

// Before this process replaces itself (xlings.entry.exec).
void leave_given_directories() {
    for (const auto name : xlings::entry::exec::kGivenDirectories)
        luban::platform::unset_env_variable(std::string(name));
}

int exec_target(const std::string& file, int argc, char** argv, const std::string& argv0) {
    leave_given_directories();
    std::vector<std::string> storage;
    storage.push_back(argv0);
    for (int i = 1; i < argc; ++i) storage.emplace_back(argv[i]);
    std::vector<char*> args;
    for (auto& s : storage) args.push_back(s.data());
    args.push_back(nullptr);
    if (auto rc = luban::platform::handoff_exec(file, static_cast<int>(storage.size()), args.data()))
        return *rc;
    return 127;
}

int exec_target(const std::string& file, int argc, char** argv) { return exec_target(file, argc, argv, file); }

// A native xlings in this process's place. It is one program for every name, as this entry is: a shim's stays the one
// it was called by, or every program of a project would answer as xlings. Its home is stated: started from the store, a
// release that was packed as a home took its own payload for it, and what it installed went there.
int exec_client(const fs::path& home, const std::string& file, int argc, char** argv) {
    luban::platform::set_env_variable("XLINGS_HOME", home.string());
    const std::string called = argv[0] ? argv[0] : "xlings";
    return exec_target(file, argc, argv, rec::takes_entry_words(called) ? file : called);
}

// Runs an ok image as a fresh process of this entry in its okrun role: the start's environment is
// the one `apply_env` made, which openkal fixes when a program starts (N1, E7).
int exec_loader(const std::string& self, const fs::path& home, const std::string& argv0,
                const std::string& image, int argc, char** argv) {
    leave_given_directories();
    std::vector<std::string> storage;
    storage.push_back(self);
    storage.push_back("__entry-loader");
    storage.push_back(home.string());
    storage.push_back(argv0);
    storage.push_back(image);
    for (int i = 1; i < argc; ++i) storage.emplace_back(argv[i]);
    if constexpr (mcpplibs::os::is_windows) {
        // Windows starts and waits: handoff_exec passes this process's own command line.
        return luban::platform::run_argv(storage);
    } else {
        std::vector<char*> args;
        for (auto& s : storage) args.push_back(s.data());
        args.push_back(nullptr);
        if (auto rc = luban::platform::handoff_exec(self, static_cast<int>(storage.size()), args.data()))
            return *rc;
        return 127;
    }
}

// The marker a new-architecture entry carries (design 2026-12-16 §5.4, ENTRY-FLOOR/C209): xlings
// scans an entry binary for it before probing a candidate through the hidden loader, and keeps the
// contentless door in place across native/ok switches.
const char* volatile kLoaderProtocolMarker = "XLINGS_DOOR_LOADER_V1";
// The second marker: the hidden loader starts a program's image other than xlings' with its own
// name and arguments. xlings writes an `@loader` record for such a program only where the entry
// carries it; an entry with V1 alone gave those images xlings' start words.
const char* volatile kProgramLoaderMarker = "XLINGS_DOOR_LOADER_V2";
// The third: the okrun whose loader this is, by which xlings decides the programs the entry runs itself.
const char* volatile kOkrunMarker = xlings_door_okrun;

// The file a program's image is told its loader is: it starts itself again, and other images, by `<file> --argv0=<name> --
// <image>`. Under a program's name those words are the program's, and on Windows a shim is a file of its own (a hard
// link), so the home's entry is named there: `mcpp pack`, which starts mcpp again, ended with "unknown option: --argv0".
std::string loader_file() {
    const auto self = luban::platform::get_executable_path();
    const auto name = rec::started_as(self.string());
    if (name == "xlings" || name == "xlings-door" || name == "okrun") return self.string();
    const auto around = home_around(self);
    const auto entry = (around.empty() ? home_dir_of() : around) / "bin" / ("xlings" + std::string(luban::platform::exe_suffix()));
    std::error_code ec;
    return fs::exists(entry, ec) ? entry.string() : self.string();
}

// The okrun role for an ok record: xlings' image is given the home and the door before its
// arguments, any other program's image its own name and arguments; the environment is this
// process's (apply_env ran before the start).
int run_entry_loader(const char* home, const char* argv0, const char* image, int nargs, char** args) {
    (void)kLoaderProtocolMarker;
    (void)kOkrunMarker;
    (void)kProgramLoaderMarker;
    (void)kDoorBuild;
    (void)kEntryMarker;
    const auto self = luban::platform::get_executable_path().string();
    std::vector<const char*> storage;
    storage.push_back(argv0);
    if (rec::takes_entry_words(argv0)) {
        storage.push_back("__entry-home");
        storage.push_back(home);
        storage.push_back("__door-program");
        storage.push_back(self.c_str());
    }
    for (int i = 0; i < nargs; ++i) storage.push_back(args[i]);
    okrun_options options{};
    // xlings' image reads from its loader's place which SubOS' shim started it.
    const auto loader = rec::takes_entry_words(argv0) ? self : loader_file();
    options.loader = loader.c_str();
    if (!env_or("XLINGS_ENTRY_DEBUG").empty()) std::println(std::cerr, "[entry] loader={}\n[entry] name={}", loader, argv0);
    char why[512] = {};
    if (int rc = okrun_run_file(image, static_cast<int>(storage.size()), storage.data(), &options, why, sizeof why)) {
        std::println(std::cerr, "xlings: {}", why);
        return rc;
    }
    return 0;
}

int run_supervised_xlings(const fs::path& home, int argc, char** argv);

int dispatch_program(const std::string& name, int argc, char** argv) {
    const auto home = home_dir_of();
    const bool debug = !env_or("XLINGS_ENTRY_DEBUG").empty();
    if (debug) std::println(std::cerr, "[entry] {} home={} project={}", name, home.string(), inside_project());
    // A project's dispatch (declarations, variants, closed scopes, ambient rules) is the full
    // xlings image's: the entry hands it over untouched.
    if (!inside_project()) {
        const auto scope = scope_of(home, argc, argv);
        auto loaded = rec::read(rec::record_file(scope, name));
        if (debug) {
            if (!loaded) std::println(std::cerr, "[entry] record: {}", loaded.error());
            else {
                std::error_code ec;
                std::println(std::cerr, "[entry] record fallback={} name={} fresh={} file={} exists={}",
                    loaded->fallback, loaded->name, rec::fresh(*loaded), loaded->file, fs::exists(loaded->file, ec));
            }
        }
        if (loaded && !loaded->fallback
            && loaded->name == name && rec::fresh(*loaded)) {
            std::error_code ec;
            if (!loaded->file.empty() && fs::exists(loaded->file, ec)) {
                apply_env(*loaded);
                if (loaded->run.size() == 1 && loaded->run[0] == "@loader") {
                    const auto self = luban::platform::get_executable_path().string();
                    // An image is told its name, as the runner's command tells it (`${argv0}`, xpkg §3.7). The word this
                    // process was started by is on Windows a path with `\` and `.exe`, in which a program of many names
                    // does not find its own ("busybox.exe: applet not found"). xlings' image finds the home by that word.
                    const auto told = argv[0] && rec::takes_entry_words(name) ? std::string(argv[0]) : name;
                    return exec_loader(self, home, told, loaded->file, argc, argv);
                }
                if (loaded->run.empty()) return exec_target(loaded->file, argc, argv);
                std::vector<std::string> words;
                for (auto w : loaded->run) {
                    for (auto at = w.find("${file}"); at != std::string::npos; at = w.find("${file}", at + loaded->file.size()))
                        w.replace(at, 7, loaded->file);
                    for (auto at = w.find("${argv0}"); at != std::string::npos; at = w.find("${argv0}", at + name.size()))
                        w.replace(at, 8, name);
                    words.push_back(std::move(w));
                }
                return exec_target(words.front(), argc, argv);
            }
        }
    }
    // The image finds the program, and this process becomes it, as it does by a record: an image starts a program
    // with its three streams, and every other descriptor of the caller was lost in a project, and at the first start
    // after a change of the home (`diff <(a) <(b)`, make's jobserver).
    return run_supervised_xlings(home, argc, argv);
}

// Runs a package's image named by its launcher (an okrun command line) for a supervised command:
// the same start the launcher would give, with the handoff request named beside the door.
int run_explicit_image(const fs::path& home, std::string_view image, std::string_view argv0, int nargs, char** args,
                       std::string_view exec_handoff) {
    char why[512] = {};
    okrun_options options{};
    const auto self = luban::platform::get_executable_path().string();
    options.loader = self.c_str();
    const auto named = handoff_words(home, fs::path(image), exec_handoff);
    std::vector<const char*> start;
    start.push_back(argv0.data());
    start.push_back("__door-program");
    start.push_back(self.c_str());
    for (const auto& word : named) start.push_back(word.c_str());
    for (int i = 0; i < nargs; ++i) start.push_back(args[i] ? args[i] : "");
    const std::string path(image);
    if (int rc = okrun_run_file(path.c_str(), static_cast<int>(start.size()), start.data(), &options,
                                why, sizeof why)) {
        std::println(std::cerr, "xlings: {}", why);
        return rc;
    }
    return 0;
}

// Interactive `subos use` replaces the caller's process with the shell. An image cannot replace
// its process image, so the native entry runs this command as a child and, when the image leaves a
// request (xlings.entry.exec), becomes the shell itself in the caller's process.
bool wants_exec_supervision(const std::vector<std::string>& words) {
    if (words.size() < 2 || words[0] != "subos" || words[1] != "use") return false;
    for (std::size_t i = 2; i < words.size(); ++i) {
        const std::string_view a(words[i]);
        if (a == "--cmd" || a.starts_with("--cmd=") || a == "--shell" || a.starts_with("--shell=")
            || a == "--global" || a == "--sandbox" || a.starts_with("--sandbox=")
            || a == "-h" || a == "--help" || a == "--help-all")
            return false;
    }
    return true;
}

bool wants_exec_supervision(int argc, char** argv) {
    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i) words.emplace_back(argv[i] ? argv[i] : "");
    return wants_exec_supervision(words);
}

// The run of a supervised command: the native entry spawns a child of itself to run the image
// with a handoff request path, waits for it, and takes the request it left (if any) into its own
// process. 127 is a start failure, 126 a failed replacement; otherwise the child's code. Nothing: the
// image asks to be run in this process.
std::optional<int> supervise_child(const fs::path& home, std::vector<std::string> child_args,
                                   std::string_view child_argv0 = {}) {
    if constexpr (mcpplibs::os::is_windows) {
        return 127;
    } else {
        if (!luban::platform::on_posix()) return 127;
        const auto request = xlings::entry::exec::place_of_request(home);
        const auto self = luban::platform::get_executable_path();
        child_args.insert(child_args.begin() + 1, {request.name.string(), home.string()});
        mcpplibs::os::process::spawn_options o;
        o.program = self;
        o.argv0 = child_argv0.empty() ? child_args.front() : std::string(child_argv0);
        o.args = child_args;
        o.in = o.out = o.err = mcpplibs::os::process::stdio::inherit;
        o.bound_lifetime = true;
        luban::platform_impl::with_live_environment(o);
        auto started = mcpplibs::os::process::process::spawn(o);
        if (!started) {
            std::println(std::cerr, "xlings: cannot start the entry: {}", started.error().message());
            return 127;
        }
        auto ended = started->wait();
        const int rc = ended ? ended->shell_code() : 127;
        if (auto requested = xlings::entry::exec::take_handoff(request.name); requested) {
            auto& r = *requested;
            if (r.argv.empty()) return std::nullopt;
            mcpplibs::os::process::spawn_options x;
            x.argv0 = r.argv.front();
            x.args.assign(r.argv.begin() + 1, r.argv.end());
            // The child began with `o''s environment and says what it changed. The directories this process was
            // handed are not the program's (xlings.entry.exec).
            std::map<std::string, std::optional<std::string>> env;
            if (!r.whole) env.insert_range(o.env);
            for (auto& [variable, value] : r.env) env.insert_or_assign(variable, std::move(value));
            for (const auto variable : xlings::entry::exec::kGivenDirectories) env.erase(std::string(variable));
            std::erase_if(env, [](const auto& entry) { return !entry.second; });
            x.clear_env = true;
            x.env.assign(env.begin(), env.end());
            if (!r.cwd.empty()) x.cwd = r.cwd;
            x.in = x.out = x.err = mcpplibs::os::process::stdio::inherit;
            if (auto program = luban::platform_impl::program_on_path(x, r.argv.front()); program)
                x.program = *program;
            else {
                std::println(std::cerr, "xlings: cannot start {}: not found on PATH", r.argv.front());
                return 127;
            }
            if (auto replaced = mcpplibs::os::process::exec(std::move(x));
                !replaced && replaced.error().code != mcpplibs::os::errc::not_supported) {
                std::println(std::cerr, "xlings: cannot replace this process with {}: {}",
                             r.argv.front(), replaced.error().message());
                return 126;
            }
            return 126;
        }
        return rc;
    }
}

int run_supervised_xlings(const fs::path& home, int argc, char** argv) {
    if constexpr (mcpplibs::os::is_windows) {
        return run_xlings_image(home, argc, argv);
    } else {
        if (!luban::platform::on_posix()) return run_xlings_image(home, argc, argv);
        const auto self = luban::platform::get_executable_path();
        const std::string orig0 = argv[0] ? argv[0] : self.string();
        std::vector<std::string> child{"__exec-supervised", orig0};
        for (int i = 1; i < argc; ++i) child.emplace_back(argv[i] ? argv[i] : "");
        if (const auto ended = supervise_child(home, std::move(child), orig0)) return *ended;
        return run_xlings_image(home, argc, argv);
    }
}

// The loader's command, `<door> --argv0=<name> -- <image> <arguments...>`: what a package's launcher says, a record of
// a runner, and an image that starts another (openkal-run).
struct PackageLaunch {
    std::string argv0;
    std::string image;
    std::vector<std::string> args;
};

std::optional<PackageLaunch> loader_command(int argc, char** argv) {
    std::string argv0;
    int i = 1;
    for (; i < argc; ++i) {
        const std::string_view a(argv[i] ? argv[i] : "");
        if (a == "--") { ++i; break; }
        if (a == "--argv0" && i + 1 < argc) { argv0 = argv[++i]; continue; }
        if (a.starts_with("--argv0=")) { argv0 = std::string(a.substr(8)); continue; }
        if (a == "--require-signature" || a == "--debugger") continue;
        if ((a == "--trust" && i + 1 < argc) || a.starts_with("--trust=") || a.starts_with("--prof=")) {
            if (a == "--trust") ++i;
            continue;
        }
        return std::nullopt;
    }
    if (i >= argc || argv0.empty()) return std::nullopt;
    PackageLaunch launch;
    launch.argv0 = std::move(argv0);
    launch.image = argv[i] ? argv[i] : "";
    for (int j = i + 1; j < argc; ++j) launch.args.emplace_back(argv[j] ? argv[j] : "");
    if (launch.image.empty()) return std::nullopt;
    return launch;
}

// Whether a launch replaces this process with what the image asks for: an interactive command of xlings, and every
// program that xlings' image of this door's own package is started for by a shim's name (a package's `bin/xlings' is a
// launcher, and a home that is an unpacked release has its shims lead to it).
bool wants_exec_supervision(const PackageLaunch& launch) {
    if (rec::takes_entry_words(launch.argv0)) return wants_exec_supervision(launch.args);
    const auto own = resolve::package_of(luban::platform::get_executable_path()) / "lib" / arch_name() / "xlings.oke";
    std::error_code ec;
    return fs::equivalent(launch.image, own, ec) && !ec;
}

// Nothing: the image is run in this process.
std::optional<int> run_supervised_package(const PackageLaunch& launch) {
    if constexpr (mcpplibs::os::is_windows) {
        return std::nullopt;
    } else {
        if (!luban::platform::on_posix() || !wants_exec_supervision(launch)) return std::nullopt;
        std::vector<std::string> child{"__exec-supervised-image", launch.argv0, launch.image};
        child.insert(child.end(), launch.args.begin(), launch.args.end());
        return supervise_child(home_dir_of(), std::move(child), launch.argv0);
    }
}

// The session host role (session family S3b/S4): an xlings image runs a session through the native
// entry, whose platform has the host's process and network facilities. The supervisor reads the
// Launch from a file in the instance's run directory.
int run_session_host(const char* homeText, const char* launchPath) {
    std::ifstream in(launchPath, std::ios::binary);
    auto doc = nlohmann::json::parse(in, nullptr, false);
    std::error_code ec;
    fs::remove(launchPath, ec);
    if (doc.is_discarded() || !doc.is_object()) {
        std::println(std::cerr, "xlings-door: invalid session launch");
        return 125;
    }
    auto launch = luban::subos::session::launch_from_json(doc);
    if (!launch) {
        std::println(std::cerr, "xlings-door: {}", launch.error());
        return 125;
    }
    return luban::subos::session::supervise_here(
        luban::subos::HomeView{fs::path(homeText)}, std::move(*launch), [](bool) {});
}

}  // namespace

// THE LUA WORKER OF AN IMAGE IS FENCED BY ITS DOOR. Inside a Luban system bwrap cannot start, and the
// launcher writes the worker's writable paths into its environment for a Landlock write fence. An image
// has no Landlock of its own, so the door puts the fence up before the image starts; the image and all it
// starts are inside it. A fence that cannot be put up ends the worker.
std::optional<int> fence_worker(int argc, char** argv) {
    if (argc < 2 || std::string_view(argv[1]) != resolve::kWorkerWord) return std::nullopt;
    const std::string key(luban::subos::session::kLandlockRwEnv);
    const auto rw = env_find(key.c_str());
    if (!rw) return std::nullopt;
    std::vector<fs::path> paths;
    for (const auto& line : std::views::split(*rw, '\n'))
        if (!line.empty()) paths.emplace_back(std::string(line.begin(), line.end()));
    luban::platform::unset_env_variable(key);
    if (auto fenced = luban::platform::landlock::restrict_writes(paths, true); !fenced) {
        std::println(std::cerr, "xlings: cannot fence the Lua worker: {}", fenced.error());
        return 125;
    }
    return std::nullopt;
}

// WINDOWS ON ARM64 (mcpp-community/mcpp design 2026-12-18 §11.1, W4): a Windows package has one
// `bin/xlings.exe`, the x86_64 door, which Windows 11 runs translated on an ARM64 machine; its
// libokrun would then run the x86_64 image translated too. Where the package carries the door of
// the machine's own architecture (`resolve::door_of`: libexec/xlings/windows-<arch>/, of the package
// this door belongs to), the call is that door's, under the same name (argv[0] decides the role). The
// machine's architecture is the system's answer (IsWow64Process2), not this program's.
std::optional<int> hand_to_the_machines_door(int argc, char** argv) {
    if constexpr (!mcpplibs::os::is_windows) {
        return std::nullopt;
    } else {
        const auto machine = mcpplibs::os::machine::arch();
        if (machine.empty() || machine == arch_name()) return std::nullopt;
        const auto self = mcpplibs::os::env::image();
        if (!self || argc < 1) return std::nullopt;
        namespace rs = xlings::entry::resolve;
        const auto door = rs::door_of(rs::package_of(*self), "windows-" + machine);
        std::error_code ec;
        if (!fs::is_regular_file(door, ec) || fs::equivalent(door, *self, ec)) return std::nullopt;
        mcpplibs::os::process::spawn_options o;
        o.program = door;
        o.argv0 = argv[0];
        for (int i = 1; i < argc; ++i) o.args.emplace_back(argv[i]);
        o.in = o.out = o.err = mcpplibs::os::process::stdio::inherit;
        auto done = mcpplibs::os::process::exec(std::move(o));
        std::println(std::cerr, "xlings: cannot start this machine's door {}: {}", door.string(),
                     done ? std::string("it returned") : done.error().message());
        return 126;
    }
}

int main(int argc, char* argv[]) {
    if (auto handed = hand_to_the_machines_door(argc, argv)) return *handed;
    if (auto refused = fence_worker(argc, argv)) return *refused;
    if (argc >= 5 && std::string_view(argv[1]) == "__exec-supervised") {
        const std::string_view request = argv[2];
        xlings::entry::exec::set_handoff(fs::path(request));
        const fs::path home{argv[3]};
        std::vector<char*> ra;
        ra.push_back(argv[4]);
        for (int i = 5; i < argc; ++i) ra.push_back(argv[i]);
        ra.push_back(nullptr);
        return run_xlings_image(home, static_cast<int>(ra.size()) - 1, ra.data(), request);
    }
    if (argc >= 6 && std::string_view(argv[1]) == "__exec-supervised-image") {
        const std::string_view request = argv[2];
        const std::string_view argv0 = argv[4];
        const std::string_view image = argv[5];
        return run_explicit_image(fs::path(argv[3]), image, argv0, argc - 6, argv + 6, request);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "__session-host") {
        if (argc < 4) return 125;
        return run_session_host(argv[2], argv[3]);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "__session-compat") {
        if (argc < 5) return 2;
        return xlings::door::compat::v2026_12::session_compat(argv[2], argv[3], argv[4]);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "__session-init") {
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) args.emplace_back(argv[i]);
        return luban::subos::session::session_init(args);
    }
    if (argc == 3 && std::string_view(argv[1]) == "__carried-files") {
        const auto carried = carried_data();
        return carried && write_carried(*carried, argv[2]) ? 0 : 1;
    }
    if (argc >= 5 && std::string_view(argv[1]) == "__entry-loader")
        return run_entry_loader(argv[2], argv[3], argv[4], argc - 5, argv + 5);
    const auto name = rec::started_as(argc > 0 && argv[0] ? argv[0] : "xlings");
    if (argc >= 2 && std::string_view(argv[1]) == "__door") return serve_door();
    if (name == "xlings-door" && argc == 1) return serve_door();
    // In a SubOS `okrun` is its package's program, as every name there is: the version selected in it runs, so that
    // installing a later one is the remedy a refused image names. Elsewhere the name is the loader this entry links.
    // The loader's command is this loader's under that name too: an image starts another by the loader that runs it,
    // and openkal-run 0.9.1 calls that one okrun whatever its file is called.
    const auto command = loader_command(argc, argv);
    if (name == "okrun" && !command && !supplied(name, argc, argv)) return okrun_main(argc, argv);
    // THE RUNNER'S WORDS ARE THE DOOR'S OWN. Started as itself (`xlings`, a release's `bin/xlings`;
    // `xlings-door`, a package's door under libexec/xlings/), the door takes okrun's options: the
    // loader form `<door> --argv0=<name> -- <file>` an image of another program is started by. Under
    // any other name it is a shim, and what follows the name is that program's: `basename -- x`,
    // `npm cache clean` and `rm -- -f` were taken for okrun's (2026.12.17.1 to 2026.12.20.1).
    const bool as_itself = name == "xlings" || name == "xlings-door" || (name == "okrun" && command);
    if (as_itself && argc >= 2) {
        const std::string_view a = argv[1];
        if (a == "--argv0" || a.starts_with("--argv0=") || a == "--require-signature" || a == "--trust"
            || a == "--debugger" || a == "--" || a.starts_with("--prof=") || a == "cache") {
            if (command)
                if (const auto ended = run_supervised_package(*command)) return *ended;
            return okrun_main(argc, argv);
        }
        if (argc == 2 && (a == "--prepare" || a == "--unprepare")) return prepare_system(argv[1], argc, argv);
    }
    if (name == "xlings") {
        // `xlings` itself runs the image; the image decides the home, the scope and the command.
        const auto home = home_dir_of();
        if (wants_exec_supervision(argc, argv)) return run_supervised_xlings(home, argc, argv);
        return run_xlings_image(home, argc, argv);
    }
    return dispatch_program(name, argc, argv);
}
