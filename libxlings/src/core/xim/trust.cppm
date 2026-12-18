// The trust roots this process verifies HTTPS servers against (xlings#780).
//
// In a root without /etc/ssl every download of 2026.12.18.1 failed, each only after its mirrors and
// retries had been tried. The home's ca-certificates payload -- the bundle the sandbox already reads
// (luban.subos.tools) -- answers there; with no roots at all a transfer fails before it starts and
// names the remedy, because no mirror and no retry can change a verification that has nothing to
// verify against.
export module xlings.core.xim.trust;

import std;

export namespace xlings::xim::trust {

// How the program takes the home's bundle as its trust roots (libxlings::network::set_trust_adopter):
// the xlings program sets SSL_CERT_FILE for itself and the processes it starts. Without an adopter
// the process's environment stays as it is (design 2026-12-18 X2), and the failure names the path.
void set_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt);

// Empty when this process can verify a server; else what is missing and what to do. Asked once a
// process, by the first transfer over HTTPS.
std::string missing();

}  // namespace xlings::xim::trust

module :private;

import mcpplibs.tinyhttps;
import luban.subos.home_view;
import luban.subos.tools;
import xlings.core.config;

namespace xlings::xim::trust {

namespace {
std::function<bool(const std::filesystem::path&)>& adopter_() {
    static std::function<bool(const std::filesystem::path&)> adopt;
    return adopt;
}
}  // namespace

void set_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt) {
    adopter_() = std::move(adopt);
}

std::string missing() {
    static const std::string answer = []() -> std::string {
        // The lookup the TLS client makes for itself: SSL_CERT_FILE, then the system's roots.
        if (!mcpplibs::tinyhttps::load_ca_certs().empty()) return {};
        const auto bundle = luban::subos::tools::payload_file(luban::subos::HomeView{Config::paths().homeDir},
                                                              "ca-certificates", "cacert.pem");
        if (bundle && adopter_() && adopter_()(*bundle) && !mcpplibs::tinyhttps::load_ca_certs().empty())
            return {};
        if (bundle)
            return std::format("no trusted root certificates: SSL_CERT_FILE is not set and this system has no CA "
                               "bundle\n  the home holds one: set SSL_CERT_FILE={}", bundle->string());
        return "no trusted root certificates: SSL_CERT_FILE is not set and this system has no CA bundle\n"
               "  set SSL_CERT_FILE to a PEM file of trusted roots, or install them into this home from a "
               "machine that has some: `xlings install ca-certificates`";
    }();
    return answer;
}

}  // namespace xlings::xim::trust
