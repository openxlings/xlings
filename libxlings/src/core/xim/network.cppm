// The connectivity check (design 2026-12-18 §5.1, the network group): which endpoints this home's
// indexes are reached at, and one small request to one of them. The machine interface's
// `network_endpoints` and `probe_url` and libxlings::network are both these functions, so the
// records are one.
export module xlings.core.xim.network;

import std;
import xlings.runtime;

export namespace xlings::xim::network {

// The discovery endpoints of the configured indexes, one row each (`resource`, `region`, `url`), as
// the record `network_endpoints`. Reads configuration only: no request, no install.
int cmd_endpoints(EventStream& stream);

// One small GET of `url` through the download transport, bounded by `socketTimeoutMs` (1 to 3000),
// as the record `network_probe`: `host`, `status` (reachable, timeout, http, connect, local),
// `http_status`, `elapsed_seconds`, `proxy`, `reachable`. A timeout outside the bounds is invalid
// input (exit 2) and nothing is asked.
int cmd_probe(std::string_view url, int socketTimeoutMs, EventStream& stream);

}  // namespace xlings::xim::network

module :private;

import nlohmann.json;
import luban.http;
import luban.platform.loopback_http;
import xlings.core.config;
import xlings.core.xim.repo;
import xlings.core.xim.indexfetch;

namespace xlings::xim::network {

namespace {

// A loopback URL is asked through the platform's own transport: the TLS client refuses plain HTTP,
// and a test serves its index on the loopback.
luban::http::ProbeResult probe_loopback_(std::string_view url, int socketTimeoutMs) {
    namespace http = luban::platform::loopback_http;
    luban::http::ProbeResult result;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(std::clamp(socketTimeoutMs, 1, 3000));
    std::error_code ec;
    auto file = std::filesystem::temp_directory_path(ec);
    if (ec) { result.status = "local"; return result; }
    file /= std::format("xlings-network-{}-{}", start.time_since_epoch().count(), std::random_device{}());
    bool limited = false;
    const auto wire = http::download(url, file,
        std::chrono::seconds(std::max(1, (socketTimeoutMs + 999) / 1000)),
        [&](double, double bytes) { limited = bytes >= 65536; },
        [&] { return limited || std::chrono::steady_clock::now() >= deadline; });
    std::filesystem::remove(file, ec);
    result.httpStatus = wire.httpStatus;
    result.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    result.reachable = wire.success || (limited && wire.httpStatus == 200);
    result.status = result.reachable ? "reachable"
                  : std::chrono::steady_clock::now() >= deadline ? "timeout"
                  : wire.failure == http::Failure::Source ? "http"
                  : wire.failure == http::Failure::Local ? "local" : "connect";
    return result;
}

}  // namespace

int cmd_endpoints(EventStream& stream) {
    auto rows = nlohmann::json::array();
    std::set<std::string> seen;
    for (const auto& repo : Config::index_repos()) {
        if (Config::is_local_repo_source(repo, false)) continue;
        if (repo.source != "git" && artifact_is_declared_for(repo, false)) {
            for (const auto& endpoint : probe_endpoints(repo.artifactBases.empty() ? nullptr : &repo))
                if (seen.insert(endpoint.url).second)
                    rows.push_back({{"resource", repo.name}, {"region", endpoint.region}, {"url", endpoint.url}});
        } else if (repo.url.starts_with("https://")) {
            auto url = repo.url;
            while (url.ends_with('/')) url.pop_back();
            url += "/info/refs?service=git-upload-pack";
            if (seen.insert(url).second)
                rows.push_back({{"resource", repo.name}, {"region", "configured"}, {"url", url}});
        }
    }
    stream.emit(DataEvent{"network_endpoints", nlohmann::json{{"endpoints", std::move(rows)}}.dump()});
    return 0;
}

int cmd_probe(std::string_view url, int socketTimeoutMs, EventStream& stream) {
    if (url.empty() || socketTimeoutMs < 1 || socketTimeoutMs > 3000) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = "a probe names a URL and a socket timeout of 1 to 3000 ms",
                               .recoverable = false});
        return 2;
    }
    const auto result = luban::http::probe_url(std::string(url), socketTimeoutMs, probe_loopback_);
    stream.emit(DataEvent{"network_probe", nlohmann::json{
        {"host", result.host}, {"status", result.status}, {"http_status", result.httpStatus},
        {"elapsed_seconds", result.elapsedSeconds}, {"proxy", result.proxy}, {"reachable", result.reachable}}.dump()});
    return 0;
}

}  // namespace xlings::xim::network
