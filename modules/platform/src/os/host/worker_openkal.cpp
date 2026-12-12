// xlings.platform.worker in an image (the manifest selects this unit for the openkal targets). The
// worker itself is the native program the host door runs (session family design S2c): its trace and
// its captured output are never asked for here. The recipe logs an image reads and prepares are
// held to their rule by status: a name, a directory that is not a link, a regular file that is not a
// link -- checked before the file is opened, where the native units open without following a link.
module xlings.platform.worker;
import std;
import mcpplibs.os;
import xlings.platform;

namespace xlings::platform::worker {

namespace {

bool plain_name(std::string_view name) {
    return !name.empty() && name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos &&
           name != "." && name != "..";
}

}  // namespace

bool install_trace(mcpplibs::os::channel::endpoint&) { return false; }

struct OutputCapture::State {};
OutputCapture::OutputCapture(const std::filesystem::path& path) {
    throw std::runtime_error(std::format("cannot capture recipe output in {}: an image runs no hook worker", path.string()));
}
OutputCapture::~OutputCapture() = default;

std::expected<std::string, std::string> read_log(const std::filesystem::path& root, std::string_view name) {
    if (!plain_name(name)) return std::unexpected("invalid recipe log name");
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(root, ec)))
        return std::unexpected("cannot open owned recipe directory");
    const auto file = root / std::string(name);
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file, ec)))
        return std::unexpected("recipe log must be a regular file");
    auto contents = mcpplibs::os::fs::read(file, (std::size_t{32} << 20) + 1);
    if (!contents) return std::unexpected("cannot read recipe output");
    if (contents->size() > (std::size_t{32} << 20)) return std::unexpected("recipe output exceeds 32 MiB log limit");
    return *contents;
}

bool prepare_log(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (std::filesystem::exists(status)) return std::filesystem::is_regular_file(status);
    return static_cast<bool>(mcpplibs::os::fs::append(path, {}));
}

}  // namespace xlings::platform::worker
