// An image's side of fs_caps (fs/fs_caps.cppm), from mcpplibs.os alone: what openkal states of a
// volume, and nothing of one system's. The manifest selects this unit for the openkal targets.
module xlings.platform;
import :fs_caps;
import std;
import mcpplibs.os;

namespace xlings::platform_impl {

namespace {
namespace os = mcpplibs::os;
constexpr int kFailed = 1;        // the operation was refused
constexpr int kUnsupported = 2;   // the volume, or openkal, has no such operation
}  // namespace

// Published under `to` and never over an entry there (os::fs::place).
int rename_no_replace_native(const std::filesystem::path& from, const std::filesystem::path& to) {
    auto placed = os::fs::place(from, to);
    if (placed) return 0;
    return placed.error().code == os::errc::not_supported ? kUnsupported : kFailed;
}

// An atomic exchange is not one of openkal's guarantees; the caller's fallback applies.
int exchange_native(const std::filesystem::path&, const std::filesystem::path&) { return kUnsupported; }

bool unsupported(int error) { return error == kUnsupported; }

std::uint64_t device_of(const std::filesystem::path& dir) {
    auto id = os::fs::identity_of(dir);
    return id ? id->volume : 0;
}

std::string filesystem_type(const std::filesystem::path& dir) { return os::fs::volume_type(dir); }

bool remote(const std::filesystem::path&, std::string_view) { return false; }

bool owner_only_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_directory(std::filesystem::symlink_status(dir, ec))
        && os::fs::owner_of(dir) == os::fs::owner::this_user;
}

std::vector<std::filesystem::path> runtime_dirs() {
    if (auto dir = os::dirs::runtime(); dir && !dir->empty()) return {*dir / "xlings"};
    return {os::dirs::temp() / "xlings"};
}

}  // namespace xlings::platform_impl
