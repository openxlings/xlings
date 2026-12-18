// What this process trusts on the network. The connectivity check of the network group is not
// in this level; the trust roots are, because a transfer cannot verify a server without them.
export module libxlings.network;

import std;

export namespace libxlings::network {

// How this program takes the home's trust roots. A transfer over HTTPS that finds no trust roots
// in this process (SSL_CERT_FILE unset, no CA bundle in the system: a minimal root) calls `adopt`
// once with the home's `ca-certificates` bundle; `adopt` makes the process trust it (the xlings
// program sets SSL_CERT_FILE for itself and the programs it starts) and returns whether it did.
// Without an adopter the library changes nothing in the process, and the transfer is
// `libxlings.network`, naming the bundle's path; with no bundle either, it names
// `xlings install ca-certificates`. Either fails before the first attempt: no mirror and no retry
// can verify a server against nothing.
void set_trust_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt);

}  // namespace libxlings::network
