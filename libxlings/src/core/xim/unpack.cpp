module xlings.core.xim.unpack;

import std;
import xlings.core.xim.stages;
import luban.platform;
import xlings.core.xim.extract;

namespace xlings::xim {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kLock = ".lock";

std::string own_name_() {
    std::random_device seed;
    return std::format("{}-{:08x}", luban::platform::get_pid(), static_cast<std::uint32_t>(seed()));
}

std::string file_name_(std::string_view name) {
    std::string out;
    for (const char c : name) out += std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.' ? c : '_';
    return out.empty() ? "archive" : out;
}

// Of commands that ended before they could remove it: nobody holds its lock.
void sweep_(const fs::path& incoming) {
    std::error_code ec;
    std::vector<fs::path> locks;
    for (fs::directory_iterator it(incoming, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == kLock) locks.push_back(it->path());
    for (const auto& lock : locks) {
        luban::platform::FileLock held;
        std::string why;
        if (!held.try_acquire(lock, why)) continue;
        auto directory = lock;
        fs::remove_all(directory.replace_extension(), ec);
        held.release();
        fs::remove(lock, ec);
    }
}

}  // namespace

Unpacking::Unpacking() : slots_(std::clamp<std::ptrdiff_t>(std::thread::hardware_concurrency(), 1, 4)) {}

Unpacking::~Unpacking() {
    std::error_code ec;
    for (auto& [incoming, place] : places_) {
        fs::remove_all(place.directory, ec);
        place.lock.release();
        auto lock = place.directory;
        fs::remove(lock += kLock, ec);
        fs::remove(incoming, ec);   // where it is empty
    }
}

fs::path Unpacking::place_(const fs::path& incoming) {
    std::lock_guard guard(mutex_);
    if (const auto it = places_.find(incoming); it != places_.end()) return it->second.directory;
    const auto one = opening();
    std::error_code ec;
    fs::create_directories(incoming, ec);
    sweep_(incoming);
    auto& place = places_[incoming];
    // Another command that sweeps may take the lock between its making and its being held here, and then the directory
    // of that name with it: another name is taken.
    for (int tries = 0; tries < 8; ++tries) {
        place.directory = incoming / own_name_();
        auto lock = place.directory;
        std::string why;
        if (place.lock.try_acquire(lock += kLock, why)) break;
    }
    fs::create_directories(place.directory, ec);
    return place.directory;
}

Unpacked Unpacking::unpack(const fs::path& incoming, const std::string& name, const fs::path& archive, const ExtractOptions& options) {
    const auto directory = place_(incoming) / file_name_(name);
    slots_.acquire();
    struct Slot {
        std::counting_semaphore<4>& of;
        ~Slot() { of.release(); }
    } slot{slots_};
    stages::Timed timed(stages::Stage::Unpack);
    std::error_code ec;
    {
        const auto one = opening();
        fs::create_directories(directory, ec);
    }
    if (ec) return { directory, std::unexpected(ExtractError{write_failure_kind(ec), directory.string() + ": " + ec.message()}) };
    auto root = extract_archive_detailed(archive, directory, options);
    if (!root) fs::remove_all(directory, ec);
    return { directory, std::move(root) };
}

}  // namespace xlings::xim
