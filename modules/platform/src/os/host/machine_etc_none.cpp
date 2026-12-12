// xlings.platform:machine_etc where no POSIX descriptors anchor a machine's /etc (Windows, an image):
// every write and read says so. The manifest selects this unit for those targets.
module xlings.platform;
import std;
import mcpplibs.os;
import :machine_etc;

namespace xlings::platform::machine_etc {
namespace {
namespace fs = std::filesystem;
}

Directory::Directory(int descriptor) : descriptor_{descriptor} {}
Directory::Directory(Directory&& other) noexcept : descriptor_{std::exchange(other.descriptor_, -1)} {}
Directory& Directory::operator=(Directory&& other) noexcept {
    if (this != &other) {
        descriptor_ = std::exchange(other.descriptor_, -1);
    }
    return *this;
}
Directory::~Directory() {
}
std::expected<Directory, std::string> Directory::open(const fs::path& root, bool create) {
    return std::unexpected("anchored machine /etc writes are unsupported here (POSIX descriptors anchor them)");
}
std::expected<bool, std::string> Directory::ensure_directory(const fs::path& relative,
                                                            std::optional<unsigned> mode) {
    return std::unexpected("anchored machine /etc writes are unsupported here (POSIX descriptors anchor them)");
}
std::expected<bool, std::string> Directory::link_missing(const fs::path& relative, const fs::path& target) {
    return std::unexpected("anchored machine /etc writes are unsupported here (POSIX descriptors anchor them)");
}
std::expected<bool, std::string> Directory::write_missing(const fs::path& relative, std::string_view bytes) {
    return std::unexpected("anchored machine /etc writes are unsupported here (POSIX descriptors anchor them)");
}
std::expected<std::optional<std::string>, std::string>
Directory::read_regular(const fs::path& relative, bool singleLink) const {
    return std::unexpected("anchored machine /etc reads are unsupported here (POSIX descriptors anchor them)");
}
std::expected<std::vector<std::string>, std::string>
Directory::append_named(const fs::path& relative, std::span<const std::pair<std::string, std::string>> rows) {
    return std::unexpected("anchored machine /etc writes are unsupported here (POSIX descriptors anchor them)");
}
}
