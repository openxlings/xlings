// The network as a home reaches it: what this process trusts, the endpoints the home's indexes are
// reached at, and one small request to one of them. The policy of a check (which endpoints, in what
// time, what counts as reachable) is the caller's; these are its two reads.
export module libxlings.network;

import std;
import libxlings.events;
import libxlings.home;

export namespace libxlings::network {

// One endpoint of a configured index (the record `network_endpoints`).
struct Endpoint {
    std::string resource;                   // the index it serves
    std::string region;                     // "GLOBAL", "CN", or "configured" for a git index's own URL
    std::string url;
};

// Where the scope's indexes are reached, one row per distinct URL. Reads configuration only: no
// request is made. A local index has none. Feature `network_check`.
[[nodiscard]] Result<std::vector<Endpoint>> endpoints(const Scope& scope, const Call& call = {});

// What one small request found (the record `network_probe`).
struct Probe {
    std::string host;
    std::string status;                     // "reachable", "timeout", "http", "connect" or "local"
    int http_status{};
    double elapsed_seconds{};
    bool proxy{false};                      // the request went through a proxy
    bool reachable{false};
};

// One small GET of `url` through the download transport, each socket wait bounded by
// `socket_timeout` (1 ms to 3 s; outside is `libxlings.invalid_input`). An unreachable URL is a
// probe that says so, not a problem. It reads nothing of the home and runs beside any other call,
// so a check of several endpoints probes them together. Feature `network_check`.
[[nodiscard]] Result<Probe> probe(const Scope& scope, std::string_view url,
                                  std::chrono::milliseconds socket_timeout = std::chrono::seconds(2),
                                  const Call& call = {});

// How this program takes the home's trust roots. A transfer over HTTPS that finds no trust roots
// in this process (SSL_CERT_FILE unset, no CA bundle in the system: a minimal root) calls `adopt`
// once with the home's `ca-certificates` bundle; `adopt` makes the process trust it (the xlings
// program sets SSL_CERT_FILE for itself and the programs it starts) and returns whether it did.
// Without an adopter the library changes nothing in the process, and the transfer is
// `libxlings.network`, naming the bundle's path; with no bundle either, it names
// `xlings install ca-certificates`. Either fails before the first attempt: no mirror and no retry
// can verify a server against nothing.
void set_trust_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt);

// A bundle the program carries: its PEM text and the date it was published. The text outlives the
// process's last transfer.
struct TrustRoots {
    std::string_view pem;
    std::string_view date;
};

// The program's own trust roots, the last that are asked: where neither the system nor the home's
// `ca-certificates` package has any, they are written to `<home>/data/trust/cacert.pem` and given to
// the adopter as the home's bundle is. Feature `network_trust_roots`.
void set_trust_roots(TrustRoots roots);

}  // namespace libxlings::network
