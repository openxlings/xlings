// xlings.platform:os in an image (`<arch>-openkal`): what the host door will answer (os.cppm), here
// from mcpplibs.os alone. An image runs on every system a loader runs upon, so nothing of one
// system's is called: what openkal does not define (owners, the user database, the administrator
// identity, the terminal's background) answers "not known", and the caller's portable path
// applies. The manifest selects this unit for the openkal targets.
module;

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

module xlings.platform;

import std;
import mcpplibs.os;

namespace os = mcpplibs::os;

namespace xlings::platform_impl {

// The C library's own environment, which the image's C library keeps.
void set_env_variable(const std::string& key, const std::string& value) {
    ::setenv(key.c_str(), value.c_str(), 1);
}

std::string user_ui_language() { return {}; }

void init_console_output() {
    (void)os::terminal::sequences(os::terminal::stream::out);
    (void)os::terminal::sequences(os::terminal::stream::err);
}

std::optional<bool> query_terminal_is_light() { return std::nullopt; }

bool create_dir_link(const std::filesystem::path& target, const std::filesystem::path& link, std::string& error) {
    auto made = os::fs::create_link(target, link, true);
    if (!made) error = made.error().message();
    return made.has_value();
}

bool create_directory_link(const std::filesystem::path& link, const std::filesystem::path& target) {
    std::error_code ec;
    if (std::filesystem::is_symlink(link, ec)) std::filesystem::remove(link, ec);
    else if (std::filesystem::exists(link, ec)) std::filesystem::remove_all(link, ec);
    std::string error;
    return create_dir_link(target, link, error);
}

std::optional<std::filesystem::path> dir_link_target(const std::filesystem::path& p) {
    auto target = os::fs::read_link(p);
    if (!target) return std::nullopt;
    std::filesystem::path named = os::fs::from_utf8(*target);
    if (named.is_relative()) named = p.parent_path() / named;
    return named.lexically_normal();
}

bool displace_locked_file(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(std::filesystem::symlink_status(path, ec))) return true;
    std::filesystem::remove(path, ec);
    return !std::filesystem::exists(std::filesystem::symlink_status(path, ec));
}

bool atomic_replace_executable(const std::filesystem::path& src, const std::filesystem::path& dst) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(src, ec) || ec) return false;
    fs::create_directories(dst.parent_path(), ec);
    auto tmp = dst;
    tmp += ".xlings.new";
    fs::remove(tmp, ec);
    ec.clear();
    fs::copy_file(src, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec || !os::fs::set_executable(tmp, true)) {
        fs::remove(tmp, ec);
        return false;
    }
    fs::rename(tmp, dst, ec);
    if (ec) fs::remove(tmp, ec);
    return !ec;
}

bool atomic_swap_paths(const std::filesystem::path&, const std::filesystem::path&) { return false; }

std::optional<FileIdentity> file_identity(const std::filesystem::path& p) {
    auto id = os::fs::identity_of(p);
    if (!id) return std::nullopt;
    return FileIdentity{.device = id->volume, .index = id->index};
}

// The image cannot replace itself by another program on every system; the caller runs itself.
std::optional<int> handoff_exec(const std::filesystem::path&, int, char*[]) { return std::nullopt; }

bool is_root() { return false; }
void lchown_path_(const std::filesystem::path&, unsigned int, unsigned int) {}
std::string home_for_user_(const std::string&) { return {}; }
std::optional<unsigned int> owner_uid(const std::filesystem::path&) { return std::nullopt; }
bool chown_tree(const std::filesystem::path&, unsigned int, unsigned int) { return false; }

// ── FileLock: mcpplibs.os' lock, kept behind the handle ──

namespace {
os::fs::lock* held_(std::intptr_t h) { return reinterpret_cast<os::fs::lock*>(h); }
}  // namespace

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

FileLock::~FileLock() { release(); }

bool FileLock::try_acquire(const std::filesystem::path& path, std::string& error) {
    release();
    error.clear();
    auto taken = os::fs::lock::acquire(path, os::fs::lock::kind::exclusive, false);
    if (!taken) {
        if (taken.error().code != os::errc::again)
            error = std::format("failed to lock {}: {}", path.string(), taken.error().message());
        return false;
    }
    handle_ = reinterpret_cast<std::intptr_t>(new os::fs::lock(std::move(*taken)));
    return true;
}

bool FileLock::acquire(const std::filesystem::path& path,
                       std::chrono::milliseconds timeout,
                       const std::function<bool()>& cancelled,
                       std::string& error,
                       const std::function<void(std::chrono::milliseconds)>& onWait) {
    const auto started = std::chrono::steady_clock::now();
    const bool bounded = timeout.count() > 0;
    bool announced = false;
    auto lastSpoke = started;
    while (!try_acquire(path, error)) {
        if (!error.empty()) return false;
        if (cancelled && cancelled()) {
            error = "cancelled while waiting for cache lock";
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (bounded && now >= started + timeout) {
            error = std::format("timed out waiting for cache lock {}", path.string());
            return false;
        }
        if (onWait && (!announced || now - lastSpoke >= std::chrono::seconds{1})) {
            announced = true;
            lastSpoke = now;
            onWait(std::chrono::duration_cast<std::chrono::milliseconds>(now - started));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    return true;
}

void FileLock::release() {
    if (handle_ == -1) return;
    delete held_(handle_);
    handle_ = -1;
}

}  // namespace xlings::platform_impl

// ── xlings.platform: what platform.cpp asks of the system, in an image ──
// Programs and files through mcpplibs.os; descriptors of this process's own streams are not
// openkal's, so a capture or a diversion of them does nothing here.

namespace xlings::platform {

bool is_quota_exceeded(std::error_code) { return false; }

int dup_stdout_fd() { return -1; }
bool write_fd(int fd, std::string_view data) {
    if (fd != 1 && fd != 2) return false;
    std::FILE* stream = fd == 1 ? stdout : stderr;
    return std::fwrite(data.data(), 1, data.size(), stream) == data.size() && std::fflush(stream) == 0;
}
void close_fd(int) {}
void divert_stderr_lines(std::function<bool(std::string_view)>, std::function<void(std::string_view)>) {}

StdoutCapture::StdoutCapture(std::function<void(std::string_view)>) {}
StdoutCapture::~StdoutCapture() {}

int exec_replace_interactive_shell() { return 127; }

namespace {
// A program run with this one's streams, waited for: its exit code, 127 when it was not found,
// 126 when it could not be started.
int run_inherited_(os::process::spawn_options o) {
    xlings::platform_impl::with_live_environment(o);
    o.in = os::process::stdio::inherit;
    o.out = os::process::stdio::inherit;
    o.err = os::process::stdio::inherit;
    auto child = os::process::process::spawn(o);
    if (!child) return child.error().code == os::errc::not_found ? 127 : 126;
    auto status = child->wait();
    return status ? status->shell_code() : 126;
}
}  // namespace

int run_shell_command(std::string_view command, bool interactive) {
    std::cout.flush();
    std::cerr.flush();
    for (const auto& shell : shell_candidates()) {
        auto argv = shell_command_argv(shell, command, interactive);
        os::process::spawn_options o;
        o.program = argv.front();
        o.args.assign(argv.begin() + 1, argv.end());
        if (const int code = run_inherited_(o); code != 127) return code;
    }
    return 127;
}

bool is_elevated() { return false; }

int run_elevated(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    return 126;   // an image asks no system for administrator rights (the host door's, §9.3)
}

int run_argv(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    std::cout.flush();
    std::cerr.flush();
    os::process::spawn_options o;
    o.program = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    return run_inherited_(o);
}

std::expected<std::string, std::error_code> read_file(const std::filesystem::path& path, std::size_t limit) {
    auto content = os::fs::read(path);
    if (!content) {
        if (content.error().code == os::errc::not_found)
            return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    if (content->size() > limit) content->resize(limit);
    return std::move(*content);
}

bool sync_file(const std::filesystem::path& path) { return os::fs::sync(path).has_value(); }

void sync_directory(const std::filesystem::path& dir) { (void)os::fs::sync(dir); }

std::optional<ChangeStamp> change_stamp(const std::filesystem::path&) { return std::nullopt; }

std::tm local_time(std::time_t t) {
    std::tm tm{};
    ::localtime_r(&t, &tm);
    return tm;
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

int system_status_code(int raw) { return raw; }

std::FILE* create_new_file(const std::filesystem::path& path, bool& taken) {
    std::error_code ec;
    taken = std::filesystem::exists(std::filesystem::symlink_status(path, ec));
    if (taken) return nullptr;
    return std::fopen(path.string().c_str(), "wbx");   // C11: fails when the name exists
}

bool flush_to_disk(std::FILE* fp) { return std::fflush(fp) == 0; }

std::error_code replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return ec;
}

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::expected<bool, std::string> read_only_mount(const std::filesystem::path& path) {
    return std::unexpected(path.string() + ": read-only namespace mount proof is not openkal's");
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

bool clone_file(const std::filesystem::path&, const std::filesystem::path&) { return false; }

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::optional<FileOwnership> file_ownership(const std::filesystem::path&) { return std::nullopt; }
std::string kernel_release() { return {}; }

}  // namespace xlings::platform

namespace xlings::platform_impl {

// The image's C library keeps the environment set_env_variable writes.
std::vector<std::string> live_environment() {
    std::vector<std::string> out;
    for (char** e = environ; e && *e; ++e) out.emplace_back(*e);
    return out;
}

}  // namespace xlings::platform_impl
