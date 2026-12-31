module xlings.core.xim.git_source;

import std;
import xlings.compat.git;
import xlings.core.log;
import xlings.core.utils;
import xlings.core.xim.route;
import xlings.core.xim.trust;
import luban.git;
import luban.platform;
import luban.runtime.cancellation;

namespace xlings::xim::git_source {

namespace {

namespace fs = std::filesystem;
namespace machine = xlings::compat::git;

// The caller's cancellation and this process's end, as the one token the library asks.
class Stop {
public:
    explicit Stop(luban::runtime::CancellationToken* cancel) {
        const auto end = route::end();
        if (cancel == nullptr && !end) return;
        watching_ = std::jthread([this, cancel, end](std::stop_token over) {
            const auto late = [&] { return end && route::Clock::now() >= *end; };
            while (!over.stop_requested() && (!cancel || cancel->is_active()) && !late()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (!over.stop_requested()) source_.request_stop();
        });
    }
    std::stop_token token() const { return source_.get_token(); }

private:
    std::stop_source source_;
    std::stop_callback<std::function<void()>> process_ { luban::platform::stop_token(), [this] { source_.request_stop(); } };
    std::jthread watching_;
};

// How long a connection may carry nothing: XLINGS_GIT_NETWORK_TIMEOUT (seconds), one setting for both readers.
int idle_bound_ms_() {
    const auto stated = utils::trim_string(utils::get_env_or_default("XLINGS_GIT_NETWORK_TIMEOUT"));
    if (stated == "off" || stated == "0") return std::numeric_limits<int>::max();
    int seconds = 0;
    const auto [end, ec] = std::from_chars(stated.data(), stated.data() + stated.size(), seconds);
    return (ec == std::errc{} && seconds > 0 ? std::min(seconds, 24 * 3600) : 60) * 1000;
}

luban::git::Options asked_(const Options& options, const Stop& stop) {
    luban::git::Options out{.idle_timeout_ms = idle_bound_ms_(), .stop = stop.token()};
    if (options.idle) out.idle_timeout_ms = std::min(out.idle_timeout_ms, static_cast<int>(options.idle->count()));
    if (options.progress)
        out.progress = [&options](const luban::git::Progress& p) { options.progress(0, static_cast<double>(p.bytes)); };
    return out;
}

// A server is verified against the roots every other transfer trusts (xlings.core.xim.trust); with none, it is not asked.
auto verified_(const std::string& url, auto&& ask) -> decltype(ask()) {
    if (url.starts_with("https://"))
        if (auto why = trust::missing(); !why.empty()) return std::unexpected(luban::git::Error{luban::git::Failure::Untrusted, std::move(why)});
    return ask();
}

// What the machine's git may serve where the library does not: an address of ssh needs it, and one is installed; a
// repository that asks for a login, or a certificate git was told to accept, may be known to the one that is there.
// The network, a missing branch, the disk and a stop are the same for both.
std::optional<machine::EnsureMode> machine_for_(luban::git::Failure kind) {
    using enum luban::git::Failure;
    if (kind == Unsupported) return machine::EnsureMode::AutoInstall;
    if (kind == Refused || kind == Untrusted) return machine::EnsureMode::NeverInstall;
    return std::nullopt;
}

template<typename Ask>
Done by_machine_or_(const luban::git::Error& why, Ask&& ask) {
    const auto mode = machine_for_(why.kind);
    if (!mode || !machine::ensure_available(*mode)) return std::unexpected(why.message);
    log::debug("{}; the machine's git is asked", why.message);
    return ask();
}

// Files of Git LFS come with a git that has git-lfs; without one the clone holds the pointers to them.
void fetch_large_files_(const std::string& url, const fs::path& dir, const Options& options) {
    auto whole = dir;
    whole += ".lfs";
    std::error_code ec;
    fs::remove_all(whole, ec);
    if (machine::fetches_large_files() && machine::clone(url, whole, options.submodules, options.cancel)) {
        fs::remove_all(dir, ec);
        if (!ec) fs::rename(whole, dir, ec);
        if (!ec) return;
    }
    fs::remove_all(whole, ec);
    log::warn("{} keeps files in Git LFS, which takes a git with git-lfs: their pointers are in place", url);
}

}  // namespace

Done clone(const std::string& url, const fs::path& dir, const Options& options) {
    if (machine::stated()) return machine::ensure_available() ? machine::clone(url, dir, options.submodules, options.cancel)
                                                              : Done(std::unexpect, "the git XLINGS_COMPACT_GIT_BIN states does not run");
    const Stop stop(options.cancel);
    const auto done = verified_(url, [&] { return luban::git::clone({.url = url, .submodules = options.submodules}, dir, asked_(options, stop)); });
    if (!done) return by_machine_or_(done.error(), [&] { return machine::clone(url, dir, options.submodules, options.cancel); });
    if (luban::git::uses_lfs(dir)) fetch_large_files_(url, dir, options);
    return {};
}

Done update(const fs::path& dir, const std::string& url, const Options& options) {
    if (machine::stated()) return machine::ensure_available() ? machine::update(dir, url)
                                                              : Done(std::unexpect, "the git XLINGS_COMPACT_GIT_BIN states does not run");
    const Stop stop(options.cancel);
    const auto done = verified_(url, [&] { return luban::git::update(dir, url, asked_(options, stop)); });
    if (done) return {};
    return by_machine_or_(done.error(), [&] { return machine::update(dir, url); });
}

}  // namespace xlings::xim::git_source
