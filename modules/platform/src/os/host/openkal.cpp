// xlings.platform:os in an image (`<arch>-openkal`): what the host door will answer (os.cppm), here
// from mcpplibs.os alone. An image runs on every system a loader runs upon, so nothing of one
// system's is called: what openkal does not define (owners, the user database, the administrator
// identity, the terminal's background) answers "not known", and the caller's portable path
// applies. The manifest selects this unit for the openkal targets.
module;

#include <stdlib.h>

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
