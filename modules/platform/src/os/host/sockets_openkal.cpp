// xlings.platform:tcp and :local_socket in an image: not provided yet -- every call says so, and the
// image line (design 2026-12-11 X5c) moves them to mcpplibs.os' net and ipc, which have no
// multi-socket wait (U3). The manifest selects this unit for the openkal targets.
module xlings.platform;

import :tcp;
import :local_socket;
import std;

namespace xlings::platform {

namespace {
constexpr std::string_view kAbsent = "sockets are not available in an image yet";
}

TcpStream::TcpStream(std::intptr_t handle) : handle_(handle) {}
TcpStream::TcpStream(TcpStream&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}
TcpStream& TcpStream::operator=(TcpStream&& other) noexcept { handle_ = std::exchange(other.handle_, -1); return *this; }
TcpStream::~TcpStream() = default;
std::expected<TcpStream, std::string> TcpStream::connect_loopback(std::uint16_t, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<std::size_t, std::string> TcpStream::receive(std::span<char>, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<std::optional<std::size_t>, std::string> TcpStream::poll_receive(std::span<char>, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<void, std::string> TcpStream::send_all(std::string_view, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void TcpStream::close() noexcept { handle_ = -1; }

LoopbackListener::LoopbackListener(std::intptr_t handle, std::uint16_t port) : handle_(handle), port_(port) {}
LoopbackListener::LoopbackListener(LoopbackListener&& other) noexcept
    : handle_(std::exchange(other.handle_, -1)), port_(std::exchange(other.port_, 0)) {}
LoopbackListener& LoopbackListener::operator=(LoopbackListener&& other) noexcept {
    handle_ = std::exchange(other.handle_, -1);
    port_ = std::exchange(other.port_, 0);
    return *this;
}
LoopbackListener::~LoopbackListener() = default;
std::expected<LoopbackListener, std::string> LoopbackListener::open(std::uint16_t) {
    return std::unexpected(std::string(kAbsent));
}
std::uint16_t LoopbackListener::port() const { return port_; }
std::expected<std::optional<TcpStream>, std::string> LoopbackListener::accept(std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void LoopbackListener::close() noexcept { handle_ = -1; }

LocalStream::LocalStream(std::intptr_t handle) : handle_(handle) {}
LocalStream::LocalStream(LocalStream&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}
LocalStream& LocalStream::operator=(LocalStream&& other) noexcept { handle_ = std::exchange(other.handle_, -1); return *this; }
LocalStream::~LocalStream() = default;
std::expected<LocalStream, std::string> LocalStream::connect(const std::filesystem::path&, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<std::optional<std::size_t>, std::string> LocalStream::poll_receive(std::span<char>, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<void, std::string> LocalStream::send_all(std::string_view, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void LocalStream::close() noexcept { handle_ = -1; }

LocalListener::LocalListener(std::intptr_t handle, std::filesystem::path path) : handle_(handle), path_(std::move(path)) {}
LocalListener::LocalListener(LocalListener&& other) noexcept
    : handle_(std::exchange(other.handle_, -1)), path_(std::move(other.path_)) {}
LocalListener& LocalListener::operator=(LocalListener&& other) noexcept {
    handle_ = std::exchange(other.handle_, -1);
    path_ = std::move(other.path_);
    return *this;
}
LocalListener::~LocalListener() = default;
std::expected<LocalListener, std::string> LocalListener::listen(const std::filesystem::path&) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<std::optional<LocalStream>, std::string> LocalListener::accept(std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void LocalListener::close() noexcept { handle_ = -1; }

std::vector<std::size_t> wait_readable(std::span<const std::intptr_t>, std::chrono::milliseconds) { return {}; }
std::size_t local_socket_path_max() { return 0; }

}  // namespace xlings::platform
