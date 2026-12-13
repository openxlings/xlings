// tray where no backend serves the system (an image): no status area. The manifest selects this unit.
module tray;

import std;

namespace tray::native {
std::expected<std::unique_ptr<Icon>, std::string> create(std::string, std::string) {
    return std::unexpected("no status area on this system");
}
}  // namespace tray::native
