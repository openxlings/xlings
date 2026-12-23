export module xlings.compat.git;

import std;
import luban.runtime.cancellation;

export namespace xlings::compat::git {

// COMPAT(0.1 -> permanent: the machine's git is whatever it is) the machine's git, for the repositories the library
// does not serve (xlings.core.xim.git_source): which git runs, where a missing one comes from, the certificates and the
// bounds it is given.

// A git a person states: it reads every repository, in the library's place (XLINGS_COMPACT_GIT_BIN).
bool stated();

enum class EnsureMode {
    NeverInstall,
    AutoInstall,
};

// Whether a git runs here, with its environment made ready for a transfer; a missing one is installed (xim:git) where
// the mode allows and XLINGS_NO_AUTO_INSTALL_GIT does not forbid it.
bool ensure_available(EnsureMode mode = EnsureMode::AutoInstall);

// Whether a git is here that has git-lfs: another one leaves the pointers to large files in place, without a word.
bool fetches_large_files();

// #378: CA bundle to pin via GIT_SSL_CAINFO. The linux xim:git static build
// bakes OPENSSLDIR=/etc/ssl, so its default CA FILE is /etc/ssl/cert.pem — a
// BSD/Alpine layout that Debian/Ubuntu/RHEL never create, which kills every
// HTTPS transport. GIT_SSL_CAINFO is the only env that overrides git's
// explicit CURLOPT_CAINFO (SSL_CERT_FILE / CURL_CA_BUNDLE / GIT_SSL_CAPATH
// all lose). Returns "" when the built-in default exists or no known bundle
// is found. Pure; existence probe injected for tests.
std::string resolve_ca_bundle(const std::function<bool(const std::string&)>& exists);

// Both ask `ensure_available` first of all. What git said is the reason of a failure.
using Done = std::expected<void, std::string>;

// `git clone --depth 1` into a directory that does not exist; a stop of the caller's ends it.
Done clone(const std::string& url, const std::filesystem::path& dir, bool submodules,
           luban::runtime::CancellationToken* cancel);

// `git pull --ff-only` from `url`, and where that is refused a reset to its default branch.
Done update(const std::filesystem::path& dir, const std::string& url);

} // namespace xlings::compat::git
