module xlings.core.xim.route;

import std;
import luban.http;
import xlings.core.log;
import xlings.core.mirror.adaptive;

namespace xlings::xim::route {

namespace {

constexpr std::string_view kOver = "the time for it is over";

std::string host_of(std::string_view url) {
    const auto scheme = url.find("://");
    const auto rest = scheme == std::string_view::npos ? url : url.substr(scheme + 3);
    return std::string(rest.substr(0, rest.find_first_of("/?#")));
}

// Written by the command's thread alone, read by its transfers.
std::atomic<Clock::rep>& end_() {
    static std::atomic<Clock::rep> end{0};
    return end;
}

}  // namespace

Wait::Wait(std::string_view url, Clock::time_point begun) : host_(host_of(url)), begun_(begun), thread_([this](std::stop_token stop) {
    std::unique_lock lock(mutex_);
    if (changed_.wait_until(lock, stop, begun_ + kSaid, [&] { return over_; }) || stop.stop_requested()) return;
    said_ = true;
    log::waiting("waiting for " + host_, host_, begun_);
}) {}

bool Wait::arrived_() {
    if (std::exchange(over_, true)) return false;
    changed_.notify_all();
    return said_;
}

void Wait::came() {
    const std::scoped_lock lock(mutex_);
    if (arrived_()) log::pulse("receiving from {}", host_);
}

void Wait::had(double bytes) {
    if (bytes <= 0) return;
    const std::scoped_lock lock(mutex_);
    const bool waited = arrived_();
    const auto now = Clock::now();
    if (!waited && now < next_) return;
    next_ = now + (now - begun_);
    log::waiting(std::format("receiving from {}, {:.1f} MB", host_, bytes / 1048576), host_, begun_);
}

Until::Until(Clock::time_point end) : before_(route::end()) {
    if (!before_ || end < *before_) end_() = end.time_since_epoch().count();
}
Until::~Until() { end_() = before_ ? before_->time_since_epoch().count() : 0; }

std::optional<Clock::time_point> end() {
    const auto at = end_().load();
    return at == 0 ? std::nullopt : std::optional(Clock::time_point(Clock::duration(at)));
}

std::chrono::milliseconds within(std::chrono::milliseconds bound) {
    const auto until = end();
    if (!until) return bound;
    return std::clamp(std::chrono::duration_cast<std::chrono::milliseconds>(*until - Clock::now()), std::chrono::milliseconds(0), bound);
}

std::expected<void, std::string> take(luban::http::DownloadOptions& opts, bool say) {
    std::string silent;
    std::erase_if(opts.urls, [&](const std::string& url) {
        const auto why = mirror::adaptive::gave_no_answer(url);
        if (why && !silent.contains(*why)) silent += (silent.empty() ? "" : "; ") + *why;
        return why.has_value();
    });
    if (opts.urls.empty()) return std::unexpected(silent.empty() ? std::string("there is no source") : silent);

    const auto seconds = [](std::chrono::milliseconds bound) { return static_cast<int>(std::chrono::ceil<std::chrono::seconds>(within(bound)).count()); };
    opts.connectTimeoutSec = seconds(kConnect);
    opts.idleTimeoutSec = static_cast<int>(kIdle.count());
    if (opts.connectTimeoutSec <= 0) return std::unexpected(std::string(kOver));
    if (end()) opts.totalTimeoutSec = seconds(opts.totalTimeoutSec > 0 ? std::chrono::seconds(opts.totalTimeoutSec) : std::chrono::hours(24));

    struct Source {
        std::string url;
        std::unique_ptr<Wait> wait;
        bool came { false };
    };
    const auto source = std::make_shared<Source>();
    opts.onUnanswered = [](const std::string& url, double waited) { mirror::adaptive::unanswered(url, waited); };
    opts.onUrlAttempt = [source, say, before = std::move(opts.onUrlAttempt)](std::string_view url) {
        *source = {.url = std::string(url), .wait = say ? std::make_unique<Wait>(url) : nullptr};
        if (before) before(url);
    };
    opts.onProgress = [source, before = std::move(opts.onProgress)](double total, double now) {
        if (now > 0 && !std::exchange(source->came, true)) {
            mirror::adaptive::answered(source->url);
            if (source->wait) source->wait->came();
        }
        if (before) before(total, now);
        else if (source->wait) source->wait->had(now);
    };
    return {};
}

std::expected<void, std::string> reach(const std::string& url) {
    if (auto why = mirror::adaptive::gave_no_answer(url)) return std::unexpected(std::move(*why));
    const auto bound = within(kConnect);
    if (bound.count() == 0) return std::unexpected(std::string(kOver));
    const Wait wait(url);
    const auto begun = Clock::now();
    if (std::isfinite(luban::http::probe_latency(url, static_cast<int>(bound.count())))) return {};
    mirror::adaptive::unanswered(url, std::chrono::duration<double>(Clock::now() - begun).count());
    return std::unexpected(mirror::adaptive::gave_no_answer(url).value_or(host_of(url) + " did not answer"));
}

}  // namespace xlings::xim::route
