module xlings.compat.git;
// COMPAT(0.1 -> permanent: the machine's git is whatever it is): see git.cppm.

import std;
import xlings.core.config;
import xlings.core.log;
import xlings.core.utils;
import luban.platform;
import luban.runtime.cancellation;

namespace xlings::compat::git {

namespace {

std::string env_(std::string_view name) { return utils::get_env_or_default(name); }

bool flag_(std::string_view name) {
    const auto value = utils::trim_string(env_(name));
    return value == "1" || value == "true" || value == "TRUE" || value == "yes" || value == "YES";
}

std::string git_bin_() {
    const auto stated = utils::trim_string(env_("XLINGS_COMPACT_GIT_BIN"));
    return stated.empty() ? std::string("git") : stated;
}

std::string command_(const std::vector<std::string>& args) {
    std::string cmd = luban::platform::shell_quote(git_bin_());
    for (const auto& arg : args) {
        cmd += ' ';
        cmd += luban::platform::shell_quote(arg);
    }
    return cmd;
}

bool runs_() { return luban::platform::run_command_capture(command_({"--version"})).first == 0; }

void prepend_current_bin_dir_() {
    const auto binDir = Config::paths().binDir.string();
    if (binDir.empty()) return;
    const auto path = env_("PATH");
    const auto separator = luban::platform::path_separator();
    for (const auto part : std::views::split(path, separator))
        if (std::string_view(part) == binDir) return;
    xlings::utils::set_env("PATH", path.empty() ? binDir : binDir + separator + path);
}

// #378: xvm-injected GIT_SSL_CAINFO (xim-pkgindex#406) never reaches us —
// the binary is executed directly, bypassing the shim. Pin it here so
// index sync works with system git, XLINGS_COMPACT_GIT_BIN overrides, and
// bootstrap alike. User/CI-set GIT_SSL_CAINFO always wins.
void ensure_ca_env_() {
    if (!luban::platform::on_linux()) return;
    if (!env_("GIT_SSL_CAINFO").empty()) return;
    const auto bundle = resolve_ca_bundle([](const std::string& p) {
        std::error_code ec;
        return std::filesystem::exists(p, ec);
    });
    if (bundle.empty()) return;
    xlings::utils::set_env("GIT_SSL_CAINFO", bundle);
    log::debug("compat::git: GIT_SSL_CAINFO={} (/etc/ssl/cert.pem absent)", bundle);
}

// #599: bound git's network operations.
//
// One stalled connection to github.com blocked `xlings update` for 11 min 27 s
// on 2026-09-16 -- the socket was ESTABLISHED with 85 bytes unacknowledged in
// the send queue, so nothing at the TCP layer ever failed and git waited for
// the peer to give up.
//
// git's own transport bound is the curl low-speed pair, which covers exactly
// this shape: an attempt whose average rate stays under `limit` bytes/s for
// `time` seconds is aborted. A transfer that never receives a byte averages
// zero, so it is aborted after `time` seconds rather than never.
//
// Set as env rather than `-c`: it reaches submodules and any git subprocess,
// and an operator who has already set either variable keeps their value.
// XLINGS_GIT_NETWORK_TIMEOUT=<seconds> overrides the window; `off`/`0`
// disables the bound entirely.
void ensure_network_bounds_() {
    // A prompt for credentials on a non-interactive fetch is the OTHER
    // unbounded wait: git blocks on the terminal forever. Index sync is never
    // authenticated, so refusing the prompt turns a hang into an error.
    if (env_("GIT_TERMINAL_PROMPT").empty()) xlings::utils::set_env("GIT_TERMINAL_PROMPT", "0");

    const auto knob = utils::trim_string(env_("XLINGS_GIT_NETWORK_TIMEOUT"));
    if (knob == "off" || knob == "0") return;
    int seconds = 0;
    const auto [end, ec] = std::from_chars(knob.data(), knob.data() + knob.size(), seconds);
    if (ec != std::errc{} || seconds <= 0) seconds = 60;   // unparsable: keep the default rather than fail a sync
    if (env_("GIT_HTTP_LOW_SPEED_LIMIT").empty()) xlings::utils::set_env("GIT_HTTP_LOW_SPEED_LIMIT", "1000");
    if (env_("GIT_HTTP_LOW_SPEED_TIME").empty()) xlings::utils::set_env("GIT_HTTP_LOW_SPEED_TIME", std::to_string(seconds));
}

bool bootstrap_() {
    // No network: installing git needs it too (design 2026-10-19 F25: the
    // same failure five times, a child xlings each).
    if (!env_("XLINGS_NET_UNREACHABLE").empty()) return false;
    if (flag_("XLINGS_COMPACT_GIT_BOOTSTRAP")) {
        log::error("git is required, but Git bootstrap is already active");
        return false;
    }
    const auto target = utils::trim_string(env_("XLINGS_COMPACT_INSTALL_TARGET"));
    if (target == "xim:git" || target == "git") {
        log::error("git is required while installing git; bootstrap skipped to avoid recursion");
        return false;
    }
    const auto exe = luban::platform::get_executable_path();
    if (exe.empty()) {
        log::error("git is required and current xlings executable path is unavailable");
        return false;
    }

    const auto oldBootstrap = env_("XLINGS_COMPACT_GIT_BOOTSTRAP");
    const auto oldTarget = env_("XLINGS_COMPACT_INSTALL_TARGET");
    xlings::utils::set_env("XLINGS_COMPACT_GIT_BOOTSTRAP", "1");
    xlings::utils::set_env("XLINGS_COMPACT_INSTALL_TARGET", "xim:git");
    log::warn("git is not available; trying to install xim:git automatically");
    const auto rc = luban::platform::exec(std::format("{} install xim:git -y", luban::platform::shell_quote(exe.string())));
    xlings::utils::set_env("XLINGS_COMPACT_GIT_BOOTSTRAP", oldBootstrap);
    xlings::utils::set_env("XLINGS_COMPACT_INSTALL_TARGET", oldTarget);
    if (rc != 0) {
        log::error("failed to install xim:git automatically (exit code {}). Please run: xlings install xim:git -y", rc);
        return false;
    }
    prepend_current_bin_dir_();
    return true;
}

Done run_(const std::vector<std::string>& args) {
    auto [rc, output] = luban::platform::run_command_capture(command_(args));
    if (rc == 0) return {};
    return std::unexpected(utils::trim_string(output));
}

} // namespace

bool stated() { return !utils::trim_string(env_("XLINGS_COMPACT_GIT_BIN")).empty(); }

std::string resolve_ca_bundle(const std::function<bool(const std::string&)>& exists) {
    if (exists("/etc/ssl/cert.pem")) return {};
    for (const char* f : {"/etc/ssl/certs/ca-certificates.crt",
                          "/etc/pki/tls/certs/ca-bundle.crt",
                          "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                          "/etc/ssl/ca-bundle.pem"}) {
        if (exists(f)) return f;
    }
    return {};
}

bool ensure_available(EnsureMode mode) {
    ensure_ca_env_();
    ensure_network_bounds_();   // #599
    prepend_current_bin_dir_();
    if (runs_()) return true;

    if (mode == EnsureMode::NeverInstall) return false;

    if (flag_("XLINGS_NO_AUTO_INSTALL_GIT")) {
        log::error("git is required, but automatic Git installation is disabled. "
                   "Run: xlings install xim:git -y");
        return false;
    }
    if (!bootstrap_()) return false;
    if (runs_()) return true;

    log::error("git is still unavailable after installing xim:git. "
               "Run: xlings install xim:git -y");
    return false;
}

bool fetches_large_files() { return ensure_available(EnsureMode::NeverInstall) && run_({"lfs", "version"}).has_value(); }

Done clone(const std::string& url, const std::filesystem::path& dir, bool submodules,
           luban::runtime::CancellationToken* cancel) {
    std::vector<std::string> args = {"clone", "--depth", "1"};
    if (submodules) args.push_back("--recursive");
    args.insert(args.end(), {"--quiet", url, dir.string()});
    if (cancel == nullptr) return run_(args);

    const auto started = luban::platform::spawn_command(command_(args));
    if (started.pid <= 0) return std::unexpected("git could not be started");
    const auto [rc, output] = luban::platform::wait_or_kill(started, cancel, std::chrono::minutes{10});
    if (!cancel->is_active()) return std::unexpected("cancelled");
    if (rc == 0) return {};
    return std::unexpected(utils::trim_string(output));
}

Done update(const std::filesystem::path& dir, const std::string& url) {
    const auto at = dir.string();
    if (const auto origin = run_({"-C", at, "remote", "set-url", "origin", url}); !origin)
        log::warn("failed to set index repo origin: {}", origin.error());
    const auto pulled = run_({"-C", at, "pull", "--ff-only"});
    if (pulled) return {};
    log::warn("git pull failed, trying reset: {}", pulled.error());
    if (auto fetched = run_({"-C", at, "fetch", "origin"}); !fetched) return fetched;
    return run_({"-C", at, "reset", "--hard", "origin/HEAD"});
}

} // namespace xlings::compat::git
