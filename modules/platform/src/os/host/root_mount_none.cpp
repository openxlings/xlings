// xlings.platform root_mount where the Linux kernel's mechanisms are not (macOS, Windows, an image): every
// call says it cannot. The manifest selects this unit for those targets.
module;

module xlings.platform.root_mount;

import std;

namespace xlings::platform::root_mount {

std::expected<std::array<int, 3>, std::string> capture() {
    return std::unexpected("root mount updates require Linux mount namespaces");
}

std::expected<void, std::string> normalize(std::array<int, 3>& target) {
    return std::unexpected("root mount namespace authority requires Linux");
}

std::expected<void, std::string> update(std::span<const int, 3> target,
                                        std::span<const Binding> add,
                                        std::span<const std::filesystem::path> remove) {
    return std::unexpected("root mount updates require Linux mount namespaces");
}
} // namespace xlings::platform::root_mount
