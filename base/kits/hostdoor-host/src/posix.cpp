// The host door's answers on Linux and macOS, over POSIX.
module;

#include <errno.h>
#include <pwd.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

module luban.hostdoor.host;

import std;
import mcpplibs.os;

namespace os = mcpplibs::os;

namespace luban::hostdoor::host::system {

namespace {

int run(const std::vector<std::string>& argv, bool quiet) {
    os::process::spawn_options o;
    o.program = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = quiet ? os::process::stdio::null : os::process::stdio::inherit;
    o.out = quiet ? os::process::stdio::null : os::process::stdio::inherit;
    o.err = quiet ? os::process::stdio::null : os::process::stdio::inherit;
    auto child = os::process::process::spawn(o);
    if (!child) return child.error().code == os::errc::not_found ? 127 : 126;
    auto status = child->wait();
    if (!status) return 126;
    return status->shell_code();
}

}  // namespace

Who who() {
    Who w;
    w.uid = static_cast<std::uint32_t>(::getuid());
    w.gid = static_cast<std::uint32_t>(::getgid());
    w.admin = ::geteuid() == 0;
    // The home this program was given ($HOME), else the user database's.
    if (auto home = os::dirs::home(); home && !home->empty()) w.home = *home;
    if (struct passwd* pw = ::getpwuid(::getuid()); pw) {
        if (pw->pw_name) w.user = pw->pw_name;
        if (w.home.empty() && pw->pw_dir) w.home = pw->pw_dir;
    }
    if (w.admin) {
        auto env = [](const char* name) {
            const char* v = std::getenv(name);
            return std::string_view(v ? v : "");
        };
        w.invoker = parse_sudo(env("SUDO_UID"), env("SUDO_GID"), env("SUDO_USER"));
        if (w.invoker) {
            w.invoker_home = home_of(w.invoker->user);
            if (w.invoker_home.empty() && !w.invoker->user.empty()) w.invoker_home = "/home/" + w.invoker->user;
        }
    }
    return w;
}

std::filesystem::path home_of(std::string_view user) {
    if (user.empty()) return {};
    const std::string name(user);
    if (struct passwd* pw = ::getpwnam(name.c_str()); pw && pw->pw_dir) return pw->pw_dir;
    return {};
}

std::optional<std::uint32_t> owner(const std::filesystem::path& p) {
    struct stat st {};
    if (::lstat(p.c_str(), &st) != 0) return std::nullopt;
    return static_cast<std::uint32_t>(st.st_uid);
}

std::optional<std::string> own(const std::filesystem::path& p, std::uint32_t uid, std::uint32_t gid, bool tree) {
    auto one = [&](const std::filesystem::path& q) -> std::optional<std::string> {
        if (::lchown(q.c_str(), static_cast<uid_t>(uid), static_cast<gid_t>(gid)) == 0) return std::nullopt;
        return std::format("{} could not be given to {}:{}: {}", q.string(), uid, gid,
                           std::error_code(errno, std::generic_category()).message());
    };
    if (auto failed = one(p)) return failed;
    std::error_code ec;
    if (!tree || !std::filesystem::is_directory(std::filesystem::symlink_status(p, ec))) return std::nullopt;
    for (auto it = std::filesystem::recursive_directory_iterator(
             p, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        if (auto failed = one(it->path())) return failed;
    if (ec) return std::format("{} could not be walked: {}", p.string(), ec.message());
    return std::nullopt;
}

bool writable(const std::filesystem::path& p) { return os::fs::writable(p); }

bool rights_without_question() {
    if (::geteuid() == 0) return true;
    // `-n': fail rather than ask; only the answer counts.
    return run({"sudo", "-n", "true"}, true) == 0;
}

int run_with_rights(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    if (::geteuid() == 0) return run(argv, false);
    std::vector<std::string> withSudo{"sudo", "--"};
    withSudo.insert(withSudo.end(), argv.begin(), argv.end());
    return run(withSudo, false);
}

bool end_program(std::uint64_t id, std::chrono::milliseconds grace) {
    const auto pid = static_cast<pid_t>(id);
    if (pid <= 1) return false;
    // Gone, or ended and not yet waited for by whoever started it (mcpplibs.os says so of both).
    const auto gone = [id] {
        auto d = os::process::describe(id);
        return !d || d->ended;
    };
    if (gone()) return true;
    (void)::kill(pid, SIGTERM);
    const auto until = std::chrono::steady_clock::now() + grace;
    while (!gone() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (gone()) return true;
    (void)::kill(pid, SIGKILL);
    for (int i = 0; i != 20 && !gone(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return gone();
}

std::optional<std::string> restart_user_space() {
    if (::kill(1, SIGQUIT) == 0) return std::nullopt;
    return std::format("init did not take the request: {}", std::error_code(errno, std::generic_category()).message());
}

std::optional<std::string> unanswered(std::string_view verb) {
    if (verb == "restart_user_space" && !os::is_linux) return std::string("only a Linux machine's init hands user space over");
    if (verb == "devices" && !os::is_linux)
        return std::string("a device is given to an environment by binding its node, which only Linux's sandboxes do");
    return std::nullopt;
}

}  // namespace luban::hostdoor::host::system
