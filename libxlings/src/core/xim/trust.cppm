// The trust roots this process verifies HTTPS servers against (xlings#780).
//
// In a root without /etc/ssl every download of 2026.12.18.1 failed, each only after its mirrors and
// retries had been tried. Four answers, the first that is there: SSL_CERT_FILE, the system's roots, the
// home's ca-certificates payload -- the bundle the sandbox already reads (luban.subos.tools) -- and the
// bundle the program carries (design 2026-12-30, D309), without which a machine that has no roots could
// not fetch the package that brings them. With none of them a transfer fails before it starts and names
// the remedy, because no mirror and no retry can change a verification that has nothing to verify against.
export module xlings.core.xim.trust;

import std;

export namespace xlings::xim::trust {

// How the program takes a bundle as its trust roots (libxlings::network::set_trust_adopter): the xlings
// program sets SSL_CERT_FILE for itself and the processes it starts. Without an adopter the process's
// environment stays as it is (design 2026-12-18 X2), and the failure names the path.
void set_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt);

// A bundle of certificates as text, and the date it was published.
struct Bundle {
    std::string_view pem;
    std::string_view date;
};

// The bundle this program carries; empty where it was built without one.
void set_own(Bundle bundle);
const Bundle& own();

// Where a home keeps the bundle a program carried to it, and that file holding it: nothing where the
// program carries none or the home cannot be written.
std::filesystem::path own_file(const std::filesystem::path& home);
std::optional<std::filesystem::path> place_own(const std::filesystem::path& home);

// Which of the four answers holds here, asked without changing anything.
struct Source {
    std::string from;             // "SSL_CERT_FILE", "system", "xim:ca-certificates", "xlings", or empty: none
    std::string detail;           // the file, the package's version or the bundle's date
};
Source source();

// Empty when this process can verify a server; else what is missing and what to do. Asked once a
// process, by the first transfer over HTTPS.
std::string missing();

}  // namespace xlings::xim::trust

module :private;

import mcpplibs.tinyhttps;
import luban.platform;
import luban.subos.home_view;
import luban.subos.tools;
import xlings.core.config;

namespace xlings::xim::trust {

namespace fs = std::filesystem;

namespace {
std::function<bool(const fs::path&)>& adopter_() {
    static std::function<bool(const fs::path&)> adopt;
    return adopt;
}
Bundle& own_() {
    static Bundle bundle;
    return bundle;
}
std::optional<fs::path> packaged_() {
    return luban::subos::tools::payload_file(luban::subos::HomeView{Config::paths().homeDir}, "ca-certificates",
                                             "cacert.pem");
}
bool adopted_(const fs::path& bundle) {
    return adopter_() && adopter_()(bundle) && !mcpplibs::tinyhttps::load_ca_certs().empty();
}
}  // namespace

void set_adopter(std::function<bool(const fs::path& bundle)> adopt) { adopter_() = std::move(adopt); }

void set_own(Bundle bundle) { own_() = bundle; }
const Bundle& own() { return own_(); }

fs::path own_file(const fs::path& home) { return home / "data" / "trust" / "cacert.pem"; }

std::optional<fs::path> place_own(const fs::path& home) {
    if (own_().pem.empty()) return std::nullopt;
    const auto file = own_file(home);
    if (const auto there = luban::platform::read_file(file); there && *there == own_().pem) return file;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return std::nullopt;
    try {
        luban::platform::write_file_atomic(file.string(), std::string(own_().pem));
    } catch (const std::exception&) {
        return std::nullopt;  // a home that is only read: said by `missing`
    }
    return file;
}

Source source() {
    if (const char* named = std::getenv("SSL_CERT_FILE"); named && *named && !mcpplibs::tinyhttps::load_ca_certs().empty())
        return {"SSL_CERT_FILE", named};
    if (!mcpplibs::tinyhttps::load_ca_certs().empty()) return {"system", {}};
    if (const auto file = packaged_()) return {"xim:ca-certificates", file->parent_path().filename().string()};
    if (!own_().pem.empty()) return {"xlings", std::string(own_().date)};
    return {};
}

std::string missing() {
    static const std::string answer = []() -> std::string {
        // The lookup the TLS client makes for itself: SSL_CERT_FILE, then the system's roots.
        if (!mcpplibs::tinyhttps::load_ca_certs().empty()) return {};
        const auto packaged = packaged_();
        if (packaged && adopted_(*packaged)) return {};
        const auto carried = packaged ? std::nullopt : place_own(Config::paths().homeDir);
        if (carried && adopted_(*carried)) return {};
        if (const auto& bundle = packaged ? packaged : carried)
            return std::format("no trusted root certificates: SSL_CERT_FILE is not set and this system has no CA "
                               "bundle\n  the home holds one: set SSL_CERT_FILE={}", bundle->string());
        return "no trusted root certificates: SSL_CERT_FILE is not set and this system has no CA bundle\n"
               "  set SSL_CERT_FILE to a PEM file of trusted roots, or install them into this home from a "
               "machine that has some: `xlings install ca-certificates`";
    }();
    return answer;
}

}  // namespace xlings::xim::trust
