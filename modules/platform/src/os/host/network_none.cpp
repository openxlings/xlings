// xlings.platform:network where proxy network sessions do not exist (macOS, Windows, an image):
// every call answers that they need Linux. The manifest selects this unit for those targets.
module xlings.platform;

import :network;

import std;

namespace xlings::platform::network {
std::expected<std::vector<Address>, std::string> resolve_proxy(std::string_view, std::uint16_t) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<void, std::string> enable_loopback() { return std::unexpected("proxy network sessions need Linux"); }
std::expected<int, std::string> listen_loopback(std::uint16_t) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<std::uint16_t, std::string> bound_port(int) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<std::optional<int>, std::string> accept(int) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<Connecting, std::string> connect_to(const Address&) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<std::optional<bool>, std::string> connected(int) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<std::optional<std::size_t>, std::string> receive(int, std::span<char>) { return std::unexpected("proxy network sessions need Linux"); }
std::expected<std::optional<std::size_t>, std::string> send(int, std::string_view) { return std::unexpected("proxy network sessions need Linux"); }
bool shutdown_write(int) { return false; }
}  // namespace xlings::platform::network
