// luban.vm.vz where there is no Virtualization.framework (every system but macOS): it says so. The
// manifest selects this unit.
module luban.vm.native.vz;

import std;

namespace luban::vm::vz {

namespace fs = std::filesystem;

std::string unsupported() { return "a virtual machine of Virtualization.framework runs on macOS"; }
std::expected<void, std::string> validate(const Plan&) { return std::unexpected(unsupported()); }
int run(const Plan&, const std::function<void()>&) { return 1; }
void set_grants(const std::map<std::string, std::pair<fs::path, bool>>&) {}
void stop() {}

}  // namespace luban::vm::vz
